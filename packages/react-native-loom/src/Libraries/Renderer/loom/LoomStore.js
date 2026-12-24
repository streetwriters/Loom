/**
 * Loom stores: a plain object whose every field is reactive, for state with structure.
 *
 *   export const app = createStore({user: {name: 'Ann'}, todos: []});
 *   <Text>{app.user.name}</Text>            // bound to that one field (react-native-loom/babel)
 *   app.user.name = 'Bo';                   // updates only what read `user.name`
 *   app.user.avatar = url;                  // a new key: whatever read `avatar` or listed the keys updates
 *   delete app.user.avatar;
 *   app.todos.push({title: 'x', done: false});
 *
 * A store is a proxy over the object it was given. The object stays plain: its keys, values and prototype are
 * untouched, apart from one non-enumerable symbol on each part the store has handed out. A field read while something
 * tracks (a computed value, an effect, a binding, a compiled render) subscribes to that field alone; its signal is
 * made on the first tracked read, so an untracked read is one trap. A nested plain object or array is handed out as a
 * proxy too, made the first time it is read, so creating a store costs nothing per object. Every change goes through
 * the proxy, whatever its syntax: a new key, `delete`, an array element written by index, a `length` write.
 *
 * Listing an object's keys (`Object.keys`, spread, `for...in`, `in`) subscribes to its keys, and reading a key it does
 * not have subscribes to them too: adding or deleting one notifies. An array is tracked as a whole: any read of it
 * subscribes to any change of its contents, and its methods (`push`, `splice`, ...) run in one batch. The objects in it
 * are fine-grained like any other.
 *
 * `snapshot(part)` is a store part as an immutable copy for code that compares by identity (a FlatList's `data`, a
 * memo'd row). A part's copy changes identity whenever anything inside it changes, and unchanged parts keep theirs.
 * Versions (what a snapshot compares) are kept only for the parts a snapshot copied, and what holds them, so the rest of
 * a store keeps the plain write path.
 */
'use strict';

const {signal, startBatch, endBatch, isTracking, checkUntrackedRead, notify, untracked} = require('./LoomSignals');

const META = Symbol.for('react-native-loom.store.meta');
const RAW = Symbol.for('react-native-loom.store.raw');
// Stores are known by identity: a Proxy of another library can answer any key, and its traps can throw.
const storeProxies = (globalThis[Symbol.for('react-native-loom.store.proxies')] ??= new WeakSet());
const metas = (globalThis[Symbol.for('react-native-loom.store.metas')] ??= new WeakMap());
const MUTATORS = new Set(['push', 'pop', 'shift', 'unshift', 'splice', 'sort', 'reverse', 'fill', 'copyWithin']);
const hasOwn = Object.prototype.hasOwnProperty;
const Devtools = __DEV__ ? require('./LoomDevtools') : null;

let changeEpoch = 0;

function plainObject(value) {
  if (value === null || typeof value !== 'object' || Array.isArray(value)) {
    return false;
  }
  const proto = Object.getPrototypeOf(value);
  return proto === Object.prototype || proto === null;
}

function wrappable(value) {
  return Array.isArray(value) || plainObject(value);
}

/** The object behind a store proxy (anything else as it is). */
function rawOf(value) {
  return storeProxies.has(value) ? value[RAW] : value;
}

function metaOf(value) {
  return value !== null && typeof value === 'object' ? metas.get(value) : undefined;
}

/** Everything reactive about one store object or array. */
function Meta(target, path) {
  this.target = target;
  this.array = Array.isArray(target);
  this.proxy = null;
  this.fields = null; // key -> signal of that field's value, made on its first tracked read (objects)
  this.keys = null; // a signal notified when its keys (an object) or contents (an array) change
  this.mutators = null; // name -> batched array method
  this.version = 0;
  this.versionSignal = null;
  this.parents = null; // the Metas that hold it (versioned parts only)
  this.versioned = false; // a snapshot copied it: writes bump its version and its holders'
  this.snapshot = null;
  this.snapshotVersion = -1;
  this.changedEpoch = 0;
  this.path = path;
  this.passedTo = undefined;
}

function metaFor(raw, path) {
  let meta = metaOf(raw);
  if (meta === undefined) {
    // A frozen object cannot be written, or hand out proxies: the store works on a copy of it.
    const target = Object.isExtensible(raw) ? raw : Array.isArray(raw) ? raw.slice() : Object.assign(Object.create(Object.getPrototypeOf(raw)), raw);
    meta = new Meta(target, path);
    Object.defineProperty(target, META, {value: meta, enumerable: false, configurable: false, writable: false});
    meta.proxy = new Proxy(target, meta.array ? arrayHandler : objectHandler);
    metas.set(raw, meta);
    if (target !== raw) {
      metas.set(target, meta);
    }
    storeProxies.add(meta.proxy);
  }
  return meta;
}

function childPath(parent, key) {
  return __DEV__ ? parent.path + (parent.array ? '[' + String(key) + ']' : '.' + String(key)) : 'store';
}

/** A value read out of `parent` at `key`: a plain object or array as its store proxy, anything else as it is. */
function exposed(value, parent, key) {
  if (value === null || typeof value !== 'object') {
    return value;
  }
  const meta = metaOf(value);
  if (meta !== undefined) {
    return meta.proxy;
  }
  return wrappable(value) ? metaFor(value, childPath(parent, key)).proxy : value;
}

function trackKeys(meta) {
  if (meta.keys === null) {
    meta.keys = signal(0, __DEV__ ? {name: meta.path + (meta.array ? ' (contents)' : ' (keys)'), kind: 'store'} : undefined);
  }
  meta.keys.value; // eslint-disable-line no-unused-expressions
}

function trackField(meta, key, value) {
  let fields = meta.fields;
  if (fields === null) {
    fields = meta.fields = Object.create(null);
  }
  let field = fields[key];
  if (field === undefined) {
    field = fields[key] = signal(value, __DEV__ ? {name: meta.path + '.' + key, kind: 'store'} : undefined);
  }
  field.value; // eslint-disable-line no-unused-expressions
}

/** A write reached `meta`: it and every part that holds it have a new version (and a new snapshot). */
function changed(meta) {
  const epoch = ++changeEpoch;
  let stack = null;
  let current = meta;
  while (current !== null) {
    let next = null;
    if (current.changedEpoch !== epoch) {
      current.changedEpoch = epoch;
      current.version++;
      if (current.versionSignal !== null) {
        current.versionSignal.value = current.version;
      }
      if (current.parents !== null) {
        for (const parent of current.parents) {
          if (next === null) {
            next = parent;
          } else {
            (stack || (stack = [])).push(parent);
          }
        }
      }
    }
    current = next !== null ? next : stack !== null && stack.length > 0 ? stack.pop() : null;
  }
}

/** Its keys or contents changed (and, for a snapshotted part, its version): one notification. */
function shapeChanged(meta) {
  if (!meta.versioned) {
    if (meta.keys !== null) {
      notify(meta.keys);
    }
    return;
  }
  startBatch();
  try {
    if (meta.keys !== null) {
      notify(meta.keys);
    }
    changed(meta);
  } finally {
    endBatch();
  }
}

function has(target, key) {
  if (typeof key !== 'symbol' && isTracking()) {
    trackKeys(target[META]);
  }
  return key in target;
}

function ownKeys(target) {
  if (isTracking()) {
    trackKeys(target[META]);
  }
  return Reflect.ownKeys(target);
}

const objectHandler = {
  get(target, key) {
    if (typeof key === 'symbol') {
      return key === RAW ? target : target[key];
    }
    const value = target[key];
    if (isTracking()) {
      if (hasOwn.call(target, key)) {
        trackField(target[META], key, value);
      } else if (!(key in target)) {
        trackKeys(target[META]); // a key it does not have yet: adding it notifies
      }
    } else if (__DEV__ && hasOwn.call(target, key)) {
      checkUntrackedRead(target[META].path + '.' + key, target[META].passedTo);
    }
    return value === null || typeof value !== 'object' ? value : exposed(value, target[META], key);
  },
  set(target, key, value) {
    if (typeof key === 'symbol') {
      target[key] = value;
      return true;
    }
    const raw = rawOf(value);
    const had = hasOwn.call(target, key);
    if (had && Object.is(target[key], raw)) {
      return true;
    }
    target[key] = raw;
    const meta = target[META];
    const field = meta.fields !== null ? meta.fields[key] : undefined;
    if (had && !meta.versioned) {
      if (field !== undefined) {
        field.value = raw; // the common write: one field, one notification
      }
      return true;
    }
    startBatch();
    try {
      if (field !== undefined) {
        field.value = raw;
      }
      if (had) {
        changed(meta);
      } else {
        shapeChanged(meta);
      }
    } finally {
      endBatch();
    }
    return true;
  },
  deleteProperty(target, key) {
    if (typeof key === 'symbol' || !hasOwn.call(target, key)) {
      return delete target[key];
    }
    delete target[key];
    const meta = target[META];
    startBatch();
    try {
      const field = meta.fields !== null ? meta.fields[key] : undefined;
      if (field !== undefined) {
        field.value = undefined;
      }
      shapeChanged(meta);
    } finally {
      endBatch();
    }
    return true;
  },
  has,
  ownKeys,
};

function mutatorOf(meta, name) {
  if (meta.mutators === null) {
    meta.mutators = Object.create(null);
  }
  let method = meta.mutators[name];
  if (method === undefined) {
    const native = Array.prototype[name];
    // On the proxy, so every element it writes goes through `set`; in one batch, so its readers update once. What it
    // reads of the array is not a read of the caller's: an effect that pushes would run again for its own write.
    method = meta.mutators[name] = function storeArrayMethod(...args) {
      startBatch();
      try {
        return isTracking() ? untracked(() => native.apply(meta.proxy, args)) : native.apply(meta.proxy, args);
      } finally {
        endBatch();
      }
    };
  }
  return method;
}

const arrayHandler = {
  get(target, key) {
    if (typeof key === 'symbol') {
      return key === RAW ? target : target[key];
    }
    const meta = target[META];
    if (MUTATORS.has(key)) {
      return mutatorOf(meta, key);
    }
    if (isTracking()) {
      trackKeys(meta);
    }
    return exposed(target[key], meta, key);
  },
  set(target, key, value) {
    if (typeof key === 'symbol') {
      target[key] = value;
      return true;
    }
    const raw = rawOf(value);
    if (hasOwn.call(target, key) && Object.is(target[key], raw)) {
      return true; // `length` after an element write past the end: already that length
    }
    target[key] = raw;
    shapeChanged(target[META]);
    return true;
  },
  deleteProperty(target, key) {
    if (typeof key === 'symbol' || !hasOwn.call(target, key)) {
      return delete target[key];
    }
    delete target[key];
    shapeChanged(target[META]);
    return true;
  },
  has,
  ownKeys,
};

// ---- the API ------------------------------------------------------------------------------------

/** `store[key] = value` as a function (code written before stores were proxies). */
function setKey(store, key, value) {
  const meta = metaOf(rawOf(store));
  if (meta === undefined) {
    throw new TypeError('Loom: setKey takes a store object or array');
  }
  meta.proxy[key] = value;
}

/** `delete store[key]` on an object, `splice(key, 1)` on an array, as a function (code written before proxies). */
function deleteKey(store, key) {
  const meta = metaOf(rawOf(store));
  if (meta === undefined) {
    throw new TypeError('Loom: deleteKey takes a store object or array');
  }
  if (meta.array) {
    meta.proxy.splice(Number(key), 1);
  } else {
    delete meta.proxy[key];
  }
}

function copyOf(meta) {
  meta.versioned = true;
  if (meta.snapshotVersion === meta.version && meta.snapshot !== null) {
    return meta.snapshot;
  }
  const target = meta.target;
  const copy = meta.array ? new Array(target.length) : Object.getPrototypeOf(target) === null ? Object.create(null) : {};
  // Before its parts are copied: a part that holds this one again gets this copy.
  meta.snapshot = copy;
  meta.snapshotVersion = meta.version;
  if (meta.array) {
    for (let i = 0; i < target.length; i++) {
      copy[i] = copyValue(meta, target[i], i);
    }
  } else {
    const keys = Object.keys(target);
    for (let i = 0; i < keys.length; i++) {
      copy[keys[i]] = copyValue(meta, target[keys[i]], keys[i]); // the stored value: no trap, no subscription
    }
  }
  if (__DEV__) {
    Object.freeze(copy); // a snapshot is read-only: write through the store
  }
  return copy;
}

function copyValue(parent, value, key) {
  if (!wrappable(value)) {
    return value;
  }
  const child = metaFor(value, childPath(parent, key));
  if (child.parents === null) {
    child.parents = new Set();
  }
  child.parents.add(parent);
  return copyOf(child);
}

/** A store part as an immutable copy (any other value as it is); subscribes to the whole part while tracking. */
function snapshot(value) {
  const meta = metaOf(rawOf(value));
  if (meta === undefined) {
    return value;
  }
  if (isTracking()) {
    if (meta.versionSignal === null) {
      meta.versionSignal = signal(meta.version, __DEV__ ? {name: meta.path + ' (any change)', kind: 'store'} : undefined);
    }
    meta.versionSignal.value; // eslint-disable-line no-unused-expressions
  }
  return copyOf(meta);
}

/** A store over `initial`, a plain object: its proxy (the object stays plain). `options.name` names it in devtools. */
function createStore(initial, options) {
  const raw = rawOf(initial);
  if (Array.isArray(raw)) {
    throw new TypeError('Loom: a store is an object: wrap the list, as in createStore({items: [...]})');
  }
  if (!plainObject(raw)) {
    throw new TypeError('Loom: createStore takes a plain object, got ' + (raw === null ? 'null' : typeof raw));
  }
  const name = options != null && options.name != null ? options.name : 'store';
  const meta = metaFor(raw, name);
  if (__DEV__) {
    Devtools.storeCreated(name, options != null ? options.source : undefined, raw);
  }
  return meta.proxy;
}

/** True for a store (or a nested object or array of one). */
function isStore(value) {
  return storeProxies.has(value);
}

/** Development only: the component a store part was last passed to as a prop, named in the untracked-read error. */
function notePassedTo(value, componentName) {
  const meta = metaOf(rawOf(value));
  if (meta !== undefined) {
    meta.passedTo = componentName;
  }
}

module.exports = {createStore, isStore, snapshot, setKey, deleteKey, notePassedTo};
