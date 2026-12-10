'use strict';
/**
 * What an app is built with. The optional features are packages the app installs next to react-native-loom
 * (`@react-native-loom/list`, `/paint`, `/startup`, `/transitions`: lib/featurePackages.js). The only setting left in
 * package.json is the release tooling:
 *
 *   "loom": {"enableReleaseTooling": true}
 *
 * or the same key in the react-native-loom config plugin's options (Expo). `enableReleaseTooling` keeps the profiler
 * and the jank reporter in release builds; development builds always have them.
 */
const fs = require('fs');
const path = require('path');
const featurePackages = require('./featurePackages');

const OFF = 'Libraries/Renderer/loom/off/';
/** Release tooling the app leaves out unless `enableReleaseTooling`: the module of the materialized tree, and its stand-in. */
const TOOLING_MODULES = {
  'Libraries/Renderer/loom/LoomReporter.js': OFF + 'LoomReporterGate.js',
  'Libraries/Renderer/loom/LoomPerformance.js': OFF + 'LoomPerformanceGate.js',
};

function fail(message) {
  throw new Error(`react-native-loom: ${message}`);
}

/** `{features, enableReleaseTooling}` from a "loom" entry (package.json) or the config plugin's options. */
function resolve(loom, where, installed = []) {
  if (loom != null && loom.features !== undefined) {
    fail(
      `${where}: "features" is gone. Install the feature's package instead (${featurePackages.ORG}list, ` +
        `${featurePackages.ORG}paint, ${featurePackages.ORG}startup, ${featurePackages.ORG}transitions).`,
    );
  }
  const tooling = loom != null ? loom.enableReleaseTooling : undefined;
  if (tooling !== undefined && typeof tooling !== 'boolean') {
    fail(`${where}: "enableReleaseTooling" must be true or false.`);
  }
  const set = new Set(installed);
  return {features: [...set], enableReleaseTooling: tooling === true, has: name => set.has(name)};
}

/** The app's choice: the feature packages it installs, and package.json "loom" (else the config plugin's options). */
function read(projectRoot) {
  const file = path.join(projectRoot, 'package.json');
  let json = {};
  try {
    json = JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch {}
  const installed = featurePackages.discover(projectRoot, null).map(feature => feature.name);
  if (json.loom != null && typeof json.loom === 'object') {
    return resolve(json.loom, `${file}: "loom"`, installed);
  }
  return resolve(expoPluginOptions(projectRoot), 'the react-native-loom config plugin', installed);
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

/** `{module: stand-in}`, both relative to the materialized tree, for the tooling the app is built without. */
function standIns(resolved) {
  return resolved.enableReleaseTooling ? {} : {...TOOLING_MODULES};
}

module.exports = {OFF, resolve, read, standIns};
