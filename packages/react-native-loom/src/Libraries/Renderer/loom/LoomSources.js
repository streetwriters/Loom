/**
 * Native signal sources: values the UI thread produces (a scroll offset, a pan, the keyboard) and styles computed from
 * them, applied natively in the same frame without JavaScript (core/LoomSources.cpp).
 *
 *   const scroll = useScrollSource();
 *   <ScrollView onScroll={scroll}>...</ScrollView>
 *   <View style={{opacity: scroll.y.interpolate([0, 120], [1, 0]), transform: [{translateY: scroll.y.multiply(-0.5)}]}} />
 *
 * A native value goes in a paint style key (`opacity`, a border radius, a shadow; a color from `interpolate` with color
 * outputs) or a transform operation (`translateX`, `translateY`, `scale`, `scaleX`, `scaleY`, `rotate`, `rotateX` and `rotateY` in degrees, `perspective`). Its first-frame value is computed here with every source at 0.
 */
'use strict';

const IS_NATIVE_VALUE = Symbol.for('react-native-loom.nativeValue');
const IS_SOURCE = Symbol.for('react-native-loom.nativeSource');
// Sources are known by identity: a Proxy of another library can answer any key, IS_SOURCE included.
const sources = (globalThis[Symbol.for('react-native-loom.nativeSources')] ??= new WeakSet());
const PRODUCERS = Symbol('loomProducers');
const HANDLERS = Symbol('loomHandlers');

const KIND_SCROLL = 1;
const KIND_PAN = 2;
const KIND_GESTURE = 3;
const KIND_POINTER = 4;
const KEYBOARD_SOURCE = 1;
const ENV_SOURCE = 2;
// The version of the expression data `toSpec` gives a native library (`{v, e}`).
const SPEC_VERSION = 1;

const NUMBER_KEYS = new Set(['opacity', 'shadowOpacity', 'shadowRadius', 'elevation']);
const COLOR_KEYS = new Set(['backgroundColor', 'tintColor', 'shadowColor']);

/** Whether `key` takes a color: `interpolate` with color outputs. */
function isColorKey(key) {
  return COLOR_KEYS.has(key) || (key.startsWith('border') && key.endsWith('Color'));
}

// Layout lengths: each change lays the view out again on the worker, so they follow a frame later than paint.
const LAYOUT_KEYS = new Set([
  'width', 'height', 'minWidth', 'minHeight', 'maxWidth', 'maxHeight', 'top', 'left', 'right', 'bottom', 'start',
  'end', 'inset', 'insetBlock', 'insetInline', 'margin', 'marginTop', 'marginBottom', 'marginLeft', 'marginRight',
  'marginStart', 'marginEnd', 'marginHorizontal', 'marginVertical', 'padding', 'paddingTop', 'paddingBottom',
  'paddingLeft', 'paddingRight', 'paddingStart', 'paddingEnd', 'paddingHorizontal', 'paddingVertical', 'gap',
  'rowGap', 'columnGap', 'flex', 'flexGrow', 'flexShrink', 'flexBasis',
]);

function isNumberKey(key) {
  return NUMBER_KEYS.has(key) || LAYOUT_KEYS.has(key) || (key.startsWith('border') && key.endsWith('Radius'));
}

function isColorTree(tree) {
  return Array.isArray(tree) && tree[0] === 'interpolateColor';
}
const TRANSFORM_OPS = new Set(['translateX', 'translateY', 'scale', 'scaleX', 'scaleY', 'rotate', 'rotateZ', 'rotateX', 'rotateY', 'perspective']);
const DEGREE_OPS = new Set(['rotate', 'rotateZ', 'rotateX', 'rotateY']);

let nextSourceId = ENV_SOURCE;
let used = false;

function isNativeValue(value) {
  return value !== null && typeof value === 'object' && value[IS_NATIVE_VALUE] === true;
}

function isSource(value) {
  return typeof value === 'function' && sources.has(value);
}

/** The `[kind, id]` pairs a source (or a `.with()` of several) produces. */
function producersOf(value) {
  return value[PRODUCERS];
}

/** True for a source with no JavaScript handler of its own: the view needs no JavaScript event for it. */
function isPureSource(value) {
  return value[HANDLERS] === null;
}

/** Set by the paint API: maps a Loom signal to the native source it is read as. */
let signalOperand = null;

function setSignalOperand(resolver) {
  signalOperand = resolver;
}

function treeOf(operand, method) {
  if (signalOperand !== null) {
    const tree = signalOperand(operand);
    if (tree !== null) {
      return tree;
    }
  }
  if (isNativeValue(operand)) {
    if (isColorTree(operand.tree)) {
      throw new TypeError(`Loom: ${method}() takes a number or a native number, got a native color.`);
    }
    return operand.tree;
  }
  if (typeof operand === 'number' && Number.isFinite(operand)) {
    return operand;
  }
  throw new TypeError(
    `Loom: ${method}() takes a number or a native value, got ${String(operand)}. ` +
      'Native values are computed on the UI thread, so they can only combine with numbers and other native values.',
  );
}

function numbers(list, name) {
  if (!Array.isArray(list) || list.length < 2 || list.some(n => typeof n !== 'number' || !Number.isFinite(n))) {
    throw new TypeError(`Loom: interpolate() needs ${name} as an array of two or more numbers, got ${JSON.stringify(list)}.`);
  }
  return list;
}

/** Host colors (processColor) of `output` when it holds colors, or null when it holds numbers. */
function colorsOf(output) {
  if (!Array.isArray(output) || output.length < 2 || output.every(n => typeof n === 'number')) {
    return null;
  }
  const {processColor} = require('./LoomRNContract');
  return output.map(color => {
    const processed = typeof color === 'string' ? processColor(color) : null;
    if (typeof processed !== 'number') {
      throw new TypeError(
        `Loom: interpolate() outputs are all numbers or all color strings, got ${JSON.stringify(color)} in ${JSON.stringify(output)}.`,
      );
    }
    return processed;
  });
}

// CSS's named curves, as cubic-bezier control points.
const EASINGS = {
  linear: null,
  ease: [0.25, 0.1, 0.25, 1],
  easeIn: [0.42, 0, 1, 1],
  easeOut: [0, 0, 0.58, 1],
  easeInOut: [0.42, 0, 0.58, 1],
};

/** `interpolate`'s `easing`: a name of EASINGS or `[x1, y1, x2, y2]`; null for linear. */
function easingOf(easing) {
  if (easing == null) {
    return null;
  }
  if (typeof easing === 'string' && Object.prototype.hasOwnProperty.call(EASINGS, easing)) {
    return EASINGS[easing];
  }
  if (
    Array.isArray(easing) &&
    easing.length === 4 &&
    easing.every(n => typeof n === 'number' && Number.isFinite(n)) &&
    easing[0] >= 0 && easing[0] <= 1 && easing[2] >= 0 && easing[2] <= 1
  ) {
    return easing.slice();
  }
  throw new TypeError(
    `Loom: interpolate() easing is one of ${Object.keys(EASINGS).join(', ')} or a cubic bezier [x1, y1, x2, y2] with ` +
      `x1 and x2 in 0..1, got ${JSON.stringify(easing)}.`,
  );
}

/** The cubic bezier (0,0) (x1,y1) (x2,y2) (1,1) at x = t: Newton steps, then bisection. Mirrors LoomSources.cpp. */
function bezier(curve, t) {
  const [x1, y1, x2, y2] = curve;
  const at = (a, b, u) => ((1 - 3 * b + 3 * a) * u + (3 * b - 6 * a)) * u * u + 3 * a * u;
  let u = t;
  for (let i = 0; i < 8; i++) {
    const x = at(x1, x2, u) - t;
    const d = (3 * (1 - 3 * x2 + 3 * x1) * u + 2 * (3 * x2 - 6 * x1)) * u + 3 * x1;
    if (Math.abs(x) < 1e-6) {
      return at(y1, y2, u);
    }
    if (Math.abs(d) < 1e-6) {
      break;
    }
    u -= x / d;
  }
  let lo = 0;
  let hi = 1;
  u = t;
  for (let i = 0; i < 30; i++) {
    const x = at(x1, x2, u);
    if (Math.abs(x - t) < 1e-6) {
      break;
    }
    if (x < t) {
      lo = u;
    } else {
      hi = u;
    }
    u = (lo + hi) / 2;
  }
  return at(y1, y2, u);
}

const proto = {
  interpolate(input, output, options) {
    if (isColorTree(this.tree)) {
      throw new TypeError('Loom: interpolate() is called on a native number, not on a native color.');
    }
    numbers(input, 'the input range');
    const colors = colorsOf(output);
    if (colors === null) {
      numbers(output, 'the output range');
    }
    if (input.length !== output.length) {
      throw new TypeError(
        `Loom: interpolate() needs as many outputs as inputs, got ${input.length} inputs and ${output.length} outputs.`,
      );
    }
    for (let i = 1; i < input.length; i++) {
      if (input[i] < input[i - 1]) {
        throw new TypeError(`Loom: interpolate() inputs must not decrease, got ${JSON.stringify(input)}.`);
      }
    }
    const extrapolate = options != null && options.extrapolate != null ? options.extrapolate : 'clamp';
    if (extrapolate !== 'clamp' && extrapolate !== 'extend') {
      throw new TypeError(`Loom: interpolate() extrapolate is 'clamp' or 'extend', got ${String(extrapolate)}.`);
    }
    const clamp = extrapolate === 'clamp';
    const easing = easingOf(options != null ? options.easing : undefined);
    const tail = easing !== null ? [easing] : [];
    if (colors !== null) {
      return nativeValue(['interpolateColor', this.tree, input.slice(), colors, clamp, clamp, ...tail]);
    }
    return nativeValue(['interpolate', this.tree, input.slice(), output.slice(), clamp, clamp, ...tail]);
  },
  add(other) {
    return nativeValue(['add', this.tree, treeOf(other, 'add')]);
  },
  subtract(other) {
    return nativeValue(['sub', this.tree, treeOf(other, 'subtract')]);
  },
  multiply(other) {
    return nativeValue(['mul', this.tree, treeOf(other, 'multiply')]);
  },
  divide(other) {
    return nativeValue(['div', this.tree, treeOf(other, 'divide')]);
  },
  /** `add`, `subtract`, `multiply` and `divide` under their short names. */
  sub(other) {
    return nativeValue(['sub', this.tree, treeOf(other, 'sub')]);
  },
  mul(other) {
    return nativeValue(['mul', this.tree, treeOf(other, 'mul')]);
  },
  div(other) {
    return nativeValue(['div', this.tree, treeOf(other, 'div')]);
  },
  /** `from` at 0 up to `to` at 1, for a value that is a fraction (`progress`, a clamped ratio). */
  lerp(from, to) {
    const a = treeOf(from, 'lerp');
    const b = treeOf(to, 'lerp');
    return nativeValue(['add', a, ['mul', ['sub', b, a], numberTree(this, 'lerp')]]);
  },
  /** The remainder after dividing by `other` (always 0 up to `other`, also for negative values). */
  mod(other) {
    return nativeValue(['mod', this.tree, treeOf(other, 'mod')]);
  },
  /** For a time in seconds: a fraction from 0 to 1 that starts over every `ms` milliseconds. */
  loop(ms) {
    if (typeof ms !== 'number' || !(ms > 0)) {
      throw new TypeError(`Loom: loop() takes a duration in milliseconds above 0, got ${String(ms)}.`);
    }
    return nativeValue(['div', ['mod', ['mul', numberTree(this, 'loop'), 1000], ms], ms]);
  },
  /** A time in seconds as a fraction: 0 at 0 and 1 at `ms` milliseconds, then stays at 1. */
  progress(ms) {
    if (typeof ms !== 'number' || !(ms > 0)) {
      throw new TypeError(`Loom: progress() takes a duration in milliseconds above 0, got ${String(ms)}.`);
    }
    return nativeValue(['clamp', ['div', ['mul', numberTree(this, 'progress'), 1000], ms], 0, 1]);
  },
  /** A fraction as a fade: `from` at 0 down to 0 at 1. */
  fade(from) {
    return nativeValue(['mul', ['sub', 1, numberTree(this, 'fade')], treeOf(from === undefined ? 1 : from, 'fade')]);
  },
  min(other) {
    return nativeValue(['min', this.tree, treeOf(other, 'min')]);
  },
  max(other) {
    return nativeValue(['max', this.tree, treeOf(other, 'max')]);
  },
  clamp(low, high) {
    return nativeValue(['clamp', this.tree, treeOf(low, 'clamp'), treeOf(high, 'clamp')]);
  },
  /** 1 while the value is above `limit`, else 0 (`true`/`false` in `get` and listeners). */
  isAbove(limit) {
    return nativeValue(['above', numberTree(this, 'isAbove'), treeOf(limit, 'isAbove')]);
  },
  isBelow(limit) {
    return nativeValue(['below', numberTree(this, 'isBelow'), treeOf(limit, 'isBelow')]);
  },
  /** Inclusive of both ends, in either order. */
  isBetween(low, high) {
    return nativeValue(['between', numberTree(this, 'isBetween'), treeOf(low, 'isBetween'), treeOf(high, 'isBetween')]);
  },
  and(other) {
    return nativeValue(['and', numberTree(this, 'and'), treeOf(other, 'and')]);
  },
  or(other) {
    return nativeValue(['or', numberTree(this, 'or'), treeOf(other, 'or')]);
  },
  not() {
    return nativeValue(['not', numberTree(this, 'not')]);
  },
  /** `whenTrue` while the value is non-zero (a condition holds), else `whenFalse`: numbers, native values or colors. */
  select(whenTrue, whenFalse) {
    const condition = numberTree(this, 'select');
    const colors = typeof whenTrue === 'string' || typeof whenFalse === 'string' ? colorsOf([whenFalse, whenTrue]) : null;
    if (colors !== null) {
      // A color pair is the condition (0 or 1) mapped to the two colors, so `timing` and `spring` cross-fade them.
      return nativeValue(['interpolateColor', ['select', condition, 1, 0], [0, 1], colors, true, true]);
    }
    return nativeValue(['select', condition, treeOf(whenTrue, 'select'), treeOf(whenFalse, 'select')]);
  },
  /** Moves to each new value over `duration` ms (default 250) along `easing` (default 'easeInOut'), on the UI thread. */
  timing(options) {
    const duration = options != null && options.duration != null ? options.duration : 250;
    if (typeof duration !== 'number' || !(duration >= 0)) {
      throw new TypeError(`Loom: timing() duration is a number of milliseconds, got ${JSON.stringify(duration)}.`);
    }
    const easing = easingOf(options != null && options.easing != null ? options.easing : 'easeInOut');
    return follow(this.tree, input => ['timing', input, duration, easing]);
  },
  /** Springs to each new value from where it is, keeping its speed, on the UI thread. */
  spring(options) {
    const spec = {stiffness: 170, damping: 26, mass: 1, ...(options ?? {})};
    for (const key of ['stiffness', 'mass']) {
      if (typeof spec[key] !== 'number' || !(spec[key] > 0)) {
        throw new TypeError(`Loom: spring() ${key} must be a positive number, got ${JSON.stringify(spec[key])}.`);
      }
    }
    if (typeof spec.damping !== 'number' || !(spec.damping >= 0)) {
      throw new TypeError(`Loom: spring() damping must be a number of 0 or more, got ${JSON.stringify(spec.damping)}.`);
    }
    return follow(this.tree, input => ['spring', input, spec.stiffness, spec.damping, spec.mass]);
  },
  /** The current value, read from native now (a condition reads `true`/`false`; `timing`/`spring` read their target). */
  get() {
    return present(this.tree, evaluate(this.tree, readSource));
  },
  /**
   * Calls `listener(value)` when the value changes, at most once per JavaScript task with the latest value. A condition
   * (`isAbove`...) calls it only when it flips. Returns `{remove()}`.
   */
  addListener(listener) {
    if (typeof listener !== 'function') {
      throw new TypeError(`Loom: addListener() takes a function, got ${String(listener)}.`);
    }
    used = true;
    const id = ++nextWatchId;
    watchers.set(id, {listener, tree: this.tree});
    installWatchHook();
    const ui = manager();
    if (ui != null && typeof ui.loomSourceWatch === 'function') {
      ui.loomSourceWatch(id, this.tree);
    }
    return {
      remove() {
        if (watchers.delete(id)) {
          const native = manager();
          if (native != null && typeof native.loomSourceUnwatch === 'function') {
            native.loomSourceUnwatch(id);
          }
        }
      },
    };
  },
};
proto[IS_NATIVE_VALUE] = true;

const CONDITIONS = new Set(['above', 'below', 'between', 'and', 'or', 'not']);

function numberTree(value, method) {
  if (isColorTree(value.tree)) {
    throw new TypeError(`Loom: ${method}() is called on a native color; it takes a native number.`);
  }
  return value.tree;
}

/** A follower over `tree`: on a color, it follows the color's input, so the colors mix rather than their bits. */
function follow(tree, wrap) {
  if (isColorTree(tree)) {
    const copy = tree.slice();
    copy[1] = wrap(tree[1]);
    return nativeValue(copy);
  }
  return nativeValue(wrap(tree));
}

/** A computed value as JavaScript sees it: a condition as a boolean, a color as a CSS color. */
function present(tree, value) {
  if (Array.isArray(tree) && CONDITIONS.has(tree[0])) {
    return value !== 0;
  }
  if (isColorTree(tree) && typeof value === 'number') {
    return mixColor(value, value, 0);
  }
  return value;
}

function readSource(id, channel) {
  if (id === ENV_SOURCE) {
    return envNow()[channel];
  }
  const ui = manager();
  return ui != null && typeof ui.loomSourceRead === 'function' ? ui.loomSourceRead(id, channel) : 0;
}

let nextWatchId = 0;
const watchers = new Map();
let watchHookInstalled = false;

function installWatchHook() {
  if (watchHookInstalled) {
    return;
  }
  watchHookInstalled = true;
  // Native calls this with [id, value, id, value, ...]: the changes since the last call, oldest first.
  global.__loomSourceChanged = changes => {
    const latest = new Map();
    for (let i = 0; i < changes.length; i += 2) {
      latest.set(changes[i], changes[i + 1]);
    }
    for (const [id, value] of latest) {
      const watcher = watchers.get(id);
      if (watcher !== undefined) {
        watcher.listener(present(watcher.tree, value));
      }
    }
  };
}

function nativeValue(tree) {
  const value = Object.create(proto);
  value.tree = tree;
  return value;
}

/** Two host colors (ARGB) mixed per channel, as a CSS color the style accepts. */
function mixColor(from, to, t) {
  const channel = shift => {
    const a = (from >>> shift) & 255;
    const b = (to >>> shift) & 255;
    return Math.round(a + (b - a) * t);
  };
  return `rgba(${channel(16)}, ${channel(8)}, ${channel(0)}, ${channel(24) / 255})`;
}

/** The value of `tree` now, read from native: what a render writes, so it matches what native shows (0 before a source reports). */
function initialOf(tree) {
  const value = evaluate(tree, readSource);
  return isColorTree(tree) && typeof value === 'number' ? mixColor(value, value, 0) : value;
}

/** `tree` evaluated with `read(sourceId, channel)` for its sources; a color tree gives its host color (ARGB). */
/** The same gradient noise as native (core/LoomSources.cpp), for values read in JavaScript. */
function gradientNoise(x, y) {
  const hash = (i, j) => {
    let h = (Math.imul(i, 374761393) + Math.imul(j, 668265263)) >>> 0;
    h = Math.imul(h ^ (h >>> 13), 1274126177) >>> 0;
    return (h ^ (h >>> 16)) >>> 0;
  };
  const gradient = (i, j, dx, dy) => {
    const angle = (hash(i, j) & 0xffff) * ((2 * Math.PI) / 65536);
    return Math.cos(angle) * dx + Math.sin(angle) * dy;
  };
  const fx = Math.floor(x);
  const fy = Math.floor(y);
  const dx = x - fx;
  const dy = y - fy;
  const fade = t => t * t * t * (t * (t * 6 - 15) + 10);
  const u = fade(dx);
  const v = fade(dy);
  const top = gradient(fx, fy, dx, dy) * (1 - u) + gradient(fx + 1, fy, dx - 1, dy) * u;
  const bottom = gradient(fx, fy + 1, dx, dy - 1) * (1 - u) + gradient(fx + 1, fy + 1, dx - 1, dy - 1) * u;
  return Math.max(-1, Math.min(1, (top * (1 - v) + bottom * v) * Math.SQRT2));
}

function evaluate(tree, read) {
  if (typeof tree === 'number') {
    return tree;
  }
  const arg = i => evaluate(tree[i], read);
  switch (tree[0]) {
    case 'source':
      return tree.link === undefined ? read(tree[1], tree[2]) : tree.link.read();
    case 'above':
      return arg(1) > arg(2) ? 1 : 0;
    case 'below':
      return arg(1) < arg(2) ? 1 : 0;
    case 'between': {
      const x = arg(1);
      const low = arg(2);
      const high = arg(3);
      return x >= Math.min(low, high) && x <= Math.max(low, high) ? 1 : 0;
    }
    case 'and':
      return arg(1) !== 0 && arg(2) !== 0 ? 1 : 0;
    case 'or':
      return arg(1) !== 0 || arg(2) !== 0 ? 1 : 0;
    case 'not':
      return arg(1) !== 0 ? 0 : 1;
    case 'select':
      return arg(1) !== 0 ? arg(2) : arg(3);
    case 'timing':
    case 'spring':
      return arg(1);
    case 'add':
      return arg(1) + arg(2);
    case 'sub':
      return arg(1) - arg(2);
    case 'mul':
      return arg(1) * arg(2);
    case 'div': {
      const divisor = arg(2);
      return divisor === 0 ? 0 : arg(1) / divisor;
    }
    case 'mod': {
      const divisor = arg(2);
      return divisor === 0 ? 0 : arg(1) - divisor * Math.floor(arg(1) / divisor);
    }
    case 'noise':
      return gradientNoise(arg(1), tree.length > 2 ? arg(2) : 0.5);
    case 'min':
      return Math.min(arg(1), arg(2));
    case 'max':
      return Math.max(arg(1), arg(2));
    case 'clamp':
      return Math.min(Math.max(arg(1), arg(2)), Math.max(arg(2), arg(3)));
    case 'interpolateColor':
    case 'interpolate': {
      const x = arg(1);
      const input = tree[2];
      const output = tree[3];
      if (x <= input[0] && tree[4]) {
        return tree[0] === 'interpolateColor' ? mixColor(output[0], output[0], 0) : output[0];
      }
      if (x >= input[input.length - 1] && tree[5]) {
        const last = output[output.length - 1];
        return tree[0] === 'interpolateColor' ? mixColor(last, last, 0) : last;
      }
      let i = 1;
      while (i < input.length - 1 && x > input[i]) {
        i++;
      }
      const span = input[i] - input[i - 1];
      let t = span === 0 ? 0 : (x - input[i - 1]) / span;
      if (tree[6] != null && t > 0 && t < 1) {
        t = bezier(tree[6], t);
      }
      if (tree[0] === 'interpolateColor') {
        return mixColor(output[i - 1], output[i], Math.min(Math.max(t, 0), 1));
      }
      return output[i - 1] + (output[i] - output[i - 1]) * t;
    }
  }
  return 0;
}

// The sources each view produces, by tag: {kind: sourceId} (`syncProducers`, and `attachFromEvent` for a source
// called from a handler the renderer could not see).
const producing = new Map();

/** A source called from an event the renderer did not attach it for: attaches it to the event's view. */
function attachFromEvent(producers, event) {
  let tag = event?.nativeEvent?.target;
  if (typeof tag !== 'number') {
    const target = event?.currentTarget ?? event?.target;
    tag = target?.__nativeTag ?? target?.nativeTag;
    if (typeof tag !== 'number') {
      return;
    }
  }
  let current = producing.get(tag);
  for (let i = 0; i < producers.length; i++) {
    const [kind, id] = producers[i];
    if (current !== undefined && current[kind] === id) {
      continue;
    }
    const ui = manager();
    if (ui == null || typeof ui.loomSourceAttach !== 'function') {
      return;
    }
    if (current === undefined) {
      current = {};
      producing.set(tag, current);
    }
    current[kind] = id;
    ui.loomSourceAttach(tag, id, kind);
  }
}

/** A callable that produces `producers` on the view whose event prop holds it, then runs `handlers`. */
function callable(kind, producers, handlers) {
  const fn = function (event) {
    attachFromEvent(producers, event);
    if (handlers !== null) {
      for (let i = 0; i < handlers.length; i++) {
        handlers[i](event);
      }
    }
  };
  fn[IS_SOURCE] = kind;
  sources.add(fn);
  fn[PRODUCERS] = producers;
  fn[HANDLERS] = handlers;
  fn.with = withHandlers;
  return fn;
}

/**
 * `source.with(...others)`: one event prop for this source and others (`pan.with(gesture)`), or for this source and
 * your own handlers (`scroll.with(e => ...)`). The renderer still attaches the sources when the view mounts.
 */
function withHandlers(...others) {
  const producers = this[PRODUCERS].slice();
  const handlers = this[HANDLERS] === null ? [] : this[HANDLERS].slice();
  for (let i = 0; i < others.length; i++) {
    const other = others[i];
    if (isSource(other)) {
      producers.push(...other[PRODUCERS]);
      if (other[HANDLERS] !== null) {
        handlers.push(...other[HANDLERS]);
      }
    } else if (typeof other === 'function') {
      handlers.push(other);
    } else {
      throw new TypeError(`Loom: .with() takes sources and functions, got ${String(other)}.`);
    }
  }
  return callable(this[IS_SOURCE], producers, handlers.length > 0 ? handlers : null);
}

function source(kind, channels) {
  used = true;
  const id = ++nextSourceId;
  const made = callable(kind, [[kind, id]], null);
  made.id = id;
  for (let i = 0; i < channels.length; i++) {
    made[channels[i]] = nativeValue(['source', id, i]);
  }
  return made;
}

const SOURCE_RESERVED = new Set(['name', 'id', 'channels', 'set', 'read', 'settle', 'halt']);

// The event props a source goes in, one per kind of per-view source: scroll in `onScroll`, pan and gesture in
// `onTouchStart`, pointer in `onPointerMove`, and the prop of every kind a library defines.
const sourceProps = ['onScroll', 'onTouchStart', 'onPointerMove'];
const definedKinds = new Map();
let nextKind = 16;
const KIND_RESERVED = new Set(['name', 'length', 'id', 'with', 'call', 'apply', 'bind', 'toString', 'prototype', 'caller', 'arguments', 'constructor']);

/** The props a source can go in: `onScroll`, `onTouchStart`, `onPointerMove` and the props of the kinds defined with `defineSourceKind`. */
function getSourceProps() {
  return sourceProps;
}

/**
 * A kind of per-view source for a native library: `defineSourceKind('acme.video', {channels: ['time', 'duration'], prop:
 * 'progressSource'})`. `kind.create()` makes a source of it; passed in `prop` of a view, the library's native code gets
 * `attach(tag, source)` (`loom::SourceKind::define`) and publishes into it while the view produces it. Scroll, pan, gesture
 * and pointer sources are kinds defined the same way.
 */
function defineSourceKind(name, options) {
  if (typeof name !== 'string' || name.length === 0 || name.startsWith('loom.')) {
    throw new TypeError(`Loom: defineSourceKind() takes a name like 'vendor.library.kind' ('loom.' is Loom's own), got ${String(name)}.`);
  }
  const channels = options != null ? options.channels : undefined;
  const prop = options != null ? options.prop : undefined;
  if (
    !Array.isArray(channels) || channels.length < 1 || channels.length > 255 ||
    channels.some(n => typeof n !== 'string' || n === '' || KIND_RESERVED.has(n)) || new Set(channels).size !== channels.length
  ) {
    throw new TypeError(
      `Loom: defineSourceKind("${name}") takes channels: 1 to 255 distinct names (not ${[...KIND_RESERVED].join(', ')}), got ${JSON.stringify(channels)}.`,
    );
  }
  if (typeof prop !== 'string' || prop.length === 0) {
    throw new TypeError(`Loom: defineSourceKind("${name}") takes prop: the name of the prop its sources go in, got ${String(prop)}.`);
  }
  const existing = definedKinds.get(name);
  if (existing !== undefined) {
    if (existing.prop !== prop || existing.channels.join() !== channels.join()) {
      throw new Error(`Loom: the source kind "${name}" is already defined with other channels or prop.`);
    }
    return existing;
  }
  used = true;
  const ui = manager();
  const id = ui != null && typeof ui.loomSourceKind === 'function' ? ui.loomSourceKind(name, channels.length) : nextKind++;
  const names = channels.slice();
  const kind = {name, id, channels: names, prop, create: () => source(id, names)};
  definedKinds.set(name, kind);
  if (!sourceProps.includes(prop)) {
    sourceProps.push(prop);
  }
  return kind;
}

/**
 * A source of numbers made by your code or by a native library, found by `name`: `createSource('acme.scene',
 * ['yaw', 'pitch'])`. Each channel is a native value (`source.yaw.mul(2)`) that any prop can follow with no JavaScript
 * per frame; `source.set({yaw: 0.3})` publishes from JavaScript, and a native library publishes the same source with
 * `loom::Source::create(runtime, name, channels)`. The same name is the same source, so use `vendor.library.thing`.
 */
function createSource(name, channels) {
  if (typeof name !== 'string' || name.length === 0) {
    throw new TypeError(`Loom: createSource() takes the source's name first, got ${String(name)}.`);
  }
  const names = typeof channels === 'number' ? Array.from({length: channels}, (_, i) => String(i)) : channels;
  if (!Array.isArray(names) || names.length < 1 || names.length > 255 || names.some(n => typeof n !== 'string' || n === '' || SOURCE_RESERVED.has(n))) {
    throw new TypeError(
      `Loom: createSource("${name}") takes a channel count or 1 to 255 channel names (not ${[...SOURCE_RESERVED].join(', ')}), got ${JSON.stringify(channels)}.`,
    );
  }
  if (new Set(names).size !== names.length) {
    throw new TypeError(`Loom: createSource("${name}") has a channel name twice: ${JSON.stringify(names)}.`);
  }
  used = true;
  const ui = manager();
  const native = ui != null && typeof ui.loomSourceRegister === 'function';
  const id = native ? ui.loomSourceRegister(name, names.length) : ++nextSourceId;
  const index = channel => {
    const at = typeof channel === 'number' ? channel : names.indexOf(channel);
    if (!Number.isInteger(at) || at < 0 || at >= names.length) {
      throw new TypeError(`Loom: source "${name}" has no channel ${JSON.stringify(channel)}; its channels are ${JSON.stringify(names)}.`);
    }
    return at;
  };
  const made = {
    name,
    id,
    channels: names,
    set(channel, value) {
      if (channel !== null && typeof channel === 'object') {
        for (const key in channel) {
          this.set(key, channel[key]);
        }
        return;
      }
      if (typeof value !== 'number' || !Number.isFinite(value)) {
        throw new TypeError(`Loom: source "${name}" takes numbers, got ${String(value)} for ${JSON.stringify(channel)}.`);
      }
      if (native) {
        ui.loomSourceSet(id, index(channel), value);
      }
    },
    /** The channel moves by itself to `to` (or the nearest of `snap`), as a spring from `velocity`. */
    settle(channel, motion) {
      const spec = motion == null ? {} : motion;
      for (const key of ['to', 'velocity', 'stiffness', 'damping', 'mass']) {
        if (spec[key] != null && (typeof spec[key] !== 'number' || !Number.isFinite(spec[key]))) {
          throw new TypeError(`Loom: source "${name}" settle.${key} must be a number, got ${JSON.stringify(spec[key])}.`);
        }
      }
      if (spec.snap != null && (!Array.isArray(spec.snap) || spec.snap.some(n => typeof n !== 'number' || !Number.isFinite(n)))) {
        throw new TypeError(`Loom: source "${name}" settle.snap must be an array of numbers, got ${JSON.stringify(spec.snap)}.`);
      }
      if (native && typeof ui.loomSourceSettle === 'function') {
        ui.loomSourceSettle(id, index(channel), spec);
      }
    },
    /** Stops a settling channel where it is (a new `set` does too). */
    halt(channel) {
      if (native && typeof ui.loomSourceHalt === 'function') {
        ui.loomSourceHalt(id, index(channel));
      }
    },
    read(channel) {
      return native ? ui.loomSourceRead(id, index(channel)) : 0;
    },
  };
  for (let i = 0; i < names.length; i++) {
    made[names[i]] = nativeValue(['source', id, i]);
  }
  return made;
}

/**
 * A native value for a value another library owns (binding/LoomSourceLink.h). `value` is what the library's native side
 * follows it by, `read()` gives the number in JavaScript. While nothing follows it natively, a read stores the number
 * for the views about to be bound to it. `onUnlinked` is called when no library follows `value`: what reads it keeps its
 * first value.
 */
function linkSource(value, read, onUnlinked) {
  used = true;
  const ui = manager();
  const native = ui != null && typeof ui.loomSourceLink === 'function';
  const id = ++nextSourceId;
  const handle = native ? ui.loomSourceLink(id, value) : null;
  if (handle === null) {
    onUnlinked();
  }
  const tree = ['source', id, 0];
  // On the tree, so every expression made from the value keeps the handle, and with it the link. JSON leaves it out.
  tree.link = {
    handle,
    read() {
      const followed = handle !== null ? handle.value : undefined;
      if (followed !== undefined) {
        return followed;
      }
      const now = read();
      if (native) {
        ui.loomSourceSet(id, 0, now);
      }
      return now;
    },
  };
  tree.link.read();
  return nativeValue(tree);
}

/**
 * The expression of a native value as plain data (`{v: 1, e: expression}`), for a native library to compile
 * (`loom::Expression::compile(runtime, spec)` in C++) and read, observe or bind on its own frame loop. Throws for anything that is not a native value; check with `isNativeValue` first.
 */
function toSpec(value) {
  if (!isNativeValue(value)) {
    throw new TypeError(`Loom: toSpec() takes a native value (scroll.y, source.yaw.mul(2)...), got ${String(value)}.`);
  }
  return {v: SPEC_VERSION, e: JSON.parse(JSON.stringify(value.tree))};
}

/**
 * A native value for a prop whose type is `number` (or a color string): the same value, typed as the library asks. It is
 * for TypeScript only; the renderer finds the native value in the prop, whatever the library says its type is.
 */
function asProp(value) {
  if (!isNativeValue(value)) {
    throw new TypeError(`Loom: asProp() takes a native value (scroll.y, source.speed.mul(2)...), got ${String(value)}.`);
  }
  return value;
}

/** A scroll offset source: pass it to a ScrollView (or FlashList, LegendList, FlatList) as `onScroll`. */
function createScrollSource() {
  return source(KIND_SCROLL, ['x', 'y']);
}

/**
 * A pan source: pass it to a View as `onTouchStart`; `x`/`y` are the finger's translation, `active` 1 while down.
 * `release: 'spring'` (or `{stiffness, damping, mass, snapX, snapY}`) springs `x`/`y` natively from the finger's
 * velocity on release, to 0 or to the snap point it was heading for, instead of returning to 0 at once.
 */
function createPanSource(options) {
  const made = source(KIND_PAN, ['x', 'y', 'active', 'vx', 'vy', 'fingers']);
  const release = options != null ? options.release : undefined;
  if (release === 'stay') {
    setRelease(made.id, {stay: true});
  } else if (release != null && release !== 'snap') {
    if (release !== 'spring' && (typeof release !== 'object' || Array.isArray(release))) {
      throw new TypeError(
        `Loom: usePanSource release is 'snap', 'stay', 'spring' or {stiffness, damping, mass, snapX, snapY}, got ${JSON.stringify(release)}.`,
      );
    }
    const spec = release === 'spring' ? {} : release;
    for (const key of ['stiffness', 'damping', 'mass']) {
      if (spec[key] != null && !(typeof spec[key] === 'number' && spec[key] > 0)) {
        throw new TypeError(`Loom: usePanSource release.${key} must be a positive number, got ${JSON.stringify(spec[key])}.`);
      }
    }
    for (const key of ['snapX', 'snapY']) {
      if (spec[key] != null && (!Array.isArray(spec[key]) || spec[key].some(n => typeof n !== 'number' || !Number.isFinite(n)))) {
        throw new TypeError(`Loom: usePanSource release.${key} must be an array of numbers, got ${JSON.stringify(spec[key])}.`);
      }
    }
    setRelease(made.id, spec);
  }
  return made;
}

function setRelease(id, spec) {
  const ui = manager();
  if (ui != null && typeof ui.loomSourceRelease === 'function') {
    ui.loomSourceRelease(id, spec);
  }
}

/**
 * A gesture source: pass it to a View as `onTouchStart` (with a pan source: `pan.with(gesture)`). `scale` is the pinch
 * scale (1 at rest), `rotation` the two-finger rotation in degrees, `focalX`/`focalY` the point between the fingers in
 * the view, `pressed` 1 while a finger is down and `fingers` how many are. They return to rest on release, or with
 * `release: 'stay'` the scale and rotation stay and the next pinch continues from there.
 */
function createGestureSource(options) {
  const made = source(KIND_GESTURE, ['scale', 'rotation', 'focalX', 'focalY', 'pressed', 'fingers']);
  made.scale = made.scale.add(1);
  const release = options != null ? options.release : undefined;
  if (release === 'stay') {
    setRelease(made.id, {stay: true});
  } else if (release != null && release !== 'snap') {
    throw new TypeError(`Loom: useGestureSource release is 'snap' or 'stay', got ${JSON.stringify(release)}.`);
  }
  return made;
}

/**
 * A pointer source (mouse, trackpad, stylus hover): pass it to a View as `onPointerMove`. `x`/`y` are the pointer in
 * the view, `inside` 1 while it is over the view.
 */
function createPointerSource() {
  return source(KIND_POINTER, ['x', 'y', 'inside']);
}

/** The keyboard: `height` in points over the window bottom, `progress` from 0 (hidden) to 1 (shown). */
const keyboardHeight = nativeValue(['source', KEYBOARD_SOURCE, 0]);
const keyboardProgress = nativeValue(['source', KEYBOARD_SOURCE, 1]);
const keyboard = {
  get height() {
    used = true;
    return keyboardHeight;
  },
  get progress() {
    used = true;
    return keyboardProgress;
  },
};

const ENV_CHANNELS = {
  'safe-area-inset-top': 0,
  'safe-area-inset-right': 1,
  'safe-area-inset-bottom': 2,
  'safe-area-inset-left': 3,
};
const envValues = new Map();

/** The window's current env values, read from native (safe area insets top, right, bottom, left; keyboard). */
function envNow() {
  const ui = manager();
  const values = ui != null && typeof ui.loomEnv === 'function' ? ui.loomEnv() : null;
  return Array.isArray(values) ? values : [0, 0, 0, 0, 0];
}

/**
 * An `env()` value as a read-only native value: `'safe-area-inset-top' | '-right' | '-bottom' | '-left'` or
 * `'keyboard-inset-height'`. It drives opacity and transforms natively like any source and starts at the current value.
 */
function useEnv(name) {
  used = true;
  if (name === 'keyboard-inset-height') {
    return keyboardHeight;
  }
  const channel = ENV_CHANNELS[name];
  if (channel === undefined) {
    throw new TypeError(
      `Loom: useEnv() takes one of ${[...Object.keys(ENV_CHANNELS), 'keyboard-inset-height'].join(', ')}, ` +
        `got ${JSON.stringify(name)}.`,
    );
  }
  let value = envValues.get(channel);
  if (value === undefined) {
    value = nativeValue(['source', ENV_SOURCE, channel]);
    envValues.set(channel, value);
  }
  return value;
}

function markUsed() {
  used = true;
}

function isUsed() {
  return used;
}

function manager() {
  return global.nativeFabricUIManager;
}

/** The degrees of a rotate value (`'45deg'`, `'1rad'`, 45), or null. */
function degrees(value) {
  if (typeof value === 'number') {
    return value;
  }
  if (typeof value === 'string') {
    const match = /^(-?[\d.]+)(deg|rad)$/.exec(value.trim());
    if (match !== null) {
      const n = parseFloat(match[1]);
      return match[2] === 'rad' ? (n * 180) / Math.PI : n;
    }
  }
  return null;
}

/**
 * Splits a transform holding native values into the native spec (`[[op, tree]]`, static operations as constants) and
 * the transform to render first. Throws a TypeError naming the problem for an operation that cannot be native.
 */
function splitTransform(transform, where) {
  const spec = [];
  const initial = [];
  for (let i = 0; i < transform.length; i++) {
    const item = transform[i];
    const op = item != null && typeof item === 'object' ? Object.keys(item)[0] : undefined;
    const value = op !== undefined ? item[op] : undefined;
    if (op === undefined || !TRANSFORM_OPS.has(op)) {
      throw new TypeError(
        `Loom: ${where} has a transform with native values, so every operation in it runs natively, but ` +
          `${JSON.stringify(item)} cannot: only ${[...TRANSFORM_OPS].join(', ')} can. Move it to a parent view.`,
      );
    }
    if (isNativeValue(value)) {
      if (isColorTree(value.tree)) {
        throw new TypeError(`Loom: ${where} has transform ${op} set to a native color; it takes a number.`);
      }
      spec.push([op, value.tree]);
      const start = initialOf(value.tree);
      initial.push({[op]: DEGREE_OPS.has(op) ? `${start}deg` : start});
      continue;
    }
    const constant = DEGREE_OPS.has(op) ? degrees(value) : value;
    if (typeof constant !== 'number' || !Number.isFinite(constant)) {
      throw new TypeError(`Loom: ${where} has transform ${op}: ${JSON.stringify(value)}, which is not a number.`);
    }
    spec.push([op, constant]);
    initial.push(item);
  }
  return {spec, initial};
}

/**
 * A key a native value can drive, or a TypeError message: paint (written in the UI frame) or a layout length (laid
 * out again on the worker).
 */
function checkKey(key, where, tree) {
  if (isColorKey(key)) {
    if (!isColorTree(tree)) {
      throw new TypeError(
        `Loom: ${where} sets "${key}" to a native number. A color takes value.interpolate(inputs, ['#fff', '#000']).`,
      );
    }
    return;
  }
  if (isColorTree(tree)) {
    throw new TypeError(`Loom: ${where} sets "${key}" to a native color; it takes a number.`);
  }
  if (!isNumberKey(key)) {
    throw new TypeError(
      `Loom: ${where} sets style "${key}" to a native value. Native values drive opacity, colors, border radii, ` +
        `shadows, transform (${[...TRANSFORM_OPS].join(', ')}) and layout lengths (width, padding, top, flex...); ` +
        `"${key}" cannot follow one.`,
    );
  }
}

/** Sends the view's native spec when it changed; `json` null unbinds. */
function syncBinding(instance, spec) {
  const json = spec === null ? null : JSON.stringify(spec);
  if (json === (instance.loomSourceJson ?? null)) {
    return;
  }
  instance.loomSourceJson = json;
  const ui = manager();
  if (ui == null || typeof ui.loomSourceBind !== 'function') {
    return; // stock renderer: the first-frame values stay
  }
  if (spec === null) {
    ui.loomSourceUnbind(instance.nativeTag);
  } else {
    ui.loomSourceBind(instance.nativeTag, spec);
  }
}

/** Makes the view produce `producers` ({kind: sourceId}), or nothing (null): attaches and detaches what changed. */
function syncProducers(instance, producers) {
  const previous = instance.loomSourceIds ?? null;
  if (previous === null && producers === null) {
    return;
  }
  instance.loomSourceIds = producers;
  if (producers === null) {
    producing.delete(instance.nativeTag);
  } else {
    producing.set(instance.nativeTag, {...producers});
  }
  const ui = manager();
  if (ui == null || typeof ui.loomSourceAttach !== 'function') {
    return;
  }
  if (previous !== null) {
    for (const kind in previous) {
      if (producers === null || producers[kind] === undefined) {
        ui.loomSourceDetach(instance.nativeTag, Number(kind));
      }
    }
  }
  if (producers !== null) {
    for (const kind in producers) {
      if (previous === null || previous[kind] !== producers[kind]) {
        ui.loomSourceAttach(instance.nativeTag, producers[kind], Number(kind));
      }
    }
  }
}

function dispose(instance, viewDeleted) {
  if (viewDeleted === true) {
    instance.loomSourceJson = null;
    instance.loomSourceIds = null;
    producing.delete(instance.nativeTag);
    return; // native dropped everything with the node
  }
  syncBinding(instance, null);
  syncProducers(instance, null);
}

/** Smooth noise in -1 to 1 of a number or two (`noise(clock.multiply(0.8))`), evaluated natively each frame. */
function noise(x, y) {
  return y === undefined ? nativeValue(['noise', treeOf(x, 'noise')]) : nativeValue(['noise', treeOf(x, 'noise'), treeOf(y, 'noise')]);
}

module.exports = {
  noise,
  nativeValue,
  createSource,
  defineSourceKind,
  getSourceProps,
  toSpec,
  linkSource,
  asProp,
  IS_SOURCE,
  KIND_SCROLL,
  KIND_PAN,
  KIND_GESTURE,
  KIND_POINTER,
  setSignalOperand,
  isNativeValue,
  isSource,
  isPureSource,
  producersOf,
  initialOf,
  createScrollSource,
  createPanSource,
  createGestureSource,
  createPointerSource,
  keyboard,
  useEnv,
  markUsed,
  isUsed,
  splitTransform,
  checkKey,
  syncBinding,
  syncProducers,
  dispose,
};
