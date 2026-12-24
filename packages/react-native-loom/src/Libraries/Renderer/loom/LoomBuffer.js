/**
 * The commit buffer and its writer: opcodes, definitions, string interning,
 * props blocks and style sections. Plain functions over module state, so a
 * template component can write the same entries.
 *
 * Two arrays go to native per commit: `defs` (every definition first needed
 * since the last commit) and `buf` (the ops). Native reads all of `defs` before
 * the first op, so a definition is always known by the time an op uses it.
 */
'use strict';

const {inBoundUpdates} = require('./LoomListHost');
const LoomRNContract = require('./LoomRNContract');
const {deepDiffer, processColor} = LoomRNContract;
const {STYLE_ID_KEY, getRegisteredStyle} = require('./LoomStyleIds');
const LoomApi = require('./LoomApi');

// Opcodes. 14 and above are reserved (templates).
const OP_DEFINE_KEY = 1;
const OP_DEFINE_TYPE = 2;
const OP_DEFINE_STRING = 3;
const OP_DEFINE_STYLE = 4;
const OP_CREATE = 5;
const OP_CREATE_TEXT = 6;
const OP_UPDATE = 7;
const OP_TEXT = 8;
const OP_APPEND = 9;
const OP_INSERT = 10;
const OP_REMOVE = 11;
const OP_HIDE = 12;
const OP_UNHIDE = 13;
/** Hydration: the replayed node `tag` takes the instance `handle` (see LoomSnapshot / LoomHostConfig). */
const OP_ADOPT = 14;
// Templates (LoomCommitFormat.h): the static part of a folded tree, defined once and expanded natively per instance.
const OP_DEFINE_TEMPLATE = 15;
const OP_INSTANTIATE = 16;
// LoomList (LoomCommitFormat.h): the list's settings, its data splices, its native-row records and its commands.
// Loom's signals (LoomSignals.js), read here without importing it: a signal the tree left in a value is written as
// its current value (an item-scoped signal of a LoomList cell, which native binds itself).
const IS_SIGNAL = Symbol.for('react-native-loom.signal');
const unwrapSignal = value => (value !== null && typeof value === 'object' && value[IS_SIGNAL] === true ? value.peek() : value);

// Channels: ordered messages to a library (`loom::Api::defineChannel`, LoomCommitFormat.h `Channel`).
const OP_DEFINE_CHANNEL = 17;
const OP_CHANNEL = 18;

// Entry kinds, in the low 3 bits of an entry's first slot.
const K_NUMBER = 0;
const K_TRUE = 1;
const K_FALSE = 2;
const K_RESET = 3;
const K_STRING = 4;
const K_SIDE = 5;
const K_STYLE_REF = 6;

/** The buffer format's version; native's is `loomProtocolVersion` (LoomCommitFormat.h `kProtocolVersion`). */
const PROTOCOL_VERSION = 1;

const MAX_STRINGS = 4096;
const MAX_STRING_LENGTH = 32;
const MAX_COLORS = 512;

let buf = new Float64Array(4096);
let len = 0;
// `buf.length`, kept here: a typed array's length is a native getter call in Hermes, and `put` runs per word.
let cap = 4096;
let defs = new Float64Array(256);
let defsLen = 0;

/** Values that aren't numbers: text, fibers, objects, arrays, long strings. */
const side = [];

const keyIds = new Map();
const channelIds = new Map();
let lastRoot = 0;
// The surface the buffer's ops belong to (0: not known). Ops of two surfaces never share the buffer: a write for another
// surface sends what is there first, so each `loomCommit` carries one surface's ops.
let writeRoot = 0;
let flushQueued = false;
const stringIds = new Map();
let typeCount = 0;
let templateCount = 0;
const styleDefined = new Uint8Array(4097);
let inStyleDefinition = false;

// Attributes of the style object, shared by every type: name -> key ID (0: not a style attribute). Filled on
// first use from the style attribute sets of the registered types (`sources`).
// Loom's own style keys, taken by every view: `transition` (LoomTransitions.cpp) animates its changes natively;
// `when` (LoomRendererQueries.cpp) applies styles by the parent's laid-out size.
// `':pressed'` and the other state keys (LoomRendererQueries.cpp) apply a style while the view is in that state.
const LOOM_STYLE = {
  transition: true,
  when: {process: processWhen},
  ':pressed': {process: processStateStyle},
  ':focused': {process: processStateStyle},
  ':hovered': {process: processStateStyle},
  ':focusWithin': {process: processStateStyle},
  ':disabled': {process: processStateStyle},
  ':selected': {process: processStateStyle},
  ':checked': {process: processStateStyle},
  ':placeholderShown': {process: processStateStyle},
  ':stuck': {process: processStateStyle},
};
const processedWhen = new WeakMap();
const processedState = new WeakMap();
const styleTable = {
  attrs: Object.create(null),
  process: Object.create(null),
  // Style keys with an `expand` (`defineStyle`): name -> its config. Their `attrs` entry is STYLE_EXPAND.
  expand: Object.create(null),
  sources: [
    {valid: LOOM_STYLE, owner: 'Loom'},
    {valid: LoomApi.styleKeys, owner: 'library'},
  ],
};

const colorCache = new Map();
const diffOptions = {unsafelyIgnoreFunctions: true};
let loomCommit = null;

function grow(array, size) {
  const grown = new Float64Array(Math.max(array.length * 2, size));
  grown.set(array);
  return grown;
}

/** Makes room for `words` more words in `buf`. */
/**
 * Where a CREATE or UPDATE being written starts, while one is: library code (`expand`, `process`, `diff`) runs inside the
 * write, and a throw leaves the op half written. The next write or the commit drops it, so no try/catch sits on the op path.
 */
let openAt = -1;

function dropOpen() {
  len = openAt;
  openAt = -1;
}

/** An op starts at `len`; whatever an earlier throw left open is dropped first. */
function beginOp() {
  if (openAt !== -1) {
    dropOpen();
  }
  openAt = len;
}

/** The op is complete. `writeProps` and the other inner writers never end it: only the op's owner does. */
function endOp() {
  openAt = -1;
}

function reserve(words) {
  if (len + words > cap) {
    buf = grow(buf, len + words);
    cap = buf.length;
  }
}

function put(value) {
  if (len === cap) {
    buf = grow(buf, 0);
    cap = buf.length;
  }
  buf[len++] = value;
}

function putDefs(a, b, c) {
  if (defsLen + 3 > defs.length) {
    defs = grow(defs, 0);
  }
  defs[defsLen++] = a;
  defs[defsLen++] = b;
  defs[defsLen++] = c;
}

function sideIndex(value) {
  return side.push(value) - 1;
}

function defineKey(name) {
  let id = keyIds.get(name);
  if (id === undefined) {
    id = keyIds.size + 1;
    keyIds.set(name, id);
    putDefs(OP_DEFINE_KEY, id, sideIndex(name));
  }
  return id;
}

// A type's attribute tables (LoomTypes.js `getType`) start empty: each prop name is looked up in the view config
// the first time it is written, so only the keys a screen sets are defined. 0 marks a name that is not an attribute.

/** True for a nested attribute set: an object of attributes rather than one attribute's options. */
function isNestedSet(config) {
  return (
    typeof config === 'object' &&
    config !== null &&
    typeof config.process !== 'function' &&
    typeof config.diff !== 'function' &&
    typeof config.expand !== 'function'
  );
}

/** The attribute's `config`, or null for one this renderer does not take. */
function usableConfig(config, owner, name) {
  if (!config || isNestedSet(config)) {
    return null;
  }
  return config;
}

/** The key ID marking a nested attribute set: its value's keys are props of their own (`writeNested`). */
const NESTED = -1;
/** The key ID marking a style key with an `expand`: the keys it expands to are written in its place. */
const STYLE_EXPAND = -2;

/** Resolves a prop name of `type`; returns its key ID, 0, or NESTED. */
function resolveKey(type, name) {
  const own = name !== 'style' ? type.valid[name] : null;
  if (typeof own === 'object' && own !== null && typeof own.expand === 'function') {
    // An expansion: its value stands for other props and style keys of this type, written in its place.
    type.nested[name] = {
      type,
      expand: own.expand,
      ownProcess: typeof own.process === 'function' ? own.process : undefined,
      cached: own.cache === true ? {objects: new WeakMap(), values: new Map()} : null,
      above: own.above === true,
      parts: new WeakMap(),
      attrs: Object.create(null),
      process: Object.create(null),
    };
    type.attrs[name] = NESTED;
    return NESTED;
  }
  if (name !== 'style' && isNestedSet(type.valid[name])) {
    // As in Fabric: the set's keys go to the native view as top-level props, each with the set's own options.
    type.nested[name] = {valid: type.valid[name], attrs: Object.create(null), process: Object.create(null)};
    type.attrs[name] = NESTED;
    return NESTED;
  }
  const config = name === 'style' ? null : usableConfig(type.valid[name], type.name, name);
  let id = 0;
  if (config !== null) {
    id = defineKey(name);
    if (typeof config === 'object') {
      if (typeof config.process === 'function') {
        type.process[name] = config.process;
      }
      const diff = config.diff;
      if (
        typeof diff === 'function' &&
        diff !== LoomRNContract.insetsDiffer &&
        diff !== LoomRNContract.pointsDiffer &&
        diff !== LoomRNContract.sizesDiffer &&
        diff !== LoomRNContract.matricesDiffer
      ) {
        type.diffs[name] = diff;
      }
    }
  }
  type.attrs[name] = id;
  return id;
}

/** Takes in one style attribute set for `name`: the key if it is an attribute there, and its `process` if any. */
function mergeStyleSource(source, name, id) {
  const config = usableConfig(source.valid[name], source.owner, name);
  if (config === null) {
    return id;
  }
  if (typeof config === 'object' && typeof config.expand === 'function') {
    styleTable.expand[name] = {
      expand: config.expand,
      ownProcess: typeof config.process === 'function' ? config.process : undefined,
      cached: config.cache === true ? {objects: new WeakMap(), values: new Map()} : null,
    };
    return STYLE_EXPAND;
  }
  delete styleTable.expand[name];
  // A component's own `process` is its own (`ownStyleKeysOf`): the shared one comes from the base attributes.
  if (typeof config === 'object' && typeof config.process === 'function' && (source.own !== true || source.valid === baseStyle())) {
    styleTable.process[name] = config.process;
  }
  return id > 0 ? id : defineKey(name);
}

/** Resolves a style attribute name; returns its key ID, or 0. A later set's `process` wins, as in Fabric's merge. */
function resolveStyleKey(name) {
  const sources = styleTable.sources;
  let id = 0;
  for (let i = 0; i < sources.length; i++) {
    id = mergeStyleSource(sources[i], name, id);
  }
  styleTable.attrs[name] = id;
  return id;
}

/** A prop defined after `type` resolved or skipped it: it is resolved again the next time it is written. */
function forgetKey(type, name) {
  delete type.attrs[name];
  delete type.process[name];
  delete type.diffs[name];
  delete type.nested[name];
}

/** A style key defined after the style table resolved or skipped it. */
function forgetStyleKey(name) {
  delete styleTable.attrs[name];
  delete styleTable.process[name];
  delete styleTable.expand[name];
}

/** Adds a type's style attribute set; the names already resolved take it in too. */
function addStyleSource(valid, owner) {
  const sources = styleTable.sources;
  for (let i = 0; i < sources.length; i++) {
    if (sources[i].valid === valid) {
      return;
    }
  }
  const source = {valid, owner, own: true};
  sources.push(source);
  const attrs = styleTable.attrs;
  for (const name in attrs) {
    attrs[name] = mergeStyleSource(source, name, attrs[name]);
  }
}

function defineType(name) {
  putDefs(OP_DEFINE_TYPE, ++typeCount, sideIndex(name));
  return typeCount;
}

/** The string's ID, or -1 when it can't be interned. */
function internString(string) {
  let id = stringIds.get(string);
  if (id === undefined) {
    // A style definition is written into `defs` in one piece, so it can't have
    // a string definition inside it; its strings are interned beforehand.
    if (inStyleDefinition || stringIds.size >= MAX_STRINGS) {
      return -1;
    }
    id = stringIds.size + 1;
    stringIds.set(string, id);
    putDefs(OP_DEFINE_STRING, id, sideIndex(string));
  }
  return id;
}

/** `when` entries with each nested style flattened and its values processed as the same keys at the top level. */
function processWhen(when) {
  if (!Array.isArray(when)) {
    return when; // development reports it (LoomPropCheck)
  }
  let processed = processedWhen.get(when);
  if (processed !== undefined) {
    return processed;
  }
  const flattenStyle = require('../../StyleSheet/flattenStyle').default;
  processed = [];
  for (let i = 0; i < when.length; i++) {
    const entry = when[i];
    if (entry == null || typeof entry !== 'object') {
      processed.push(null);
      continue;
    }
    processed.push({
      minWidth: entry.minWidth,
      maxWidth: entry.maxWidth,
      minHeight: entry.minHeight,
      maxHeight: entry.maxHeight,
      colorScheme: entry.colorScheme,
      reduceMotion: entry.reduceMotion,
      style: processNestedStyle(flattenStyle(entry.style) ?? {}, false),
    });
  }
  processedWhen.set(when, processed);
  return processed;
}

/** A state style (`':pressed': {...}`) flattened, its values processed as the same keys at the top level. */
function processStateStyle(style) {
  if (style == null || typeof style !== 'object') {
    return style; // development reports it (LoomPropCheck)
  }
  let processed = processedState.get(style);
  if (processed === undefined) {
    const flattenStyle = require('../../StyleSheet/flattenStyle').default;
    processed = processNestedStyle(flattenStyle(style) ?? {}, true);
    processedState.set(style, processed);
  }
  return processed;
}

/** Processes the values of a nested style. `transition` is kept for a state (the timing of entering it). */
function processNestedStyle(style, keepTransition) {
  const attrs = styleTable.attrs;
  const processes = styleTable.process;
  const out = {};
  for (const key in style) {
    if (key === 'when' || key.charCodeAt(0) === 58 /* ':' */ || (key === 'transition' && !keepTransition)) {
      continue;
    }
    let keyId = attrs[key];
    if (keyId === undefined) {
      keyId = resolveStyleKey(key);
    }
    if (keyId === 0) {
      continue;
    }
    if (keyId === STYLE_EXPAND) {
      const expanded = expandValue(styleTable.expand[key], style[key]);
      for (const name in expanded) {
        let id = attrs[name];
        if (id === undefined) {
          id = resolveStyleKey(name);
        }
        const inner = unwrapSignal(expanded[name]);
        const innerProcess = processes[name];
        out[name] = id > 0 && innerProcess !== undefined && inner != null ? processValue(innerProcess, inner) : inner === undefined ? null : inner;
      }
      continue;
    }
    let value = unwrapSignal(style[key]);
    const process = processes[key];
    if (process !== undefined && value != null) {
      value = processValue(process, value);
    }
    out[key] = value === undefined ? null : value;
  }
  return out;
}

function processValue(process, value) {
  if (process !== processColor || typeof value !== 'string') {
    return process(value);
  }
  let processed = colorCache.get(value);
  if (processed === undefined) {
    if (colorCache.size >= MAX_COLORS) {
      colorCache.clear();
    }
    processed = process(value);
    colorCache.set(value, processed);
  }
  return processed;
}

function putEntry(keyId, kind, value) {
  if (len + 2 > cap) {
    reserve(2);
  }
  buf[len++] = keyId * 8 + kind;
  buf[len++] = value;
}

/** One entry: two slots, `keyId * 8 + kind` and the value. */
function writeEntry(keyId, value) {
  switch (typeof value) {
    case 'number':
      return putEntry(keyId, K_NUMBER, value);
    case 'boolean':
      return putEntry(keyId, value ? K_TRUE : K_FALSE, 0);
    case 'function':
      return putEntry(keyId, K_TRUE, 0);
    case 'undefined':
      return putEntry(keyId, K_RESET, 0);
    case 'string': {
      const id = value.length <= MAX_STRING_LENGTH ? internString(value) : -1;
      return id < 0
        ? putEntry(keyId, K_SIDE, sideIndex(value))
        : putEntry(keyId, K_STRING, id);
    }
    default:
      if (value !== null && value[IS_SIGNAL] === true) {
        // A signal the tree did not resolve (an item-scoped one of a LoomList cell, which native binds): its value.
        return writeEntry(keyId, value.peek());
      }
      return value === null
        ? putEntry(keyId, K_RESET, 0)
        : putEntry(keyId, K_SIDE, sideIndex(value));
  }
}

/** `expand(value)` of an expansion `set` (`{expand, ownProcess, cached}`), cached by the value; null when it expands to nothing. */
function expandValue(set, value) {
  value = unwrapSignal(value);
  if (value == null || typeof value === 'function') {
    return null;
  }
  if (set.ownProcess !== undefined) {
    value = processValue(set.ownProcess, value);
  }
  const cached = set.cached;
  const isObject = typeof value === 'object';
  let result;
  if (cached !== null) {
    result = isObject ? cached.objects.get(value) : cached.values.get(value);
    if (result !== undefined) {
      return result;
    }
  }
  result = set.expand(value, LoomApi.env);
  if (result === null || typeof result !== 'object' || Array.isArray(result)) {
    result = null;
  }
  if (cached !== null) {
    if (isObject) {
      cached.objects.set(value, result);
    } else {
      if (cached.values.size >= MAX_COLORS) {
        cached.values.clear();
      }
      cached.values.set(value, result);
    }
  }
  return result;
}

/** An expansion split into its style keys and its other props (`{style, props}`, each null when empty), cached. */
function splitExpansion(set, expanded) {
  let parts = set.parts.get(expanded);
  if (parts !== undefined) {
    return parts;
  }
  const attrs = styleTable.attrs;
  let style = null;
  let props = null;
  for (const key in expanded) {
    let id = attrs[key];
    if (id === undefined) {
      id = resolveStyleKey(key);
    }
    if (id !== 0) {
      if (expanded[key] !== undefined) {
        (style ??= {})[key] = expanded[key];
      }
    } else {
      (props ??= {})[key] = expanded[key];
    }
  }
  parts = {style, props};
  set.parts.set(expanded, parts);
  return parts;
}

/** The props (not the style keys) an expanding prop's value stands for. */
function expandedProps(set, value) {
  const expanded = expandValue(set, value);
  return expanded === null ? null : splitExpansion(set, expanded).props;
}

/**
 * The style an element is written with: its `style` (none when its type does not take one), between the style keys
 * its expanding props give, those of `precedence: 'below'` first and those of `'above'` last.
 */
function styleOf(type, props) {
  const own = type.styled !== false ? props.style : undefined;
  const names = type.expanding;
  if (names === undefined || names.length === 0) {
    return own;
  }
  let below = null;
  let above = null;
  for (let i = 0; i < names.length; i++) {
    const name = names[i];
    const value = props[name];
    if (value == null) {
      continue;
    }
    if (type.attrs[name] === undefined) {
      resolveKey(type, name);
    }
    const set = type.nested[name];
    const expanded = set !== undefined && set.expand !== undefined ? expandValue(set, value) : null;
    const style = expanded !== null ? splitExpansion(set, expanded).style : null;
    if (style !== null) {
      if (set.above) {
        (above ??= []).push(style);
      } else {
        (below ??= []).push(style);
      }
    }
  }
  if (below === null && above === null) {
    return own;
  }
  const layers = below ?? [];
  if (Array.isArray(own)) {
    layers.push(...own);
  } else if (own != null) {
    layers.push(own);
  }
  if (above !== null) {
    layers.push(...above);
  }
  return layers;
}

/** True when two styles of `styleOf` are the same layers. */
function sameStyle(a, b) {
  if (a === b) {
    return true;
  }
  if (!Array.isArray(a) || !Array.isArray(b) || a.length !== b.length) {
    return false;
  }
  for (let i = 0; i < a.length; i++) {
    if (a[i] !== b[i]) {
      return false;
    }
  }
  return true;
}

/** The style keys of an expanding style key, written in its place; returns the entry count. */
function writeExpandedStyle(key, value) {
  const expanded = expandValue(styleTable.expand[key], value);
  if (expanded === null) {
    return 0;
  }
  const attrs = styleTable.attrs;
  const processes = styleTable.process;
  let count = 0;
  for (const name in expanded) {
    let id = attrs[name];
    if (id === undefined) {
      id = resolveStyleKey(name);
    }
    if (id > 0) {
      let inner = unwrapSignal(expanded[name]);
      const process = processes[name];
      if (process !== undefined && inner != null) {
        inner = processValue(process, inner);
      }
      writeEntry(id, inner);
      count++;
    }
  }
  return count;
}

let baseStyleAttributes;
/** React Native's style attributes: what a component's style config is compared with. */
function baseStyle() {
  if (baseStyleAttributes === undefined) {
    baseStyleAttributes = LoomRNContract.ReactNativeStyleAttributes ?? null;
  }
  return baseStyleAttributes;
}

/** An own style key of a type that takes it without a `process`. */
const NO_PROCESS = 0;
const ownStyleKeys = new WeakMap();

function processOf(config) {
  return config != null && typeof config === 'object' && typeof config.process === 'function' ? config.process : undefined;
}

/**
 * The style keys `type`'s `validAttributes.style` takes differently from the base attributes, as Fabric applies each
 * component's own: key -> false (disabled), its own `process`, or NO_PROCESS. Null when there are none.
 */
function ownStyleKeysOf(type) {
  if (type == null) {
    return null;
  }
  const validStyle =
    type.viewConfig != null && type.viewConfig.validAttributes != null
      ? type.viewConfig.validAttributes.style
      : type.valid != null
        ? type.valid.style
        : null;
  if (validStyle === type.styleValidRef) {
    return type.ownStyleKeys ?? null;
  }
  type.styleValidRef = validStyle;
  let own = null;
  if (validStyle != null && typeof validStyle === 'object' && validStyle !== baseStyle()) {
    own = ownStyleKeys.get(validStyle);
    if (own === undefined) {
      own = null;
      const base = baseStyle() ?? {};
      for (const key in validStyle) {
        const attr = validStyle[key];
        let value;
        if (attr === null || attr === false) {
          value = false;
        } else if (typeof attr === 'object' && typeof attr.expand === 'function') {
          continue;
        } else {
          const process = processOf(attr);
          if (process === processOf(base[key])) {
            continue;
          }
          value = process ?? NO_PROCESS;
        }
        if (own === null) {
          own = new Map();
        }
        own.set(key, value);
      }
      ownStyleKeys.set(validStyle, own);
    }
  }
  type.ownStyleKeys = own;
  return own;
}

/** Whether hiding a node of `type` hides it: Fabric hides with `display: 'none'` through the type's own style config. */
function hidesWithDisplayNone(type) {
  const own = ownStyleKeysOf(type);
  const process = own !== null ? own.get('display') : undefined;
  if (process === undefined || process === NO_PROCESS) {
    return true;
  }
  return process !== false && process('none') === 'none';
}

function writeStyleEntries(style, own) {
  const attrs = styleTable.attrs;
  const processes = styleTable.process;
  let count = 0;
  for (const key in style) {
    let process = own !== null ? own.get(key) : undefined;
    if (process === false) {
      continue;
    }
    let keyId = attrs[key];
    if (keyId === undefined) {
      keyId = resolveStyleKey(key);
    }
    if (keyId === STYLE_EXPAND) {
      count += writeExpandedStyle(key, style[key]);
    } else if (keyId !== 0) {
      let value = unwrapSignal(style[key]);
      if (process === undefined) {
        process = processes[key];
      } else if (process === NO_PROCESS) {
        process = undefined;
      }
      if (process !== undefined && value != null) {
        value = processValue(process, value);
      }
      writeEntry(keyId, value);
      count++;
    }
  }
  return count;
}

/** A registered style, written once into `defs`. */
function defineStyle(id) {
  const style = getRegisteredStyle(id);
  for (const key in style) {
    const value = style[key];
    if (typeof value === 'string' && value.length <= MAX_STRING_LENGTH) {
      internString(value);
    }
  }
  const start = len;
  inStyleDefinition = true;
  let count;
  try {
    count = writeStyleEntries(style, null);
  } finally {
    inStyleDefinition = false;
  }
  styleDefined[id] = 1;
  const words = len - start;
  if (defsLen + 3 + words > defs.length) {
    defs = grow(defs, defsLen + 3 + words);
  }
  putDefs(OP_DEFINE_STYLE, id, count);
  defs.set(buf.subarray(start, len), defsLen);
  defsLen += words;
  len = start;
}

/** Walks a style value and writes its layers in order; returns the entry count. */
function writeStyleLayers(style, own) {
  if (!style || typeof style !== 'object') {
    return 0;
  }
  if (Array.isArray(style)) {
    let count = 0;
    for (let i = 0; i < style.length; i++) {
      count += writeStyleLayers(style[i], own);
    }
    return count;
  }
  const id = style[STYLE_ID_KEY];
  if (id === undefined) {
    return writeStyleEntries(style, own);
  }
  if (own !== null) {
    // A registered style is defined with the shared table: one with a key this type takes its own way is written here.
    const registered = getRegisteredStyle(id);
    if (registered != null && typeof registered === 'object') {
      for (const key in registered) {
        if (own.has(key)) {
          return writeStyleEntries(registered, own);
        }
      }
    }
  }
  if (styleDefined[id] === 0) {
    defineStyle(id);
  }
  putEntry(0, K_STYLE_REF, id);
  return 1;
}

/** Whether `style` (or a style in it) sets `key`. */
function styleHolds(style, key) {
  if (Array.isArray(style)) {
    for (let i = 0; i < style.length; i++) {
      if (styleHolds(style[i], key)) {
        return true;
      }
    }
    return false;
  }
  return style != null && typeof style === 'object' && style[key] != null;
}

/** Whether a layer of `style` has `key`, whatever its value. */
function styleHasKey(style, key) {
  if (!style || typeof style !== 'object') {
    return false;
  }
  if (Array.isArray(style)) {
    for (let i = 0; i < style.length; i++) {
      if (styleHasKey(style[i], key)) {
        return true;
      }
    }
    return false;
  }
  const id = style[STYLE_ID_KEY];
  return key in (id !== undefined ? getRegisteredStyle(id) : style);
}

/** A reset for each key `old` has and `style` leaves out; returns the entry count. `now` is what replaced `old` in `style`. */
function writeStyleResets(old, now, style) {
  if (old === now || !old || typeof old !== 'object') {
    return 0;
  }
  let count = 0;
  if (Array.isArray(old)) {
    const layers = Array.isArray(now);
    for (let i = 0; i < old.length; i++) {
      count += writeStyleResets(old[i], layers ? now[i] : undefined, style);
    }
    return count;
  }
  const id = old[STYLE_ID_KEY];
  const layer = id !== undefined ? getRegisteredStyle(id) : old;
  const kept = now && typeof now === 'object' ? now : NO_STYLE;
  for (const key in layer) {
    // The layer in its place has it, in nearly every update: one lookup.
    if (kept[key] === undefined && !styleHasKey(style, key)) {
      count += writeStyleReset(key, layer[key]);
    }
  }
  return count;
}

const NO_STYLE = {};

function writeStyleReset(key, value) {
  const attrs = styleTable.attrs;
  const keyId = attrs[key] !== undefined ? attrs[key] : resolveStyleKey(key);
  if (keyId !== STYLE_EXPAND) {
    if (keyId !== 0) {
      putEntry(keyId, K_RESET, 0);
    }
    return keyId !== 0 ? 1 : 0;
  }
  let count = 0;
  const expanded = expandValue(styleTable.expand[key], value);
  for (const name in expanded) {
    const inner = attrs[name] !== undefined ? attrs[name] : resolveStyleKey(name);
    if (inner > 0) {
      putEntry(inner, K_RESET, 0);
      count++;
    }
  }
  return count;
}

/**
 * A style section: the entry count, then the entries. `old` is the style it replaces, for a component whose props its
 * own descriptor parses over the previous ones: the resets come first, so what `style` sets wins.
 */
function writeStyle(style, type, old) {
  const countSlot = len;
  put(0);
  // The count first: writing the layers can grow `buf`, and `buf[slot] = f()` would store into the old array.
  const resets = old != null ? writeStyleResets(old, style, style) : 0;
  const count = resets + writeStyleLayers(style, ownStyleKeysOf(type));
  buf[countSlot] = count;
}

/** One prop's entry, as `writeProps` writes it; 1 when written, 0 for a key the type does not take or a null value. */
function writePropEntry(type, key, value) {
  value = unwrapSignal(value);
  if (value == null || key === 'children' || key === 'style') {
    return 0;
  }
  let keyId = type.attrs[key];
  if (keyId === undefined) {
    keyId = resolveKey(type, key);
  }
  if (keyId === 0) {
    return 0;
  }
  if (keyId === NESTED) {
    return writeNested(type, key, value, undefined);
  }
  const process = type.process[key];
  writeEntry(keyId, process !== undefined && typeof value !== 'function' ? processValue(process, value) : value);
  return 1;
}

/** The entries of `props` (not its style), with their count first. */
function writePropEntries(type, props) {
  const countSlot = len;
  put(0);
  let written = 0;
  for (const key in props) {
    written += writePropEntry(type, key, props[key]);
  }
  buf[countSlot] = written;
}

/** An element's dynamic entries in an instance: `dynamic` is `[key, slot, ...]`, its style is sent apart. */
function writeDynamicEntries(type, dynamic, values) {
  const countSlot = len;
  put(0);
  let written = 0;
  for (let i = 0; i < dynamic.length; i += 2) {
    written += writePropEntry(type, dynamic[i], values[dynamic[i + 1]]);
  }
  buf[countSlot] = written;
}

/**
 * Defines a template from `nodes` (LoomBlock.js `templateOf`), in preorder, and returns its ID. Each is
 * `{kind, type, parentIndex, handleSource, flags, props, style, text}`: an element (kind 0) with its static props
 * (entries; `style` is its static style, or undefined when it has none or sends its own), a raw text (kind 1) with its
 * static text, or a skipped node (kind 2). Written like a style definition: into `buf`, then moved to `defs`, so the
 * strings and styles it uses are defined before it.
 */
function defineTemplate(nodes) {
  const id = templateCount + 1;
  beginOp();
  const start = len;
  put(OP_DEFINE_TEMPLATE);
  put(id);
  put(nodes.length);
  for (let i = 0; i < nodes.length; i++) {
    const node = nodes[i];
    put(node.kind);
    if (node.kind === 0) {
      put(node.type.id);
      put(node.parentIndex);
      put(node.handleSource);
      put(node.flags);
      writePropEntries(node.type, node.props);
      writeStyle(node.style, node.type);
      put(node.text != null ? sideIndex(node.text) : -1);
    } else if (node.kind === 1) {
      put(node.parentIndex);
      put(node.flags);
      put(node.text != null ? sideIndex(node.text) : -1);
    }
  }
  const words = len - start;
  if (defsLen + words > defs.length) {
    defs = grow(defs, defsLen + words);
  }
  defs.set(buf.subarray(start, len), defsLen);
  defsLen += words;
  len = start;
  endOp();
  templateCount = id;
  return id;
}

/** The head of an `INSTANTIATE`; the instance's own words follow (LoomBlock.js `placeTemplate`). */
function writeInstantiate(templateId, baseTag, parentTag, rootHandle) {
  beginOp();
  if (len + 5 > cap) {
    reserve(5);
  }
  buf[len++] = OP_INSTANTIATE;
  buf[len++] = templateId;
  buf[len++] = baseTag;
  buf[len++] = parentTag;
  buf[len++] = rootHandle;
}

/**
 * The props block of a `CREATE`. Returns the number of keys in `props`. `ordered`: the props are in the order they were
 * written in, so one that comes after `style` wins over the style's, as in Fabric. (A folded block's are not.)
 */
function writeProps(type, props, ordered) {
  const countSlot = len;
  put(0);
  if (props == null) {
    put(0);
    return 0;
  }
  const attrs = type.attrs;
  const processes = type.process;
  let written = 0;
  let total = 0;
  let afterStyle = false;
  let later = null;
  for (const key in props) {
    total++;
    let value = unwrapSignal(props[key]);
    if (value == null || key === 'children' || key === 'style') {
      if (key === 'style') {
        afterStyle = ordered === true;
      }
      continue;
    }
    if (afterStyle && (styleTable.attrs[key] ?? resolveStyleKey(key)) !== 0 && styleHolds(props.style, key)) {
      later ??= {};
      later[key] = value;
    }
    let keyId = attrs[key];
    if (keyId === undefined) {
      keyId = resolveKey(type, key);
    }
    if (keyId === NESTED) {
      written += writeNested(type, key, value, undefined);
    } else if (keyId !== 0) {
      const process = processes[key];
      if (process !== undefined && typeof value !== 'function') {
        value = processValue(process, value);
      }
      writeEntry(keyId, value);
      written++;
    }
  }
  buf[countSlot] = written;
  const style = styleOf(type, props);
  writeStyle(later === null ? style : [style, later], type);
  return total;
}

/** The names of the props of `type` that have a library callback (`LoomApi.check`), refreshed when a library defines one. */
function refreshCheckKeys(type) {
  const keys = [];
  const names = LoomApi.check.props;
  for (let i = 0; i < names.length; i++) {
    if (LoomApi.callbacks.has(type.valid[names[i]])) {
      keys.push(names[i]);
    }
  }
  type.checkKeys = keys;
  type.checkVersion = LoomApi.check.version;
  return keys;
}

/**
 * Runs the callbacks a library gave a prop or style key (`expand`, `process`) for an element being created, in the
 * render phase: under Fabric they run there, and React hands a throw to the nearest error boundary of the element. Only
 * the props and style keys with such a callback are looked at; each result is the one `writeProps` computes again when the
 * commit places the view (`expand` is cached by value).
 */
function checkProps(type, props) {
  if (LoomApi.check.version === 0) {
    return;
  }
  const keys = type.checkVersion === LoomApi.check.version ? type.checkKeys : refreshCheckKeys(type);
  for (let i = 0; i < keys.length; i++) {
    const value = props[keys[i]];
    if (value != null) {
      checkProp(type, keys[i], value);
    }
  }
  if (type.styled !== false && props.style != null && LoomApi.check.styles.length > 0) {
    checkStyle(props.style);
  }
}

/** One prop with a library callback. */
function checkProp(type, key, value) {
  value = unwrapSignal(value);
  if (value == null || typeof value === 'function') {
    return;
  }
  let keyId = type.attrs[key];
  if (keyId === undefined) {
    keyId = resolveKey(type, key);
  }
  if (keyId === NESTED) {
    const set = type.nested[key];
    if (set.expand !== undefined) {
      expandValue(set, value);
    }
  } else if (keyId > 0 && type.process[key] !== undefined) {
    processValue(type.process[key], value);
  }
}

let styleChecksVersion = -1;
const styleChecks = []; // by registered style id: 1 no library key, 2 has one

function hasCheckKey(style) {
  const keys = LoomApi.check.styles;
  for (let i = 0; i < keys.length; i++) {
    if (keys[i] in style) {
      return true;
    }
  }
  return false;
}

function checkStyle(style) {
  if (style == null || typeof style !== 'object') {
    return;
  }
  if (Array.isArray(style)) {
    for (let i = 0; i < style.length; i++) {
      checkStyle(style[i]);
    }
    return;
  }
  const id = style[STYLE_ID_KEY];
  if (id !== undefined) {
    if (styleChecksVersion !== LoomApi.check.version) {
      styleChecks.length = 0;
      styleChecksVersion = LoomApi.check.version;
    }
    let known = styleChecks[id];
    if (known === undefined) {
      const registered = getRegisteredStyle(id);
      known = registered != null && typeof registered === 'object' && hasCheckKey(registered) ? 2 : 1;
      styleChecks[id] = known;
    }
    if (known === 2) {
      checkStyleKeys(getRegisteredStyle(id));
    }
  } else if (hasCheckKey(style)) {
    checkStyleKeys(style);
  }
}

function checkStyleKeys(style) {
  const keys = LoomApi.check.styles;
  for (let i = 0; i < keys.length; i++) {
    const key = keys[i];
    const value = key in style ? unwrapSignal(style[key]) : null;
    if (value == null) {
      continue;
    }
    let keyId = styleTable.attrs[key];
    if (keyId === undefined) {
      keyId = resolveStyleKey(key);
    }
    if (keyId === STYLE_EXPAND) {
      expandValue(styleTable.expand[key], value);
    } else if (keyId > 0 && styleTable.process[key] !== undefined) {
      processValue(styleTable.process[key], value);
    }
  }
}

/** A nested set's value as one object (an array of objects merges like a style). */
function flattenNested(value) {
  value = unwrapSignal(value);
  if (value == null || typeof value !== 'object') {
    return null;
  }
  if (!Array.isArray(value)) {
    return value;
  }
  const out = {};
  for (let i = 0; i < value.length; i++) {
    const part = flattenNested(value[i]);
    if (part != null) {
      Object.assign(out, part);
    }
  }
  return out;
}

/** An inner key of a nested set: its key ID (0 when the set does not list it). */
function nestedKey(set, name) {
  let id = set.attrs[name];
  if (id === undefined && set.expand !== undefined) {
    // An expansion's key is a prop of the type or a style key; one that is neither is dropped.
    const type = set.type;
    id = type.attrs[name];
    if (id === undefined) {
      id = resolveKey(type, name);
    }
    if (id > 0) {
      set.process[name] = type.process[name];
    } else {
      id = styleTable.attrs[name];
      if (id === undefined) {
        id = resolveStyleKey(name);
      }
      if (id > 0) {
        set.process[name] = styleTable.process[name];
      } else {
        id = 0;
      }
    }
    set.attrs[name] = id;
    return id;
  }
  if (id === undefined) {
    const config = usableConfig(set.valid[name], 'nested', name);
    id = config !== null ? defineKey(name) : 0;
    if (config !== null && typeof config === 'object' && typeof config.process === 'function') {
      set.process[name] = config.process;
    }
    set.attrs[name] = id;
  }
  return id;
}

function writeNestedEntry(set, name, value) {
  const id = nestedKey(set, name);
  if (id === 0) {
    return 0;
  }
  value = unwrapSignal(value);
  if (value === undefined) {
    putEntry(id, K_RESET, 0);
    return 1;
  }
  const process = set.process[name];
  writeEntry(id, process !== undefined && value != null && typeof value !== 'function' ? processValue(process, value) : value);
  return 1;
}

/** The entries of a nested set's value; with `oldValue`, only the keys that changed (and resets for removed ones). */
function writeNested(type, name, newValue, oldValue) {
  const set = type.nested[name];
  const next = set.expand !== undefined ? expandedProps(set, newValue) : flattenNested(newValue);
  const prev = oldValue == null ? null : set.expand !== undefined ? expandedProps(set, oldValue) : flattenNested(oldValue);
  let written = 0;
  if (next != null) {
    for (const key in next) {
      const value = next[key];
      if (prev != null && key in prev) {
        const before = prev[key];
        if (before === value || (typeof value === 'object' && value !== null && !deepDiffer(before, value, diffOptions))) {
          continue;
        }
      }
      if (value !== undefined || (prev != null && key in prev)) {
        written += writeNestedEntry(set, key, value);
      }
    }
  }
  if (prev != null) {
    for (const key in prev) {
      if (next == null || !(key in next)) {
        written += writeNestedEntry(set, key, undefined);
      }
    }
  }
  return written;
}

/** Writes the entry for a changed prop; false when an object or function didn't change. */
function writeChanged(type, key, keyId, oldValue, newValue) {
  newValue = unwrapSignal(newValue);
  if (typeof newValue === 'function') {
    if (typeof oldValue === 'function') {
      return false;
    }
  } else if (newValue !== null && typeof newValue === 'object') {
    const differ = type.diffs[key];
    if (differ !== undefined ? !differ(oldValue, newValue) : !deepDiffer(oldValue, newValue, diffOptions)) {
      return false;
    }
  }
  const process = type.process[key];
  if (process !== undefined && newValue != null && typeof newValue !== 'function') {
    newValue = processValue(process, newValue);
  }
  writeEntry(keyId, newValue);
  return true;
}

// Core types whose style is sent in full: native compares it with the one before.
const FULL_STYLE_TYPES = new Set([
  'RCTSelectableText',
  'RCTImageView',
  'RCTScrollView',
  'AndroidTextInput',
  'RCTSinglelineTextInputView',
  'RCTMultilineTextInputView',
]);
const CORE_DELTA_TYPES = new Set(['RCTView', 'RCTText', 'RCTVirtualText']);

/** True when `key` is set by a style layer that comes after the layer that changed. */
function laterLayerHasKey(layer, key) {
  if (!layer) {
    return false;
  }
  if (typeof layer !== 'object' || Array.isArray(layer)) {
    return true; // a shape this fast path does not follow: treat as a conflict
  }
  const id = layer[STYLE_ID_KEY];
  return id !== undefined ? key in getRegisteredStyle(id) : key in layer;
}

/**
 * The style change of an `UPDATE` as a delta (only the changed keys), for the common shapes: the
 * old and new style are one plain object each, or arrays of the same length that differ in one
 * layer, which is a plain object in both and sets no changed key in a later layer. The count slot
 * is `-(count + 2)` (native adds the entries to the node's baseline style). Returns 0 when the style
 * must be written in full, 1 when a delta was written, 2 when nothing about the style changed.
 */
function writeStyleDelta(oldStyle, newStyle) {
  let from = oldStyle;
  let to = newStyle;
  let next = -1; // the index of the first layer after the changed one, in an array
  if (Array.isArray(newStyle)) {
    if (!Array.isArray(oldStyle) || oldStyle.length !== newStyle.length) {
      return 0;
    }
    let changed = -1;
    for (let i = 0; i < newStyle.length; i++) {
      if (oldStyle[i] !== newStyle[i]) {
        if (changed !== -1) {
          return 0;
        }
        changed = i;
      }
    }
    if (changed === -1) {
      return 2;
    }
    from = oldStyle[changed];
    to = newStyle[changed];
    next = changed + 1;
  }
  if (
    !from ||
    !to ||
    typeof from !== 'object' ||
    typeof to !== 'object' ||
    Array.isArray(from) ||
    Array.isArray(to) ||
    from[STYLE_ID_KEY] !== undefined ||
    to[STYLE_ID_KEY] !== undefined
  ) {
    return 0;
  }
  const attrs = styleTable.attrs;
  for (const key in from) {
    if (!(key in to) && (attrs[key] !== undefined ? attrs[key] : resolveStyleKey(key)) !== 0) {
      return 0; // a removed key may fall back to an earlier layer: send the whole section
    }
  }
  for (const key in to) {
    if (from[key] !== to[key] && (attrs[key] !== undefined ? attrs[key] : resolveStyleKey(key)) === STYLE_EXPAND) {
      return 0; // an expanding key: the keys it stood for before may be gone
    }
  }
  const later = next === -1 ? 0 : newStyle.length - next;
  let count = 0;
  for (const key in to) {
    if (from[key] !== to[key] && (attrs[key] !== undefined ? attrs[key] : resolveStyleKey(key)) !== 0) {
      for (let i = 0; i < later; i++) {
        if (laterLayerHasKey(newStyle[next + i], key)) {
          return 0;
        }
      }
      count++;
    }
  }
  if (count === 0) {
    return 2;
  }
  const countSlot = len;
  put(-(count + 2));
  const processes = styleTable.process;
  for (const key in to) {
    const value = to[key];
    if (from[key] !== value) {
      const keyId = attrs[key];
      if (keyId !== 0) {
        const process = processes[key];
        writeEntry(keyId, process !== undefined && value != null ? processValue(process, value) : value);
      }
    }
  }
  return 1;
}

/** An `UPDATE` op for `instance`; nothing is written if no prop and no style changed. */
function writeUpdate(instance, oldProps, newProps) {
  if (inBoundUpdates()) {
    // A LoomList catch-up: native already shows these values (LoomListHost.js `setBoundUpdates`).
    let total = 0;
    for (const key in newProps) {
      total++;
    }
    instance.propCount = total;
    return;
  }
  beginOp();
  const type = instance.type;
  const start = len;
  put(OP_UPDATE);
  put(instance.nativeTag);
  const countSlot = len;
  put(0);
  let written = 0;
  let total = 0;
  let existing = 0;
  for (const key in newProps) {
    total++;
    const oldValue = oldProps[key];
    if (oldValue !== undefined || key in oldProps) {
      existing++;
    }
    const newValue = newProps[key];
    if (newValue !== oldValue && key !== 'children' && key !== 'style') {
      let keyId = type.attrs[key];
      if (keyId === undefined) {
        keyId = resolveKey(type, key);
      }
      if (keyId === NESTED) {
        written += writeNested(type, key, newValue, oldValue);
      } else if (keyId !== 0 && writeChanged(type, key, keyId, oldValue, newValue)) {
        written++;
      }
    }
  }
  if (existing < instance.propCount) {
    for (const key in oldProps) {
      if (key in newProps || key === 'children' || key === 'style') {
        continue;
      }
      let keyId = type.attrs[key];
      if (keyId === undefined) {
        keyId = resolveKey(type, key);
      }
      if (keyId === NESTED) {
        written += writeNested(type, key, undefined, oldProps[key]);
      } else if (keyId !== 0) {
        putEntry(keyId, K_RESET, 0);
        written++;
      }
    }
  }
  instance.propCount = total;
  buf[countSlot] = written;
  let newStyle = newProps.style;
  let oldStyle = oldProps.style;
  if (type.expanding !== undefined && (type.expanding.length !== 0 || type.styled === false)) {
    newStyle = styleOf(type, newProps);
    oldStyle = styleOf(type, oldProps);
    if (sameStyle(newStyle, oldStyle)) {
      oldStyle = newStyle;
    }
  }
  if (newStyle !== oldStyle) {
    const host = type.host ?? type.name;
    const full = FULL_STYLE_TYPES.has(host);
    const delta = !full && ownStyleKeysOf(type) === null ? writeStyleDelta(oldStyle, newStyle) : 0;
    if (delta === 0) {
      // A component with a descriptor of its own parses its props over the previous ones: what is gone is reset.
      writeStyle(newStyle, type, full || CORE_DELTA_TYPES.has(host) ? null : oldStyle);
    } else if (delta === 2) {
      if (written === 0) {
        len = start;
        endOp();
        return false;
      }
      put(-1);
    }
  } else if (written === 0) {
    len = start;
    endOp();
    return false;
  } else {
    put(-1);
  }
  endOp();
  return true;
}

function writeOp(op, a, b, c) {
  if (openAt !== -1) {
    dropOpen();
  }
  if (len + 4 > cap) {
    reserve(4);
  }
  buf[len++] = op;
  buf[len++] = a;
  if (b !== undefined) {
    buf[len++] = b;
    if (c !== undefined) {
      buf[len++] = c;
    }
  }
}

/**
 * A `CREATE`: `[op, tag, typeId * 4 + flags, handle, parent?, text?]`. Flag 1: `parent` follows and the
 * node is appended to it, so a newly placed subtree needs no `APPEND`. Flag 2: `text` (a side index)
 * follows, the single raw-text child of a text view, which native creates with the tag `tag + 2`.
 */
function writeCreate(tag, typeId, handle, parent, text) {
  beginOp();
  if (len + 6 > cap) {
    reserve(6);
  }
  buf[len++] = OP_CREATE;
  buf[len++] = tag;
  buf[len++] = typeId * 4 + (parent !== 0 ? 1 : 0) + (text !== -1 ? 2 : 0);
  buf[len++] = handle;
  if (parent !== 0) {
    buf[len++] = parent;
  }
  if (text !== -1) {
    buf[len++] = text;
  }
}

/** A `CREATE_TEXT`: `[op, tag, textIndex * 2 + hasParent, parent?]`. */
function writeCreateText(tag, text, parent) {
  if (openAt !== -1) {
    dropOpen();
  }
  if (len + 4 > cap) {
    reserve(4);
  }
  buf[len++] = OP_CREATE_TEXT;
  buf[len++] = tag;
  buf[len++] = text * 2 + (parent !== 0 ? 1 : 0);
  if (parent !== 0) {
    buf[len++] = parent;
  }
}

/** True for two arrays of the same length whose elements are identical, or two objects with identical members. */
function sameContents(a, b) {
  if (a === null || b === null || typeof a !== 'object' || typeof b !== 'object') {
    return false;
  }
  if (Array.isArray(a)) {
    if (!Array.isArray(b) || a.length !== b.length) {
      return false;
    }
    for (let i = 0; i < a.length; i++) {
      if (a[i] !== b[i]) {
        return false;
      }
    }
    return true;
  }
  if (Array.isArray(b)) {
    return false;
  }
  let count = 0;
  for (const key in a) {
    count++;
    if (a[key] !== b[key]) {
      return false;
    }
  }
  for (const key in b) {
    count--;
  }
  return count === 0;
}

/** No prop of `newProps` differs from `oldProps` in a way the writer would write (see `commitUpdate`). */
function sameProps(oldProps, newProps, propCount) {
  let count = 0;
  for (const key in newProps) {
    count++;
    const value = newProps[key];
    const before = oldProps[key];
    if (value === before || key === 'children') {
      continue;
    }
    if (typeof value === 'function' && typeof before === 'function') {
      continue;
    }
    if (!sameContents(before, value)) {
      return false;
    }
  }
  return count === propCount;
}

/** The channel `name`'s ID, defined for native on first use. */
function defineChannel(name) {
  let id = channelIds.get(name);
  if (id === undefined) {
    id = channelIds.size + 1;
    channelIds.set(name, id);
    putDefs(OP_DEFINE_CHANNEL, id, sideIndex(name));
  }
  return id;
}

/** `[18, channel, tag, n, word..., m, side...]`: a message to a library's channel; `values` go through as typed values. */
function writeChannel(id, tag, words, values) {
  if (openAt !== -1) {
    dropOpen();
  }
  const n = words.length;
  const m = values.length;
  reserve(n + m + 5);
  buf[len++] = OP_CHANNEL;
  buf[len++] = id;
  buf[len++] = tag;
  buf[len++] = n;
  for (let i = 0; i < n; i++) {
    buf[len++] = words[i];
  }
  buf[len++] = m;
  for (let i = 0; i < m; i++) {
    buf[len++] = sideIndex(values[i]);
  }
}

/**
 * Sends what was written if React does not do it first: a message sent outside a render (from a scroll or a timer) has
 * no `resetAfterCommit` to carry it.
 */
function queueFlush() {
  if (flushQueued || lastRoot === 0) {
    return;
  }
  flushQueued = true;
  Promise.resolve().then(() => {
    flushQueued = false;
    if (len > 0) {
      commit(writeRoot !== 0 ? writeRoot : lastRoot);
    }
  });
}

function hasOps() {
  return len > 0;
}

/** Called before writing ops for `root`'s surface. */
function switchRoot(root) {
  if (root !== writeRoot) {
    if (len > 0 && writeRoot !== 0) {
      commit(writeRoot);
    }
    writeRoot = root;
  }
}

/** The surface of the ops in the buffer, 0 when it is not known. */
function currentRoot() {
  return writeRoot;
}

/**
 * Sends the commit. The writer is reset first, so nothing is replayed if the
 * call throws; native stores every definition before it can fail on an op, so
 * nothing needs re-sending either. `side` keeps no reference afterwards.
 */
function commit(rootTag) {
  if (openAt !== -1) {
    dropOpen();
  }
  lastRoot = rootTag;
  const start = profile !== null ? now() : 0;
  const defsBuffer = defs.buffer;
  const defsLength = defsLen;
  const opsLength = len;
  defsLen = 0;
  len = 0;
  writeRoot = 0;
  if (loomCommit === null) {
    loomCommit = global.nativeFabricUIManager.loomCommit;
    if (__DEV__) {
      checkProtocol();
    }
  }
  const devStart = __DEV__ ? now() : 0;
  try {
    loomCommit(rootTag, defsBuffer, defsLength, buf.buffer, opsLength, side);
    if (__DEV__) {
      require('./LoomDevtools').committed(opsLength, now() - devStart);
    }
  } finally {
    side.length = 0;
    if (profile !== null) {
      profile.flushMs += now() - start;
      profile.commits++;
    }
  }
}

function checkProtocol() {
  const version = global.nativeFabricUIManager.loomProtocolVersion;
  if (typeof version === 'number' && version !== PROTOCOL_VERSION) {
    console.error(
      `Loom: the JS renderer writes commit format ${PROTOCOL_VERSION} and native reads ${version}. ` +
        'Rebuild the app after updating react-native-loom.',
    );
  }
}

// Profiling: the writer's and the flush's time per commit, kept only in a profiling
// build (`global.__LOOM_PROFILE`, set by the native binding there). Off, `profile` is
// null and the exports below are the plain functions.
const profile = global.__LOOM_PROFILE === true ? {propsMs: 0, flushMs: 0, commits: 0} : null;

function now() {
  return global.performance.now();
}

function timed(write) {
  return function timedWrite(a, b, c) {
    const start = now();
    const result = write(a, b, c);
    profile.propsMs += now() - start;
    return result;
  };
}

/** The writer numbers since the last call, or null when not profiling. */
function takeProfile() {
  if (profile === null) {
    return null;
  }
  const taken = {...profile};
  profile.propsMs = profile.flushMs = profile.commits = 0;
  return taken;
}

module.exports = {
  PROTOCOL_VERSION,
  processValue,
  OP_CREATE,
  OP_CREATE_TEXT,
  OP_TEXT,
  OP_APPEND,
  OP_INSERT,
  OP_REMOVE,
  OP_HIDE,
  OP_UNHIDE,
  OP_ADOPT,
  side,
  styleTable,
  resolveKey,
  forgetKey,
  forgetStyleKey,
  resolveStyleKey,
  addStyleSource,
  hidesWithDisplayNone,
  defineKey,
  defineType,
  sideIndex,
  writeStyle,
  styleOf,
  checkProps,
  checkProp,
  checkStyle,
  refreshCheckKeys,
  writeProps: profile !== null ? timed(writeProps) : writeProps,
  writeUpdate: profile !== null ? timed(writeUpdate) : writeUpdate,
  writeOp,
  writeCreate,
  writeCreateText,
  writeWord: put,
  writePropEntry,
  writePropEntries,
  writeDynamicEntries,
  defineTemplate,
  writeInstantiate,
  endOp,
  writePropEntries,
  defineChannel,
  writeChannel,
  queueFlush,
  sameProps,
  hasOps,
  switchRoot,
  currentRoot,
  commit,
  takeProfile,
};
