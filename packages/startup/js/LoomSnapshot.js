/**
 * First-screen snapshots: the JS side. While armed, every host node the renderer places leaves a
 * record here (its tag, JS host type and a digest of the JS-form props); `capture(routeKey)` hands
 * those records to native, which merges them into the tree it exported and saves the snapshot.
 *
 * A signal of the JS renderer's own structures is not enough for hydration: `canHydrateInstance`
 * compares the *JS* props digest, which is what this file computes.
 *
 * Off unless the `snapshot` setting is on, and inert while off: `record`/`refresh` are one boolean
 * test each.
 */
'use strict';

const {renderer} = require('react-native-loom/internals');

const {STYLE_ID_KEY, getRegisteredStyle} = renderer.LoomStyleIds;
const {isSignal} = renderer.LoomSignals;

let capturing = false;
let hydrating = false;
let activeRootTag = 0;
const records = new Map(); // tag -> {tag, type, nativeType, hash, text, shell, sb, se, drop, splash}
// An app that never calls `capture` must not keep recording (memory, and a digest per update): capture
// stops itself after this many records or this long after being armed.
const MAX_RECORDS = 20000;
const MAX_ARMED_MS = 20000;
let armedAt = 0;

// `snapshot` and `snapshotTrace` are startup settings: read once, then a plain boolean. Not cached
// until the settings object exists (the binding may install after this module loads).
let traceOn = null;

/** True when trace lines are wanted. Callers that build a message guard on this so an off trace costs nothing. */
function tracing() {
  if (traceOn === null) {
    const ui = host();
    const settings = ui != null ? ui.loomSettings : null;
    if (settings == null) {
      return false;
    }
    traceOn = settings.snapshot === true && settings.snapshotTrace === true;
  }
  return traceOn;
}

/** A trace line to the platform log. A no-op, with no JSI call, unless `snapshot` and `snapshotTrace` are on. */
function trace(message) {
  if (tracing()) {
    const ui = host();
    if (typeof ui.loomSnapshotTrace === 'function') {
      ui.loomSnapshotTrace(message);
    }
  }
}

function host() {
  return global.nativeFabricUIManager;
}

function isSnapshotEnabled() {
  const ui = host();
  const settings = ui != null ? ui.loomSettings : null;
  return settings != null && settings.snapshot === true;
}

/** `style` the way the writer sees it: layers flattened in order, registered styles resolved. */
function flattenStyle(style, out) {
  if (style == null) {
    return out;
  }
  if (Array.isArray(style)) {
    for (let i = 0; i < style.length; i++) {
      flattenStyle(style[i], out);
    }
    return out;
  }
  if (typeof style !== 'object') {
    return out;
  }
  const id = style[STYLE_ID_KEY];
  const source = id !== undefined ? getRegisteredStyle(id) : style;
  for (const key in source) {
    out[key] = source[key];
  }
  return out;
}

// FNV-1a over 32-bit units. Values are fed as a type tag and their contents, with no string built on the way:
// the digest runs for every replayed node at hydration, where it must cost less than writing the props.
const TAG_NULL = 1;
const TAG_FUNCTION = 2;
const TAG_INT = 3;
const TAG_NUMBER = 4;
const TAG_STRING = 5;
const TAG_TRUE = 6;
const TAG_FALSE = 7;
const TAG_ARRAY = 8;
const TAG_OBJECT = 9;
const TAG_END = 10;
const TAG_DEEP = 11;
const TAG_KEY = 12;

const numberBits = new Float64Array(1);
const numberWords = new Int32Array(numberBits.buffer);

function mix(hash, unit) {
  return Math.imul(hash ^ unit, 16777619);
}

/** Two UTF-16 units per step, the step written out: Hermes interprets this loop, and a call per unit doubled it. */
function feedString(hash, text) {
  const length = text.length;
  hash = Math.imul(hash ^ length, 16777619);
  let i = 0;
  for (; i + 1 < length; i += 2) {
    hash = Math.imul(hash ^ (text.charCodeAt(i) | (text.charCodeAt(i + 1) << 16)), 16777619);
  }
  if (i < length) {
    hash = Math.imul(hash ^ text.charCodeAt(i), 16777619);
  }
  return hash;
}

// Prop and style key names come from a small fixed set: each is hashed once. Bounded, for objects keyed by data.
const keyCodes = new Map();
const KEY_CODES_MAX = 4096;

function feedKey(hash, key) {
  let code = keyCodes.get(key);
  if (code === undefined) {
    code = feedString(TAG_KEY, key);
    if (keyCodes.size < KEY_CODES_MAX) {
      keyCodes.set(key, code);
    }
  }
  return Math.imul(hash ^ code, 16777619);
}

/**
 * A 32-bit FNV-1a of `props` as the JS host holds them: keys in object order, `style` flattened, functions as
 * a tag, `children`/`ref`/`nativeID` ignored, nested values recursed.
 * With the view config's `validAttributes`, only the props that reach native are digested, as the
 * snapshot only replays those: a JS-only prop can be any size (a list host's `data`, its controller), and
 * digesting one walked the whole data set on every capture and every hydration.
 */
const DIGEST_BUDGET = 20000;

// A bound on the values visited: the depth limit alone still walks a wide object graph (a controller reachable
// from a prop no view config names) for minutes. The same props always stop at the same value, so capture and
// hydration still agree.
let digestBudget = 0;

function digestProps(props, validAttributes) {
  digestBudget = DIGEST_BUDGET;
  let hash = mix(2166136261, TAG_OBJECT);
  if (props != null) {
    for (const key in props) {
      if (key === 'children' || key === 'ref') {
        continue;
      }
      // Not part of the digest: Reanimated numbers every animated view with a module counter, so the id
      // depends on how many components rendered before it. Hydration writes the current id onto the view.
      if (key === 'nativeID') {
        continue;
      }
      if (validAttributes != null && !validAttributes[key]) {
        continue;
      }
      hash = feedKey(hash, key);
      hash = key === 'style' ? feedStyle(hash, props[key], 1) : feedValue(hash, props[key], 1);
    }
  }
  return mix(hash, TAG_END) >>> 0;
}

/**
 * A style as the writer sees it, flattened: the same digest whatever its shape. One object (or a registered
 * style) is already flat and is fed in place; only an array is flattened into a new object.
 */
function feedStyle(hash, style, depth) {
  if (Array.isArray(style)) {
    return feedValue(hash, flattenStyle(style, {}), depth);
  }
  if (style == null || typeof style !== 'object') {
    return mix(mix(hash, TAG_OBJECT), TAG_END); // flattens to an empty style
  }
  const id = style[STYLE_ID_KEY];
  return feedValue(hash, id !== undefined ? getRegisteredStyle(id) : style, depth);
}

function feedValue(hash, value, depth) {
  if (--digestBudget < 0) {
    return hash;
  }
  // A signal prop is what the record saw once resolved: its current value.
  if (isSignal(value)) {
    value = value.peek();
  }
  if (value === null || value === undefined) {
    return mix(hash, TAG_NULL);
  }
  switch (typeof value) {
    case 'function':
      return mix(hash, TAG_FUNCTION);
    case 'number':
      if ((value | 0) === value) {
        return mix(mix(hash, TAG_INT), value);
      }
      numberBits[0] = value;
      return mix(mix(mix(hash, TAG_NUMBER), numberWords[0]), numberWords[1]);
    case 'string':
      return feedString(mix(hash, TAG_STRING), value);
    case 'boolean':
      return mix(hash, value ? TAG_TRUE : TAG_FALSE);
    default:
      break;
  }
  if (depth > 8) {
    return mix(hash, TAG_DEEP); // a cycle or an object graph no host prop should carry
  }
  if (Array.isArray(value)) {
    hash = mix(hash, TAG_ARRAY);
    for (let i = 0; i < value.length; i++) {
      hash = feedValue(hash, value[i], depth + 1);
    }
    return mix(hash, TAG_END);
  }
  hash = mix(hash, TAG_OBJECT);
  for (const key in value) {
    if (key === 'children' || key === 'ref') {
      continue;
    }
    hash = feedKey(hash, key);
    hash = feedValue(hash, value[key], depth + 1);
  }
  return mix(hash, TAG_END);
}

/**
 * The name of a prop whose value a JSON snapshot cannot carry, or null. A host object (Nitro hybrid
 * objects, shared values, class instances) or any object holding functions would be stored as a
 * plain object with nulls, and replaying it makes the native view's props parse throw (which kills
 * the surface). Top-level functions are event handlers and never reach native, so they are fine.
 */
function unsafeKeys(props, validAttributes) {
  if (props == null) {
    return null;
  }
  let keys = null;
  const unsafeValue = (value, depth) => {
    if (value === null || value === undefined) {
      return false;
    }
    if (isSignal(value)) {
      value = value.peek();
      if (value === null || value === undefined) {
        return false;
      }
    }
    const kind = typeof value;
    if (kind === 'function') {
      return depth > 0;
    }
    if (kind !== 'object') {
      return false;
    }
    if (depth > 6) {
      return true;
    }
    if (Array.isArray(value)) {
      for (let i = 0; i < value.length; i++) {
        if (unsafeValue(value[i], depth + 1)) {
          return true;
        }
      }
      return false;
    }
    const proto = Object.getPrototypeOf(value);
    if (proto !== Object.prototype && proto !== null) {
      return true;
    }
    for (const key in value) {
      if (unsafeValue(value[key], depth + 1)) {
        return true;
      }
    }
    return false;
  };
  for (const key in props) {
    if (key === 'children' || key === 'ref') {
      continue;
    }
    // Only what reaches native matters: a prop the view config does not declare (a ScrollView's
    // `refreshControl` element, a JS-only option) is never sent, so it is not in the snapshot.
    if (validAttributes != null && !validAttributes[key]) {
      continue;
    }
    if (unsafeValue(props[key], 0)) {
      (keys ??= []).push(key);
    }
  }
  return keys;
}

/**
 * The shell marker a host node carries (`<LoomShell>`): `{id, color}` (`color` the processed placeholder color, null when none) or null. A JS-only prop, so it never reaches native; native reads it from the capture row.
 */
function shellOf(props) {
  const id = props != null ? props.loomShell : undefined;
  if (typeof id !== 'string') {
    return null;
  }
  const color = props.loomShellColor;
  return {id, color: typeof color === 'number' ? color : null};
}

// The reconciler's root fiber for a surface (set by LoomRenderer): capture reads the Suspense boundaries
// from it, because a boundary is not a host node and so never reaches the host config.
let rootFiberGetter = null;

function setRootFiberGetter(getter) {
  rootFiberGetter = getter;
}

// Fiber tags (stable across the reconciler versions this renderer supports).
const FIBER_HOST_COMPONENT = 5;
const FIBER_HOST_TEXT = 6;
const FIBER_SUSPENSE = 13;

/** The native tags of the host nodes directly under `fiber` and its siblings (not inside another host node). */
function topHostTags(fiber, out) {
  for (let current = fiber; current !== null; current = current.sibling) {
    if (current.tag === FIBER_HOST_COMPONENT || current.tag === FIBER_HOST_TEXT) {
      const instance = current.stateNode;
      if (instance != null && typeof instance.nativeTag === 'number') {
        out.push(instance.nativeTag);
      }
    } else if (current.child !== null) {
      topHostTags(current.child, out);
    }
  }
}

/**
 * Every settled Suspense boundary of the tree as the list of host tags directly inside it, outer
 * boundaries before inner ones. (react-native-screens wraps each screen in one, through react-freeze.)
 */
function collectBoundaries(rootFiber) {
  const boundaries = [];
  const walk = fiber => {
    for (let current = fiber; current !== null; current = current.sibling) {
      if (current.tag === FIBER_SUSPENSE && current.memoizedState === null && current.child !== null) {
        const hosts = [];
        topHostTags(current.child, hosts);
        boundaries.push(hosts);
      }
      if (current.child !== null) {
        walk(current.child);
      }
    }
  };
  if (rootFiber != null && rootFiber.child != null) {
    walk(rootFiber.child);
  }
  return boundaries;
}

/** The number of native nodes `fiber` puts directly into its host parent (a `LoomTextSlot` counts what it holds, a splash none). */
function hostCount(fiber) {
  // A `<LoomSnapshotSplash>` root is left out of the snapshot (a replayed launch renders nothing there).
  if (fiber.tag === FIBER_HOST_COMPONENT && fiber.memoizedProps != null && fiber.memoizedProps.loomSplash === true) {
    return 0;
  }
  if (fiber.tag === FIBER_HOST_COMPONENT || fiber.tag === FIBER_HOST_TEXT) {
    const instance = fiber.stateNode;
    if (instance == null || instance.isSlot !== true) {
      return 1;
    }
  }
  let count = 0;
  for (let child = fiber.child; child !== null; child = child.sibling) {
    count += hostCount(child);
  }
  return count;
}

const HOLE_COUNTS = '\u001f';
const HOLE_KIND = 2; // LoomBlock.js HOLE

/**
 * A block's holes put a varying number of native nodes into its inner nodes. Hydration must know where each hole's
 * nodes end, so the record of every inner node with holes carries their counts, in child order, after its type:
 * `RCTView\u001f2,0`. An unfolded replay reads only the type before the separator.
 */
function annotateBlocks(rootFiber) {
  const walk = fiber => {
    for (let current = fiber; current !== null; current = current.sibling) {
      const block = current.tag === FIBER_HOST_COMPONENT && current.stateNode != null ? current.stateNode : null;
      if (block !== null && block.block !== undefined && block.block.nodes != null) {
        const counts = [];
        for (let child = current.child; child !== null; child = child.sibling) {
          counts[child.index] = hostCount(child);
        }
        const nodes = block.block.nodes;
        for (let i = 0; i < nodes.length; i++) {
          const kids = nodes[i].children;
          if (kids == null || nodes[i].kind === HOLE_KIND) {
            continue;
          }
          let held = null;
          for (let k = 0; k < kids.length; k++) {
            if (kids[k].kind === HOLE_KIND) {
              (held || (held = [])).push(counts[kids[k].hole] || 0);
            }
          }
          if (held !== null) {
            const tag = block.tags === null ? block.nativeTag + 2 * i : block.tags[i];
            const entry = records.get(tag);
            if (entry !== undefined && typeof entry.type === 'string' && entry.type.indexOf(HOLE_COUNTS) < 0) {
              entry.type = entry.type + HOLE_COUNTS + held.join(',');
            }
          }
        }
      }
      if (current.child !== null) {
        walk(current.child);
      }
    }
  };
  if (rootFiber != null && rootFiber.child != null) {
    walk(rootFiber.child);
  }
}

/** Arms capture for a root: the first render of a root with no hydration tree (see LoomRenderer). */
function arm(rootTag) {
  activeRootTag = rootTag;
  if (capturing || !isSnapshotEnabled()) {
    return;
  }
  capturing = true;
  armedAt = Date.now();
  records.clear();
}

/** True while recording is allowed; stops (and frees) an armed capture that was never collected. */
function stillCapturing() {
  if (records.size > MAX_RECORDS || Date.now() - armedAt > MAX_ARMED_MS) {
    capturing = false;
    records.clear();
    return false;
  }
  return true;
}

/** The props a host type sends to native (its view config's `validAttributes`), or null when unknown. */
function validAttributesOf(type) {
  return type != null && type.viewConfig != null ? type.viewConfig.validAttributes : null;
}

/**
 * The digest hydration compares, and the props a snapshot cannot carry (a native object such as an image handle):
 * those are left out of the capture, so the replay shows the view without them, and the digest is moved off the
 * render's own so hydration writes the node's props, the left-out ones included.
 */
function digestOf(node) {
  const attributes = validAttributesOf(node.type);
  const hash = digestProps(node.currentProps, attributes);
  const drop = unsafeKeys(node.currentProps, attributes);
  return {hash: drop === null ? hash : (hash + 1) >>> 0, drop};
}

/** One host node was placed (or a raw text node). */
function record(node) {
  if (capturing === false || stillCapturing() === false) {
    return;
  }
  if (node.type === undefined) {
    records.set(node.nativeTag, {tag: node.nativeTag, type: null, nativeType: null, hash: 0, text: node.text, shell: null, sb: 0, se: 0, drop: null, splash: false});
    return;
  }
  const {hash, drop} = digestOf(node);
  records.set(node.nativeTag, {
    tag: node.nativeTag,
    // What React passes as the host type (`LoomText` for an elided Text) and what the node really is.
    type: node.hostType !== undefined ? node.hostType : node.type.name,
    nativeType: node.type.name,
    hash,
    text: null,
    shell: shellOf(node.currentProps),
    sb: 0,
    se: 0,
    drop,
    splash: node.currentProps != null && node.currentProps.loomSplash === true,
  });
}

/** A placed node changed: its record must match what hydration will compare. */
function refresh(node) {
  if (capturing === false || stillCapturing() === false) {
    return;
  }
  if (node.type === undefined) {
    const existing = records.get(node.nativeTag);
    if (existing !== undefined) {
      existing.text = node.text;
      return;
    }
    records.set(node.nativeTag, {tag: node.nativeTag, type: null, nativeType: null, hash: 0, text: node.text, shell: null, sb: 0, se: 0, drop: null, splash: false});
    return;
  }
  const existing = records.get(node.nativeTag);
  if (existing !== undefined) {
    const {hash, drop} = digestOf(node);
    existing.hash = hash;
    existing.drop = drop;
    existing.shell = shellOf(node.currentProps);
    existing.splash = node.currentProps != null && node.currentProps.loomSplash === true;
  }
}

/**
 * Captures the current screen under `routeKey`. A no-op (and it clears the records) when the
 * setting is off, nothing was armed, or the caller marks the screen `sensitive`.
 */
function capture(routeKey, options) {
  const ui = host();
  const sensitive = options != null && options.sensitive === true;
  if (
    capturing === false ||
    sensitive === true ||
    !isSnapshotEnabled() ||
    ui == null ||
    typeof ui.loomSnapshotCapture !== 'function'
  ) {
    capturing = false;
    records.clear();
    return;
  }
  // A Suspense boundary is marked on its first host node (`sb`, opens before it) and on its last (`se`,
  // closes after it): hydration rebuilds the boundary from those two marks.
  if (rootFiberGetter !== null) {
    annotateBlocks(rootFiberGetter(activeRootTag));
    const boundaries = collectBoundaries(rootFiberGetter(activeRootTag));
    for (let i = 0; i < boundaries.length; i++) {
      const hosts = boundaries[i];
      const first = hosts.length > 0 ? records.get(hosts[0]) : undefined;
      const last = hosts.length > 0 ? records.get(hosts[hosts.length - 1]) : undefined;
      if (first !== undefined && last !== undefined) {
        first.sb++;
        last.se++;
      }
    }
  }
  const list = [];
  for (const entry of records.values()) {
    list.push([entry.tag, entry.type, entry.nativeType, entry.hash, entry.text, entry.shell, entry.sb, entry.se, entry.drop, entry.splash]);
  }
  records.clear();
  capturing = false;
  const maxAgeMs = options != null && typeof options.maxAgeMs === 'number' ? options.maxAgeMs : 0;
  if (__DEV__) {
    renderer.LoomDevtools.emit('snapshot:capture', {route: routeKey, nodes: list.length});
  }
  ui.loomSnapshotCapture(activeRootTag, routeKey, list, maxAgeMs);
}

/**
 * Stores the splash `tag` shows (`<LoomSnapshotSplash>`) with its sampled animation: native draws each animated
 * part once, and a replayed launch plays them over the replayed screen before any JavaScript runs.
 */
function captureSplash(tag, animation) {
  const ui = host();
  if (isSnapshotEnabled() && ui != null && typeof ui.loomSnapshotSplash === 'function') {
    ui.loomSnapshotSplash(tag, animation);
  }
}

/** Forgets the route's snapshot now (a screen the app knows is not worth replaying). */
function disable(routeKey) {
  const ui = host();
  if (ui != null && typeof ui.loomSnapshotDisable === 'function') {
    ui.loomSnapshotDisable(routeKey);
  }
}

/** Deletes every stored snapshot and the saved launch text (a logout, or a content reset the app knows about). */
function clearAll() {
  const ui = host();
  if (ui != null && typeof ui.loomSnapshotClearAll === 'function') {
    ui.loomSnapshotClearAll();
  }
}

/**
 * Names the app's variant (a theme, a plan): snapshots are kept per variant. The key is saved and
 * applies from the next launch's replay; a capture records the variant set when it runs. Keep the
 * set of keys small (each is a file, at most four per screen).
 */
function setVariant(key) {
  const ui = host();
  if (ui != null && typeof ui.loomSnapshotSetVariant === 'function') {
    ui.loomSnapshotSetVariant(key == null ? '' : String(key));
  }
}

/** `clearAll` for a content change: the reason shows in the trace. */
function invalidate(reason) {
  const ui = host();
  if (ui != null && typeof ui.loomSnapshotInvalidate === 'function') {
    ui.loomSnapshotInvalidate(String(reason));
  }
}

/** What the store holds: `{launchRoute, variant, bundled, lastLaunch, routes: [{route, disabled, variants: [...]}]}`, or null when snapshots are unavailable. */
function status() {
  const ui = host();
  return ui != null && typeof ui.loomSnapshotList === 'function' ? ui.loomSnapshotList() : null;
}

/**
 * True when this launch's first surface was replayed from a snapshot (the native tree is already on
 * screen before React runs). Apps with their own JS splash read this to skip showing it over the
 * replayed screen. Constant after the first render; false when snapshots are off or nothing replayed.
 */
let replayedLaunch = false;

function setReplayed(value) {
  replayedLaunch = value === true;
}

function isReplayed() {
  return replayedLaunch;
}

// Dehydrated Suspense boundaries claimed but not yet hydrated (or cleared): React hydrates their
// content in later passes, so the tree is still being hydrated while any is open.
let pendingBoundaries = 0;

function boundaryClaimed() {
  pendingBoundaries++;
}

function boundaryResolved() {
  if (pendingBoundaries > 0) {
    pendingBoundaries--;
  }
}

/** True from the moment a hydration tree is consumed until React has hydrated the container and every boundary. */
function isHydrating() {
  return hydrating || pendingBoundaries > 0;
}

function setHydrating(value) {
  hydrating = value === true;
  if (!hydrating && value !== true) {
    // A new hydration (or a client-render fallback) starts from no open boundaries.
  }
}

function isCapturing() {
  return capturing;
}

module.exports = {
  trace,
  tracing,
  arm,
  record,
  refresh,
  capture,
  captureSplash,
  disable,
  clearAll,
  setVariant,
  invalidate,
  status,
  isHydrating,
  boundaryClaimed,
  boundaryResolved,
  setRootFiberGetter,
  collectBoundaries,
  isReplayed,
  setReplayed,
  setHydrating,
  isCapturing,
  isSnapshotEnabled,
  digestProps,
  digestOf,
  validAttributesOf,
  flattenStyle,
  unsafeKeys,
};
