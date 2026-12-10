/**
 * The `paint` prop: a draw list for a View, drawn natively behind and in front of its children (core/LoomPaint.cpp).
 *
 *   <View paint={paint(({w, h}) => [
 *     bleed(24),
 *     roundRect({w, h, radius: 16, fill: '#161a22', shadow: {color: '#61dafb', blur: 24}}),
 *     above([circle({x: touch.x, y: touch.y, radius: 20, fill: color('#61dafb').alpha(0.4)})]),
 *   ])} />
 *
 * The function runs once per render and returns the list. Every number and color in it may be a native value (a
 * source, `size`, `clock`, a touch value, a Loom signal), which the UI thread evaluates each frame with no JavaScript.
 */
'use strict';

const Sources = require('./LoomSources');
const {isSignal} = require('./LoomSignals');
const RNContract = require('./LoomRNContract');
const {callNativeFunction, onNativeEvent} = require('./LoomExtensions');

const {nativeValue, isNativeValue} = Sources;
const SIGNAL_BASE = 0x80000000;
const MAX_BLEED = 512;

const IS_COLOR = Symbol.for('react-native-loom.paintColor');
const IS_GRADIENT = Symbol.for('react-native-loom.paintGradient');
const IS_ITEM = Symbol.for('react-native-loom.paintItem');
const IS_LIST = Symbol.for('react-native-loom.paintList');

function fail(what, value) {
  let shown;
  try {
    shown = typeof value === 'function' ? 'a function' : JSON.stringify(value);
  } catch {
    shown = String(value);
  }
  throw new TypeError(`Loom paint: ${what}, got ${shown === undefined ? String(value) : shown}.`);
}

function manager() {
  return global.nativeFabricUIManager;
}

// ---- Signals ----------------------------------------------------------------------------------------------------

const signalIds = new WeakMap();
let nextSignalId = 0x10000000;

function pushSignal(id, value) {
  const ui = manager();
  if (ui != null && typeof ui.loomSourceSignalSet === 'function') {
    ui.loomSourceSignalSet(id, typeof value === 'boolean' ? (value ? 1 : 0) : Number(value));
  }
}

/** The native source a signal's number is read as: pushed once now and on every change. */
function signalSource(signal) {
  let id = signalIds.get(signal);
  if (id === undefined) {
    id = typeof signal.signalId === 'number' ? signal.signalId : ++nextSignalId;
    signalIds.set(signal, id);
    const current = signal.peek();
    if (typeof current !== 'number' && typeof current !== 'boolean') {
      fail('a signal used in a paint holds a number (or a boolean)', current);
    }
    pushSignal(id, current);
    signal.subscribe(value => pushSignal(id, value));
  }
  return ['source', SIGNAL_BASE + id, 0];
}

Sources.setSignalOperand(value => (isSignal(value) ? signalSource(value) : null));

// ---- Values -----------------------------------------------------------------------------------------------------

/** A number, a native number or a signal of a number, as the tree native evaluates. */
function num(value, what) {
  if (typeof value === 'number') {
    if (!Number.isFinite(value)) {
      fail(`${what} must be a finite number`, value);
    }
    return value;
  }
  if (isNativeValue(value)) {
    if (Array.isArray(value.tree) && value.tree[0] === 'interpolateColor') {
      fail(`${what} takes a number, not a native color`, 'a native color');
    }
    return value.tree;
  }
  if (isSignal(value)) {
    return signalSource(value);
  }
  if (typeof value === 'boolean') {
    return value ? 1 : 0;
  }
  return fail(`${what} must be a number or a native number`, value);
}

function optionalNum(value, what, fallback) {
  return value === undefined || value === null ? fallback : num(value, what);
}

/** A color: a CSS color string, a processed host color, `color()`, or a native color. */
function colorOf(value, what) {
  if (value !== null && typeof value === 'object' && value[IS_COLOR] === true) {
    return value.tree;
  }
  if (isNativeValue(value)) {
    if (!Array.isArray(value.tree) || value.tree[0] !== 'interpolateColor') {
      fail(`${what} must be a color, not a native number`, 'a native number');
    }
    return value.tree;
  }
  if (typeof value === 'number') {
    return value;
  }
  if (typeof value === 'string') {
    const processed = RNContract.processColor(value);
    if (typeof processed !== 'number') {
      fail(`${what} is not a color`, value);
    }
    return processed;
  }
  return fail(`${what} must be a color`, value);
}

function pair(value, what) {
  if (!Array.isArray(value) || value.length !== 2) {
    fail(`${what} must be [x, y]`, value);
  }
  return [num(value[0], what), num(value[1], what)];
}

function stopsOf(stops, what) {
  if (!Array.isArray(stops) || stops.length < 1) {
    fail(`${what} needs one or more stops`, stops);
  }
  return stops.map((stop, index) => {
    if (Array.isArray(stop) && stop.length === 2 && !(typeof stop[0] === 'string')) {
      return [num(stop[0], `${what} stop position`), colorOf(stop[1], `${what} stop color`)];
    }
    const position = stops.length === 1 ? 0 : index / (stops.length - 1);
    return [position, colorOf(stop, `${what} stop`)];
  });
}

/** `color('#fff').alpha(0.4)`: a color whose alpha is a number or a native number. */
function color(value) {
  const tree = colorOf(value, 'color()');
  const make = t => {
    const out = {
      [IS_COLOR]: true,
      tree: t,
      alpha(amount) {
        return make(['alpha', t, num(amount, 'alpha()')]);
      },
      mix(other, amount) {
        return make(['mix', t, colorOf(other, 'mix()'), num(amount, 'mix()')]);
      },
    };
    return out;
  };
  return make(tree);
}

function linear(from, to, stops) {
  return {[IS_GRADIENT]: true, spec: {g: 'linear', from: pair(from, 'linear() from'), to: pair(to, 'linear() to'), stops: stopsOf(stops, 'linear()')}};
}

function radial(center, radius, stops) {
  return {[IS_GRADIENT]: true, spec: {g: 'radial', center: pair(center, 'radial() center'), radius: num(radius, 'radial() radius'), stops: stopsOf(stops, 'radial()')}};
}

/** `start` is in degrees, clockwise from 3 o'clock. */
function sweep(center, stops, start) {
  return {[IS_GRADIENT]: true, spec: {g: 'sweep', center: pair(center, 'sweep() center'), start: optionalNum(start, 'sweep() start', 0), stops: stopsOf(stops, 'sweep()')}};
}

function paintOf(value, what) {
  if (value !== null && typeof value === 'object' && value[IS_GRADIENT] === true) {
    return value.spec;
  }
  return colorOf(value, what);
}

// ---- Items ------------------------------------------------------------------------------------------------------

const BLENDS = {normal: true, plus: true, screen: true, multiply: true};
const CAPS = {butt: true, round: true, square: true};
const JOINS = {miter: true, round: true, bevel: true};

function styleOf(options, shape, filled) {
  const out = {};
  if (options.fill != null) {
    if (!filled) {
      fail(`${shape}() has no fill (it is only stroked)`, options.fill);
    }
    out.fill = paintOf(options.fill, `${shape}() fill`);
  }
  if (options.stroke != null) {
    const stroke = options.stroke;
    if (typeof stroke !== 'object' || stroke === null || Array.isArray(stroke) || (stroke.color == null && stroke.paint == null)) {
      fail(`${shape}() stroke must be {color, width}`, stroke);
    }
    if (stroke.cap !== undefined && CAPS[stroke.cap] !== true) {
      fail(`${shape}() stroke cap is butt, round or square`, stroke.cap);
    }
    if (stroke.join !== undefined && JOINS[stroke.join] !== true) {
      fail(`${shape}() stroke join is miter, round or bevel`, stroke.join);
    }
    out.stroke = {
      paint: paintOf(stroke.color != null ? stroke.color : stroke.paint, `${shape}() stroke color`),
      width: optionalNum(stroke.width, `${shape}() stroke width`, 1),
      cap: stroke.cap,
      join: stroke.join,
    };
  }
  if (options.shadow != null) {
    const shadow = options.shadow;
    if (typeof shadow !== 'object' || shadow === null || shadow.color == null || shadow.blur == null) {
      fail(`${shape}() shadow must be {color, blur}`, shadow);
    }
    out.shadow = {
      color: colorOf(shadow.color, `${shape}() shadow color`),
      blur: num(shadow.blur, `${shape}() shadow blur`),
      dx: optionalNum(shadow.dx, `${shape}() shadow dx`, 0),
      dy: optionalNum(shadow.dy, `${shape}() shadow dy`, 0),
    };
  }
  if (options.opacity !== undefined) {
    out.opacity = num(options.opacity, `${shape}() opacity`);
  }
  if (options.blend !== undefined) {
    if (BLENDS[options.blend] !== true) {
      fail(`${shape}() blend is normal, plus, screen or multiply`, options.blend);
    }
    out.blend = options.blend;
  }
  return out;
}

function checkOptions(options, shape) {
  if (options === null || typeof options !== 'object' || Array.isArray(options)) {
    fail(`${shape}() takes an options object`, options);
  }
}

function box(shape, filled) {
  return options => {
    checkOptions(options, shape);
    const out = {
      [IS_ITEM]: true,
      t: shape,
      x: optionalNum(options.x, `${shape}() x`, 0),
      y: optionalNum(options.y, `${shape}() y`, 0),
      w: num(options.w, `${shape}() w`),
      h: num(options.h, `${shape}() h`),
      ...styleOf(options, shape, filled),
      ...hitOf(options, shape),
    };
    if (options.radius !== undefined && shape === 'roundRect') {
      out.radius = Array.isArray(options.radius)
        ? options.radius.map(r => num(r, 'roundRect() radius'))
        : num(options.radius, 'roundRect() radius');
      if (Array.isArray(out.radius) && out.radius.length !== 4) {
        fail('roundRect() radius is a number or [topLeft, topRight, bottomRight, bottomLeft]', options.radius);
      }
    }
    return out;
  };
}

// ---- Press handlers ------------------------------------------------------------------------------------------------

const HANDLERS = Symbol.for('react-native-loom.paintHandlers');
const HANDLER_KEYS = ['onPressIn', 'onPressOut', 'onPress'];
let nextHit = 0;
let hitsInstalled = false;
/** hit id -> the handlers object, held weakly: the program that holds it is what keeps it alive. */
const hitHandlers = new Map();

function installHits() {
  if (hitsInstalled) {
    return;
  }
  if (typeof global.nativeFabricUIManager?.loomCall !== 'function') {
    return;
  }
  hitsInstalled = true;
  callNativeFunction('loom.paint.watchHits');
  onNativeEvent('loom.paint.hit', (kind, ids, x, y) => {
    for (const id of ids) {
      const held = hitHandlers.get(id);
      const handlers = held === undefined ? undefined : typeof WeakRef === 'function' ? held.deref() : held;
      if (handlers === undefined) {
        hitHandlers.delete(id);
        continue;
      }
      const handler = handlers[HANDLER_KEYS[kind]];
      if (handler !== undefined) {
        handler({x, y});
      }
    }
  });
}

/** `{hit, [HANDLERS]}` for the press handlers in `options` (`onPressIn`, `onPressOut`, `onPress`), or nothing. */
function hitOf(options, shape) {
  let handlers;
  for (const key of HANDLER_KEYS) {
    const handler = options[key];
    if (handler === undefined || handler === null) {
      continue;
    }
    if (typeof handler !== 'function') {
      fail(`${shape}() ${key} is a function`, handler);
    }
    handlers = handlers || {};
    handlers[key] = handler;
  }
  if (handlers === undefined) {
    return {};
  }
  const id = ++nextHit;
  hitHandlers.set(id, typeof WeakRef === 'function' ? new WeakRef(handlers) : handlers);
  installHits();
  return {hit: id, [HANDLERS]: handlers};
}

/** Keeps the handlers of every item in `items` alive with the program. */
function collectHandlers(items, out) {
  for (const item of items) {
    if (item[HANDLERS] !== undefined) {
      out.push(item[HANDLERS]);
    }
    if (Array.isArray(item.items)) {
      collectHandlers(item.items, out);
    }
  }
  return out;
}

const rect = box('rect', true);
const roundRect = box('roundRect', true);
const oval = box('oval', true);

function circle(options) {
  checkOptions(options, 'circle');
  return {
    [IS_ITEM]: true,
    t: 'circle',
    x: optionalNum(options.x, 'circle() x', 0),
    y: optionalNum(options.y, 'circle() y', 0),
    radius: num(options.radius, 'circle() radius'),
    ...styleOf(options, 'circle', true),
    ...hitOf(options, 'circle'),
  };
}

function line(options) {
  checkOptions(options, 'line');
  return {
    [IS_ITEM]: true,
    t: 'line',
    x0: num(options.x0, 'line() x0'),
    y0: num(options.y0, 'line() y0'),
    x1: num(options.x1, 'line() x1'),
    y1: num(options.y1, 'line() y1'),
    ...styleOf(options, 'line', false),
    ...hitOf(options, 'line'),
  };
}

/** Angles are degrees, clockwise from 3 o'clock; `center: true` closes the sweep through the center (a pie slice). */
function arc(options) {
  checkOptions(options, 'arc');
  return {
    [IS_ITEM]: true,
    t: 'arc',
    x: optionalNum(options.x, 'arc() x', 0),
    y: optionalNum(options.y, 'arc() y', 0),
    radius: num(options.radius, 'arc() radius'),
    start: optionalNum(options.start, 'arc() start', 0),
    sweep: optionalNum(options.sweep, 'arc() sweep', 360),
    center: options.center === true,
    ...styleOf(options, 'arc', true),
    ...hitOf(options, 'arc'),
  };
}

const COMMAND_ARGS = {M: 2, L: 2, H: 1, V: 1, Q: 4, C: 6, S: 4, T: 2, A: 7, Z: 0};

/** An elliptical arc from (x0, y0) as cubic segments (SVG's endpoint parameterization). */
function arcToCubics(x0, y0, rxIn, ryIn, rotation, largeArc, sweep, x, y, out) {
  let rx = Math.abs(rxIn);
  let ry = Math.abs(ryIn);
  if (rx === 0 || ry === 0 || (x0 === x && y0 === y)) {
    if (x0 !== x || y0 !== y) {
      out.push(['L', x, y]);
    }
    return;
  }
  const phi = (rotation * Math.PI) / 180;
  const cosPhi = Math.cos(phi);
  const sinPhi = Math.sin(phi);
  const dx = (x0 - x) / 2;
  const dy = (y0 - y) / 2;
  const x1p = cosPhi * dx + sinPhi * dy;
  const y1p = -sinPhi * dx + cosPhi * dy;
  const lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
  if (lambda > 1) {
    const root = Math.sqrt(lambda);
    rx *= root;
    ry *= root;
  }
  const numerator = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
  const denominator = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
  const factor = (largeArc === sweep ? -1 : 1) * Math.sqrt(Math.max(0, numerator / denominator));
  const cxp = (factor * rx * y1p) / ry;
  const cyp = (-factor * ry * x1p) / rx;
  const cx = cosPhi * cxp - sinPhi * cyp + (x0 + x) / 2;
  const cy = sinPhi * cxp + cosPhi * cyp + (y0 + y) / 2;
  const angle = (ux, uy, vx, vy) => {
    const sign = ux * vy - uy * vx < 0 ? -1 : 1;
    const dot = (ux * vx + uy * vy) / (Math.hypot(ux, uy) * Math.hypot(vx, vy));
    return sign * Math.acos(Math.max(-1, Math.min(1, dot)));
  };
  const theta = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
  let delta = angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
  if (!sweep && delta > 0) {
    delta -= 2 * Math.PI;
  } else if (sweep && delta < 0) {
    delta += 2 * Math.PI;
  }
  const pieces = Math.max(1, Math.ceil(Math.abs(delta) / (Math.PI / 2) - 1e-9));
  const step = delta / pieces;
  const k = (4 / 3) * Math.tan(step / 4);
  for (let i = 0; i < pieces; i++) {
    const a0 = theta + i * step;
    const a1 = a0 + step;
    const point = a => [
      cx + rx * Math.cos(a) * cosPhi - ry * Math.sin(a) * sinPhi,
      cy + rx * Math.cos(a) * sinPhi + ry * Math.sin(a) * cosPhi,
    ];
    const tangent = a => [-rx * Math.sin(a) * cosPhi - ry * Math.cos(a) * sinPhi, -rx * Math.sin(a) * sinPhi + ry * Math.cos(a) * cosPhi];
    const p0 = point(a0);
    const p3 = i === pieces - 1 ? [x, y] : point(a1);
    const t0 = tangent(a0);
    const t1 = tangent(a1);
    out.push(['C', p0[0] + k * t0[0], p0[1] + k * t0[1], p3[0] - k * t1[0], p3[1] - k * t1[1], p3[0], p3[1]]);
  }
}


/** An SVG path string (M L H V Q C S T Z, absolute or relative) as segments. */
function parsePathData(data) {
  const tokens = data.match(/[a-zA-Z]|-?\d*\.?\d+(?:e[-+]?\d+)?/g) || [];
  const out = [];
  let i = 0;
  let cx = 0;
  let cy = 0;
  let sx = 0;
  let sy = 0;
  // The last curve's control point and kind, for S and T to reflect.
  let px = 0;
  let py = 0;
  let last = '';
  let command = '';
  while (i < tokens.length) {
    if (/[a-zA-Z]/.test(tokens[i])) {
      command = tokens[i++];
    } else if (command === '') {
      fail('a path string must start with a command', data);
    }
    const upper = command.toUpperCase();
    const relative = command !== upper;
    if (COMMAND_ARGS[upper] === undefined) {
      fail(`a path string supports M L H V Q C S T A Z, got ${command}`, data);
    }
    const count = COMMAND_ARGS[upper];
    const args = [];
    for (let k = 0; k < count; k++) {
      const value = Number(tokens[i++]);
      if (!Number.isFinite(value)) {
        fail('a path string has a missing number', data);
      }
      args.push(value);
    }
    const ox = relative ? cx : 0;
    const oy = relative ? cy : 0;
    switch (upper) {
      case 'M':
        cx = sx = args[0] + ox;
        cy = sy = args[1] + oy;
        out.push(['M', cx, cy]);
        command = relative ? 'l' : 'L';
        break;
      case 'L':
        cx = args[0] + ox;
        cy = args[1] + oy;
        out.push(['L', cx, cy]);
        break;
      case 'H':
        cx = args[0] + ox;
        out.push(['L', cx, cy]);
        break;
      case 'V':
        cy = args[0] + oy;
        out.push(['L', cx, cy]);
        break;
      case 'Q':
        out.push(['Q', args[0] + ox, args[1] + oy, args[2] + ox, args[3] + oy]);
        px = args[0] + ox;
        py = args[1] + oy;
        cx = args[2] + ox;
        cy = args[3] + oy;
        break;
      case 'C':
        out.push(['C', args[0] + ox, args[1] + oy, args[2] + ox, args[3] + oy, args[4] + ox, args[5] + oy]);
        px = args[2] + ox;
        py = args[3] + oy;
        cx = args[4] + ox;
        cy = args[5] + oy;
        break;
      case 'S': {
        const x1 = last === 'C' || last === 'S' ? 2 * cx - px : cx;
        const y1 = last === 'C' || last === 'S' ? 2 * cy - py : cy;
        out.push(['C', x1, y1, args[0] + ox, args[1] + oy, args[2] + ox, args[3] + oy]);
        px = args[0] + ox;
        py = args[1] + oy;
        cx = args[2] + ox;
        cy = args[3] + oy;
        break;
      }
      case 'T': {
        const x1 = last === 'Q' || last === 'T' ? 2 * cx - px : cx;
        const y1 = last === 'Q' || last === 'T' ? 2 * cy - py : cy;
        out.push(['Q', x1, y1, args[0] + ox, args[1] + oy]);
        px = x1;
        py = y1;
        cx = args[0] + ox;
        cy = args[1] + oy;
        break;
      }
      case 'A': {
        const x = args[5] + ox;
        const y = args[6] + oy;
        arcToCubics(cx, cy, args[0], args[1], args[2], args[3] !== 0, args[4] !== 0, x, y, out);
        cx = x;
        cy = y;
        break;
      }
      default:
        out.push(['Z']);
        cx = sx;
        cy = sy;
        break;
    }
    last = upper;
    if (count === 0 && i < tokens.length && !/[a-zA-Z]/.test(tokens[i])) {
      fail('a path string has numbers after Z', data);
    }
  }
  return out;
}

/** `d` is an SVG path string or segments `['M', x, y]`, `['L', x, y]`, `['Q', cx, cy, x, y]`, `['C', ...]`, `['Z']`. */
function path(options) {
  checkOptions(options, 'path');
  const source = typeof options.d === 'string' ? parsePathData(options.d) : options.d;
  if (!Array.isArray(source)) {
    fail('path() needs d, an SVG path string or an array of segments', options.d);
  }
  const d = source.map(segment => {
    if (!Array.isArray(segment) || typeof segment[0] !== 'string' || COMMAND_ARGS[segment[0]] === undefined || segment[0] === 'H' || segment[0] === 'V' || segment[0] === 'S' || segment[0] === 'T' || segment[0] === 'A') {
      fail('a path segment is [M|L|Q|C|Z, ...numbers]', segment);
    }
    if (segment.length !== COMMAND_ARGS[segment[0]] + 1) {
      fail(`a path ${segment[0]} segment takes ${COMMAND_ARGS[segment[0]]} numbers`, segment);
    }
    return [segment[0], ...segment.slice(1).map(n => num(n, 'path() coordinate'))];
  });
  if (options.rule !== undefined && options.rule !== 'nonzero' && options.rule !== 'evenodd') {
    fail("path() rule is 'nonzero' or 'evenodd'", options.rule);
  }
  const out = {[IS_ITEM]: true, t: 'path', d, rule: options.rule, ...styleOf(options, 'path', true), ...hitOf(options, 'path')};
  if (options.trim !== undefined) {
    if (!Array.isArray(options.trim) || options.trim.length !== 2) {
      fail('path() trim is [start, end], fractions of the path length', options.trim);
    }
    out.trim = [num(options.trim[0], 'path() trim start'), num(options.trim[1], 'path() trim end')];
  }
  if (options.dash !== undefined) {
    if (!Array.isArray(options.dash) || options.dash.length === 0) {
      fail('path() dash is [on, off, ...] lengths', options.dash);
    }
    out.dash = options.dash.map(length => num(length, 'path() dash'));
  }
  if (options.dashOffset !== undefined) {
    out.dashOffset = num(options.dashOffset, 'path() dashOffset');
  }
  return out;
}

const ALIGNS = {left: true, center: true, right: true};
const MAX_TEXT = 512;

/**
 * `text({x, y, text, size, weight, align, family, fill, stroke})`: one line of text with its baseline at `y`, drawn
 * from the font's outlines, so it takes gradients, strokes, shadows and native values like any shape. `align` is the
 * side of `x` the text sits on. It does not wrap or truncate; use a `Text` view for that.
 */
function text(options) {
  checkOptions(options, 'text');
  if (typeof options.text !== 'string') {
    fail('text() takes the string to draw as text', options.text);
  }
  if (options.text.length > MAX_TEXT) {
    fail(`text() draws up to ${MAX_TEXT} characters`, options.text.length);
  }
  if (options.align !== undefined && ALIGNS[options.align] !== true) {
    fail('text() align is left, center or right', options.align);
  }
  if (options.family !== undefined && typeof options.family !== 'string') {
    fail('text() family is a font family name', options.family);
  }
  const style = styleOf(options, 'text', true);
  if (style.fill === undefined && style.stroke === undefined) {
    style.fill = -16777216;
  }
  return {
    [IS_ITEM]: true,
    t: 'text',
    x: optionalNum(options.x, 'text() x', 0),
    y: optionalNum(options.y, 'text() y', 0),
    size: optionalNum(options.size, 'text() size', 14),
    weight: optionalNum(options.weight, 'text() weight', 400),
    align: options.align,
    family: options.family,
    text: options.text,
    ...style,
  };
}

function flatten(value, out, what) {
  if (value === undefined || value === null || value === false) {
    return out;
  }
  if (Array.isArray(value)) {
    for (let i = 0; i < value.length; i++) {
      flatten(value[i], out, what);
    }
    return out;
  }
  if (typeof value !== 'object' || value[IS_ITEM] !== true) {
    fail(`${what} holds shapes (rect, roundRect, circle, oval, line, arc, path, text, group, each), bleed() and above()`, value);
  }
  out.push(value);
  return out;
}

function clipOf(value) {
  if (value === undefined) {
    return undefined;
  }
  if (value === null || typeof value !== 'object' || value[IS_ITEM] !== true || (value.t !== 'rect' && value.t !== 'roundRect' && value.t !== 'circle')) {
    fail('group() clip is a rect(), roundRect() or circle()', value);
  }
  const {fill, stroke, shadow, opacity, blend, ...geometry} = value;
  return geometry;
}

/** `group({alpha, translate, scale, rotate, rotateX, rotateY, origin, clip}, items)`: items drawn together under one transform and alpha. */
function group(options, items) {
  checkOptions(options, 'group');
  const out = {[IS_ITEM]: true, t: 'group', items: flatten(items, [], 'group()'), ...hitOf(options, 'group')};
  if (options.alpha !== undefined) {
    out.alpha = num(options.alpha, 'group() alpha');
  }
  if (options.translate !== undefined) {
    out.translate = pair(options.translate, 'group() translate');
  }
  if (options.scale !== undefined) {
    out.scale = Array.isArray(options.scale) ? pair(options.scale, 'group() scale') : num(options.scale, 'group() scale');
  }
  if (options.rotate !== undefined) {
    out.rotate = num(options.rotate, 'group() rotate');
  }
  if (options.rotateX !== undefined) {
    out.rotateX = num(options.rotateX, 'group() rotateX');
  }
  if (options.rotateY !== undefined) {
    out.rotateY = num(options.rotateY, 'group() rotateY');
  }
  if (options.origin !== undefined) {
    out.origin = pair(options.origin, 'group() origin');
  }
  const clip = clipOf(options.clip);
  if (clip !== undefined) {
    out.clip = clip;
  }
  return out;
}

const ITEM_FIELDS = ['x', 'y', 'age', 'index', 'count'];

/** `each(touch.taps, tap => circle({x: tap.x, y: tap.y, ...}))`: the body is drawn once per entry of the list. */
function each(list, build) {
  if (list === null || typeof list !== 'object' || list[IS_LIST] !== true) {
    fail('each() takes touch.taps or touch.trail', list);
  }
  if (typeof build !== 'function') {
    fail('each() takes a function that returns the shapes for one entry', build);
  }
  const entry = {};
  for (const field of ITEM_FIELDS) {
    entry[field] = nativeValue(['item', field]);
  }
  const out = {[IS_ITEM]: true, t: 'each', list: list.list, max: list.limit, life: list.lifetime, items: flatten(build(entry), [], 'each()')};
  return out;
}

function listOf(name, limit, lifetime) {
  const make = (max, life) => ({
    [IS_LIST]: true,
    list: name,
    limit: max,
    lifetime: life,
    /** The most entries drawn, newest first. */
    max(n) {
      if (!Number.isInteger(n) || n < 1) {
        fail(`${name}.max() takes a whole number above 0`, n);
      }
      return make(n, life);
    },
    /** How long an entry stays in the list, in ms; its `age` runs from 0 to this, then it is gone. */
    life(ms) {
      if (typeof ms !== 'number' || !(ms > 0) || ms > 10000) {
        fail(`${name}.life() takes milliseconds from 0 up to 10000`, ms);
      }
      return make(max, ms);
    },
  });
  return make(limit, lifetime);
}

const BLEED = Symbol.for('react-native-loom.paintBleed');
const ABOVE = Symbol.for('react-native-loom.paintAbove');

/** How far the paint may draw outside the view, in points: `bleed(24)` or `bleed(top, right, bottom, left)`. */
function bleed(...sides) {
  if (sides.length !== 1 && sides.length !== 4) {
    fail('bleed() takes one number or four (top, right, bottom, left)', sides);
  }
  const values = sides.length === 1 ? [sides[0], sides[0], sides[0], sides[0]] : sides;
  return {
    [BLEED]: true,
    values: values.map(side => {
      const tree = num(side, 'bleed()');
      if (typeof tree === 'number' && (tree < 0 || tree > MAX_BLEED)) {
        fail(`bleed() is between 0 and ${MAX_BLEED}`, tree);
      }
      return tree;
    }),
  };
}

/** Shapes drawn in front of the children instead of behind them. */
function above(items) {
  return {[ABOVE]: true, items};
}

const SIZE = {w: nativeValue(['size', 0]), h: nativeValue(['size', 1])};
/** Seconds since the view first drew; the view redraws every frame while the paint reads it. */
const clock = nativeValue(['clock']);

/** A copy without `undefined` values or the item marker: what is sent to native. */
/**
 * The version of what a drawing is encoded as: the compiler (babel/paint.js) ships parts of drawings it built ahead
 * of time, and one built for another version is refused instead of misread.
 */
const ENCODING = 1;
const BRAND_PREFIX = 'react-native-loom.';

function checkEncoding(encoding) {
  if (encoding !== ENCODING) {
    throw new Error('Loom paint: a drawing was compiled by another version of react-native-loom. Restart Metro with --reset-cache.');
  }
}

/** A part of a drawing the compiler built ahead of time: its brands (`$b`) become the symbols the builders set. */
function constant(value, encoding) {
  checkEncoding(encoding);
  return revive(typeof value === 'string' ? JSON.parse(value) : value);
}

/** A whole program the compiler built ahead of time (`paint()`, `warp.xxx()`): it holds no brands, so it is used as it is. */
function program(value, encoding) {
  checkEncoding(encoding);
  return typeof value === 'string' ? JSON.parse(value) : value;
}

function revive(value) {
  if (Array.isArray(value)) {
    for (let i = 0; i < value.length; i++) {
      value[i] = revive(value[i]);
    }
  } else if (value !== null && typeof value === 'object') {
    const brands = value.$b;
    if (brands !== undefined) {
      delete value.$b;
      for (let i = 0; i < brands.length; i++) {
        value[Symbol.for(BRAND_PREFIX + brands[i])] = true;
      }
    }
    for (const key of Object.keys(value)) {
      value[key] = revive(value[key]);
    }
  }
  return value;
}

function clean(value) {
  if (Array.isArray(value)) {
    return value.map(clean);
  }
  if (value !== null && typeof value === 'object') {
    const out = {};
    for (const key of Object.keys(value)) {
      if (value[key] !== undefined) {
        out[key] = clean(value[key]);
      }
    }
    return out;
  }
  return value;
}

/** The `fps` of an options object: how many frames a second the view redraws while it animates, or undefined. */
function fpsOf(options, what) {
  if (options === undefined || options === null) {
    return undefined;
  }
  if (typeof options !== 'object' || Array.isArray(options)) {
    fail(`${what} takes an options object`, options);
  }
  if (options.fps === undefined) {
    return undefined;
  }
  if (typeof options.fps !== 'number' || !(options.fps >= 1) || options.fps > 240) {
    fail(`${what} fps is a number from 1 to 240`, options.fps);
  }
  return options.fps;
}

/** Builds the program for `<View paint={...}>`. */
function paint(build, options) {
  if (typeof build !== 'function') {
    fail('paint() takes a function that returns the shapes', build);
  }
  const fps = fpsOf(options, 'paint()');
  const list = build({w: SIZE.w, h: SIZE.h});
  const below = [];
  const front = [];
  let bleeds = [0, 0, 0, 0];
  const visit = value => {
    if (Array.isArray(value)) {
      value.forEach(visit);
    } else if (value !== null && typeof value === 'object' && value[BLEED] === true) {
      bleeds = value.values;
    } else if (value !== null && typeof value === 'object' && value[ABOVE] === true) {
      flatten(value.items, front, 'above()');
    } else {
      flatten(value, below, 'paint()');
    }
  };
  visit(list);
  const program = {v: 1, bleed: bleeds, below: clean(below), above: clean(front)};
  if (fps !== undefined) {
    program.fps = fps;
  }
  const handlers = collectHandlers(front, collectHandlers(below, []));
  if (handlers.length !== 0) {
    program[HANDLERS] = handlers;
  }
  return program;
}

// ---- Warp -------------------------------------------------------------------------------------------------------

const WARP_ARGS = 8;

const opt = (value, what, fallback) => num(value === undefined || value === null ? fallback : value, what);

function warpOf(kind, args, options) {
  const fps = fpsOf(options, 'warp');
  const out = {v: 1, kind, args: args.concat(new Array(WARP_ARGS).fill(0)).slice(0, WARP_ARGS)};
  if (fps !== undefined) {
    out.fps = fps;
  }
  return out;
}

const center = (options, what) => {
  const at = options.center === undefined ? [SIZE.w.mul(0.5), SIZE.h.mul(0.5)] : options.center;
  if (!Array.isArray(at) || at.length !== 2) {
    fail(`${what}() center is [x, y]`, options.center);
  }
  return at;
};

const optionsOf = (options, what) => {
  const given = options === undefined ? {} : options;
  checkOptions(given, what);
  return given;
};

/**
 * Effects for `<View warp={...}>`: they distort what the view and its children draw, per pixel, on the GPU. Every
 * number may be a native value, so an effect follows the clock, a touch or a scroll with no JavaScript per frame.
 * Lengths are points.
 */
const warp = {
  /** Rings that travel out from `center`: `phase` (radians) moves them, `radius` fades them out (0: no fade). */
  ripple(options) {
    const o = optionsOf(options, 'warp.ripple');
    const [cx, cy] = center(o, 'warp.ripple');
    return warpOf(1, [
      num(cx, 'warp.ripple() center x'),
      num(cy, 'warp.ripple() center y'),
      opt(o.amplitude, 'warp.ripple() amplitude', 8),
      opt(o.wavelength, 'warp.ripple() wavelength', 40),
      opt(o.phase, 'warp.ripple() phase', clock.mul(6)),
      opt(o.radius, 'warp.ripple() radius', 0),
    ], o);
  },
  /** A sine wave across the view, displacing sideways to the direction it travels (`angle`, degrees). */
  wave(options) {
    const o = optionsOf(options, 'warp.wave');
    return warpOf(2, [
      opt(o.amplitude, 'warp.wave() amplitude', 6),
      opt(o.wavelength, 'warp.wave() wavelength', 60),
      opt(o.phase, 'warp.wave() phase', clock.mul(4)),
      opt(o.angle, 'warp.wave() angle', 0),
    ], o);
  },
  /** Magnifies (`strength` above 0, up to 1) or squeezes (below 0) the view around `center`, within `radius`. */
  pinch(options) {
    const o = optionsOf(options, 'warp.pinch');
    const [cx, cy] = center(o, 'warp.pinch');
    return warpOf(3, [
      num(cx, 'warp.pinch() center x'),
      num(cy, 'warp.pinch() center y'),
      opt(o.radius, 'warp.pinch() radius', 80),
      opt(o.strength, 'warp.pinch() strength', 0.5),
    ], o);
  },
  /** Twists the view around `center`, by `angle` degrees at the center fading to none at `radius`. */
  swirl(options) {
    const o = optionsOf(options, 'warp.swirl');
    const [cx, cy] = center(o, 'warp.swirl');
    return warpOf(4, [
      num(cx, 'warp.swirl() center x'),
      num(cy, 'warp.swirl() center y'),
      opt(o.radius, 'warp.swirl() radius', 100),
      opt(o.angle, 'warp.swirl() angle', 90),
    ], o);
  },
  /** Splits the red and blue channels apart by `[dx, dy]` points, as a glitch or a lens does. */
  shift(options) {
    const o = optionsOf(options, 'warp.shift');
    return warpOf(5, [
      opt(o.dx, 'warp.shift() dx', 3),
      opt(o.dy, 'warp.shift() dy', 0),
    ], o);
  },
  /** Coarse square pixels, `size` points wide. */
  pixelate(options) {
    const o = optionsOf(options, 'warp.pixelate');
    return warpOf(6, [opt(o.size, 'warp.pixelate() size', 8)], o);
  },
  /** Peels the view back from its far edge over a cylinder, like a sticker or a page: the back shows, lit and shadowed. */
  curl(options) {
    const o = optionsOf(options, 'warp.curl');
    return warpOf(7, [
      opt(o.fold, 'warp.curl() fold', 0),
      opt(o.radius, 'warp.curl() radius', 18),
      opt(o.angle, 'warp.curl() angle', 0),
      opt(o.light, 'warp.curl() light', 1),
      opt(o.shadow, 'warp.curl() shadow', 1),
    ], o);
  },
};

// ---- Touch ------------------------------------------------------------------------------------------------------

/** The touch on the view that holds the paint (observed only: its children and handlers work as without it). */
function createTouchSource() {
  return {
    x: nativeValue(['touch', 'x']),
    y: nativeValue(['touch', 'y']),
    /** 1 while a finger is down. */
    down: nativeValue(['touch', 'down']),
    /** Points per second. */
    vx: nativeValue(['touch', 'vx']),
    vy: nativeValue(['touch', 'vy']),
    /** One entry per touch-down (the last 8), newest first. */
    taps: listOf('taps', 8, 1000),
    /** The recent positions while touching (the last 48), newest first. */
    trail: listOf('trail', 48, 1000),
  };
}

// ---- Motion -----------------------------------------------------------------------------------------------------

const MOTION_BASE = 0x0f000000;
const motionValue = channel => nativeValue(['source', SIGNAL_BASE + MOTION_BASE + channel, 0]);

/**
 * The device's motion as native values, read on the UI thread with no JavaScript per sample:
 * `gravity.x/y/z` (g, the direction of gravity in the device's axes: upright in portrait is y = -1, face up is
 * z = -1), `rotation.x/y/z` (rad/s) and `shake` (0 at rest, above 1 for a hard shake, falling back within a second).
 */
function createMotionSource() {
  return {
    gravity: {x: motionValue(0), y: motionValue(1), z: motionValue(2)},
    rotation: {x: motionValue(3), y: motionValue(4), z: motionValue(5)},
    shake: motionValue(6),
  };
}

// ---- Export -----------------------------------------------------------------------------------------------------

let nextExport = 0;
const exports_ = new Map();
let hookInstalled = false;

function installExportHook() {
  if (hookInstalled) {
    return;
  }
  hookInstalled = true;
  onNativeEvent('loom.paint.exported', (id, ok, result) => {
    const pending = exports_.get(id);
    if (pending === undefined) {
      return;
    }
    exports_.delete(id);
    if (ok) {
      pending.resolve({uri: result, width: pending.width, height: pending.height});
    } else {
      pending.reject(new Error(`Loom paint: ${result}`));
    }
  });
}

/**
 * Renders a paint to an image file, including its bleed: `toImage(p, {width, height, scale, format, quality})`.
 * Native values are sampled as they are now.
 */
function toImage(program, options) {
  if (program === null || typeof program !== 'object' || program.v !== 1 || !Array.isArray(program.below)) {
    return Promise.reject(new TypeError('Loom paint: toImage() takes the value paint() returns.'));
  }
  if (options === null || typeof options !== 'object' || !(options.width > 0) || !(options.height > 0)) {
    return Promise.reject(new TypeError('Loom paint: toImage() needs a width and a height above 0.'));
  }
  const format = options.format === undefined ? 'png' : options.format;
  if (format !== 'png' && format !== 'jpeg') {
    return Promise.reject(new TypeError(`Loom paint: toImage() format is png or jpeg, got ${String(format)}.`));
  }
  const scale = options.scale === undefined ? require('../../Utilities/PixelRatio').default.get() : options.scale;
  if (!(scale > 0) || scale > 8) {
    return Promise.reject(new TypeError(`Loom paint: toImage() scale is above 0 up to 8, got ${String(scale)}.`));
  }
  if (typeof global.nativeFabricUIManager?.loomCall !== 'function') {
    return Promise.reject(new Error('Loom paint: toImage() needs the Loom renderer.'));
  }
  installExportHook();
  const id = ++nextExport;
  const sides = program.bleed.map(side => (typeof side === 'number' ? side : 0));
  return new Promise((resolve, reject) => {
    exports_.set(id, {
      resolve,
      reject,
      width: Math.max(1, Math.round((options.width + sides[1] + sides[3]) * scale)),
      height: Math.max(1, Math.round((options.height + sides[0] + sides[2]) * scale)),
    });
    try {
      callNativeFunction('loom.paint.export', id, program, options.width, options.height, scale, format, options.quality === undefined ? 0.92 : options.quality);
    } catch (error) {
      exports_.delete(id);
      reject(error);
    }
  });
}

module.exports = {
  ENCODING,
  constant,
  program,
  paint,
  warp,
  bleed,
  above,
  group,
  each,
  rect,
  roundRect,
  circle,
  oval,
  line,
  arc,
  path,
  text,
  linear,
  radial,
  sweep,
  color,
  clock,
  noise: Sources.noise,
  size: SIZE,
  createTouchSource,
  createMotionSource,
  toImage,
  parsePathData,
  processColor: value => RNContract.processColor(value),
};
