'use strict';
/**
 * Loom's optional features, and which an app is built with. An app names them in its package.json:
 *
 *   "loom": {"features": ["lists", "paint"]}
 *   "loom": {"features": "all"}
 *   "loom": {"features": [], "enableReleaseTooling": true}
 *
 * or in the react-native-loom config plugin's options (Expo), with the same keys. Signals, native values and layout
 * are always built in. A feature that is off leaves its JavaScript out of the bundle (Metro resolves its modules to
 * stand-ins that warn on use) and its compiler pass out of Babel.
 *
 * `enableReleaseTooling` keeps the profiler and the jank reporter in release builds; development builds always have them.
 */
const fs = require('fs');
const path = require('path');

const FEATURES = {
  lists: {babel: ['listBind'], about: 'LoomList, the native list.'},
  paint: {babel: ['paint'], about: 'Paint: shapes, gradients, SVG and 3D drawn natively.'},
  startup: {babel: [], about: 'Launch snapshots, the snapshot splash and screen snapshots.'},
  transitions: {babel: [], about: 'View transitions and their native animations.'},
};

const NAMES = Object.keys(FEATURES);

/** The modules of the materialized tree each feature owns, and the stand-in (src/Libraries/Renderer/loom/off) for each. */
const OFF = 'Libraries/Renderer/loom/off/';
const MODULES = {
  lists: {
    'Libraries/Lists/LoomList.js': OFF + 'LoomListOff.js',
    'Libraries/Lists/LoomListBind.js': OFF + 'LoomListBindOff.js',
  },
  paint: {
    'Libraries/Renderer/loom/LoomPaint.js': OFF + 'LoomPaintOff.js',
    'Libraries/Renderer/loom/LoomPaintSvg.js': OFF + 'LoomPaintOff.js',
  },
  startup: {
    'Libraries/Renderer/loom/LoomSnapshot.js': OFF + 'LoomSnapshotOff.js',
    'Libraries/Renderer/loom/LoomSnapshotSplash.js': OFF + 'LoomSnapshotSplashOff.js',
    'Libraries/Loom/LoomScreenSnapshot.js': OFF + 'LoomScreenOff.js',
    'Libraries/Loom/LoomScreenPrerender.js': OFF + 'LoomScreenOff.js',
  },
  transitions: {},
};
const TOOLING_MODULES = {
  'Libraries/Renderer/loom/LoomReporter.js': OFF + 'LoomReporterGate.js',
  'Libraries/Renderer/loom/LoomPerformance.js': OFF + 'LoomPerformanceGate.js',
};

function fail(message) {
  throw new Error(`react-native-loom: ${message}`);
}

/** `{features, enableReleaseTooling}` from a "loom" entry (package.json) or the config plugin's options. */
function resolve(loom, where) {
  const value = loom != null ? loom.features : undefined;
  let names;
  if (value === undefined || value === null) {
    names = [];
  } else if (value === 'all') {
    names = NAMES;
  } else if (Array.isArray(value)) {
    names = value.includes('all') ? NAMES : value;
  } else {
    fail(`${where}: "features" must be "all" or a list of feature names (${NAMES.join(', ')}).`);
  }
  for (const name of names) {
    if (!FEATURES[name]) {
      fail(`${where}: unknown feature ${JSON.stringify(name)}. The features are ${NAMES.join(', ')}; signals, native values and layout are always on.`);
    }
  }
  const tooling = loom != null ? loom.enableReleaseTooling : undefined;
  if (tooling !== undefined && typeof tooling !== 'boolean') {
    fail(`${where}: "enableReleaseTooling" must be true or false.`);
  }
  const set = new Set(names);
  return {features: NAMES.filter(name => set.has(name)), enableReleaseTooling: tooling === true, has: name => set.has(name)};
}

/** The app's choice: package.json "loom", else the react-native-loom config plugin's options in app.json / app.config. */
function read(projectRoot) {
  const file = path.join(projectRoot, 'package.json');
  let json = {};
  try {
    json = JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch {}
  if (json.loom != null && typeof json.loom === 'object') {
    return resolve(json.loom, `${file}: "loom"`);
  }
  const plugin = expoPluginOptions(projectRoot);
  return resolve(plugin, 'the react-native-loom config plugin');
}

function expoPluginOptions(projectRoot) {
  let config = null;
  try {
    const {getConfig} = require(require.resolve('@expo/config', {paths: [projectRoot]}));
    config = getConfig(projectRoot, {skipSDKVersionRequirement: true, isPublicConfig: false}).exp;
  } catch {
    return null;
  }
  for (const entry of (config && config.plugins) || []) {
    if (Array.isArray(entry) && entry[0] === 'react-native-loom' && entry[1] != null && typeof entry[1] === 'object') {
      return entry[1];
    }
  }
  return null;
}

/** The Babel features the app's features turn on, over the always-on ones. */
function babelFeatures(resolved) {
  const out = {listBind: false, paint: false};
  for (const name of resolved.features) {
    for (const babel of FEATURES[name].babel) {
      out[babel] = true;
    }
  }
  return out;
}

/** `{module: stand-in}`, both relative to the materialized tree, for what the app is built without. */
function standIns(resolved) {
  const out = {};
  for (const name of NAMES) {
    if (!resolved.has(name)) {
      Object.assign(out, MODULES[name]);
    }
  }
  if (!resolved.enableReleaseTooling) {
    Object.assign(out, TOOLING_MODULES);
  }
  return out;
}

/** The list as a comma-separated string, for build properties. */
function toList(resolved) {
  return resolved.features.join(',');
}

module.exports = {FEATURES, NAMES, OFF, resolve, read, babelFeatures, standIns, toList};
