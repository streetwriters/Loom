'use strict';

/**
 * Runs Loom's paint code at build time, for the `paint` feature of the Babel plugin (babel/paint.js): the plugin
 * evaluates the parts of a drawing that depend on nothing at runtime and ships their result instead of the code.
 *
 * The runtime is the package's own paint code (src/Libraries/Renderer/loom), loaded into Node with a small module
 * loader. Color strings are processed as React Native does for the platform being built.
 */
const fs = require('fs');
const path = require('path');

const SUBDIR = path.join('src', 'Libraries', 'Renderer', 'loom');
// The package's own modules, then the neighbours they require from react-native-loom.
const DIRS = [path.join(__dirname, '..', SUBDIR)];
try {
  DIRS.push(path.join(path.dirname(require.resolve('react-native-loom/package.json', {paths: [process.cwd(), __dirname]})), SUBDIR));
} catch {}

function sourceOf(name) {
  const file = name.replace('./', '') + '.js';
  for (const dir of DIRS) {
    const full = path.join(dir, file);
    if (fs.existsSync(full)) {
      return fs.readFileSync(full, 'utf8');
    }
  }
  throw new Error(`paint: ${name} not found`);
}
const BRANDS = new Set(['paintItem', 'paintList', 'paintBleed', 'paintAbove']);
const PREFIX = 'react-native-loom.';
const runtimes = new Map();

function normalizeColorFor(from) {
  try {
    const file = require.resolve('@react-native/normalize-colors', {paths: [from, __dirname, process.cwd()]});
    const mod = require(file);
    return mod.default || mod;
  } catch {
    return null;
  }
}

/** The paint runtime for `platform` ('ios' or 'android'), or null when it cannot be loaded. */
function runtime(platform, from) {
  if (platform !== 'ios' && platform !== 'android') {
    return null;
  }
  if (runtimes.has(platform)) {
    return runtimes.get(platform);
  }
  let loaded = null;
  try {
    const normalizeColor = normalizeColorFor(from);
    if (normalizeColor !== null && fs.existsSync(path.join(DIRS[0], 'LoomPaint.js'))) {
      const contract = {
        processColor(value) {
          if (typeof value !== 'string') {
            return undefined;
          }
          const normalized = normalizeColor(value);
          if (typeof normalized !== 'number') {
            return undefined;
          }
          const argb = ((normalized << 24) | (normalized >>> 8)) >>> 0;
          return platform === 'android' ? argb | 0 : argb;
        },
      };
      const cache = new Map();
      const load = name => {
        if (name === './LoomRNContract') {
          return contract;
        }
        if (name === './LoomExtensions') {
          return {callNativeFunction() {}, onNativeEvent() {}};
        }
        if (cache.has(name)) {
          return cache.get(name).exports;
        }
        const module_ = {exports: {}};
        cache.set(name, module_);
        // eslint-disable-next-line no-new-func
        new Function('require', 'module', 'exports', '__DEV__', sourceOf(name))(load, module_, module_.exports, false);
        return module_.exports;
      };
      const paint = load('./LoomPaint');
      let svg = null;
      try {
        svg = load('./LoomPaintSvg');
      } catch {}
      loaded = {paint, svg, encoding: paint.ENCODING};
    }
  } catch {
    loaded = null;
  }
  if (loaded !== null && typeof loaded.encoding !== 'number') {
    loaded = null;
  }
  runtimes.set(platform, loaded);
  return loaded;
}

/** What `value` is as plain data, with the brands of paint items kept as `$b`; undefined when it holds anything else. */
function toData(value) {
  if (value === null || typeof value === 'boolean' || typeof value === 'string') {
    return value;
  }
  if (typeof value === 'number') {
    return Number.isFinite(value) ? value : undefined;
  }
  if (Array.isArray(value)) {
    const out = [];
    for (const item of value) {
      const data = toData(item);
      if (data === undefined) {
        return undefined;
      }
      out.push(data);
    }
    return out;
  }
  if (typeof value !== 'object') {
    return undefined;
  }
  const out = {};
  const brands = [];
  for (const symbol of Object.getOwnPropertySymbols(value)) {
    const key = Symbol.keyFor(symbol);
    if (key === undefined || !key.startsWith(PREFIX) || !BRANDS.has(key.slice(PREFIX.length)) || value[symbol] !== true) {
      return undefined;
    }
    brands.push(key.slice(PREFIX.length));
  }
  if (brands.length !== 0) {
    out.$b = brands;
  }
  for (const key of Object.keys(value)) {
    if (value[key] === undefined) {
      continue;
    }
    if (key === '$b') {
      return undefined;
    }
    const data = toData(value[key]);
    if (data === undefined) {
      return undefined;
    }
    out[key] = data;
  }
  return out;
}

/**
 * Runs `body` (the statements of a function that returns the value) with the paint runtime in scope and the
 * names in `imports` ({local: exported name, or '*' for the whole module}). The result as data, or undefined when
 * it throws or does not come out as plain data.
 */
function evaluate(rt, imports, size, body) {
  const lines = ["'use strict';"];
  for (const local of Object.keys(imports)) {
    lines.push(imports[local] === '*' ? `const ${local} = __loom;` : `const ${local} = __loom[${JSON.stringify(imports[local])}];`);
  }
  lines.push(body);
  try {
    // eslint-disable-next-line no-new-func
    const value = new Function('__loom', '__size', lines.join('\n'))(rt.svg === null ? rt.paint : {...rt.paint, svg: rt.svg.svg}, size === undefined ? undefined : rt.paint.size);
    return toData(value);
  } catch {
    return undefined;
  }
}

module.exports = {runtime, evaluate};
