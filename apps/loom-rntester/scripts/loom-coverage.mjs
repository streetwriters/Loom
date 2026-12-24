#!/usr/bin/env node
// The Loom tab's coverage gate. Every public export, every prop props.d.ts adds and every docs heading must map to at
// least one example id (a `<Module>/<example name>` of the Loom tab) or a scripted test id (`script:<name>`) in
// loom/coverage.json, unless it is listed in `ignore` with a reason. Fails on an unmapped item, a mapping to an id that
// does not exist, or a stale item that is no longer in the sources.
// Usage: node scripts/loom-coverage.mjs [--list]   (--list prints every item still unmapped)
import fs from 'node:fs';
import path from 'node:path';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repo = path.resolve(app, '../..');
const pkg = path.join(repo, 'packages/react-native-loom');
const coveragePath = path.join(app, 'loom/coverage.json');

const items = new Set();

// Exports of the type entry points of Loom and its packages.
const entries = [
  ...['index', 'signals', 'internals', 'host'].map(entry => [entry, path.join(pkg, `${entry}.d.ts`)]),
  ...['list', 'motion', 'paint', 'startup', 'transitions'].map(name => [`@react-native-loom/${name}`, path.join(repo, 'packages', name, 'index.d.ts')]),
];
for (const [entry, file] of entries) {
  const source = fs.readFileSync(file, 'utf8');
  for (const m of source.matchAll(/^export\s+(?:declare\s+)?(?:default\s+)?(?:abstract\s+)?(?:function|const|let|class|type|interface|enum|namespace)\s+([A-Za-z_$][\w$]*)/gm)) {
    items.add(`export:${entry}:${m[1]}`);
  }
  for (const m of source.matchAll(/^export\s+(?:type\s+)?\{([^}]*)\}/gm)) {
    for (const part of m[1].split(',')) {
      const name = part.trim().split(/\s+as\s+/).pop().trim();
      if (name) items.add(`export:${entry}:${name}`);
    }
  }
}

// Props and style keys added to React Native's interfaces.
{
  const source = fs.readFileSync(path.join(pkg, 'props.d.ts'), 'utf8');
  for (const block of source.matchAll(/interface\s+(\w+)[^{]*\{(?!\})([\s\S]*?)\n  \}/g)) {
    for (const m of block[2].matchAll(/^\s{4}(\w+)\??:/gm)) items.add(`prop:${block[1]}.${m[1]}`);
  }
}

// Runtime settings (the LoomSettings interface) and Expo plugin options (its defaults), so an undocumented one is caught.
{
  const source = fs.readFileSync(path.join(pkg, 'index.d.ts'), 'utf8');
  const body = source.match(/export interface LoomSettings \{([\s\S]*?)^\}/m)?.[1] ?? '';
  for (const m of body.matchAll(/^  (\w+)\??:/gm)) items.add(`setting:${m[1]}`);
  const plugin = fs.readFileSync(path.join(pkg, 'plugin/index.js'), 'utf8');
  const defaults = plugin.match(/const DEFAULTS = \{([^}]*)\}/)?.[1] ?? '';
  for (const m of defaults.matchAll(/(\w+):/g)) items.add(`expo-option:${m[1]}`);
}

// Docs headings.
const docs = path.join(repo, 'website');
const walk = dir => fs.readdirSync(dir, {withFileTypes: true}).flatMap(e => (e.isDirectory() ? walk(path.join(dir, e.name)) : e.name.endsWith('.md') ? [path.join(dir, e.name)] : []));
for (const file of [...walk(path.join(docs, 'reference')), ...walk(path.join(docs, 'docs'))]) {
  const rel = path.relative(docs, file);
  let fence = false;
  for (const line of fs.readFileSync(file, 'utf8').split('\n')) {
    if (line.startsWith('```')) fence = !fence;
    const m = !fence && line.match(/^#{2,3}\s+(.+?)\s*$/);
    if (m) items.add(`doc:${rel}#${m[1].replace(/`/g, '')}`);
  }
}

// loom/coverage/<module>.json maps items to example ids and may list scripted tests; ignore.json lists items no
// example can reach, each with a reason.
const coverage = {items: {}, ignore: {}, scripts: []};
const coverageDir = path.join(app, 'loom/coverage');
for (const file of fs.readdirSync(coverageDir).filter(f => f.endsWith('.json'))) {
  const part = JSON.parse(fs.readFileSync(path.join(coverageDir, file), 'utf8'));
  for (const [item, ids] of Object.entries(part.items ?? {})) coverage.items[item] = [...(coverage.items[item] ?? []), ...ids];
  Object.assign(coverage.ignore, part.ignore ?? {});
  coverage.scripts.push(...(part.scripts ?? []));
}

// Example ids that exist: every module is compiled and evaluated with stubbed native imports, and its examples' names are read.
const examples = new Set();
const modulesDir = path.join(app, 'loom/modules');
const require = createRequire(import.meta.url);
const babel = require(path.join(app, 'node_modules/@babel/core'));
const stub = () => new Proxy(function () {}, {
  get: (_, key) => (key === Symbol.toPrimitive ? () => 0 : key === '__esModule' ? false : stub()),
  apply: () => stub(),
  construct: () => stub(),
});
const cache = new Map();
function load(file) {
  if (cache.has(file)) return cache.get(file).exports;
  const {code} = babel.transformFileSync(file, {
    babelrc: false,
    configFile: false,
    presets: [[path.join(app, 'node_modules/@react-native/babel-preset'), {disableImportExportTransform: false}]],
  });
  const module = {exports: {}};
  cache.set(file, module);
  const localRequire = id => {
    if (id.startsWith('.')) {
      const resolved = path.resolve(path.dirname(file), id);
      return load(fs.existsSync(resolved + '.js') ? resolved + '.js' : resolved);
    }
    if (id === 'react') return require(path.join(app, 'node_modules/react'));
    return stub();
  };
  new Function('module', 'exports', 'require', code)(module, module.exports, localRequire);
  return module.exports;
}
const rules = require(path.join(app, 'loom/rules.js'));
const ruleProblems = [];
for (const file of fs.existsSync(modulesDir) ? fs.readdirSync(modulesDir).filter(f => f.endsWith('.js') && !f.includes('.shared.')) : []) {
  const exported = load(path.join(modulesDir, file)).default;
  for (const example of exported.examples) examples.add(`${exported.moduleKey}/${example.name}`);
  const entries = rules[exported.moduleKey] ?? [];
  for (const example of exported.examples) {
    const hit = entries.find(([pattern]) => pattern.test(example.name));
    if (hit == null) ruleProblems.push(`no pass rule: ${exported.moduleKey}/${example.name}`);
    else if (hit[1].twin?.startsWith('+') && !exported.examples.some(e => e.name === example.name + hit[1].twin.slice(1))) ruleProblems.push(`no twin ${example.name}${hit[1].twin.slice(1)} for ${exported.moduleKey}/${example.name}`);
  }
}
const scripts = new Set(coverage.scripts ?? []);

const problems = [...ruleProblems];
for (const item of items) {
  if (item in coverage.ignore) continue;
  const ids = coverage.items[item];
  if (!ids || ids.length === 0) problems.push(`unmapped: ${item}`);
}
for (const [item, ids] of Object.entries(coverage.items)) {
  if (!items.has(item)) problems.push(`stale: ${item}`);
  for (const id of ids) if (!(id.startsWith('script:') ? scripts.has(id.slice(7)) : examples.has(id))) problems.push(`missing id ${id} for ${item}`);
}
for (const [item, reason] of Object.entries(coverage.ignore)) if (!reason) problems.push(`ignore without a reason: ${item}`);

const mapped = [...items].filter(i => i in coverage.ignore || coverage.items[i]?.length).length;
console.log(`${mapped}/${items.size} items covered, ${examples.size} examples`);
if (problems.length) {
  const all = process.argv.includes('--list');
  console.log(problems.slice(0, all ? Infinity : 40).join('\n') + (!all && problems.length > 40 ? `\n... ${problems.length - 40} more` : ''));
  process.exit(1);
}
