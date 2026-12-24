/**
 * Signal bindings: a signal used as a prop value, in a flat `style` object, or as a text child
 * updates its host view directly, without a React render. Apps write `fade.value`; the compiler
 * (react-native-loom/babel, `reactive`) hands the host the signal itself, which is what this file sees:
 *
 *   <View style={{opacity: fade}} />
 *   <Text>{title}</Text>
 *
 * At create (and at every later props resolve) each bound path is subscribed. A write rewrites the
 * one path into the commit buffer with `writeUpdate` and schedules a microtask commit; React's own
 * commit flushes the same buffer, and the microtask is a no-op when nothing is left. The tree keeps
 * the resolved value of every bound path, so React's normal update diff never fights the binding
 * (single ownership).
 *
 * With `signal(v, {native: true})` any prop the view config knows skips the JS commit: the value is
 * processed exactly as the commit buffer would write it and `loomSignalSet` hands it to the native
 * signal table (`LoomSignalTable`), which patches the view (paint keys directly, layout keys through
 * a native commit, a text child through the raw text node). The tree keeps the value it was created
 * with. Only a value native cannot represent (a function, a host object, a platform colour) takes
 * the JS path.
 *
 * A signal nested in a style value (`transform: [{scale: sig}]`, `shadowOffset: {width: sig}`) binds
 * the style key: on a change JS rebuilds that one array or object and writes the key.
 *
 * `LoomSignalText` is the host element a signal child becomes. Its instance is the raw text node itself
 * (a `TextInstance` that carries the binding), so a value change is one `OP_TEXT` op and a bound text costs
 * one node, not a view plus a text.
 */
'use strict';

const {OP_TEXT, sideIndex, writeUpdate, writeOp, hasOps, commit, switchRoot, currentRoot, styleTable, processValue, resolveKey, resolveStyleKey} = require('./LoomBuffer');
const {allocateTags, getType, Instance, TextInstance} = require('./LoomTypes');
const {processColor} = require('./LoomRNContract');
const {inBoundUpdates} = require('./LoomListHost');
const {isSignal, promote, isSignalsUsed, observeWith, unobserve, linkTable, releaseTableLink, upgradeExpr, peekBound, BOUND_FAILED} = require('./LoomSignals');
const Sources = require('./LoomSources');
const Animated = require('./LoomAnimated');
const {STYLE_ID_KEY, MAX_STYLES} = require('./LoomStyleIds');

// Development only (LoomDevtools.js); production bundles drop the require.
const Devtools = __DEV__ ? require('./LoomDevtools') : null;

const scheduleMicrotask =
  typeof queueMicrotask === 'function' ? queueMicrotask : fn => Promise.resolve().then(fn);

/**
 * The value a signal holds, with any signal held inside it unwrapped. A signal of a signal (a state
 * signal passed as a prop to a `loomComponent`) must never reach native as an object.
 */
function plainValue(value) {
  let current = value;
  while (isSignal(current)) {
    current = current.peek();
  }
  return current;
}

/**
 * An item-scoped signal of a recycled cell (LoomItemScope.js): the list binds it natively for whichever item the cell
 * shows, so it is never bound here. A JS binding would keep writing the item the cell was rendered with after native
 * recycled the cell for another one.
 */
function listOwned(signal) {
  return signal.loomItem !== undefined;
}

function containerTagOf(container) {
  return typeof container === 'number' ? container : container.containerTag;
}

// The native signal table, when this build has one. Read once, after the binding exists.
let nativeRead = false;
let nativeSet = null;
let nativeSetMany = null;
let nativeBind = null;
let nativeUnbind = null;

function nativeCapabilities() {
  if (!nativeRead) {
    const ui = global.nativeFabricUIManager;
    if (ui == null) {
      return false; // asked before the binding installed: ask again next time
    }
    nativeRead = true;
    if (typeof ui.loomSignalSet === 'function') {
      nativeSet = ui.loomSignalSet;
      nativeSetMany = typeof ui.loomSignalSetMany === 'function' ? ui.loomSignalSetMany : null;
      nativeBind = ui.loomSignalBind;
      nativeUnbind = ui.loomSignalUnbind;
    }
  }
  return nativeSet !== null;
}

/** A value `signalValueFromJs` can convert: primitives, and arrays and plain objects of them. */
function representable(value, depth) {
  switch (typeof value) {
    case 'number':
    case 'string':
    case 'boolean':
      return true;
    case 'object': {
      if (value === null) {
        return true;
      }
      if (depth > 4) {
        return false;
      }
      if (Array.isArray(value)) {
        for (let i = 0; i < value.length; i++) {
          if (!representable(value[i], depth + 1)) {
            return false;
          }
        }
        return true;
      }
      const proto = Object.getPrototypeOf(value);
      if (proto !== Object.prototype && proto !== null) {
        return false; // a host object or class instance
      }
      for (const key in value) {
        if (!representable(value[key], depth + 1)) {
          return false;
        }
      }
      return true;
    }
    default:
      return false; // a function, symbol or undefined
  }
}

/**
 * The value the native table takes for `key`, or undefined when it cannot take this one. It is the
 * form the commit buffer writes: the attribute's own `process` (a colour is the processed integer,
 * never the string `'red'`; a transform is whatever `processTransform` gives). A key the view config
 * does not know, a platform colour (an object that must be resolved per view) and anything
 * `signalValueFromJs` cannot convert stay on the JS path.
 */
function nativeValue(instance, key, isStyle, value) {
  const type = instance.type;
  let process;
  if (isStyle) {
    if (styleKeyOf(key) === 0) {
      return undefined;
    }
    process = styleTable.process[key];
  } else {
    if (keyOf(type, key) <= 0) {
      return undefined;
    }
    process = type.process[key];
  }
  if (value == null) {
    return null; // a reset
  }
  let processed = value;
  if (process !== undefined && typeof value !== 'function') {
    processed = processValue(process, value);
    if (typeof processed !== 'number' && processed != null && isColorProcess(process)) {
      return undefined;
    }
  }
  return representable(processed, 0) ? processed : undefined;
}

function keyOf(type, key) {
  const id = type.attrs[key];
  return id !== undefined ? id : resolveKey(type, key);
}

function styleKeyOf(key) {
  const id = styleTable.attrs[key];
  return id !== undefined ? id : resolveStyleKey(key);
}

function isColorProcess(process) {
  return process === processColor;
}

/** Development only: why a native signal's binding of `key` has to use the JS path. */
function fallbackReason(instance, key, isStyle, value, nested) {
  if (nested) {
    return 'it is nested in a style value (`transform`, `shadowOffset`), which JS rebuilds';
  }
  if (nativeCapabilities() !== true) {
    return 'this build has no native signal table';
  }
  const known = (isStyle ? styleKeyOf(key) : keyOf(instance.type, key)) > 0;
  if (!known) {
    return 'the view config does not know `' + key + '`';
  }
  if (typeof value === 'function') {
    return 'its value is a function';
  }
  const process = isStyle ? styleTable.process[key] : instance.type.process[key];
  if (isColorProcess(process)) {
    return 'its value is a platform color, which is resolved per view';
  }
  return 'its value is a host object or another value native cannot represent';
}

// Native sets are coalesced per (container, signal) and sent once per microtask: N bindings of one signal
// each get the new value from their own subscription, but the native table fans one value out to all of
// them, so one `loomSignalSet` is all it takes (200 bindings used to mean 200 worker jobs per write).
const pendingNativeSets = new Map();

// The entry the last set went to: consecutive sets are mostly for one signal, so most skip the lookup.
let lastSet = null;

/**
 * Queues `encoded` for the signal in container `tag`. `raw` (the signal's value) and the `group` let a React commit
 * in the same tick take the value through its own buffer instead (`foldNativeSets`).
 */
function queueNativeSet(tag, signalId, encoded, raw, group, loose) {
  let entry = lastSet;
  if (entry === null || entry.signalId !== signalId || entry.tag !== tag) {
    const key = tag + ':' + signalId;
    entry = pendingNativeSets.get(key);
    if (entry === undefined) {
      entry = {tag, signalId, value: encoded, raw, group, loose: null};
      pendingNativeSets.set(key, entry);
    }
    lastSet = entry;
  }
  entry.value = encoded;
  entry.raw = raw;
  if (group !== null) {
    entry.group = group;
  } else if (loose !== undefined) {
    // A native binding outside a group (a placed text not yet addressed natively): folded on its own.
    (entry.loose || (entry.loose = [])).push(loose);
  }
  scheduleFlush();
}

/**
 * React is committing a tick in which native signals were also written: their new values go in the commit
 * buffer (one `loomCommit`, one native batch) instead of a native set of their own (a second batch, and
 * a second UI thread hop). Called with ops pending, so it adds nothing to a commit that was not going.
 * The tree takes the value here (`pinned`): this is the one write path that touches every binding.
 */
function foldNativeSets(container) {
  if (pendingNativeSets.size === 0) {
    return;
  }
  const tag = containerTagOf(container);
  for (const [key, entry] of pendingNativeSets) {
    if (entry.tag !== tag || (entry.group === null && entry.loose === null)) {
      continue; // nothing to write into the tree: the set goes to native as it is
    }
    pendingNativeSets.delete(key);
    if (lastSet === entry) {
      lastSet = null;
    }
    if (entry.group !== null) {
      foldInto(entry.group.bindings, tag, entry.raw);
    }
    if (entry.loose !== null) {
      foldInto(entry.loose, tag, entry.raw);
    }
  }
}

function foldInto(bindings, tag, raw) {
  for (let i = 0; i < bindings.length; i++) {
    const binding = bindings[i];
    const instance = binding.instance;
    if (containerTagOf(instance.container) !== tag) {
      continue;
    }
    if (binding.isText === true) {
      const text = String(plainValue(raw));
      binding.pinned = text;
      instance.text = text;
      writeTextOp(instance, text);
    } else {
      binding.pinned = plainValue(raw);
      writeBound(instance, binding, raw);
    }
  }
}

/**
 * One lane of one signal: a single observer for all its bindings in that lane, so a write is O(1) whatever the number
 * of bound views.
 *  - Native lane: the native table holds the views and fans one value out to all of them. A write encodes the value
 *    once and queues one set per surface. The tree keeps the values the views were created with (`pinned`) until a
 *    React commit folds a write in.
 *  - JS lane: a write keeps the value and queues the group once; the bindings are written into the commit buffer
 *    once per flush (`applyJsGroups`), however many writes came before it.
 */
class SignalGroup {
  constructor(signal, native) {
    this.signal = signal;
    this.native = native;
    this.value = undefined; // JS lane: the value to apply
    this.queued = false;
    this.bindings = []; // members, each with `groupIndex`
    this.count = 0;
    this.containers = []; // [containerTag, bindingCount, ...]
    // The encoding of the first member; `mixed` once a member encodes differently (another key or view type).
    this.isText = false;
    this.key = null;
    this.isStyle = false;
    this.type = null;
    this.mixed = false;
    // Observer fields (LoomSignals `observeWith`).
    this.state = 0;
    this.disposed = false;
    this.node = null;
    this.deps = null;
    this.depsTail = null;
  }

  fire(value) {
    if (this.native) {
      groupWrite(this, value);
      return;
    }
    this.value = value;
    if (!this.queued) {
      this.queued = true;
      pendingJsGroups.push(this);
      scheduleFlush();
    }
  }
}

Object.assign(SignalGroup.prototype, {isEffect: true, isListener: true, isGroup: true, listener: undefined});

const GROUP = Symbol('loomNativeGroup');
const JS_GROUP = Symbol('loomJsGroup');
let pendingJsGroups = [];

/**
 * The JS-lane groups written since the last flush: each binding gets the group's latest value, once. A binding whose
 * value cannot be written does not hold up the others; the first such error is returned, wrapped, else null.
 */
function applyJsGroups() {
  let failure = null;
  while (pendingJsGroups.length !== 0) {
    const groups = pendingJsGroups;
    pendingJsGroups = [];
    for (let g = 0; g < groups.length; g++) {
      const group = groups[g];
      group.queued = false;
      const value = group.value;
      const bindings = group.bindings;
      for (let i = 0; i < bindings.length; i++) {
        const binding = bindings[i];
        try {
          if (binding.isText === true) {
            writeBoundText(binding.instance, binding, value);
          } else {
            writeBound(binding.instance, binding, value);
          }
        } catch (error) {
          failure ??= {error};
        }
      }
    }
  }
  return failure;
}

/**
 * A text binding that is the only JS-lane binding of its signal observes the signal itself, with no group: the common
 * one-text-per-signal case costs one record. A second JS-lane binding moves it into the signal's group first.
 */
function joinGroup(binding) {
  const signal = binding.signal;
  if (binding.native !== true) {
    const node = signal.node;
    if (node !== undefined && node.jsSolo !== undefined) {
      const solo = node.jsSolo;
      if (solo === null) {
        if (node.jsGroup === null && binding.isText === true && observeWith(signal, binding)) {
          node.jsSolo = binding;
          binding.solo = true;
          return;
        }
      } else {
        node.jsSolo = null;
        solo.solo = false;
        unobserve(solo);
        joinGroupNow(solo);
      }
    }
  }
  joinGroupNow(binding);
}

function joinGroupNow(binding) {
  const signal = binding.signal;
  const lane = binding.native === true ? GROUP : JS_GROUP;
  let group = signal[lane];
  if (group === undefined || group === null) {
    group = new SignalGroup(signal, lane === GROUP);
    observeWith(signal, group);
    if (lane === GROUP) {
      group.node.nativeGroup = group;
    } else {
      group.node.jsGroup = group;
    }
    signal[lane] = group;
    group.isText = binding.isText === true;
    group.key = binding.key;
    group.isStyle = binding.isStyle;
    group.type = binding.isStyle ? null : binding.instance.type;
  } else if (
    group.mixed === false &&
    (group.isText !== (binding.isText === true) ||
      group.key !== binding.key ||
      group.isStyle !== binding.isStyle ||
      (!binding.isStyle && group.type !== binding.instance.type))
  ) {
    group.mixed = true;
  }
  binding.group = group;
  binding.groupIndex = group.bindings.length;
  group.bindings.push(binding);
  group.count++;
  const tag = containerTagOf(binding.instance.container);
  const containers = group.containers;
  for (let i = 0; i < containers.length; i += 2) {
    if (containers[i] === tag) {
      containers[i + 1]++;
      return;
    }
  }
  containers.push(tag, 1);
}

function leaveGroup(binding) {
  const group = binding.group;
  binding.group = null;
  const bindings = group.bindings;
  const last = bindings.pop();
  if (last !== binding) {
    bindings[binding.groupIndex] = last;
    last.groupIndex = binding.groupIndex;
  }
  binding.groupIndex = -1;
  group.count--;
  const tag = containerTagOf(binding.instance.container);
  const containers = group.containers;
  for (let i = 0; i < containers.length; i += 2) {
    if (containers[i] === tag) {
      if (--containers[i + 1] === 0) {
        containers.splice(i, 2);
      }
      break;
    }
  }
  if (group.count === 0) {
    unobserve(group);
    if (group.native) {
      group.node.nativeGroup = null;
      group.signal[GROUP] = null;
    } else {
      group.node.jsGroup = null;
      group.signal[JS_GROUP] = null;
    }
  }
}

/** The form native takes for this binding's key, or undefined when it cannot take `value`. */
function encodeFor(binding, value) {
  return binding.isText === true ? String(plainValue(value)) : encodedValue(binding.instance, binding, value);
}

function groupWrite(group, value) {
  const signalId = group.signal.signalId;
  if (group.mixed === false) {
    const encoded = encodeFor(group.bindings[0], value);
    if (encoded !== undefined) {
      const containers = group.containers;
      for (let i = 0; i < containers.length; i += 2) {
        queueNativeSet(containers[i], signalId, encoded, value, group);
      }
      return;
    }
  }
  // Members that encode differently (or a value native cannot take): each one, from the end, since a member
  // that leaves the lane is swapped out of the array.
  const bindings = group.bindings;
  for (let i = bindings.length - 1; i >= 0; i--) {
    const binding = bindings[i];
    const encoded = encodeFor(binding, value);
    if (encoded === undefined) {
      leaveNativeLane(binding, value);
    } else {
      queueNativeSet(containerTagOf(binding.instance.container), signalId, encoded, value, group);
    }
  }
}

/** A value native cannot take: from here the tree owns the key, through the signal's JS lane. */
function leaveNativeLane(binding, value) {
  leaveGroup(binding);
  binding.native = false;
  joinGroup(binding);
  if (__DEV__) {
    const reason = fallbackReason(binding.instance, binding.key, binding.isStyle, plainValue(value), false);
    Devtools.nativeFallback(binding.signal, binding.key, reason);
    Devtools.bindingCreated(binding.signal, binding.instance, binding.path, 'js', reason);
  }
  if (binding.isText === true) {
    writeBoundText(binding.instance, binding, value);
  } else {
    writeBound(binding.instance, binding, value);
  }
}

function flushNativeSets() {
  const sets = Array.from(pendingNativeSets.values());
  pendingNativeSets.clear();
  lastSet = null;
  encodedFor = undefined; // a later type may teach the style table a key: encode afresh next tick
  encodedKey = null;
  if (nativeSet === null) {
    return;
  }
  if (nativeSetMany === null) {
    for (let i = 0; i < sets.length; i++) {
      nativeSet(sets[i].tag, sets[i].signalId, sets[i].value);
    }
    return;
  }
  // Every signal written this tick, per surface, in one call: native applies them as one batch.
  const byContainer = new Map();
  for (let i = 0; i < sets.length; i++) {
    let flat = byContainer.get(sets[i].tag);
    if (flat === undefined) {
      flat = [];
      byContainer.set(sets[i].tag, flat);
    }
    flat.push(sets[i].signalId, sets[i].value);
  }
  for (const [tag, flat] of byContainer) {
    nativeSetMany(tag, flat);
  }
}

/** True when this path can skip the commit: an opt-in signal, a native table, a value native takes. */
// A signal that was not asked to be native moves a view's binding to the native lane once this many views are bound
// to it: one value then reaches them all without a JS commit.
const PROMOTE_AT = 2;

function useNative(instance, signal, key, isStyle, value) {
  if (nativeCapabilities() !== true) {
    return false;
  }
  if (signal.native !== true) {
    const group = signal.node.jsGroup;
    if (signal.auto !== true || group === null || group.count < PROMOTE_AT - 1 || listOwned(signal)) {
      return false;
    }
    if (encodeKey(instance, key, isStyle, value) === undefined) {
      return false;
    }
    promote(signal);
    return true;
  }
  if (typeof signal.signalId !== 'number') {
    return false;
  }
  return encodeKey(instance, key, isStyle, value) !== undefined; // many views bind one signal: encoded once
}

// Bound commits are collected per container and flushed once per tick, after any React render queued
// in that tick: React's own commit flushes the same buffer (`resetAfterCommit`), so a write that comes
// with a render (a parent re-rendering for its own reasons) costs one `loomCommit`, not two. The flush
// waits two microtask hops, so React's root scheduling microtask (queued by a `setState` before or after
// our write) has queued its render task first, then runs as a Normal-priority task behind it. With no
// React work pending it is a flush of exactly the bound ops, one task later than a microtask would be.
const pendingContainers = new Set();
let commitScheduled = false;
let Scheduler = null;

function scheduleBoundCommit(container) {
  if (container == null) {
    return;
  }
  pendingContainers.add(container);
  if (commitScheduled === true) {
    return;
  }
  commitScheduled = true;
  scheduleMicrotask(hopBoundCommit);
}

function scheduleFlush() {
  if (commitScheduled === true) {
    return;
  }
  commitScheduled = true;
  scheduleMicrotask(hopBoundCommit);
}

// The second hop: a `setState` made after our write queued React's root scheduling microtask behind ours.
function hopBoundCommit() {
  scheduleMicrotask(queueBoundCommitTask);
}

function queueBoundCommitTask() {
  if (Scheduler === null) {
    Scheduler = require('scheduler');
  }
  Scheduler.unstable_scheduleCallback(Scheduler.unstable_NormalPriority, flushBoundCommits);
}

function flushBoundCommits() {
  const failure = applyJsGroups(); // while `commitScheduled` is still set: the containers it adds join this flush
  commitScheduled = false;
  const containers = Array.from(pendingContainers);
  pendingContainers.clear();
  // What is left in the buffer belongs to the surface written last; React's own commits and the writes of the other
  // surfaces already sent theirs.
  if (hasOps() && containers.length > 0) {
    const root = currentRoot();
    commit(root !== 0 ? root : containerTagOf(containers[0]));
  }
  flushNativeSets();
  if (failure !== null) {
    throw failure.error;
  }
}

function findBinding(bindings, path) {
  if (bindings == null) {
    return null;
  }
  for (let i = 0; i < bindings.length; i++) {
    if (bindings[i].path === path) {
      return bindings[i];
    }
  }
  return null;
}

/** Writes one resolved path into the props copy `resolveProps` is building; `at` is the path's style place, if any. */
function writeResolved(state, path, value, at) {
  if (state.resolved === state.props) {
    state.resolved = {...state.props};
  }
  if (at === null) {
    state.resolved[path] = value;
    return;
  }
  if (at.layer < 0) {
    if (state.style === null) {
      state.style = {...state.props.style};
    }
    state.resolved.style = state.style;
    state.style[at.key] = value;
    return;
  }
  if (state.style === null) {
    state.style = state.props.style.slice();
    state.layers = []; // the copied layers, by layer index
  }
  state.resolved.style = state.style;
  let layer = state.layers[at.layer];
  if (layer === undefined) {
    layer = {...state.style[at.layer]};
    state.style[at.layer] = layer;
    state.layers[at.layer] = layer;
  }
  layer[at.key] = value;
}

/** Replaces every signal inside an array or plain object with its value, copying only what contains one. */
function resolveNested(value) {
  if (isSignal(value)) {
    return plainValue(value);
  }
  if (Array.isArray(value)) {
    return value.map(resolveNested);
  }
  if (value !== null && typeof value === 'object') {
    const copy = {};
    for (const key in value) {
      copy[key] = resolveNested(value[key]);
    }
    return copy;
  }
  return value;
}

/**
 * The signals nested inside a style value, as `[path, signal]` pairs: `transform[0].scale`. Looks
 * three levels down, which covers `transform`, `shadowOffset` and the like.
 */
function collectNested(value, prefix, depth, found) {
  if (Array.isArray(value)) {
    for (let i = 0; i < value.length; i++) {
      const item = value[i];
      if (isSignal(item)) {
        found.push([prefix + '[' + i + ']', item]);
      } else if (depth < 3 && item !== null && typeof item === 'object') {
        collectNested(item, prefix + '[' + i + ']', depth + 1, found);
      }
    }
  } else {
    for (const key in value) {
      const item = value[key];
      if (isSignal(item)) {
        found.push([prefix + '.' + key, item]);
      } else if (depth < 3 && item !== null && typeof item === 'object') {
        collectNested(item, prefix + '.' + key, depth + 1, found);
      }
    }
  }
  return found;
}

/** Whether `collectNested` would find a signal in `value`, without building its paths. */
function holdsNestedSignal(value, depth) {
  if (Array.isArray(value)) {
    for (let i = 0; i < value.length; i++) {
      const item = value[i];
      if (isSignal(item) || (depth < 3 && item !== null && typeof item === 'object' && holdsNestedSignal(item, depth + 1))) {
        return true;
      }
    }
    return false;
  }
  for (const key in value) {
    const item = value[key];
    if (isSignal(item) || (depth < 3 && item !== null && typeof item === 'object' && holdsNestedSignal(item, depth + 1))) {
      return true;
    }
  }
  return false;
}

// A registered style's scan, by style ID: 0 not scanned, 1 no signal, 2 a signal. Native takes a
// registered style once, by ID, so its values are fixed from registration on.
const registeredScan = new Uint8Array(MAX_STYLES + 1);

/** Whether a style layer has a key `bindStyleValue` would bind. */
function styleHoldsSignal(styles) {
  const id = styles[STYLE_ID_KEY];
  if (id !== undefined) {
    let scan = registeredScan[id];
    if (scan === 0) {
      scan = scanStyle(styles) ? 2 : 1;
      registeredScan[id] = scan;
    }
    return scan === 2;
  }
  return scanStyle(styles);
}

function scanStyle(styles) {
  for (const styleKey in styles) {
    const styleValue = styles[styleKey];
    if (styleValue !== null && typeof styleValue === 'object' && (isSignal(styleValue) || holdsNestedSignal(styleValue, 0))) {
      return true;
    }
  }
  return false;
}

/** Whether `resolveProps` would bind anything in `props`: the same walk, with no allocation. */
function propsHoldSignal(props) {
  for (const key in props) {
    if (key === 'children') {
      continue;
    }
    const value = props[key];
    if (key === 'style') {
      if (Array.isArray(value)) {
        for (let layer = 0; layer < value.length; layer++) {
          const styles = value[layer];
          if (styles !== null && typeof styles === 'object' && !Array.isArray(styles) && styleHoldsSignal(styles)) {
            return true;
          }
        }
      } else if (value !== null && typeof value === 'object' && styleHoldsSignal(value)) {
        return true;
      }
    } else if (isSignal(value)) {
      return true;
    }
  }
  return false;
}

/**
 * A bound prop or style key. A native-lane binding is a member of its signal's `NativeGroup`; any other has a
 * member of the signal's JS-lane group, which writes the key into the commit buffer once per flush.
 */
class PropBinding {
  constructor(instance, path, key, isStyle, signal, nested, at) {
    this.instance = instance;
    this.at = at; // the style place of the key (`{layer, key}`, layer -1 for a flat style), null for a prop
    this.path = path;
    this.key = key;
    this.isStyle = isStyle;
    this.signal = signal;
    this.native = false;
    this.pinned = undefined;
    this.base = nested !== null ? nested.base : null;
    this.original = nested !== null ? nested.original : undefined;
    this.group = null; // the signal's group for this binding's lane
    this.groupIndex = -1;
  }

  dispose() {
    if (__DEV__) {
      Devtools.bindingDisposed(this.signal, this.instance, this.path);
    }
    if (this.group !== null) {
      leaveGroup(this);
    }
  }
}

PropBinding.prototype.isText = false;

function bindInstance(instance, state, path, key, signal, value, nested, at) {
  if (state.next === null) {
    state.next = [];
  }
  const isStyle = at !== null;
  const previous = findBinding(instance.bindings, path);
  if (previous !== null && previous.signal === signal) {
    state.next.push(previous);
    if (nested !== null) {
      previous.original = nested.original; // the element is new on every render; the signals are the same
    } else if (previous.native === true) {
      // Native owns the key: the tree keeps the value it was created with.
      writeResolved(state, path, previous.pinned, at);
    }
    return;
  }
  if (previous !== null) {
    previous.dispose();
  }
  const binding = new PropBinding(instance, path, key, isStyle, signal, nested, at);
  if (nested === null && useNative(instance, signal, key, isStyle, value)) {
    binding.native = true;
    binding.pinned = value;
    nativeBind(containerTagOf(instance.container), instance.nativeTag, key, signal.signalId);
    instance.nativeSignalBound = true;
  }
  joinGroup(binding);
  if (__DEV__) {
    let reason = null;
    if (signal.native === true && !binding.native) {
      reason = fallbackReason(instance, key, isStyle, value, nested !== null);
      Devtools.nativeFallback(signal, key, reason);
    }
    Devtools.bindingCreated(signal, instance, path, binding.native ? 'native' : 'js', reason);
  }
  state.next.push(binding);
}

/** A short description of the view, for errors. */
function whereOf(instance) {
  const fiber = instance.internalInstanceHandle;
  let owner = fiber != null ? fiber._debugOwner : null;
  const name = owner != null && owner.type != null ? owner.type.displayName || owner.type.name : null;
  return `<${instance.hostType ?? 'View'}>` + (name ? ` in <${name}>` : '');
}

/** Native values in one style object: its paint and layout keys and transform into `out`, their first-frame values in place. */
function collectSourceStyle(style, out, where) {
  let copy = null;
  for (const key in style) {
    const value = style[key];
    if (value === null || typeof value !== 'object') {
      continue;
    }
    if (Sources.isNativeValue(value)) {
      Sources.checkKey(key, where, value.tree);
      out.props[key] = value.tree;
      if (copy === null) {
        copy = {...style};
      }
      copy[key] = Sources.initialOf(value.tree);
    } else if (key === 'transform' && Array.isArray(value) && value.some(hasNativeValue)) {
      const {spec, initial} = Sources.splitTransform(value, where);
      out.transform = spec;
      if (copy === null) {
        copy = {...style};
      }
      copy.transform = initial;
    }
  }
  return copy;
}

/** Whether `collectSourceStyle` would find a native value in one style object. */
function styleHoldsNativeValue(style) {
  for (const key in style) {
    const value = style[key];
    if (
      value !== null &&
      typeof value === 'object' &&
      (Sources.isNativeValue(value) || (key === 'transform' && Array.isArray(value) && value.some(hasNativeValue)))
    ) {
      return true;
    }
  }
  return false;
}

/** Whether `resolveSources` would bind a native value in `props`: its style walk and prop walk, with no allocation. */
function holdsNativeValue(props) {
  const style = props.style;
  if (style != null && typeof style === 'object') {
    if (Array.isArray(style)) {
      for (let i = 0; i < style.length; i++) {
        const layer = style[i];
        if (layer !== null && typeof layer === 'object' && !Array.isArray(layer) && styleHoldsNativeValue(layer)) {
          return true;
        }
      }
    } else if (styleHoldsNativeValue(style)) {
      return true;
    }
  }
  for (const key in props) {
    if (key !== 'style' && key !== 'children' && Sources.isNativeValue(props[key])) {
      return true;
    }
  }
  return false;
}

function hasNativeValue(item) {
  if (item === null || typeof item !== 'object') {
    return false;
  }
  for (const op in item) {
    if (Sources.isNativeValue(item[op])) {
      return true;
    }
  }
  return false;
}

// The props a source goes in: `onScroll={scroll}`, `onTouchStart={pan}` (or `pan.with(gesture)`),
// `onPointerMove={pointer}`, and the prop of each kind a library defines (`defineSourceKind`).

function addProducers(producers, value) {
  const pairs = Sources.producersOf(value);
  for (let i = 0; i < pairs.length; i++) {
    producers[pairs[i][0]] = pairs[i][1];
  }
}

/**
 * Sources given to the components that render this host view (`FlatList` → `VirtualizedList` → `ScrollView` →
 * the native scroll view): they wrap the event prop in handlers of their own, so the source is found in their props,
 * up to the nearest host parent. Attached at mount, before any event.
 */
function wrappedSources(instance, producers) {
  let fiber = instance.internalInstanceHandle;
  if (fiber == null || typeof fiber.tag !== 'number') {
    return producers;
  }
  fiber = fiber.return;
  const events = Sources.getSourceProps();
  for (let depth = 0; fiber != null && depth < 16; depth++, fiber = fiber.return) {
    const tag = fiber.tag;
    if (tag === 3 || tag === 5 || tag === 26 || tag === 27) {
      break; // a host parent or the root: its props are its own
    }
    const props = fiber.memoizedProps ?? fiber.pendingProps;
    if (props == null || typeof props !== 'object') {
      continue;
    }
    for (let i = 0; i < events.length; i++) {
      const value = props[events[i]];
      if (value != null && Sources.isSource(value)) {
        if (producers === null) {
          producers = {};
        }
        addProducers(producers, value);
      }
    }
  }
  return producers;
}

/**
 * Native sources in `props`: a source in `onScroll` / `onTouchStart` / `onPointerMove` makes the view a producer (attached here, at
 * mount); native values in style keys (or a transform operation) bind the view to them. Returns the props with the
 * native values replaced by their first-frame value, and a source with no handler of its own dropped (the view
 * needs no JavaScript event for it).
 */
function resolveSources(instance, props) {
  let out = props;
  let producers = null;
  const events = Sources.getSourceProps();
  for (let i = 0; i < events.length; i++) {
    const key = events[i];
    const value = props[key];
    if (value == null || !Sources.isSource(value)) {
      continue;
    }
    if (producers === null) {
      producers = {};
    }
    addProducers(producers, value);
    if (Sources.isPureSource(value)) {
      if (out === props) {
        out = {...props};
      }
      delete out[key];
    }
  }
  producers = wrappedSources(instance, producers);
  Sources.syncProducers(instance, producers);
  if (!holdsNativeValue(props)) {
    Sources.syncBinding(instance, null);
    return out;
  }
  const style = props.style;
  const spec = {props: {}, transform: null};
  if (style != null && typeof style === 'object') {
    const where = whereOf(instance);
    if (Array.isArray(style)) {
      let layers = null;
      for (let i = 0; i < style.length; i++) {
        const layer = style[i];
        if (layer === null || typeof layer !== 'object' || Array.isArray(layer)) {
          continue;
        }
        const copy = collectSourceStyle(layer, spec, where);
        if (copy !== null) {
          if (layers === null) {
            layers = style.slice();
          }
          layers[i] = copy;
        }
      }
      if (layers !== null) {
        if (out === props) {
          out = {...props};
        }
        out.style = layers;
      }
    } else {
      const copy = collectSourceStyle(style, spec, where);
      if (copy !== null) {
        if (out === props) {
          out = {...props};
        }
        out.style = copy;
      }
    }
  }
  // Any other prop (a library view's `progress`, a TextInput's `value`): it reaches the view as a prop update.
  for (const key in props) {
    if (key === 'style' || key === 'children') {
      continue;
    }
    const value = props[key];
    if (value !== null && typeof value === 'object' && Sources.isNativeValue(value)) {
      spec.props[key] = value.tree;
      if (out === props) {
        out = {...props};
      }
      out[key] = Sources.initialOf(value.tree);
    }
  }
  const bound = Object.keys(spec.props).length > 0 || spec.transform !== null;
  Sources.syncBinding(instance, bound ? {props: spec.props, transform: spec.transform ?? []} : null);
  return out;
}

/** Binds a style value that is a signal or holds one (`transform: [{scale: sig}]`). */
function bindStyleValue(instance, state, basePath, layer, styleKey, styleValue) {
  const at = {layer, key: styleKey};
  if (isSignal(styleValue)) {
    const value = plainValue(styleValue.peek());
    writeResolved(state, basePath, value, at);
    if (!listOwned(styleValue)) {
      bindInstance(instance, state, basePath, styleKey, styleValue, value, null, at);
    }
    return;
  }
  if (styleValue === null || typeof styleValue !== 'object') {
    return;
  }
  const found = collectNested(styleValue, basePath, 0, []);
  if (found.length === 0) {
    return;
  }
  writeResolved(state, basePath, resolveNested(styleValue), at);
  for (let i = 0; i < found.length; i++) {
    bindInstance(instance, state, found[i][0], styleKey, found[i][1], undefined, {base: basePath, original: styleValue}, at);
  }
}

/**
 * Resolves the signal values in `props` and records the instance's bindings. Returns `props` itself
 * when nothing is bound, so the common path allocates nothing.
 */
function resolveProps(instance, props) {
  if (props === null || typeof props !== 'object') {
    return props;
  }
  if (instance.bindings == null && instance.loomAnimated == null && instance.loomSourceIds == null) {
    let hasObject = false;
    for (const key in props) {
      if (key === 'children') {
        continue;
      }
      const value = props[key];
      if (value !== null && typeof value === 'object') {
        hasObject = true;
        break;
      }
    }
    if (!hasObject) {
      return props; // no objects: cannot hold Animated nodes, sources, or signals
    }
  }
  if (Animated.isUsed()) {
    props = Animated.resolveAnimated(instance, props);
  }
  if (Sources.isUsed() === true) {
    props = resolveSources(instance, props);
  }
  if (isSignalsUsed() !== true) {
    return props;
  }
  if (instance.bindings == null && !propsHoldSignal(props)) {
    return props;
  }
  const state = {props, resolved: props, style: null, layers: null, next: null};
  for (const key in props) {
    if (key === 'children') {
      continue;
    }
    const value = props[key];
    if (key === 'style') {
      if (Array.isArray(value)) {
        // Idiomatic RN styles: an array of layers. Each layer can own a bound key of its own.
        for (let layer = 0; layer < value.length; layer++) {
          const styles = value[layer];
          if (styles === null || typeof styles !== 'object' || Array.isArray(styles)) {
            continue;
          }
          for (const styleKey in styles) {
            const styleValue = styles[styleKey];
            // Only an object can be or hold a signal: the path string is built for those alone.
            if (styleValue !== null && typeof styleValue === 'object') {
              bindStyleValue(instance, state, 'style[' + layer + '].' + styleKey, layer, styleKey, styleValue);
            }
          }
        }
      } else if (value !== null && typeof value === 'object') {
        for (const styleKey in value) {
          const styleValue = value[styleKey];
          if (styleValue !== null && typeof styleValue === 'object') {
            bindStyleValue(instance, state, 'style.' + styleKey, -1, styleKey, styleValue);
          }
        }
      }
    } else if (isSignal(value)) {
      const resolvedValue = plainValue(value.peek());
      writeResolved(state, key, resolvedValue, null);
      if (!listOwned(value)) {
        bindInstance(instance, state, key, key, value, resolvedValue, null, null);
      }
    }
  }
  const previous = instance.bindings;
  if (previous != null && previous !== state.next) {
    for (let i = 0; i < previous.length; i++) {
      const old = previous[i];
      if (state.next === null || state.next.indexOf(old) === -1) {
        old.dispose();
      }
    }
  }
  if (previous != null || state.next !== null) {
    instance.bindings = state.next === null || state.next.length === 0 ? null : state.next;
  }
  return state.resolved;
}

// One write of a native signal reaches every binding of it with the same value: the encoded form of the last
// (value, key, type) is kept, so N bindings encode it once. A style key's encoding does not depend on the type.
let encodedFor = undefined;
let encodedKey = null;
let encodedType = null;
let encoded = undefined;

function encodedValue(instance, binding, value) {
  return encodeKey(instance, binding.key, binding.isStyle, value);
}

function encodeKey(instance, key, isStyle, value) {
  const type = isStyle ? null : instance.type;
  if (value === encodedFor && key === encodedKey && type === encodedType && value !== undefined) {
    return encoded;
  }
  const result = nativeValue(instance, key, isStyle, plainValue(value));
  if (typeof value !== 'object' && typeof value !== 'function') {
    // Only a primitive: an object's contents can change under the same identity.
    encodedFor = value;
    encodedKey = key;
    encodedType = type;
    encoded = result;
  }
  return result;
}

/** Applies one changed bound value: a direct native write, or one buffer update and a commit. */
function applyBound(instance, binding, value) {
  if (binding.native === true) {
    // Native-lane bindings are written by their group (`groupWrite`); this is only reached outside one.
    const encoded = encodedValue(instance, binding, value);
    if (encoded !== undefined) {
      queueNativeSet(containerTagOf(instance.container), binding.signal.signalId, encoded, value, null, binding);
      return;
    }
    binding.native = false; // a value native cannot take: from here the tree owns the key
    if (__DEV__) {
      const reason = fallbackReason(instance, binding.key, binding.isStyle, plainValue(value), false);
      Devtools.nativeFallback(binding.signal, binding.key, reason);
      Devtools.bindingCreated(binding.signal, instance, binding.path, 'js', reason);
    }
  }
  writeBound(instance, binding, value);
}

/** One bound value into the instance's props and the commit buffer. */
function writeBound(instance, binding, value) {
  const oldProps = instance.currentProps;
  const next = {...oldProps};
  let written = value;
  const at = binding.at;
  if (binding.base !== null) {
    // A signal nested in a style value: rebuild that one value from the element's own.
    written = resolveNested(binding.original);
  }
  if (at === null) {
    next[binding.path] = written;
  } else if (at.layer < 0) {
    next.style = {...oldProps.style, [at.key]: written};
  } else {
    const style = oldProps.style.slice();
    style[at.layer] = {...style[at.layer], [at.key]: written};
    next.style = style;
  }
  instance.currentProps = next;
  if (instance.placed !== true) {
    return; // not created natively yet: `place` writes its props from `currentProps`
  }
  if (instance.hiddenDepth > 0) {
    // Hidden (`<Activity mode="hidden">`, a suspended boundary): nothing is drawn, so nothing is committed. The
    // props native last saw are kept and the difference is written once the view shows again (`resumeHidden`).
    if (instance.pausedProps === undefined) {
      instance.pausedProps = oldProps;
    }
    return;
  }
  switchRoot(containerTagOf(instance.container));
  writeUpdate(instance, oldProps, next);
  scheduleBoundCommit(instance.container);
}

/** Calls `visit` for `node` and every instance below it (slots, blocks and text children included). */
function eachInSubtree(node, visit) {
  visit(node);
  const children = node.children;
  if (Array.isArray(children)) {
    for (let i = 0; i < children.length; i++) {
      eachInSubtree(children[i], visit);
    }
  }
  const instances = node.block !== undefined ? node.instances : undefined;
  if (Array.isArray(instances)) {
    for (let i = 1; i < instances.length; i++) {
      if (instances[i] != null && instances[i] !== node) {
        eachInSubtree(instances[i], visit);
      }
    }
  }
}

/**
 * React hid (`hidden`) or showed `node`'s subtree. While hidden, JS-lane signal writes in it are held: each instance
 * keeps the props native last saw (`pausedProps`) and the latest text, and showing it writes only the difference.
 */
function setSubtreeHidden(node, hidden) {
  // React may hide a node that is already hidden; one hidden root counts once.
  if (node.hiddenRoot === hidden || (!hidden && node.hiddenRoot === undefined)) {
    return;
  }
  node.hiddenRoot = hidden;
  eachInSubtree(node, instance => {
    if (hidden) {
      instance.hiddenDepth = (instance.hiddenDepth || 0) + 1;
      return;
    }
    if (!(instance.hiddenDepth > 0)) {
      return;
    }
    instance.hiddenDepth -= 1;
    if (instance.hiddenDepth > 0) {
      return;
    }
    if (instance.pausedProps !== undefined) {
      const from = instance.pausedProps;
      instance.pausedProps = undefined;
      switchRoot(containerTagOf(instance.container));
      writeUpdate(instance, from, instance.currentProps);
      scheduleBoundCommit(instance.container);
    }
    if (instance.pausedText !== undefined) {
      instance.pausedText = undefined;
      writeTextOp(instance, instance.text);
    }
  });
}

/** The props native last saw for `instance`: what React's own update must diff against. */
function takePausedProps(instance) {
  const paused = instance.pausedProps;
  if (paused === undefined) {
    return instance.currentProps;
  }
  instance.pausedProps = undefined;
  return paused;
}

/**
 * Drops every binding of `instance`, and its native bindings once per node. `viewDeleted`: the view is being deleted,
 * and native drops a deleted node's bindings itself (LoomRenderer `dropSubtree`), so no call is made for it.
 */
function disposeBindings(instance, viewDeleted) {
  if (instance.loomAnimated != null) {
    Animated.dispose(instance);
  }
  if (instance.loomSourceJson != null || instance.loomSourceIds != null) {
    Sources.dispose(instance, viewDeleted);
  }
  const bindings = instance.bindings;
  instance.bindings = null;
  if (bindings == null) {
    return;
  }
  if (instance.nativeSignalBound === true) {
    instance.nativeSignalBound = false;
    if (nativeUnbind !== null && viewDeleted !== true) {
      const container = containerTagOf(instance.container);
      nativeUnbind(container, instance.nativeTag);
    }
  }
  for (let i = 0; i < bindings.length; i++) {
    bindings[i].dispose();
  }
}

/** A surface stopped: nothing queued for it may reach native, and nothing it held stays referenced. */
function clearContainer(containerTag) {
  for (const [key, entry] of pendingNativeSets) {
    if (entry.tag === containerTag) {
      pendingNativeSets.delete(key);
    }
  }
  lastSet = null;
  for (const container of pendingContainers) {
    if (containerTagOf(container) === containerTag) {
      pendingContainers.delete(container);
    }
  }
}

function writeBoundText(instance, binding, value) {
  const text = String(plainValue(value));
  instance.text = text;
  if (instance.placed !== true) {
    return; // not created natively yet: `place` writes the text from `text`
  }
  if (binding.native === true) {
    queueNativeSet(containerTagOf(instance.container), binding.signal.signalId, text, value, binding.group, binding);
    return;
  }
  if (instance.hiddenDepth > 0) {
    instance.pausedText = true; // written by `setSubtreeHidden` when the text shows again
    return;
  }
  writeTextOp(instance, text);
}

function writeTextOp(instance, text) {
  if (inBoundUpdates()) {
    return; // a LoomList catch-up: the cell's binding already shows this item's value (LoomListHost.js)
  }
  switchRoot(containerTagOf(instance.container));
  writeOp(OP_TEXT, instance.nativeTag, sideIndex(text));
  scheduleBoundCommit(instance.container);
}

/**
 * A text child's binding, which is also its observer record in the signal: one object, no closures. It carries
 * what `foldNativeSets` and the devtools read of any binding (`path`, `key`, `signal`, `native`, `pinned`).
 */
class TextBinding {
  constructor(instance, signal, native, pinned) {
    this.signal = signal;
    this.native = native;
    this.pinned = pinned;
    this.instance = instance;
    this.state = 0; // the observer fields (LoomSignals `observeWith`)
    this.disposed = false;
    this.node = null;
    this.deps = null;
    this.depsTail = null;
    this.group = null; // placed on a native signal: a member of its group, no longer an observer of its own
    this.groupIndex = -1;
    this.solo = false; // the only JS-lane binding of its signal: observes it directly
  }

  fire(value) {
    writeBoundText(this.instance, this, value);
  }

  dispose() {
    if (__DEV__) {
      Devtools.bindingDisposed(this.signal, this.instance, 'text');
    }
    if (this.group !== null) {
      leaveGroup(this);
    } else {
      if (this.solo === true) {
        this.solo = false;
        this.node.jsSolo = null;
      }
      unobserve(this);
    }
  }
}

// Constant for every text binding: on the prototype, not in each one.
Object.assign(TextBinding.prototype, {path: 'signal', key: 'text', isStyle: false, isText: true, isEffect: true, isListener: true, listener: undefined});

/** A text child bound to `signal`: a native signal updates the raw text natively, others write an `OP_TEXT`. */
function bindText(instance, signal, text) {
  const native = signal.native === true && typeof signal.signalId === 'number' && nativeCapabilities() === true;
  const binding = new TextBinding(instance, signal, native, native ? text : undefined);
  if (native) {
    // Until it is placed, native cannot address the text: it observes on its own, then joins the native group.
    observeWith(signal, binding); // `isSignal` is true only for Loom's own signals, which are all registered
  } else {
    joinGroup(binding);
  }
  if (__DEV__) {
    Devtools.bindingCreated(signal, instance, 'text', binding.native ? 'native' : 'js', null);
  }
  return binding;
}

/**
 * The signal texts of one folded block that are bound by link alone: the table is one observer of all their signals,
 * and a text costs one link (tagged with its native tag) instead of an instance, a binding and a link of its own. A
 * write queues the table once; it writes the texts whose signal's version moved.
 */
class TextTable {
  constructor(container) {
    this.container = container;
    this.state = 0; // the observer fields (LoomSignals `runEffect`)
    this.disposed = false;
    this.deps = null;
    this.depsTail = null;
  }

  fire() {
    let again = true;
    while (again) {
      again = false;
      for (let l = this.deps; l !== null; l = l.nextDep) {
        const dep = l.dep;
        const value = peekBound(dep);
        if (l.expr !== null) {
          if (dep.version === l.version) {
            continue;
          }
          // A source of an expression the table adopted moved: it becomes a computed value, and the links change.
          const expr = l.expr;
          const at = l.at;
          const next = upgradeExpr(this, l);
          if (next !== BOUND_FAILED && !Object.is(next, expr.v)) {
            expr.v = next;
            writeTextAt(this.container, at, String(plainValue(next)));
          }
          again = true;
          break;
        }
        if (value === BOUND_FAILED || dep.version === l.version) {
          continue;
        }
        l.version = dep.version;
        writeTextAt(this.container, l.at, String(plainValue(value)));
      }
    }
  }
}

Object.assign(TextTable.prototype, {isEffect: true, isMulti: true});

function writeTextAt(container, tag, text) {
  if (inBoundUpdates()) {
    return; // a LoomList catch-up: the cell's binding already shows this item's value (LoomListHost.js)
  }
  switchRoot(containerTagOf(container));
  writeOp(OP_TEXT, tag, sideIndex(text));
  scheduleBoundCommit(container);
}

/** A signal a table can bind: one of Loom's own, on the JS lane, not owned by a LoomList cell. */
function tableEligible(signal) {
  return isSignal(signal) && signal.native !== true && signal.signalId === 0 && !listOwned(signal);
}

/** The text a signal shows: what a text bound to it starts with. */
function textOf(signal) {
  return String(plainValue(signal.peek()));
}

function createTable(container) {
  return new TextTable(container);
}

function tableAdd(table, signal, tag) {
  return linkTable(table, signal, tag);
}

function tableRelease(table, tag) {
  return releaseTableLink(table, tag);
}

function tableDispose(table) {
  unobserve(table);
}

/**
 * The host of a signal child: the raw text node itself, carrying the binding. The value updates with one
 * `OP_TEXT` on its tag, or natively for a native signal. Its tag is final only when it is placed (a text
 * view's only child is folded into the view's CREATE with a reserved tag), so the native binding is made
 * there (`placedSignalText`).
 */
function createSignalText(props, container, hostContext, fiber) {
  if (__DEV__ && !hostContext.isInAParentText) {
    console.error('Text strings must be rendered within a <Text> component.');
  }
  const signal = props.signal;
  const text = String(plainValue(signal != null && isSignal(signal) ? signal.peek() : signal));
  const instance = new TextInstance(allocateTags(1), text, fiber, container);
  adoptSignalText(instance, signal, text);
  return instance;
}

function adoptSignalText(instance, signal, text, known) {
  instance.hostType = 'LoomSignalText';
  instance.signalText = true;
  if ((known === true || isSignal(signal)) && !listOwned(signal)) {
    instance.bindings = [bindText(instance, signal, text)];
  }
}

/** The text node has its final tag and is in the commit: a native signal can now address it. */
function placedSignalText(instance) {
  const bindings = instance.bindings;
  if (bindings != null && bindings[0].native === true && instance.nativeSignalBound !== true) {
    instance.nativeSignalBound = true;
    const binding = bindings[0];
    nativeBind(containerTagOf(instance.container), instance.nativeTag, 'text', binding.signal.signalId);
    // Placed: native addresses the text node now, so its writes go through the signal's group.
    unobserve(binding);
    joinGroup(binding);
  }
}

/** A replayed raw text node adopted by a signal text element (snapshot hydration). */
function hydrateSignalText(node, props, handle) {
  const signal = props.signal;
  const text = String(plainValue(signal != null && isSignal(signal) ? signal.peek() : signal));
  node.internalInstanceHandle = handle;
  node.hydrated = true;
  adoptSignalText(node, signal, text);
  if (node.text !== text) {
    node.text = text;
    writeTextOp(node, text);
  }
  placedSignalText(node);
  return true;
}

/**
 * The raw text node of a folded block that shows a signal (LoomBlock.js): the same instance a `LoomSignalText`
 * element makes, with the tag the block gave it. The block owns the binding and disposes it with the block.
 */
function createBlockText(tag, signal, container) {
  const known = isSignal(signal);
  const text = String(plainValue(known ? signal.peek() : signal));
  const instance = new TextInstance(tag, text, null, container);
  adoptSignalText(instance, signal, text, known);
  return instance;
}

/** A `LoomSignalText` element received a different `signal` prop. */
function updateSignalText(instance, oldProps, newProps) {
  repointSignalText(instance, newProps.signal);
}

/** A signal text now shows `signal`: its binding moves there, and the text is written once. */
function repointSignalText(instance, signal) {
  const binding = instance.bindings != null ? instance.bindings[0] : null;
  if (binding != null && binding.signal === signal) {
    return;
  }
  if (binding != null) {
    disposeBindings(instance);
  }
  if (isSignal(signal) && listOwned(signal)) {
    const text = String(plainValue(signal.peek()));
    if (instance.text !== text) {
      instance.text = text;
      writeTextOp(instance, text);
    }
    return;
  }
  if (isSignal(signal)) {
    const next = bindText(instance, signal, String(plainValue(signal.peek())));
    instance.bindings = [next];
    placedSignalText(instance);
    // The new signal's value goes through the same route a later change takes.
    writeBoundText(instance, next, signal.peek());
  }
}

module.exports = {
  tableEligible,
  textOf,
  createTable,
  tableAdd,
  tableRelease,
  tableDispose,
  nativeValue,
  resolveProps,
  applyBound,
  disposeBindings,
  createSignalText,
  createBlockText,
  repointSignalText,
  placedSignalText,
  hydrateSignalText,
  updateSignalText,
  scheduleBoundCommit,
  clearContainer,
  foldNativeSets,
  setSubtreeHidden,
  takePausedProps,
};
