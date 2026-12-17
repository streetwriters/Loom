'use strict';
// Swift Package Manager: libraries Loom builds differently. React Native's autolinking links a library's own package
// from node_modules, which Loom never modifies, so a changed library is a mirrored package of symlinks that
// `react-native.config.js` hands to autolinking in its place (`dependencies`, see lib/setup.js).

const fs = require('fs');
const path = require('path');
const {findSpmProject, rendererOff} = require('../lib/spm');

const ADAPTER = path.join(__dirname, '..', 'adapters', 'reanimated');

function readJson(file) {
  try {
    return JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch {
    return null;
  }
}

function resolvePackage(root, name) {
  try {
    return path.dirname(fs.realpathSync(require.resolve(`${name}/package.json`, {paths: [root]})));
  } catch {
    return null;
  }
}

function link(target, file) {
  fs.mkdirSync(path.dirname(file), {recursive: true});
  fs.rmSync(file, {force: true});
  fs.symlinkSync(target, file);
}

function mirror(from, to) {
  fs.mkdirSync(to, {recursive: true});
  for (const entry of fs.readdirSync(from, {withFileTypes: true})) {
    const source = path.join(from, entry.name);
    if (entry.isDirectory()) mirror(source, path.join(to, entry.name));
    else link(source, path.join(to, entry.name));
  }
}

function geVersion(version, minimum) {
  const a = version.split(/[.-]/).map(Number);
  const b = minimum.split('.').map(Number);
  for (let i = 0; i < 3; i++) if ((a[i] || 0) !== b[i]) return (a[i] || 0) > b[i];
  return true;
}

const FLAGS = `var staticFeatureFlags = readStaticFeatureFlags()
// Loom (loom spm): Reanimated animates through the animation backend Loom implements, which cannot be combined with
// forcing a React render for settled animations.
if staticFeatureFlags["USE_ANIMATION_BACKEND"] != nil {
    staticFeatureFlags["USE_ANIMATION_BACKEND"] = "true"
    staticFeatureFlags["FORCE_REACT_RENDER_FOR_SETTLED_ANIMATIONS"] = "false"
}`;

/**
 * Reanimated's package with Loom's changes: the feature flags Loom needs, and for a supported version the adapter and
 * its copy of ReanimatedModuleProxy.cpp in place of the original (see adapters/reanimated/README.md). Null without
 * Reanimated.
 */
function reanimatedOverlay(root) {
  const source = resolvePackage(root, 'react-native-reanimated');
  if (!source) return null;
  const version = readJson(path.join(source, 'package.json')).version;
  const supported = (readJson(path.join(ADAPTER, 'supported.json')) || {versions: []}).versions.includes(version);
  const out = path.join(root, 'node_modules', '.loom', 'spm', 'react-native-reanimated');
  const loomVersion = require('../package.json').version;
  const stamp = path.join(out, '.loom-overlay');
  const wanted = `${loomVersion} ${version} ${source}`;
  if (fs.existsSync(stamp) && fs.readFileSync(stamp, 'utf8') === wanted) return out;

  fs.rmSync(out, {recursive: true, force: true});
  for (const dir of ['Common', 'apple', 'include', 'src/specs']) mirror(path.join(source, dir), path.join(out, dir));
  // What the CLI reads to see an iOS library (its podspec) and its settings.
  for (const file of fs.readdirSync(source)) {
    if (file === 'package.json' || file === 'react-native.config.js' || file.endsWith('.podspec')) link(path.join(source, file), path.join(out, file));
  }
  link(path.join(source, 'src', 'featureFlags', 'staticFlags.json'), path.join(out, 'src', 'featureFlags', 'staticFlags.json'));

  let manifest = fs.readFileSync(path.join(source, 'Package.swift'), 'utf8');
  if (!manifest.includes('let staticFeatureFlags = readStaticFeatureFlags()')) throw new Error(`react-native-reanimated ${version}: Package.swift has an unknown layout`);
  manifest = manifest.replace('let staticFeatureFlags = readStaticFeatureFlags()', FLAGS);
  if (supported) {
    const loom = 'Common/cpp/reanimated/Loom';
    for (const file of fs.readdirSync(path.join(ADAPTER, 'cpp'))) link(path.join(ADAPTER, 'cpp', file), path.join(out, loom, file));
    link(path.join(ADAPTER, 'patched', version, 'ReanimatedModuleProxy.cpp'), path.join(out, 'Common/cpp/reanimated/NativeModules/ReanimatedModuleProxy.cpp'));
    const settings = [`.headerSearchPath("${loom}"),`];
    if (geVersion(version, '4.8.0')) settings.push('.define("LOOM_REANIMATED_GE_4_8", to: "1"),');
    manifest = manifest.split('.headerSearchPath("apple"),').join(`.headerSearchPath("apple"),\n                ${settings.join('\n                ')}`);
  }
  fs.writeFileSync(path.join(out, 'Package.swift'), manifest);
  fs.writeFileSync(stamp, wanted);
  return out;
}

/** For `dependencies` in react-native.config.js: the changed packages of an SPM app, nothing for any other app. */
function dependencies(projectRoot) {
  // Plain React Native (loom.renderer=false) needs none of Loom's changes to libraries.
  if (!findSpmProject(projectRoot) || rendererOff(projectRoot)) return {};
  const result = {};
  const reanimated = reanimatedOverlay(projectRoot);
  if (reanimated) result['react-native-reanimated'] = {root: reanimated};
  return result;
}

module.exports = {dependencies, reanimatedOverlay};
