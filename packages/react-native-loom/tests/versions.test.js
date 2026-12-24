'use strict';

// The places a Loom release number or a supported version is written must agree.

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {test} = require('node:test');

const root = path.resolve(__dirname, '..');
const pkg = require('../package.json');
const overrides = require('../overrides.json');
const read = file => fs.readFileSync(path.join(root, file), 'utf8');

test('Loom 0.<minor> equals the React Native minor it is built on', () => {
  const minor = version => version.split('.').slice(0, 2).join('.');
  assert.equal(minor(pkg.version), minor(overrides.upstream.version));
  assert.equal(overrides.upstream.minor, minor(overrides.upstream.version));
  assert.ok(overrides.upstream.supported.includes(overrides.upstream.version));
});

test('peer dependencies cover the pinned React Native and the reconciler\'s React series', () => {
  const {REACT_SERIES} = require('../lib/jsRenderer');
  // react-native: lower bound is the first verified release, upper bound the next minor.
  const [low, high] = pkg.peerDependencies['react-native'].split(' ');
  assert.equal(low, `>=${overrides.upstream.supported[0]}`);
  const [major, minor] = overrides.upstream.version.split('.');
  assert.equal(high, `<${major}.${Number(minor) + 1}.0`);
  // react: exactly the series Metro enforces and the reconciler pins.
  assert.equal(pkg.peerDependencies.react, `>=${REACT_SERIES}.0 <${REACT_SERIES.split('.')[0]}.${Number(REACT_SERIES.split('.')[1]) + 1}.0`);
  assert.equal(pkg.devDependencies.react.startsWith(`${REACT_SERIES}.`), true);
});

test('the Reanimated adapter patches exactly the versions supported.json lists', () => {
  const supported = require('../adapters/reanimated/supported.json').versions;
  const patched = fs.readdirSync(path.join(root, 'adapters/reanimated/patched')).filter(name => /^\d/.test(name));
  assert.deepEqual([...supported].sort(), [...patched].sort());
  for (const version of supported) {
    assert.ok(fs.existsSync(path.join(root, 'adapters/reanimated/patched', version, 'ReanimatedModuleProxy.cpp')), version);
  }
});
