'use strict';

/**
 * The project index: every app file's flow summary (babel/flow.js) and the props, hook parameters and contexts they
 * join to, solved over the whole project. Metro's main process builds it once at startup (`prepare`, from `withLoom`
 * in integration/metro.js) before any file is transformed; each transform worker reads it (`load`) and solves only its
 * own file on top.
 *
 * Fast on a second start: a summary is kept by the file's mtime and size, and a worker that compiled a changed file
 * leaves its fresh summary in `updates/`, so a start parses only files changed while Metro was not running. `hash`
 * covers what one file's output can depend on in other files (the joined values, what exports hold, what exported
 * functions read and return). Metro's `cacheVersion` includes it, so a module is never reused from its cache after a
 * flow into it changed: every release build (a fresh Metro) compiles against the current project.
 */
const fs = require('fs');
const nodePath = require('path');
const crypto = require('crypto');
const flow = require('./flow');

const INDEX_VERSION = 1;
const SKIP_DIRS = new Set(['node_modules', 'Pods', '__tests__', '__mocks__']);
/** Skipped only beside a package.json: deeper, these are names an app gives its own folders. */
const SKIP_PACKAGE_DIRS = new Set(['android', 'ios', 'build', 'dist', 'coverage', 'vendor', 'web-build']);

function cacheDir(root) {
  return nodePath.join(root, 'node_modules', '.cache', 'react-native-loom', 'flow');
}

/** The app's source files: .js/.jsx/.ts/.tsx under `root`, without dependencies, native projects or tests. */
function listFiles(root) {
  const out = [];
  const walk = dir => {
    let entries;
    try {
      entries = fs.readdirSync(dir, {withFileTypes: true});
    } catch (error) {
      return;
    }
    const isPackage = dir === root || entries.some(entry => entry.name === 'package.json');
    for (const entry of entries) {
      if (entry.name[0] === '.') {
        continue;
      }
      const full = nodePath.join(dir, entry.name);
      if (entry.isDirectory()) {
        if (!SKIP_DIRS.has(entry.name) && !(isPackage && SKIP_PACKAGE_DIRS.has(entry.name))) {
          walk(full);
        }
      } else if (/\.(jsx?|tsx?)$/.test(entry.name) && !entry.name.endsWith('.d.ts') && !/\.(test|spec)\.[jt]sx?$/.test(entry.name)) {
        out.push(full);
      }
    }
  };
  walk(root);
  return out.sort();
}

function stamp(file) {
  try {
    const stat = fs.statSync(file);
    return {m: stat.mtimeMs, s: stat.size};
  } catch (error) {
    return null;
  }
}

function readJson(file) {
  try {
    return JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch (error) {
    return null;
  }
}

function writeAtomic(file, text) {
  const temp = file + '.' + process.pid + '.' + Math.random().toString(36).slice(2) + '.tmp';
  fs.writeFileSync(temp, text);
  fs.renameSync(temp, file);
}

// Files outside the index (a workspace package reached by a relative path): summarised on first use, by mtime.
const outside = new Map();

function lazySummary(file, root) {
  const now = stamp(file);
  if (now === null) {
    return null;
  }
  const cached = outside.get(file);
  if (cached !== undefined && cached.m === now.m && cached.s === now.s) {
    return cached.summary;
  }
  const summary = flow.summarizeFile(file, root);
  outside.set(file, {m: now.m, s: now.s, summary});
  return summary;
}

/** An `env` in which every parameter is Loom state: what an exported helper reads at most. */
const ALL_LOOM = new Proxy([], {get: (target, key) => (typeof key === 'string' && /^\d+$/.test(key) ? flow.LOOM : target[key])});

/** What other files can see of `file`: each export's value, and for an exported function what it reads and returns. */
function outgoingOf(file, summary, solver) {
  const out = {};
  if (summary === null) {
    return out;
  }
  for (const name of Object.keys(summary.exports).sort()) {
    const ref = summary.exports[name];
    const target = solver.canon(ref);
    const fn = target !== null && target[0] === 'fn' ? solver.fnOf(target) : null;
    out[name] = fn !== null
      ? [fn.kind, solver.readsValue(fn, null), solver.readsValue(fn, ALL_LOOM), solver.value(fn.returns, null), solver.value(fn.returns, ALL_LOOM)]
      : [solver.value(ref), solver.kindOf(ref)];
  }
  return out;
}

function sortedEntries(map) {
  return [...map.entries()].filter(([, value]) => value > 0).sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0));
}

/** Brings the index of `root` up to date and solves it. Returns where it is, its hash and what it took. */
function prepare(root) {
  const started = Date.now();
  const dir = cacheDir(root);
  fs.mkdirSync(nodePath.join(dir, 'updates'), {recursive: true});
  let index = readJson(nodePath.join(dir, 'index.json'));
  if (index === null || index.v !== INDEX_VERSION || index.sv !== flow.SUMMARY_VERSION || index.root !== root) {
    index = {files: {}};
  }
  const updates = new Map();
  const updateFiles = [];
  for (const name of fs.readdirSync(nodePath.join(dir, 'updates'))) {
    const full = nodePath.join(dir, 'updates', name);
    updateFiles.push(full);
    const update = readJson(full);
    if (update !== null && typeof update.file === 'string') {
      updates.set(update.file, update);
    }
  }
  const files = {};
  let parsed = 0;
  for (const file of listFiles(root)) {
    const now = stamp(file);
    if (now === null) {
      continue;
    }
    const update = updates.get(file);
    const previous = index.files[file];
    if (update !== undefined && update.m === now.m && update.s === now.s) {
      files[file] = {m: now.m, s: now.s, summary: update.summary};
    } else if (previous !== undefined && previous.m === now.m && previous.s === now.s) {
      files[file] = previous;
    } else {
      files[file] = {m: now.m, s: now.s, summary: flow.summarizeFile(file, root)};
      parsed++;
    }
  }
  const summaries = new Map(Object.keys(files).map(file => [file, files[file].summary]));
  const summaryOf = file => (summaries.has(file) ? summaries.get(file) : lazySummary(file, root));
  const solver = flow.createSolver(summaryOf);
  solver.solve([...summaries.keys()]);
  const nodes = sortedEntries(solver.table);
  const escaped = [...solver.escaped].sort();
  const forwards = [...solver.forwards.entries()].sort((a, b) => (a[0] < b[0] ? -1 : 1));
  const outgoing = {};
  for (const file of summaries.keys()) {
    const out = outgoingOf(file, summaries.get(file), solver);
    if (Object.keys(out).length > 0) {
      outgoing[file] = out;
    }
  }
  const hash = crypto.createHash('sha1').update(JSON.stringify({nodes, escaped, forwards, outgoing})).digest('hex').slice(0, 12);
  writeAtomic(nodePath.join(dir, 'index.json'), JSON.stringify({v: INDEX_VERSION, sv: flow.SUMMARY_VERSION, root, files, nodes, escaped, forwards, hash}));
  for (const file of updateFiles) {
    try {
      fs.unlinkSync(file);
    } catch (error) {
      // another start took it
    }
  }
  return {dir, hash, files: summaries.size, parsed, ms: Date.now() - started};
}

let loaded = null;

/** The index a worker solves against: read once, again only when a new start rewrote it. */
function load(dir) {
  const file = nodePath.join(dir, 'index.json');
  const now = stamp(file);
  if (now === null) {
    return null;
  }
  if (loaded !== null && loaded.file === file && loaded.m === now.m) {
    return loaded;
  }
  const data = readJson(file);
  if (data === null) {
    return null;
  }
  loaded = {
    file,
    m: now.m,
    root: data.root,
    hash: data.hash,
    files: data.files,
    summaries: new Map(Object.keys(data.files).map(name => [name, data.files[name].summary])),
    held: {nodes: new Map(data.nodes), escaped: new Set(data.escaped), forwards: new Map(data.forwards)},
  };
  return loaded;
}

/** A worker compiled `file` and its summary changed: the next start uses it instead of parsing the file again. */
function recordUpdate(dir, file, summary) {
  const now = stamp(file);
  if (now === null) {
    return;
  }
  const name = crypto.createHash('sha1').update(file).digest('hex').slice(0, 16) + '.json';
  try {
    writeAtomic(nodePath.join(dir, 'updates', name), JSON.stringify({file, m: now.m, s: now.s, summary}));
  } catch (error) {
    // the cache is an optimisation
  }
}

module.exports = {prepare, load, recordUpdate, lazySummary, outgoingOf, cacheDir, listFiles};
