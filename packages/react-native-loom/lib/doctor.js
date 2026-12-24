'use strict';

/**
 * `loom doctor`: read-only checks of an app against the React Native it installed and the Loom it installed. Nothing is
 * written. Toolchain requirements are read from the installed react-native itself (gradle/libs.versions.toml), so
 * nothing here pins a React Native release.
 */
const fs = require('fs');
const path = require('path');
const setup = require('./setup');
const featurePackages = require('./featurePackages');

const OK = '✓';
const WARN = '!';
const FAIL = '✗';
const UPGRADE_HELPER = 'https://react-native-community.github.io/upgrade-helper/';

function readText(file) {
  try {
    return fs.readFileSync(file, 'utf8');
  } catch {
    return null;
  }
}

function minor(version) {
  return (/^(\d+)\.(\d+)/.exec(version) || []).slice(1, 3).join('.');
}

/** The `key = "value"` pairs of the [versions] table of a Gradle version catalog. */
function catalogVersions(text) {
  const out = {};
  const table = /^\[versions\]\s*$([\s\S]*?)(?=^\[|$(?![\s\S]))/m.exec(text);
  for (const line of (table ? table[1] : '').split('\n')) {
    const m = /^\s*([A-Za-z0-9_.-]+)\s*=\s*"([^"]*)"/.exec(line);
    if (m) out[m[1]] = m[2];
  }
  return out;
}

/** An `ext` value of the app's android/build.gradle (`compileSdkVersion = 37`, `ndkVersion = "28.2.1"`). */
function gradleExt(text, key) {
  const m = new RegExp(`\\b${key}\\s*=\\s*["']?([0-9][0-9A-Za-z.+-]*)["']?`).exec(text);
  return m ? m[1] : null;
}

/** Compares dotted version strings numerically. */
function compare(a, b) {
  const x = String(a).split('.').map(Number);
  const y = String(b).split('.').map(Number);
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const d = (x[i] || 0) - (y[i] || 0);
    if (d !== 0) return d < 0 ? -1 : 1;
  }
  return 0;
}

function installedReactNative(root) {
  try {
    const file = require.resolve('react-native/package.json', {paths: [root]});
    return {dir: path.dirname(file), version: JSON.parse(fs.readFileSync(file, 'utf8')).version};
  } catch {
    return null;
  }
}

function checkVersions(root, results) {
  const loom = require('../package.json').version;
  const upstream = require('../overrides.json').upstream;
  const supported = upstream.supported || [upstream.version];
  const rn = installedReactNative(root);
  if (rn === null) {
    results.push({level: FAIL, name: 'react-native', detail: 'is not installed', fix: 'Install your dependencies first (npm install).'});
    return null;
  }
  if (minor(rn.version) !== minor(loom)) {
    const target = supported[supported.length - 1];
    results.push({
      level: FAIL,
      name: 'Versions',
      detail: `react-native ${rn.version} is not supported by Loom ${loom} (it supports react-native ${supported.join(', ')})`,
      fix:
        `Upgrade react-native to ${target} (${UPGRADE_HELPER}?from=${rn.version}&to=${target}), ` +
        `or install the Loom release made for react-native ${minor(rn.version)} if one is published (npm view react-native-loom versions).`,
    });
    return rn;
  }
  if (!supported.includes(rn.version)) {
    results.push({
      level: WARN,
      name: 'Versions',
      detail: `react-native ${rn.version}; Loom ${loom} is validated against ${supported.join(', ')}`,
      fix: `Use react-native ${supported[supported.length - 1]} for the combination Loom is tested with.`,
    });
  } else {
    results.push({level: OK, name: 'Versions', detail: `react-native ${rn.version}, Loom ${loom}`});
  }
  try {
    const features = featurePackages.discover(root, loom);
    if (features.length > 0) {
      results.push({level: OK, name: 'Feature packages', detail: features.map(f => `${f.name}@${f.version}`).join(', ')});
    }
  } catch (e) {
    results.push({level: FAIL, name: 'Feature packages', detail: e.message.replace(/^react-native-loom: /, '')});
  }
  return rn;
}

function checkAndroid(root, rn, results) {
  const buildGradle = readText(path.join(root, 'android', 'build.gradle'));
  const catalog = readText(path.join(rn.dir, 'gradle', 'libs.versions.toml'));
  if (buildGradle === null || catalog === null) return;
  const want = catalogVersions(catalog);
  const problems = [];
  const warnings = [];
  const numeric = (key, wantKey, label) => {
    const have = gradleExt(buildGradle, key);
    if (have !== null && want[wantKey] && compare(have, want[wantKey]) < 0) problems.push(`${label} ${have}, react-native ${rn.version} needs ${want[wantKey]}`);
  };
  numeric('compileSdkVersion', 'compileSdk', 'compileSdk');
  numeric('minSdkVersion', 'minSdk', 'minSdk');
  const tools = gradleExt(buildGradle, 'buildToolsVersion');
  if (tools !== null && want.buildTools && compare(tools, want.buildTools) < 0) problems.push(`buildTools ${tools}, react-native needs ${want.buildTools}`);
  const ndk = gradleExt(buildGradle, 'ndkVersion');
  if (ndk !== null && want.ndkVersion && ndk !== want.ndkVersion) warnings.push(`ndkVersion ${ndk}, react-native uses ${want.ndkVersion}`);
  const fix = `Match the ext values in android/build.gradle to react-native's own (node_modules/react-native/gradle/libs.versions.toml).`;
  if (problems.length > 0) results.push({level: FAIL, name: 'Android toolchain', detail: problems.join('; '), fix});
  else if (warnings.length > 0) results.push({level: WARN, name: 'Android toolchain', detail: warnings.join('; '), fix});
  else results.push({level: OK, name: 'Android toolchain', detail: `matches react-native ${rn.version}`});
}

function checkSetup(root, results) {
  const {readGradleSwitches} = require('./materialize');
  const options = {js: readGradleSwitches(root)['loom.js'] === 'main' ? 'main' : 'background', jsRenderer: 'loom'};
  const pending = [];
  for (const step of setup.plan(root, options)) {
    const r = setup.runStep(root, step, true);
    if (r.status === 'done') pending.push(step.name);
    else if (r.status === 'failed') pending.push(`${step.name} (${r.detail})`);
  }
  if (pending.length === 0) results.push({level: OK, name: 'Loom setup', detail: 'every step is applied'});
  else results.push({level: WARN, name: 'Loom setup', detail: `not applied: ${pending.join(', ')}`, fix: 'Run npx loom setup.'});
}

function checkLinker(root, results) {
  if (setup.linkerStep(root, true) !== null) {
    results.push({
      level: FAIL,
      name: 'Yarn',
      detail: "Plug'n'Play has no node_modules, which React Native's native builds read",
      fix: 'Run npx loom setup (it sets nodeLinker: node-modules), delete .pnp.cjs, then yarn install.',
    });
  }
}

function checkTree(root, rn, results) {
  const stamp = path.join(root, 'node_modules', '.loom', 'react-native', '.loom-stamp.json');
  if (!fs.existsSync(stamp)) {
    results.push({level: WARN, name: 'Materialized tree', detail: 'node_modules/.loom/react-native is missing', fix: 'Run npx loom materialize (a build does it too).'});
  } else {
    results.push({level: OK, name: 'Materialized tree', detail: 'present'});
  }
}

function checkSpm(root, rn, results) {
  const spm = require('./spm');
  if (!spm.isSpmApp(root)) return;
  const loomVersion = require('../package.json').version;
  const problems = [];
  for (const flavor of ['debug', 'release']) {
    const classifier = spm.flavorClassifier(root, flavor);
    let stamp = '';
    try {
      stamp = fs.readFileSync(path.join(spm.generatedDir(root), 'spm-artifacts', flavor, '.loom-core'), 'utf8');
    } catch {}
    if (!stamp.startsWith(`${loomVersion} ${rn.version} ${classifier} `)) problems.push(`${flavor}: ${stamp ? `built for ${stamp.trim()}` : 'no Loom core linked'}`);
  }
  const pkg = JSON.parse(fs.readFileSync(path.join(root, 'package.json'), 'utf8'));
  const declared = ((pkg.swiftpmConfig || {}).modules || []).some(m => m && m.name === spm.RUNTIME_MODULE);
  if (!declared && !spm.rendererOff(root)) problems.push(`package.json does not declare the ${spm.RUNTIME_MODULE} module`);
  if (problems.length === 0) results.push({level: OK, name: 'Swift Package Manager', detail: 'Loom core linked for Debug and Release'});
  else results.push({level: WARN, name: 'Swift Package Manager', detail: problems.join('; '), fix: 'Run npx loom setup, then build the app.'});
}

function doctor(args, log = console.log) {
  const root = path.resolve(args.root || process.cwd());
  if (!fs.existsSync(path.join(root, 'package.json'))) throw new Error(`no package.json in ${root}; run doctor from the app's root`);
  const results = [];
  checkLinker(root, results);
  const rn = checkVersions(root, results);
  if (rn !== null) {
    checkAndroid(root, rn, results);
    checkTree(root, rn, results);
    checkSpm(root, rn, results);
    checkSetup(root, results);
  }
  log('Loom doctor (read-only)\n');
  for (const r of results) {
    log(`${r.level} ${r.name}: ${r.detail}`);
    if (r.fix) log(`    ${r.fix}`);
  }
  const failed = results.filter(r => r.level === FAIL).length;
  const warned = results.filter(r => r.level === WARN).length;
  log(`\n${failed} problem(s), ${warned} warning(s).`);
  return failed > 0 ? 1 : 0;
}

module.exports = {doctor, catalogVersions, gradleExt};
