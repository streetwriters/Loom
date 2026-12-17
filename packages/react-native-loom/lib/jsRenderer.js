'use strict';

const fs = require('fs');
const path = require('path');

/** The react-reconciler release the JS renderer is built against. A branch for another React changes only this and package.json. */
const RECONCILER_VERSION = '0.34.0';

/** The React series that reconciler pins (its `react` peer is `^19.3.0`): `<major>.<minor>`. */
const REACT_SERIES = '19.3';

const PKG_ROOT = path.resolve(__dirname, '..');

/** The JS renderer's own copy of react-reconciler, never the app's hoisted one. */
function resolveReconcilerDir() {
  const declared = require('../package.json').dependencies['react-reconciler'];
  if (declared !== RECONCILER_VERSION) {
    throw new Error(`react-native-loom declares react-reconciler ${declared}, but lib/jsRenderer.js expects ${RECONCILER_VERSION}.`);
  }
  const dir = path.dirname(require.resolve('react-reconciler/package.json', {paths: [PKG_ROOT]}));
  const version = JSON.parse(fs.readFileSync(path.join(dir, 'package.json'), 'utf8')).version;
  if (version !== RECONCILER_VERSION) {
    throw new Error(`Loom's JS renderer needs react-reconciler ${RECONCILER_VERSION}, found ${version} at ${dir}.`);
  }
  return dir;
}

/**
 * The app's `react` must be the release the reconciler pins; another one fails the bundle with a clear
 * message instead of a confusing crash at startup. `appReactVersion` is read from the app's react package.
 */
function assertAppReactVersion(appReactVersion, appReactDir) {
  const series = String(appReactVersion).split('.').slice(0, 2).join('.');
  if (series !== REACT_SERIES) {
    throw new Error(
      `react-native-loom's JS renderer needs React ${REACT_SERIES}.x (react-reconciler ${RECONCILER_VERSION}), ` +
        `but the app's react is ${appReactVersion} (${appReactDir}). Install react@${REACT_SERIES}.x.`,
    );
  }
}

/**
 * The JS renderer an app is bundled with when `withLoom` is given none: React's own when every native project
 * sets `loom.renderer` to false (plain React Native), Loom's otherwise.
 */
function defaultJsRenderer(projectRoot) {
  if (process.env.LOOM_RENDERER) return process.env.LOOM_RENDERER === 'false' ? 'fabric' : 'loom';
  const flags = [];
  const ios = path.join(projectRoot, 'ios', 'Podfile.properties.json');
  if (fs.existsSync(path.join(projectRoot, 'ios'))) {
    let value;
    try {
      value = JSON.parse(fs.readFileSync(ios, 'utf8'))['loom.renderer'];
    } catch (_) {}
    flags.push(String(value) === 'false');
  }
  if (fs.existsSync(path.join(projectRoot, 'android'))) {
    let text = '';
    try {
      text = fs.readFileSync(path.join(projectRoot, 'android', 'gradle.properties'), 'utf8');
    } catch (_) {}
    flags.push(/^\s*loom\.renderer\s*=\s*false\s*$/m.test(text));
  }
  return flags.length > 0 && flags.every(Boolean) ? 'fabric' : 'loom';
}

module.exports = {RECONCILER_VERSION, REACT_SERIES, resolveReconcilerDir, assertAppReactVersion, defaultJsRenderer};
