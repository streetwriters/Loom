/**
 * `react-native-loom/reanimated`: Reanimated's shared values as Loom's native values. Import it only in an app that has
 * react-native-reanimated. The native side is the adapter Loom builds into Reanimated (adapters/reanimated).
 */
'use strict';

const {isSharedValue} = require('react-native-reanimated');
const {createSerializable} = require('react-native-worklets');
const {linkSource} = require('./runtime/api');

const linked = new WeakMap();

function numberOf(shared) {
  const value = shared.get();
  if (typeof value === 'boolean') {
    return value ? 1 : 0;
  }
  if (typeof value !== 'number' || !Number.isFinite(value)) {
    throw new TypeError(`Loom: fromShared() takes a shared value of a number or a boolean; this one holds ${JSON.stringify(value)}.`);
  }
  return value;
}

function warnUnlinked() {
  if (__DEV__) {
    const {versions} = require('./adapters/reanimated/supported.json');
    console.error(
      'Loom: fromShared() cannot follow shared values with this react-native-reanimated, so views keep their first value. ' +
        `Supported versions: ${versions.join(', ')}. After changing the version, rebuild the app.`,
    );
  }
}

/**
 * The shared value as a native value: `<View style={{opacity: fromShared(progress)}} />`. Views, paints and props that use
 * it follow the shared value on the UI thread. The same shared value gives the same native value.
 */
function fromShared(shared) {
  let value = shared !== null && typeof shared === 'object' ? linked.get(shared) : undefined;
  if (value === undefined) {
    if (!isSharedValue(shared)) {
      throw new TypeError(`Loom: fromShared() takes a shared value (useSharedValue, useDerivedValue), got ${String(shared)}.`);
    }
    value = linkSource(createSerializable(shared), () => numberOf(shared), warnUnlinked);
    linked.set(shared, value);
  }
  return value;
}

module.exports = {fromShared};
