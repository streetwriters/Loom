/**
 * `react-native-loom/reanimated`: Reanimated's shared values as Loom's native values, and the reverse. Import it only in an app that has
 * react-native-reanimated. The native side is the adapter Loom builds into Reanimated (adapters/reanimated).
 */
'use strict';

const {isSharedValue, makeMutable} = require('react-native-reanimated');
const {createSerializable, scheduleOnUI} = require('react-native-worklets');
const {isNativeValue, linkSource, toSpec} = require('./runtime/api');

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

function unsupported(effect) {
  const {versions} = require('./adapters/reanimated/supported.json');
  return (
    `Loom: ${effect} with this react-native-reanimated. ` +
    `Supported versions: ${versions.join(', ')}. After changing the version, rebuild the app.`
  );
}

function warnUnlinked() {
  if (__DEV__) {
    console.error(unsupported('fromShared() cannot follow shared values, so views keep their first value,'));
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

const READ_ONLY =
  'Loom: a shared value made by toShared() is read-only, its value comes from the native value it was made from.';

/**
 * Makes `shared` the native value of `spec` on the UI runtime: read from Loom, and followed (its listeners called, which
 * runs the animated styles and derived values that read it) only while it has listeners.
 */
function attach(shared, spec, kind, readOnly, warning) {
  'worklet';
  const createReader = globalThis.__loomSourceReader;
  if (createReader === undefined) {
    if (warning !== null) {
      console.error(warning);
    }
    return;
  }
  let followed = globalThis.__loomFollowed;
  if (followed === undefined) {
    followed = globalThis.__loomFollowed = new Map();
    globalThis.__loomSourcesChanged = changes => {
      for (let i = 0; i < changes.length; i += 2) {
        const follower = globalThis.__loomFollowed.get(changes[i]);
        if (follower !== undefined) {
          follower(changes[i + 1]);
        }
      }
      if (globalThis.__mapperRun !== undefined) {
        globalThis.__mapperRun();
      }
    };
  }
  const reader = createReader(spec);
  const id = reader.id;
  const present = value => {
    if (kind === 'boolean') {
      return value !== 0;
    }
    if (kind === 'color') {
      return `rgba(${(value >>> 16) & 255}, ${(value >>> 8) & 255}, ${value & 255}, ${((value >>> 24) & 255) / 255})`;
    }
    return value;
  };
  const refuse = () => {
    throw new Error(readOnly);
  };
  const {addListener, removeListener} = shared;
  const listeners = new Set();
  Object.defineProperty(shared, 'value', {
    get: () => (listeners.size > 0 ? shared._value : present(reader.value)),
    set: refuse,
    enumerable: true,
    configurable: true,
  });
  shared.modify = refuse;
  shared.addListener = (listenerId, listener) => {
    if (listeners.size === 0) {
      reader.follow();
      shared._value = present(reader.value);
      followed.set(id, value => {
        shared._value = present(value);
      });
    }
    listeners.add(listenerId);
    addListener(listenerId, listener);
  };
  shared.removeListener = listenerId => {
    removeListener(listenerId);
    if (listeners.delete(listenerId) && listeners.size === 0) {
      reader.stop();
      followed.delete(id);
    }
  };
}

const KINDS = {above: 'boolean', below: 'boolean', between: 'boolean', and: 'boolean', or: 'boolean', not: 'boolean', interpolateColor: 'color'};

// By expression: a native value is a new object in every render.
const made = new Map();
let sweepAt = 64;

function sweep() {
  if (made.size >= sweepAt) {
    for (const [spec, ref] of made) {
      if (ref.deref() === undefined) {
        made.delete(spec);
      }
    }
    sweepAt = Math.max(64, made.size * 2);
  }
}

/**
 * The native value as a read-only shared value, for animated styles, derived values and worklets:
 * `const y = toShared(scroll.y)`. The same native value gives the same shared value.
 */
function toShared(value) {
  if (!isNativeValue(value)) {
    if (!isSharedValue(value) && typeof value?.get === 'function' && global.nativeFabricUIManager?.loomSourceLink === undefined) {
      return makeMutable(value.get()); // Without the Loom renderer a native value stays at its first number.
    }
    throw new TypeError(`Loom: toShared() takes a native value (scroll.y, pan.x.multiply(2)...), got ${String(value)}.`);
  }
  const data = toSpec(value);
  const spec = JSON.stringify(data);
  const existing = made.get(spec);
  let shared = existing === undefined ? undefined : existing.deref();
  if (shared === undefined) {
    shared = makeMutable(value.get());
    const refuse = () => {
      throw new Error(READ_ONLY);
    };
    Object.defineProperty(shared, 'value', {get: () => value.get(), set: refuse, enumerable: true, configurable: true});
    shared.modify = refuse;
    const kind = Array.isArray(data.e) ? KINDS[data.e[0]] : undefined;
    const warning = __DEV__ ? unsupported('toShared() cannot follow native values, so the shared value stays still in worklets,') : null;
    scheduleOnUI(attach, shared, spec, kind ?? 'number', READ_ONLY, warning);
    if (kind === undefined) {
      linked.set(shared, value);
    }
    sweep();
    made.set(spec, new WeakRef(shared));
  }
  return shared;
}

module.exports = {fromShared, toShared};
