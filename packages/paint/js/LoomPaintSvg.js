/**
 * `svg(source, options)`: an SVG document as paint shapes. The source is parsed once (and cached); what comes out is
 * the same shapes, groups and gradients a hand-written paint holds, so it draws natively and costs nothing per frame.
 *
 *   paint(() => svg(source, {parts: {wheel: {rotate: spin}, 'needle': {rotate: gyro.roll}}}))
 *
 * Elements with an `id` named in `parts` can be moved by native values: `rotate`, `translate`, `scale`, `alpha`,
 * `origin` (the element's center by default), and for strokes `trim`, `dash`, `dashOffset`, `stroke` and `fill`.
 *
 * Supported: svg, g, use, rect, circle, ellipse, line, polyline, polygon, path (including arcs), linear and radial
 * gradients, transform, opacity, fill and stroke (with opacity, width, cap, join, dash), fill-rule. Text, images,
 * masks, clip paths, filters and CSS classes are not drawn.
 */
'use strict';

const Paint = require('./LoomPaint');

const KAPPA = 0.5522847498307936;
const cache = new Map();

function fail(what, value) {
  let shown;
  try {
    shown = JSON.stringify(value);
  } catch {
    shown = String(value);
  }
  throw new TypeError(`Loom paint: svg() ${what}${value === undefined ? '' : `, got ${shown === undefined ? String(value) : shown}`}.`);
}

// ---- XML ------------------------------------------------------------------------------------------------------

const ENTITIES = {amp: '&', lt: '<', gt: '>', quot: '"', apos: "'"};

function decode(text) {
  return text.replace(/&(#x[0-9a-fA-F]+|#[0-9]+|[a-z]+);/g, (match, name) => {
    if (name[0] === '#') {
      const code = name[1] === 'x' ? parseInt(name.slice(2), 16) : parseInt(name.slice(1), 10);
      return String.fromCodePoint(code);
    }
    return ENTITIES[name] !== undefined ? ENTITIES[name] : match;
  });
}

function parseXml(source) {
  const root = {tag: '#root', attrs: {}, children: []};
  const stack = [root];
  const token = /<!--[\s\S]*?-->|<!\[CDATA\[[\s\S]*?\]\]>|<\?[\s\S]*?\?>|<!DOCTYPE(?:[^[>]|\[[\s\S]*?\])*>|<\/\s*([^\s>]+)\s*>|<([^\s/>!?]+)((?:\s+[^\s=/>]+\s*=\s*(?:"[^"]*"|'[^']*'))*)\s*(\/?)>/g;
  const attribute = /([^\s=/>]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g;
  let match;
  while ((match = token.exec(source)) !== null) {
    if (match[1] !== undefined) {
      if (stack.length > 1 && stack[stack.length - 1].tag === match[1]) {
        stack.pop();
      }
    } else if (match[2] !== undefined) {
      const attrs = {};
      let found;
      attribute.lastIndex = 0;
      while ((found = attribute.exec(match[3])) !== null) {
        attrs[found[1]] = decode(found[2] !== undefined ? found[2] : found[3]);
      }
      const node = {tag: match[2].replace(/^.*:/, ''), attrs, children: []};
      stack[stack.length - 1].children.push(node);
      if (match[4] !== '/') {
        stack.push(node);
      }
    }
  }
  const svg = root.children.find(node => node.tag === 'svg');
  if (svg === undefined) {
    fail('needs an <svg> document', source.slice(0, 40));
  }
  return svg;
}

// ---- Attributes -------------------------------------------------------------------------------------------------

function styleDeclarations(text) {
  const out = {};
  for (const declaration of text.split(';')) {
    const at = declaration.indexOf(':');
    if (at > 0) {
      out[declaration.slice(0, at).trim()] = declaration.slice(at + 1).trim();
    }
  }
  return out;
}

/** The element's presentation attributes with its `style` declarations on top. */
function propertiesOf(node) {
  if (node.properties === undefined) {
    node.properties = node.attrs.style !== undefined ? {...node.attrs, ...styleDeclarations(node.attrs.style)} : node.attrs;
  }
  return node.properties;
}

function length(value, fallback, reference) {
  if (value === undefined) {
    return fallback;
  }
  const match = /^\s*(-?\d*\.?\d+(?:e[-+]?\d+)?)\s*(%|px|pt|em)?\s*$/i.exec(value);
  if (match === null) {
    return fallback;
  }
  const number = Number(match[1]);
  if (match[2] === '%') {
    return (number / 100) * reference;
  }
  return match[2] === 'pt' ? (number * 4) / 3 : number;
}

function numbers(value) {
  return value === undefined ? [] : (value.match(/-?\d*\.?\d+(?:e[-+]?\d+)?/gi) || []).map(Number);
}

// ---- Matrices ---------------------------------------------------------------------------------------------------

const IDENTITY = [1, 0, 0, 1, 0, 0];

function multiply(m, n) {
  return [
    m[0] * n[0] + m[2] * n[1],
    m[1] * n[0] + m[3] * n[1],
    m[0] * n[2] + m[2] * n[3],
    m[1] * n[2] + m[3] * n[3],
    m[0] * n[4] + m[2] * n[5] + m[4],
    m[1] * n[4] + m[3] * n[5] + m[5],
  ];
}

function transformOf(text) {
  let matrix = IDENTITY;
  if (text === undefined) {
    return matrix;
  }
  const operation = /(matrix|translate|scale|rotate|skewX|skewY)\s*\(([^)]*)\)/g;
  let match;
  while ((match = operation.exec(text)) !== null) {
    const a = numbers(match[2]);
    let next;
    switch (match[1]) {
      case 'matrix':
        next = a.length === 6 ? a : IDENTITY;
        break;
      case 'translate':
        next = [1, 0, 0, 1, a[0] || 0, a[1] || 0];
        break;
      case 'scale':
        next = [a[0] === undefined ? 1 : a[0], 0, 0, a[1] === undefined ? (a[0] === undefined ? 1 : a[0]) : a[1], 0, 0];
        break;
      case 'rotate': {
        const radians = ((a[0] || 0) * Math.PI) / 180;
        const cos = Math.cos(radians);
        const sin = Math.sin(radians);
        next = [cos, sin, -sin, cos, 0, 0];
        if (a.length === 3) {
          next = multiply(multiply([1, 0, 0, 1, a[1], a[2]], next), [1, 0, 0, 1, -a[1], -a[2]]);
        }
        break;
      }
      case 'skewX':
        next = [1, 0, Math.tan(((a[0] || 0) * Math.PI) / 180), 1, 0, 0];
        break;
      default:
        next = [1, Math.tan(((a[0] || 0) * Math.PI) / 180), 0, 1, 0, 0];
        break;
    }
    matrix = multiply(matrix, next);
  }
  return matrix;
}

function isIdentity(m) {
  return m[0] === 1 && m[1] === 0 && m[2] === 0 && m[3] === 1 && m[4] === 0 && m[5] === 0;
}

/** A matrix as translate, rotate and scale (a group's transform); a skew cannot be drawn. */
function decompose(m, what) {
  const sx = Math.hypot(m[0], m[1]);
  const determinant = m[0] * m[3] - m[1] * m[2];
  const sy = sx === 0 ? 0 : determinant / sx;
  const rotation = Math.atan2(m[1], m[0]);
  const skew = sx === 0 ? 0 : (m[0] * m[2] + m[1] * m[3]) / (sx * sx);
  if (Math.abs(skew) > 1e-6) {
    fail(`cannot draw the skewed transform on ${what}`, m);
  }
  return {translate: [m[4], m[5]], rotate: (rotation * 180) / Math.PI, scale: [sx, sy]};
}

// ---- Geometry ---------------------------------------------------------------------------------------------------

function boundsOf(points) {
  let x0 = Infinity;
  let y0 = Infinity;
  let x1 = -Infinity;
  let y1 = -Infinity;
  for (let i = 0; i < points.length; i += 2) {
    x0 = Math.min(x0, points[i]);
    x1 = Math.max(x1, points[i]);
    y0 = Math.min(y0, points[i + 1]);
    y1 = Math.max(y1, points[i + 1]);
  }
  return x0 === Infinity ? null : {x: x0, y: y0, w: x1 - x0, h: y1 - y0};
}

function union(a, b) {
  if (a === null) {
    return b;
  }
  if (b === null) {
    return a;
  }
  const x = Math.min(a.x, b.x);
  const y = Math.min(a.y, b.y);
  return {x, y, w: Math.max(a.x + a.w, b.x + b.w) - x, h: Math.max(a.y + a.h, b.y + b.h) - y};
}

function transformBounds(bounds, m) {
  if (bounds === null || isIdentity(m)) {
    return bounds;
  }
  const corners = [bounds.x, bounds.y, bounds.x + bounds.w, bounds.y, bounds.x, bounds.y + bounds.h, bounds.x + bounds.w, bounds.y + bounds.h];
  const out = [];
  for (let i = 0; i < 8; i += 2) {
    out.push(m[0] * corners[i] + m[2] * corners[i + 1] + m[4], m[1] * corners[i] + m[3] * corners[i + 1] + m[5]);
  }
  return boundsOf(out);
}

function ellipsePath(cx, cy, rx, ry) {
  const kx = rx * KAPPA;
  const ky = ry * KAPPA;
  return [
    ['M', cx + rx, cy],
    ['C', cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry],
    ['C', cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy],
    ['C', cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry],
    ['C', cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy],
    ['Z'],
  ];
}

function rectPath(x, y, w, h, rx, ry) {
  if (rx <= 0 || ry <= 0) {
    return [['M', x, y], ['L', x + w, y], ['L', x + w, y + h], ['L', x, y + h], ['Z']];
  }
  const kx = rx * KAPPA;
  const ky = ry * KAPPA;
  return [
    ['M', x + rx, y],
    ['L', x + w - rx, y],
    ['C', x + w - rx + kx, y, x + w, y + ry - ky, x + w, y + ry],
    ['L', x + w, y + h - ry],
    ['C', x + w, y + h - ry + ky, x + w - rx + kx, y + h, x + w - rx, y + h],
    ['L', x + rx, y + h],
    ['C', x + rx - kx, y + h, x, y + h - ry + ky, x, y + h - ry],
    ['L', x, y + ry],
    ['C', x, y + ry - ky, x + rx - kx, y, x + rx, y],
    ['Z'],
  ];
}

function pointsPath(text, close) {
  const values = numbers(text);
  const out = [];
  for (let i = 0; i + 1 < values.length; i += 2) {
    out.push([i === 0 ? 'M' : 'L', values[i], values[i + 1]]);
  }
  if (close && out.length > 0) {
    out.push(['Z']);
  }
  return out;
}

function segmentBounds(segments) {
  const points = [];
  for (const segment of segments) {
    for (let i = 1; i < segment.length; i++) {
      points.push(segment[i]);
    }
  }
  return boundsOf(points);
}

const SHAPES = {rect: true, circle: true, ellipse: true, line: true, polyline: true, polygon: true, path: true};

/** The element's outline as path segments (a shape's own geometry). */
function segmentsOf(node) {
  const a = node.attrs;
  switch (node.tag) {
    case 'rect': {
      const w = length(a.width, 0, 0);
      const h = length(a.height, 0, 0);
      let rx = length(a.rx, undefined, w);
      let ry = length(a.ry, undefined, h);
      if (rx === undefined) {
        rx = ry === undefined ? 0 : ry;
      }
      if (ry === undefined) {
        ry = rx;
      }
      return rectPath(length(a.x, 0, 0), length(a.y, 0, 0), w, h, Math.min(rx, w / 2), Math.min(ry, h / 2));
    }
    case 'circle': {
      const r = length(a.r, 0, 0);
      return ellipsePath(length(a.cx, 0, 0), length(a.cy, 0, 0), r, r);
    }
    case 'ellipse':
      return ellipsePath(length(a.cx, 0, 0), length(a.cy, 0, 0), length(a.rx, 0, 0), length(a.ry, 0, 0));
    case 'line':
      return [['M', length(a.x1, 0, 0), length(a.y1, 0, 0)], ['L', length(a.x2, 0, 0), length(a.y2, 0, 0)]];
    case 'polyline':
      return pointsPath(a.points, false);
    case 'polygon':
      return pointsPath(a.points, true);
    default:
      return typeof a.d === 'string' ? Paint.parsePathData(a.d) : [];
  }
}

// ---- Paints -----------------------------------------------------------------------------------------------------

function withAlpha(value, alpha) {
  if (alpha >= 1 || typeof value !== 'number') {
    return value;
  }
  const argb = value >>> 0;
  const a = Math.round(((argb >>> 24) & 255) * alpha);
  const out = (a << 24) | (argb & 0xffffff);
  return value < 0 ? out : out >>> 0;
}

function colorValue(text, alpha, context) {
  const value = text.trim();
  if (value === 'currentColor') {
    return context.options.color === undefined ? withAlpha(Paint.processColor('#000'), alpha) : context.options.color;
  }
  const processed = Paint.processColor(value);
  if (typeof processed !== 'number') {
    fail('cannot read the color', value);
  }
  return withAlpha(processed, alpha);
}

function stopsOf(gradient, context) {
  const seen = new Set();
  let node = gradient;
  while (node !== undefined && !seen.has(node)) {
    seen.add(node);
    const stops = node.children.filter(child => child.tag === 'stop');
    if (stops.length > 0) {
      return stops.map(stop => {
        const properties = propertiesOf(stop);
        const offset = properties.offset === undefined ? 0 : /%/.test(properties.offset) ? parseFloat(properties.offset) / 100 : parseFloat(properties.offset);
        const opacity = properties['stop-opacity'] === undefined ? 1 : parseFloat(properties['stop-opacity']);
        const color = properties['stop-color'] === undefined ? '#000' : properties['stop-color'];
        return [Math.max(0, Math.min(1, offset || 0)), colorValue(color, opacity, context)];
      });
    }
    const href = node.attrs.href || node.attrs['xlink:href'];
    node = href !== undefined ? context.ids[href.replace(/^#/, '')] : undefined;
  }
  return [];
}

function gradientOf(id, bounds, context) {
  const node = context.ids[id];
  if (node === undefined || (node.tag !== 'linearGradient' && node.tag !== 'radialGradient')) {
    return undefined;
  }
  const stops = stopsOf(node, context);
  if (stops.length === 0) {
    return undefined;
  }
  if (stops.length === 1) {
    return stops[0][1];
  }
  const a = node.attrs;
  const box = a.gradientUnits !== 'userSpaceOnUse';
  if (box && (bounds === null || bounds.w === 0 || bounds.h === 0)) {
    return undefined;
  }
  const at = (text, fallback, origin, extent) => {
    const fraction = box ? (text === undefined ? fallback : /%/.test(text) ? parseFloat(text) / 100 : parseFloat(text)) : undefined;
    if (box) {
      return origin + fraction * extent;
    }
    return length(text, fallback * extent, extent);
  };
  const b = bounds === null ? {x: 0, y: 0, w: 1, h: 1} : bounds;
  if (node.tag === 'linearGradient') {
    return Paint.linear(
      [at(a.x1, 0, b.x, b.w), at(a.y1, 0, b.y, b.h)],
      [at(a.x2, 1, b.x, b.w), at(a.y2, 0, b.y, b.h)],
      stops,
    );
  }
  const radius = box ? (a.r === undefined ? 0.5 : /%/.test(a.r) ? parseFloat(a.r) / 100 : parseFloat(a.r)) * ((b.w + b.h) / 2) : length(a.r, 0.5 * ((b.w + b.h) / 2), (b.w + b.h) / 2);
  return Paint.radial([at(a.cx, 0.5, b.x, b.w), at(a.cy, 0.5, b.y, b.h)], radius, stops);
}

/** The paint for a `fill`/`stroke` value, or null for none. */
function paintFor(text, opacity, bounds, context) {
  if (text === undefined) {
    return undefined;
  }
  const value = text.trim();
  if (value === 'none' || value === 'transparent') {
    return null;
  }
  const reference = /^url\(\s*['"]?#([^'")\s]+)['"]?\s*\)\s*(.*)$/.exec(value);
  if (reference !== null) {
    const gradient = gradientOf(reference[1], bounds, context);
    if (gradient !== undefined) {
      return gradient;
    }
    return reference[2] !== '' ? colorValue(reference[2], opacity, context) : null;
  }
  return colorValue(value, opacity, context);
}

// ---- Building ---------------------------------------------------------------------------------------------------

const INHERITED = ['fill', 'stroke', 'stroke-width', 'stroke-linecap', 'stroke-linejoin', 'fill-opacity', 'stroke-opacity', 'fill-rule', 'stroke-dasharray', 'stroke-dashoffset', 'color'];

function inheritedFrom(parent, node) {
  const properties = propertiesOf(node);
  const out = {...parent};
  for (const name of INHERITED) {
    if (properties[name] !== undefined && properties[name] !== 'inherit') {
      out[name] = properties[name];
    }
  }
  return out;
}

function hasEffect(part) {
  return part !== undefined && (part.trim !== undefined || part.dash !== undefined || part.dashOffset !== undefined);
}

function shapeItem(node, style, part, context) {
  const properties = propertiesOf(node);
  if (properties.display === 'none' || properties.visibility === 'hidden') {
    return null;
  }
  const segments = segmentsOf(node);
  const bounds = segmentBounds(segments);
  const fillOpacity = style['fill-opacity'] === undefined ? 1 : parseFloat(style['fill-opacity']);
  const strokeOpacity = style['stroke-opacity'] === undefined ? 1 : parseFloat(style['stroke-opacity']);
  const fill = part !== undefined && part.fill !== undefined ? part.fill : paintFor(style.fill === undefined ? '#000' : style.fill, fillOpacity, bounds, context);
  const strokePaint = part !== undefined && part.stroke !== undefined ? part.stroke : paintFor(style.stroke, strokeOpacity, bounds, context);
  const width = length(style['stroke-width'], 1, 0);
  const options = {};
  if (fill !== null && fill !== undefined && node.tag !== 'line') {
    options.fill = fill;
  }
  if (strokePaint !== null && strokePaint !== undefined && width > 0) {
    options.stroke = {color: strokePaint, width, cap: style['stroke-linecap'], join: style['stroke-linejoin']};
  }
  if (options.fill === undefined && options.stroke === undefined) {
    return {item: null, bounds};
  }
  if (properties['fill-rule'] === 'evenodd' || style['fill-rule'] === 'evenodd') {
    options.rule = 'evenodd';
  }
  const dasharray = numbers(style['stroke-dasharray']);
  const wantsDash = dasharray.length > 0 && dasharray.some(value => value > 0);
  if (hasEffect(part) || wantsDash) {
    options.d = segments;
    if (part !== undefined && part.trim !== undefined) {
      options.trim = part.trim;
    }
    if (part !== undefined && part.dash !== undefined) {
      options.dash = part.dash;
    } else if (wantsDash) {
      options.dash = dasharray;
    }
    if (part !== undefined && part.dashOffset !== undefined) {
      options.dashOffset = part.dashOffset;
    } else if (wantsDash) {
      options.dashOffset = length(style['stroke-dashoffset'], 0, 0);
    }
    return {item: Paint.path(options), bounds};
  }
  switch (node.tag) {
    case 'rect': {
      const a = node.attrs;
      const w = length(a.width, 0, 0);
      const h = length(a.height, 0, 0);
      let rx = length(a.rx, undefined, w);
      let ry = length(a.ry, undefined, h);
      rx = rx === undefined ? (ry === undefined ? 0 : ry) : rx;
      ry = ry === undefined ? rx : ry;
      if (rx > 0 && Math.abs(rx - ry) < 1e-9) {
        return {item: Paint.roundRect({x: length(a.x, 0, 0), y: length(a.y, 0, 0), w, h, radius: Math.min(rx, w / 2, h / 2), ...options}), bounds};
      }
      if (rx > 0) {
        options.d = segments;
        return {item: Paint.path(options), bounds};
      }
      return {item: Paint.rect({x: length(a.x, 0, 0), y: length(a.y, 0, 0), w, h, ...options}), bounds};
    }
    case 'circle':
      return {item: Paint.circle({x: length(node.attrs.cx, 0, 0), y: length(node.attrs.cy, 0, 0), radius: length(node.attrs.r, 0, 0), ...options}), bounds};
    case 'ellipse': {
      const rx = length(node.attrs.rx, 0, 0);
      const ry = length(node.attrs.ry, 0, 0);
      return {item: Paint.oval({x: length(node.attrs.cx, 0, 0) - rx, y: length(node.attrs.cy, 0, 0) - ry, w: rx * 2, h: ry * 2, ...options}), bounds};
    }
    default:
      options.d = segments;
      return {item: Paint.path(options), bounds};
  }
}

function transformGroup(matrix, items, what) {
  if (isIdentity(matrix)) {
    return items;
  }
  const t = decompose(matrix, what);
  return [Paint.group({translate: t.translate, rotate: t.rotate, scale: t.scale}, items)];
}

/** `{items, bounds}` of an element in its parent's coordinates. */
function build(node, parentStyle, context, depth) {
  if (depth > 32) {
    fail('is nested too deeply (a <use> that includes itself?)', node.tag);
  }
  const properties = propertiesOf(node);
  if (properties.display === 'none') {
    return {items: [], bounds: null};
  }
  const style = inheritedFrom(parentStyle, node);
  const matrix = transformOf(node.attrs.transform);
  const id = node.attrs.id;
  const part = id !== undefined && context.parts !== undefined ? context.parts[id] : undefined;
  let items = [];
  let bounds = null;
  if (SHAPES[node.tag]) {
    const shape = shapeItem(node, style, part, context);
    if (shape !== null) {
      if (shape.item !== null) {
        items = [shape.item];
      }
      bounds = shape.bounds;
    }
  } else if (node.tag === 'g' || node.tag === 'svg' || node.tag === 'a' || node.tag === 'switch') {
    for (const child of node.children) {
      if (child.tag === 'defs' || child.tag === 'symbol' || child.tag === 'clipPath' || child.tag === 'mask') {
        continue;
      }
      const built = build(child, style, context, depth + 1);
      items = items.concat(built.items);
      bounds = union(bounds, built.bounds);
    }
  } else if (node.tag === 'use') {
    const href = node.attrs.href || node.attrs['xlink:href'];
    const target = href === undefined ? undefined : context.ids[href.replace(/^#/, '')];
    if (target !== undefined) {
      const built = build(target, style, context, depth + 1);
      const offset = [1, 0, 0, 1, length(node.attrs.x, 0, 0), length(node.attrs.y, 0, 0)];
      items = transformGroup(offset, built.items, '<use>');
      bounds = transformBounds(built.bounds, offset);
    }
  }
  if (items.length === 0 && part === undefined) {
    return {items, bounds: transformBounds(bounds, matrix)};
  }
  const opacity = properties.opacity === undefined ? 1 : parseFloat(properties.opacity);
  if (opacity < 1) {
    items = [Paint.group({alpha: opacity}, items)];
  }
  items = transformGroup(matrix, items, `<${node.tag}${id !== undefined ? ` id="${id}"` : ''}>`);
  bounds = transformBounds(bounds, matrix);
  if (part !== undefined && items.length > 0) {
    const options = {};
    for (const key of ['alpha', 'translate', 'scale', 'rotate']) {
      if (part[key] !== undefined) {
        options[key] = part[key];
      }
    }
    if (Object.keys(options).length > 0) {
      options.origin = part.origin !== undefined ? part.origin : bounds === null ? [0, 0] : [bounds.x + bounds.w / 2, bounds.y + bounds.h / 2];
      items = [Paint.group(options, items)];
    }
  }
  return {items, bounds};
}

// ---- Fit --------------------------------------------------------------------------------------------------------

const {nativeValue} = require('react-native-loom/internals').renderer.LoomSources;

const isNumber = value => typeof value === 'number';

function mul(a, b) {
  return isNumber(a) && isNumber(b) ? a * b : isNumber(a) ? b.multiply(a) : a.multiply(b);
}
function div(a, b) {
  return isNumber(a) && isNumber(b) ? a / b : isNumber(a) ? nativeValue(a).divide(b) : a.divide(b);
}
function sub(a, b) {
  return isNumber(a) && isNumber(b) ? a - b : isNumber(a) ? mul(b, -1).add(a) : a.subtract(b);
}
function add(a, b) {
  return isNumber(a) && isNumber(b) ? a + b : isNumber(a) ? b.add(a) : a.add(b);
}
function smaller(a, b) {
  return isNumber(a) && isNumber(b) ? Math.min(a, b) : isNumber(a) ? b.min(a) : a.min(b);
}
function larger(a, b) {
  return isNumber(a) && isNumber(b) ? Math.max(a, b) : isNumber(a) ? b.max(a) : a.max(b);
}

function parseDocument(source) {
  let parsed = cache.get(source);
  if (parsed === undefined) {
    const root = parseXml(source);
    const ids = {};
    const visit = node => {
      if (node.attrs.id !== undefined) {
        ids[node.attrs.id] = node;
      }
      node.children.forEach(visit);
    };
    visit(root);
    const box = numbers(root.attrs.viewBox);
    const width = length(root.attrs.width, undefined, 0);
    const height = length(root.attrs.height, undefined, 0);
    const view = box.length === 4 ? box : [0, 0, width === undefined ? 100 : width, height === undefined ? 100 : height];
    parsed = {root, ids, view, parts: Object.keys(ids)};
    if (cache.size >= 64) {
      cache.delete(cache.keys().next().value);
    }
    cache.set(source, parsed);
  }
  return parsed;
}

/**
 * `svg(source, {x, y, w, h, fit, parts, color})`: the document drawn into the box (the whole view by default).
 * `fit` is `'contain'` (default), `'cover'` or `'fill'`.
 */
function svg(source, options) {
  if (typeof source !== 'string') {
    fail('takes the SVG source text', typeof source);
  }
  const opts = options === undefined ? {} : options;
  const document = parseDocument(source);
  if (opts.parts !== undefined) {
    for (const key of Object.keys(opts.parts)) {
      if (document.ids[key] === undefined) {
        fail(`has no element with the id "${key}" (ids: ${document.parts.join(', ') || 'none'})`);
      }
    }
  }
  const [minX, minY, viewW, viewH] = document.view;
  if (!(viewW > 0) || !(viewH > 0)) {
    fail('needs a viewBox or a width and a height above 0', document.view);
  }
  const context = {ids: document.ids, parts: opts.parts, options: opts};
  const body = build(document.root, {}, context, 0).items;
  const x = opts.x === undefined ? 0 : opts.x;
  const y = opts.y === undefined ? 0 : opts.y;
  const w = opts.w === undefined ? Paint.size.w : opts.w;
  const h = opts.h === undefined ? Paint.size.h : opts.h;
  const fit = opts.fit === undefined ? 'contain' : opts.fit;
  if (fit !== 'contain' && fit !== 'cover' && fit !== 'fill') {
    fail("fit is 'contain', 'cover' or 'fill'", fit);
  }
  const fx = div(w, viewW);
  const fy = div(h, viewH);
  let sx;
  let sy;
  if (fit === 'fill') {
    sx = fx;
    sy = fy;
  } else {
    sx = sy = fit === 'contain' ? smaller(fx, fy) : larger(fx, fy);
  }
  const left = add(x, div(sub(w, mul(sx, viewW)), 2));
  const top = add(y, div(sub(h, mul(sy, viewH)), 2));
  return Paint.group(
    {
      translate: [sub(left, mul(sx, minX)), sub(top, mul(sy, minY))],
      scale: [sx, sy],
    },
    body,
  );
}

/** What a document holds, without drawing it: its size and the ids that can be named in `parts`. */
svg.info = function info(source) {
  const document = parseDocument(source);
  return {width: document.view[2], height: document.view[3], ids: document.parts.slice()};
};

module.exports = {svg, parseXml, transformOf};
