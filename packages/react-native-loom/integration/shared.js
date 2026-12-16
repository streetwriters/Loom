'use strict';

/**
 * What the Metro (integration/metro.js) and Rspack / Re.Pack (integration/rspack.js) integrations share: the
 * materialized tree's runtime files, the Babel plugin's cache hash, the project indexes the compiler reads, and the
 * lookups in React Native's `exports` map.
 */
const path = require('path');

/** runtime/<name>.js -> the materialized module it stands for (relative to the materialized react-native). */
const RUNTIME_FILES = {
  api: 'Libraries/Loom/index.js',
  list: 'Libraries/Lists/LoomList.js',
  listBind: 'Libraries/Lists/LoomListBind.js',
  listBindOptional: 'Libraries/Lists/LoomListBind.js',
  blocks: 'Libraries/Renderer/loom/LoomBlockRuntime.js',
  signals: 'Libraries/Renderer/loom/LoomSignals.js',
  buffer: 'Libraries/Renderer/loom/LoomBuffer.js',
  host: 'Libraries/Renderer/loom/LoomHost.js',
};

/** A hash of the Babel plugin's sources (babel/*.js). */
function babelPluginHash() {
  const fs = require('fs');
  const hash = require('crypto').createHash('sha1');
  const dirs = [path.join(__dirname, '..', 'babel')];
  for (const name of ['list', 'paint']) {
    try {
      dirs.push(path.dirname(require.resolve(`@react-native-loom/${name}/babel`, {paths: [process.env.LOOM_PROJECT_ROOT || process.cwd(), __dirname]})));
    } catch {}
  }
  for (const dir of dirs) {
    for (const name of fs.readdirSync(dir).filter(file => file.endsWith('.js')).sort()) {
      hash.update(name);
      hash.update(fs.readFileSync(path.join(dir, name)));
    }
  }
  return hash.digest('hex').slice(0, 12);
}

/** The project's flow index, up to date: LOOM_FLOW_DIR for the transform workers. Null if it cannot be built. */
function prepareFlowIndex(projectRoot) {
  if (process.env.LOOM_SKIP_FLOW_INDEX === '1') {
    return null;
  }
  try {
    const prepared = require('../babel/flowIndex').prepare(path.resolve(projectRoot));
    process.env.LOOM_FLOW_DIR = prepared.dir;
    if (prepared.parsed > 0) {
      console.log(`react-native-loom: indexed ${prepared.files} files for Loom state (${prepared.parsed} parsed) in ${prepared.ms} ms`);
    }
    return prepared;
  } catch (error) {
    console.warn('react-native-loom: the Loom state index could not be built, so only what each file shows is compiled: ' + error.message);
    return null;
  }
}

/**
 * The files a LoomList cell can render (@react-native-loom/list/babel/rowIndex.js): LOOM_ROWS_FILE for the transform workers, so a production
 * bundle compiles cell bindings only where a cell can use them. Null (everything) if it cannot be built.
 */
function prepareRowIndex(projectRoot) {
  try {
    const rowIndexModule = require('../lib/featurePackages').optional('@react-native-loom/list/babel/rowIndex', projectRoot);
    if (rowIndexModule === null) {
      delete process.env.LOOM_ROWS_FILE;
      return null;
    }
    const prepared = rowIndexModule.prepare(path.resolve(projectRoot));
    if (prepared.file !== null) {
      process.env.LOOM_ROWS_FILE = prepared.file;
    } else {
      delete process.env.LOOM_ROWS_FILE;
    }
    return prepared;
  } catch (error) {
    console.warn('react-native-loom: the LoomList cell index could not be built, so every component gets cell bindings: ' + error.message);
    delete process.env.LOOM_ROWS_FILE;
    return null;
  }
}

/**
 * A `react-native/...` subpath has to be looked up in the package's own
 * `exports` map before falling back to a literal file path: entries such as
 * `./asset-registry` and `./setup-env` have no file at the package root, so
 * they only resolve through the map. Pattern entries (`./Libraries/*`) are not
 * literal keys and are real files, which is what the fallback covers.
 *
 * The returned value keeps its leading slash, so it can be concatenated onto
 * the package directory.
 */
function exportsSubpath(packageDir, rest) {
  let exportsMap;
  try {
    exportsMap = JSON.parse(
      require('fs').readFileSync(path.join(packageDir, 'package.json'), 'utf8'),
    ).exports;
  } catch {
    return rest;
  }
  const target = pickCondition(exportsMap && exportsMap['.' + rest]);
  return target && target.startsWith('./') ? target.slice(1) : rest;
}

/**
 * The literal `exports` subpaths of a package that point at another file, as `[subpath, target]` with the target's
 * leading slash: `['asset-registry', '/src/asset-registry.js']`, not `Libraries/*` or a type declaration.
 */
function exportsAliases(packageDir) {
  let exportsMap;
  try {
    exportsMap = JSON.parse(require('fs').readFileSync(path.join(packageDir, 'package.json'), 'utf8')).exports;
  } catch {
    return [];
  }
  if (!exportsMap || typeof exportsMap !== 'object') {
    return [];
  }
  const aliases = [];
  for (const [key, value] of Object.entries(exportsMap)) {
    const target = key.startsWith('./') && !key.includes('*') ? pickCondition(value) : null;
    if (target && target.startsWith('./') && !target.endsWith('.d.ts') && target !== key) {
      aliases.push([key.slice(2), target.slice(1)]);
    }
  }
  return aliases;
}

/** The first usable target of an `exports` entry (string / array / conditions). */
function pickCondition(value) {
  if (typeof value === 'string') {
    return value;
  }
  if (Array.isArray(value)) {
    for (const entry of value) {
      const picked = pickCondition(entry);
      if (picked) {
        return picked;
      }
    }
    return null;
  }
  if (value && typeof value === 'object') {
    if (typeof value.default === 'string') {
      return value.default;
    }
    for (const entry of Object.values(value)) {
      const picked = pickCondition(entry);
      if (picked) {
        return picked;
      }
    }
  }
  return null;
}

/**
 * Metro only emits the "run before main module" statements for paths that are
 * present verbatim in the bundle graph — metro/src/lib/getAppendScripts.js
 * compares `module.path === path` and silently drops every entry that does not
 * match. The default config resolves `react-native/setup-env` with Node, which
 * finds the pristine package, while every module in the graph now comes from
 * `rnDir`. Retarget the path, or React Native's JavaScript environment is never
 * set up: `window`, the timers, the console and the HMR client all go missing.
 */
function retargetReactNativePath(modulePath, rnDir) {
  const marker = `${path.sep}node_modules${path.sep}react-native${path.sep}`;
  const index = modulePath.lastIndexOf(marker);
  if (index === -1) {
    return modulePath;
  }
  return path.join(rnDir, modulePath.slice(index + marker.length));
}

module.exports = {
  RUNTIME_FILES,
  babelPluginHash,
  prepareFlowIndex,
  prepareRowIndex,
  exportsSubpath,
  exportsAliases,
  pickCondition,
  retargetReactNativePath,
};
