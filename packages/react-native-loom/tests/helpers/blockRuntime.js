/**
 * What compiled test code (`*-test.jsx`, tests/helpers/fold-transform.js) gets for
 * `react-native-loom/runtime/blocks`. The descriptors are made once, when the test file loads,
 * but each test renders through a fresh module registry (`jest.resetModules` in the harness): so `define` keeps the
 * plugin's description, and `block` turns it into a descriptor of the runtime the current registry holds.
 */
'use strict';

const RUNTIME = '../../src/Libraries/Renderer/loom/LoomBlockRuntime';

const marker = kind => index => ({compiled: kind, index});
const s = marker('s');
const ss = marker('ss');
const x = marker('x');
const h = marker('h');
const none = Object.freeze([]);

function convert(value, runtime) {
  if (Array.isArray(value)) {
    return value.map(item => convert(item, runtime));
  }
  if (value !== null && typeof value === 'object' && typeof value.compiled === 'string') {
    return runtime[value.compiled](value.index);
  }
  return value;
}

/** A node spec `[name, props, children, ...]`: its props' slot markers and its children are converted. */
function convertNode(node, runtime) {
  const props = {};
  for (const key in node[1]) {
    props[key] = convert(node[1][key], runtime);
  }
  const children = node[2].map(child => (Array.isArray(child) ? convertNode(child, runtime) : convert(child, runtime)));
  return [node[0], props, children, ...node.slice(3)];
}

// The tests mock 'react-native' with host type strings: the module's View and Text are not checked here (LoomBlock-test
// covers a replaced component through the runtime directly). Its other components are: the runtime reads them.
function define(spec, types, place) {
  const named = types === undefined ? undefined : () => [undefined, undefined, ...types().slice(2)];
  return {spec, types: named, place, made: new WeakMap()};
}

function current(raw) {
  const runtime = require(RUNTIME);
  let desc = raw.made.get(runtime);
  if (desc === undefined) {
    desc = runtime.define(convertNode(raw.spec, runtime), raw.types, raw.place);
    raw.made.set(runtime, desc);
  }
  return {runtime, desc};
}

function block(raw, key, values, holes) {
  const {runtime, desc} = current(raw);
  return runtime.block(desc, key, values, holes);
}

function fallback(reason, place) {
  require(RUNTIME).fallback(reason, place);
}

function proven(element) {
  return require(RUNTIME).proven(element);
}

module.exports = {define, block, fallback, proven, s, ss, x, h, none};
