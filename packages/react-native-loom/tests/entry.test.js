'use strict';

// `react-native-loom` under stock React Native (no `react-native/Libraries/Loom`): every export is
// there and inert. Here react-native is the stock package, which has no Libraries/Loom.

const assert = require('node:assert/strict');
const {test} = require('node:test');

global.__DEV__ = true;
const loom = require('../index.js');

test('the public entry exports the whole API', () => {
  for (const name of [
    'Loom', 'IS_SIGNAL', 'signal', 'computed', 'effect', 'batch', 'untracked', 'isSignal', 'isSignalsUsed',
    'useLoomSignal', 'useLoomComputed', 'useLoomEffect', 'useLoomMount', 'useLoomStore', 'createStore', 'isStore',
    'snapshot', 'loomComponent', 'LoomShell', '__loom',
  ]) {
    assert.notEqual(loom[name], undefined, name);
  }
  for (const other of ['LoomList', 'paint', 'LoomSnapshot', 'registerViewTransitionClass', 'useMotionSource']) {
    assert.equal(loom[other], undefined, other);
  }
});

test('without the Loom renderer, compiled reads are plain values and a store is a plain-JS store', () => {
  const count = loom.signal(2);
  assert.equal(loom.__loom.derive(() => count.value * 2), 4); // no host binds a signal here
  assert.equal(loom.__loom.read(count), 2);
  const app = loom.createStore({user: {name: 'Ann'}});
  const seen = [];
  const dispose = loom.effect(() => {
    seen.push(app.user.name);
  });
  app.user.name = 'Bo';
  dispose();
  assert.deepEqual(seen, ['Ann', 'Bo']);
});

test('signals work as plain JS without the Loom renderer', () => {
  const count = loom.signal(1);
  const double = loom.computed(() => count.value * 2);
  const seen = [];
  const dispose = loom.effect(() => {
    seen.push(double.value);
  });
  count.value = 2;
  loom.batch(() => {
    count.value = 3;
    count.value = 4;
  });
  dispose();
  count.value = 5;
  assert.deepEqual(seen, [2, 4, 8]);
  assert.equal(loom.isSignal(count), true);
  assert.throws(() => count + 1, /primitive/); // no implicit conversion (development)
  assert.equal(count.value + 1, 6);
});

test('Loom reports the stock renderer', () => {
  assert.equal(loom.Loom.renderer, 'fabric');
  assert.equal(loom.Loom.jsFold, false);
});
