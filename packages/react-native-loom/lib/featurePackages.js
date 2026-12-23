'use strict';

/**
 * Feature packages: `@react-native-loom/<name>`, React Native modules an app installs next to `react-native-loom`. Loom
 * reads their `package.json` to check the versions fit and to find what the renderer loads:
 *
 *   "loomFeature": {
 *     "name": "startup",
 *     "setup": "setup.js"   // optional: a module that runs before the first root renders
 *   }
 */

const fs = require('fs');
const path = require('path');

const ORG = '@react-native-loom/';

function parseVersion(text) {
  const match = /^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?/.exec(text);
  return match == null ? null : {nums: [+match[1], +match[2], +match[3]], pre: match[4] ? match[4].split('.') : []};
}

function compareVersions(a, b) {
  for (let i = 0; i < 3; i++) {
    if (a.nums[i] !== b.nums[i]) {
      return a.nums[i] < b.nums[i] ? -1 : 1;
    }
  }
  if (a.pre.length === 0 || b.pre.length === 0) {
    return a.pre.length === b.pre.length ? 0 : a.pre.length === 0 ? 1 : -1;
  }
  for (let i = 0; i < Math.max(a.pre.length, b.pre.length); i++) {
    const x = a.pre[i];
    const y = b.pre[i];
    if (x === undefined || y === undefined) {
      return x === undefined ? -1 : 1;
    }
    if (x !== y) {
      const xn = /^\d+$/.test(x);
      const yn = /^\d+$/.test(y);
      if (xn && yn) {
        return +x < +y ? -1 : 1;
      }
      return xn ? -1 : yn ? 1 : x < y ? -1 : 1;
    }
  }
  return 0;
}

/**
 * Whether `version` satisfies a peer range of `||`-separated sets of comparators (`>=`, `>`, `<=`, `<`, `=`, `^`)
 * that all must hold. A prerelease of a release satisfies the same bounds as the release (`^0.89.0-0` takes
 * `0.89.0-rc.4`), as the lines Loom supports publish release candidates before the release.
 */
function satisfies(version, range) {
  const v = parseVersion(version);
  if (v == null) {
    return false;
  }
  return range.split('||').some(set =>
    set
      .trim()
      .split(/\s+/)
      .filter(Boolean)
      .every(comparator => {
        const match = /^(>=|<=|>|<|=|\^)?(.+)$/.exec(comparator);
        if (match[2] === '*') {
          return true;
        }
        const target = parseVersion(match[2]);
        if (target == null) {
          return false;
        }
        const cmp = compareVersions(v, target);
        switch (match[1]) {
          case '>=':
            return cmp >= 0;
          case '>':
            return cmp > 0;
          case '<=':
            return cmp <= 0;
          case '<':
            return cmp < 0;
          case '^': {
            const upper = target.nums[0] > 0 ? [target.nums[0] + 1, 0, 0] : [0, target.nums[1] + 1, 0];
            return cmp >= 0 && compareVersions(v, {nums: upper, pre: ['0']}) < 0;
          }
          default:
            return cmp === 0;
        }
      }),
  );
}

function resolvePackageDir(name, fromDir) {
  for (let dir = fromDir; ; dir = path.dirname(dir)) {
    const candidate = path.join(dir, 'node_modules', name);
    if (fs.existsSync(path.join(candidate, 'package.json'))) {
      return fs.realpathSync(candidate);
    }
    if (path.dirname(dir) === dir) {
      return null;
    }
  }
}

/** The feature packages the app depends on, each `{packageName, name, dir, version, setup}`. */
function discover(projectRoot, coreVersion) {
  let json = {};
  try {
    json = JSON.parse(fs.readFileSync(path.join(projectRoot, 'package.json'), 'utf8'));
  } catch {}
  const names = Object.keys({...json.dependencies, ...json.devDependencies, ...json.peerDependencies})
    .filter(name => name.startsWith(ORG))
    .sort();
  const found = [];
  for (const packageName of names) {
    const installed = resolvePackageDir(packageName, projectRoot);
    if (installed == null) {
      throw new Error(`react-native-loom: ${packageName} is a dependency of the app but is not installed.`);
    }
    const dir = fs.realpathSync(installed);
    const pkg = JSON.parse(fs.readFileSync(path.join(dir, 'package.json'), 'utf8'));
    const feature = pkg.loomFeature;
    if (feature == null || typeof feature.name !== 'string') {
      throw new Error(`react-native-loom: ${packageName} has no "loomFeature" entry in its package.json.`);
    }
    const range = pkg.peerDependencies && pkg.peerDependencies['react-native-loom'];
    if (coreVersion != null && range != null && !satisfies(coreVersion, range)) {
      throw new Error(
        `react-native-loom: ${packageName}@${pkg.version} supports react-native-loom ${range}, and ${coreVersion} is installed. ` +
          `Install a ${packageName} release that supports react-native-loom ${coreVersion}, or the react-native-loom release it supports.`,
      );
    }
    found.push({
      packageName,
      name: feature.name,
      dir,
      version: pkg.version,
      setup: feature.setup != null ? path.join(dir, feature.setup) : null,
    });
  }
  return found;
}

/**
 * Writes the module that loads the packages' `setup` modules (`react-native-loom/packages-setup`, which the renderer
 * requires before the first root renders) into `dir`: its path.
 */
function writeSetup(features, dir) {
  const file = path.join(dir, 'packages-setup.js');
  const setups = features.map(feature => feature.setup).filter(setup => setup !== null);
  fs.writeFileSync(file, "'use strict';\n" + setups.map(setup => `require(${JSON.stringify(setup)});\n`).join(''));
  return file;
}

/** The nearest package.json at or above `dir`, parsed; null when there is none. */
function nearestPackageJson(dir) {
  for (let current = path.resolve(dir); ; current = path.dirname(current)) {
    try {
      return JSON.parse(fs.readFileSync(path.join(current, 'package.json'), 'utf8'));
    } catch {}
    if (path.dirname(current) === current) {
      return null;
    }
  }
}

/** The module `name` of a feature package the app depends on, or null: an install elsewhere in a monorepo is not the app's. */
function optional(name, projectRoot) {
  const roots = [projectRoot, process.env.LOOM_PROJECT_ROOT, process.cwd()].filter(Boolean);
  const packageName = name.split('/').slice(0, 2).join('/');
  const json = nearestPackageJson(roots[0]);
  if (json == null || ![json.dependencies, json.devDependencies, json.peerDependencies].some(deps => deps != null && packageName in deps)) {
    return null;
  }
  let file;
  try {
    file = require.resolve(name, {paths: roots});
  } catch {
    return null;
  }
  return require(file);
}

module.exports = {ORG, satisfies, optional, discover, writeSetup, resolvePackageDir};
