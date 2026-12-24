#!/usr/bin/env node
// Compares Oracle Probe snapshots of the Loom flavor with cached Stock baselines.
//   node scripts/oracle-diff.mjs record <platform> <log>   store the stock snapshots in the baseline cache
//   node scripts/oracle-diff.mjs diff <platform> <log>     diff the loom snapshots against the baselines
// <log> is a directory of snapshot files the probe wrote in the app's storage (a console log of chunked lines also works).
import fs from 'node:fs';
import path from 'node:path';

const baselines = process.env.LOOM_ORACLE_BASELINES ?? '/Volumes/Data/loom-oracle-baselines';
const reports = process.env.LOOM_ORACLE_REPORTS ?? '/Volumes/Data/loom-oracle-reports';
const tolerance = 0.5;
const [mode, platform, log] = process.argv.slice(2);
if (!['record', 'diff', 'parity'].includes(mode) || !platform || !log) {
  console.error('usage: oracle-diff.mjs record|diff <platform> <log>');
  process.exit(2);
}

function snapshotsOf(file) {
  if (fs.statSync(file).isDirectory()) {
    const byLabel = {};
    const files = [];
    const walk = dir => {
      for (const entry of fs.readdirSync(dir, {withFileTypes: true})) {
        if (entry.isDirectory()) walk(path.join(dir, entry.name));
        else if (entry.name.endsWith('.json')) files.push(path.join(dir, entry.name));
      }
    };
    walk(file);
    files.sort((a, b) => path.basename(a).localeCompare(path.basename(b), undefined, {numeric: true}));
    for (const name of files) {
      const value = JSON.parse(fs.readFileSync(name, 'utf8'));
      Object.assign((byLabel[value.label] ??= {}), value);
    }
    return byLabel;
  }
  const finished = [];
  const open = new Map();
  for (const line of fs.readFileSync(file, 'utf8').split('\n')) {
    const match = /\[oracle (\w+) (\d+)\/(\d+)\] (.*)~$/.exec(line);
    if (match == null) continue;
    let entry = open.get(match[1]);
    // The same id twice: an app restart reused it, so the earlier snapshot is done (complete or not).
    if (entry != null && (entry.parts.has(+match[2]) || entry.count !== +match[3])) {
      finished.push(entry);
      entry = undefined;
    }
    entry ??= {count: +match[3], parts: new Map()};
    entry.parts.set(+match[2], match[4].replaceAll('\\134', '\\'));
    open.set(match[1], entry);
  }
  finished.push(...open.values());
  const byLabel = {};
  for (const {count, parts} of finished) {
    if (parts.size !== count) {
      console.error(`incomplete snapshot: ${parts.size}/${count} chunks`);
      process.exitCode = 3;
      continue;
    }
    const text = Array.from({length: count}, (_, i) => parts.get(i + 1)).join('');
    try {
      const value = JSON.parse(text);
      const entry = (byLabel[value.label] ??= {});
      Object.assign(entry, value);
    } catch {}
  }
  return byLabel;
}

function flatten(nodes, out = new Map()) {
  for (const node of nodes ?? []) {
    out.set(node.path, node);
    flatten(node.children, out);
  }
  return out;
}

// Native subtrees an Animated loop moves while the snapshot is taken (two stock runs differ there): their frames and alpha are not compared.
const animatedSubtrees = JSON.parse(fs.readFileSync(new URL('../animated-subtrees.json', import.meta.url), 'utf8'));
// Examples whose stock run crashes the app: there is no stock tree to compare, and what Loom renders instead is documented.
const stockCrashes = JSON.parse(fs.readFileSync(new URL('../known-stock-crashes.json', import.meta.url), 'utf8'));
// Load logs print each event's time and a URL carries a timestamp: the times are not compared.
const timeless = text => (typeof text === 'string' ? text.replace(/\(\+\d+ms\)/g, '(+ms)').replace(/t=\d+/g, 't=') : text);
// Examples whose content from some node on is fed by the network (a load log, remote images): their load events and sizes differ
// between two Stock runs. From a listed node on, that node, its later siblings and their subtrees are not compared, and the
// frames of the ancestors whose size they set are not either.
const networkFrom = JSON.parse(fs.readFileSync(new URL('../network-subtrees.json', import.meta.url), 'utf8'));
const close = (a, b) => a.length === b.length && a.every((v, i) => Math.abs(v - b[i]) <= tolerance);

function compare(stock, loom) {
  const problems = [];
  const moving = animatedSubtrees[(stock.label ?? '').replace(/^ex-/, '')] ?? [];
  const net = networkFrom[(stock.label ?? '').replace(/^ex-/, '')] ?? [];
  const inNetwork = key => net.some(from => {
    const cut = from.lastIndexOf('/');
    const parent = from.slice(0, cut);
    const index = Number(from.slice(cut + 1));
    return key.startsWith(parent + '/') && Number(key.slice(parent.length + 1).split('/')[0]) >= index;
  });
  const setsNetworkSize = key => net.some(from => from.startsWith(key + '/'));
  const isMoving = (key) => moving.some((prefix) => key === prefix || key.startsWith(prefix + '/'));
  const crashed = (stock.label ?? '').replace(/^ex-/, '') in stockCrashes && !stock.views;
  const a = flatten(stock.views ? [stock.views] : []);
  const b = flatten(crashed ? [] : loom.views ? [loom.views] : []);
  // UIKit's own chrome (scroll indicators that flash with scrolling, touch pass-through containers) is not what a renderer produces.
  const chrome = [...a.values(), ...b.values()].filter(v => typeof v.type === 'string' && v.type.startsWith('_UI')).map(v => v.path);
  const inChrome = key => chrome.some(prefix => key === prefix || key.startsWith(prefix + '/'));
  for (const [key, node] of a) {
    if (inChrome(key) || inNetwork(key)) continue;
    const other = b.get(key);
    if (other == null) {
      problems.push(`${key} ${node.type}: missing under Loom`);
      continue;
    }
    if (node.type !== other.type && node.text === undefined) {
      problems.push(`${key}: type ${node.type} vs ${other.type}`);
    }
    if (timeless(node.text) !== timeless(other.text)) problems.push(`${key}: text ${JSON.stringify(node.text)} vs ${JSON.stringify(other.text)}`);
    // Fabric never lays out a display:none view (it stays hidden at a stale recycled position), so only its size is compared.
    const noLayout = (v) => v.visibility === 4 && v.frame?.[2] === 0 && v.frame?.[3] === 0;
    // A text field's placeholder label loses the room UIKit keeps for the clear button, whose size UIKit sets when it
    // last rebuilt the button for that view instance (a recycled field keeps its old one), so its width is not compared.
    const placeholderLabel = node.type === 'UITextFieldLabel' && other.type === 'UITextFieldLabel';
    const sameFrame = (x, y) =>
      noLayout(node) && noLayout(other)
        ? x[2] === y[2] && x[3] === y[3]
        : placeholderLabel
          ? close([x[0], x[1], x[3]], [y[0], y[1], y[3]])
          : close(x, y);
    if (!node.animated && !isMoving(key) && !setsNetworkSize(key) && node.frame && other.frame && !sameFrame(node.frame, other.frame)) {
      problems.push(`${key} ${node.type}: frame [${node.frame}] vs [${other.frame}]`);
    }
    for (const field of ['label', 'testID', 'alpha', 'visibility', 'inset', 'image']) {
      if ((node.animated || isMoving(key)) && field === 'alpha') continue;
      if (JSON.stringify(node[field]) !== JSON.stringify(other[field])) {
        problems.push(`${key}: ${field} ${JSON.stringify(node[field])} vs ${JSON.stringify(other[field])}`);
      }
    }
    if (JSON.stringify(node.props) !== JSON.stringify(other.props)) problems.push(`${key} ${node.type}: props differ`);
    if (JSON.stringify(node.handlers) !== JSON.stringify(other.handlers)) problems.push(`${key} ${node.type}: handlers differ`);
  }
  for (const [key, node] of b) {
    if (inChrome(key) || inNetwork(key)) continue;
    if (!a.has(key)) problems.push(`${key} ${node.type}: extra under Loom`);
  }
  // What JS reads of each node: frame (measureInWindow), measure and getBoundingClientRect. A folded region has no fibers
  // under Loom (its views are checked by the native comparison above), so the two fiber trees are walked together and a
  // subtree is compared only where both have the same type and child count.
  const compareReads = (node, other) => {
    for (const field of node.animated ? [] : ['frame', 'measure', 'rect']) {
      const x = node[field];
      const y = other[field];
      if (x == null || y == null) {
        if (JSON.stringify(x ?? null) !== JSON.stringify(y ?? null)) problems.push(`js ${node.path} ${node.type}: ${field} ${JSON.stringify(x)} vs ${JSON.stringify(y)}`);
      } else if (x.length !== y.length || x.some((v, i) => v === null || y[i] === null ? v !== y[i] : Math.abs(v - y[i]) > tolerance)) {
        problems.push(`js ${node.path} ${node.type}: ${field} [${x}] vs [${y}]`);
      }
    }
    const a = node.children ?? [];
    const b = other.children ?? [];
    if (a.length !== b.length) return;
    a.forEach((child, i) => {
      if (child.type === b[i].type) compareReads(child, b[i]);
    });
  };
  const stockTrees = stock.trees ?? [];
  const loomTrees = loom.trees ?? [];
  if (stockTrees.length === loomTrees.length) {
    stockTrees.forEach((tree, i) => {
      if (tree.type === loomTrees[i].type) compareReads(tree, loomTrees[i]);
    });
  }
  if (JSON.stringify(stock.events?.counts) !== JSON.stringify(loom.events?.counts)) {
    problems.push(`event counts ${JSON.stringify(stock.events?.counts)} vs ${JSON.stringify(loom.events?.counts)}`);
  }
  const lines = (s) => s.textLayout ?? [];
  const x = lines(stock);
  const y = lines(loom);
  if (x.length !== y.length) problems.push(`onTextLayout: ${x.length} lines vs ${y.length}`);
  x.forEach((line, i) => {
    const other = y[i];
    if (other == null) return;
    if (line.text !== other.text) problems.push(`onTextLayout line ${i}: text differs`);
    for (const k of ['x', 'y', 'width', 'height', 'ascender', 'descender', 'capHeight', 'xHeight']) {
      if (Math.abs((line[k] ?? 0) - (other[k] ?? 0)) > tolerance) problems.push(`onTextLayout line ${i} ${k}: ${line[k]} vs ${other[k]}`);
    }
  });
  return problems;
}

// A field that differs between two Stock runs is not a Loom difference: LOOM_ORACLE_STOCK_B names a second Stock run, and the
// problems found between the baseline and that run (identified without their values) are left out of the Loom diff.
const problemId = problem => {
  const [, head = '', rest = problem] = problem.match(/^((?:js )?\S+)(.*)$/s) ?? [];
  return head + rest.replace(/"(?:[^"\\]|\\.)*"/g, '').replace(/\[[^\]]*\]/g, '').replace(/-?\d+(\.\d+)?/g, '');
};
const stockB = process.env.LOOM_ORACLE_STOCK_B ? snapshotsOf(process.env.LOOM_ORACLE_STOCK_B) : {};

const snapshots = snapshotsOf(log);
const dir = path.join(baselines, platform);
if (mode === 'parity') {
  // An example with the parity rule against its '+suffix' twin in the same run (rules.json of the run).
  const rules = JSON.parse(fs.readFileSync(process.argv[5], 'utf8'));
  const rows = [];
  for (const [key, rule] of Object.entries(rules)) {
    if (rule?.rule !== 'parity' || !rule.twin?.startsWith('+')) continue;
    const a = snapshots[`ex-${key}`] ?? snapshots[key];
    const b = snapshots[`ex-${key}${rule.twin.slice(1)}`] ?? snapshots[`${key}${rule.twin.slice(1)}`];
    rows.push({label: key, problems: a == null || b == null ? ['missing snapshot of the example or its twin'] : compare(b, a)});
  }
  const bad = rows.filter(r => r.problems.length > 0);
  console.log(`${rows.length - bad.length}/${rows.length} twin pairs identical`);
  for (const r of bad) console.log(`  ${r.label}: ${r.problems.slice(0, 3).join(' | ')}`);
  process.exit(bad.length === 0 ? 0 : 1);
} else if (mode === 'record') {
  fs.mkdirSync(dir, {recursive: true});
  for (const [label, snapshot] of Object.entries(snapshots)) {
    fs.writeFileSync(path.join(dir, label + '.json'), JSON.stringify(snapshot));
  }
  console.log(`recorded ${Object.keys(snapshots).length} stock snapshots for ${platform}`);
} else {
  if (Object.keys(snapshots).length === 0 || process.exitCode === 3) {
    console.error(`oracle diff compared nothing reliable: no loom snapshots${process.exitCode === 3 ? ' (incomplete snapshots in the log)' : ''}`);
    process.exit(4);
  }
  const rows = [];
  let masked = 0;
  for (const [label, loom] of Object.entries(snapshots)) {
    // `ready` marks the probe's launch, not a screen.
    if (label === 'ready') continue;
    const file = path.join(dir, label + '.json');
    if (!fs.existsSync(file)) {
      rows.push({label, problems: ['no stock baseline']});
      continue;
    }
    const stock = JSON.parse(fs.readFileSync(file, 'utf8'));
    let problems = compare(stock, loom);
    if (stockB[label] != null) {
      const unstable = new Set(compare(stock, stockB[label]).map(problemId));
      const kept = problems.filter(p => !unstable.has(problemId(p)));
      masked += problems.length - kept.length;
      problems = kept;
    }
    rows.push({label, problems});
  }
  fs.mkdirSync(reports, {recursive: true});
  const esc = s => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;');
  const html = `<!doctype html><meta charset=utf-8><title>Loom oracle diff</title><body style="font:14px system-ui;margin:24px"><h1>Loom oracle diff (${esc(platform)})</h1>${rows
    .map(r => `<h2>${esc(r.label)}: ${r.problems.length === 0 ? 'identical' : r.problems.length + ' differences'}</h2><ul>${r.problems.map(p => `<li>${esc(p)}</li>`).join('')}</ul>`)
    .join('')}`;
  fs.writeFileSync(path.join(reports, 'latest.html'), html);
  // Snapshots are matched by name: a stock baseline Loom never produced (every one of them under a full run) is reported apart.
  const stockOnly = process.env.ONLY || !fs.existsSync(dir) ? [] : fs.readdirSync(dir).filter(f => f.endsWith('.json') && !(f.slice(0, -5) in snapshots)).map(f => f.slice(0, -5));
  const bad = rows.filter(r => r.problems.length > 0);
  console.log(`${rows.length - bad.length}/${rows.length} snapshots identical (${masked} differences also differ between two Stock runs and are not counted); report ${path.join(reports, 'latest.html')}`);
  for (const r of bad) console.log(`  ${r.label}: ${r.problems.slice(0, 3).join(' | ')}`);
  if (stockOnly.length > 0) console.log(`  unmatched: ${stockOnly.length} stock baselines without a Loom snapshot: ${stockOnly.join(', ')}`);
  process.exit(bad.length === 0 && stockOnly.length === 0 ? 0 : 1);
}
