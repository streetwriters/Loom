'use strict';

process.env.LOOM_PROJECT_ROOT = require('path').join(__dirname, '../../../apps/loom-rntester');

const test = require('node:test');
const assert = require('node:assert');
const babel = require('@babel/core');
const path = require('node:path');
const {runtime} = require('../../paint/babel/paintEval');

const PLUGIN = path.join(__dirname, '../babel');

function compile(source, options, platform) {
  return babel.transformSync(source, {
    filename: '/app/src/Screen.js',
    babelrc: false,
    configFile: false,
    envName: 'development',
    caller: {name: 'test', platform: platform === undefined ? 'ios' : platform || undefined},
    plugins: [[PLUGIN, {listBind: false, fold: false, ...(options || {})}], '@babel/plugin-transform-modules-commonjs'],
  }).code;
}

/** How many times the compiled code calls the drawing function `name`. */
function calls(out, name) {
  return (out.match(new RegExp(`\\.${name}\\)?\\(`, 'g')) || []).length;
}

const HEAD = "import {paint, warp, bleed, above, roundRect, circle, rect, text, group, linear, clock} from '@react-native-loom/paint'; import {useGestureSource} from 'react-native-loom';\nimport {View} from 'react-native';\n";

/** Runs compiled code against the real paint runtime; `module.exports` of the code is returned. */
function run(code) {
  const rt = runtime('ios', __dirname);
  const module_ = {exports: {}};
  const require_ = name => {
    if (name === '@react-native-loom/paint') {
      return {...rt.paint, svg: rt.svg.svg};
    }
    if (name === '@react-native-loom/paint/runtime') {
      return {paintConst: (value, encoding) => rt.paint.constant(value, encoding), paintProgram: (value, encoding) => rt.paint.program(value, encoding)};
    }
    return {View: 'View'};
  };
  // eslint-disable-next-line no-new-func
  new Function('require', 'module', 'exports', code)(require_, module_, module_.exports);
  return module_.exports;
}

function same(source, call) {
  const folded = run(compile(source));
  const plain = run(compile(source, {paint: false}));
  assert.deepStrictEqual(folded[call.name](...call.args), plain[call.name](...call.args));
  return compile(source);
}

test('a drawing that depends on nothing is built by the compiler', () => {
  const src = HEAD + "export const make = () => paint(({w, h}) => [bleed(8), roundRect({w, h, radius: 12, fill: '#ff0000', shadow: {color: '#00ff00', blur: 4}})]);";
  const out = same(src, {name: 'make', args: []});
  assert.match(out, /paint(Const|Program)\(/);
  assert.equal(calls(out, 'roundRect'), 0);
});

test('module constants, build-function locals and loops are run by the compiler', () => {
  const src =
    HEAD +
    "const R = 6;\nconst COLORS = ['#ff0000', '#00ff00'];\nexport const make = () => paint(({w}) => {\n  const gap = R * 2;\n  const out = [];\n  for (let i = 0; i < 4; i++) out.push(circle({x: i * gap, y: 4, radius: R, fill: COLORS[i % 2]}));\n  out.push(rect({w, h: 4, fill: linear([0, 0], [10, 0], ['#ff0000', '#00ff00'])}));\n  return out;\n});";
  const out = same(src, {name: 'make', args: []});
  assert.match(out, /paint(Const|Program)\(/);
  assert.equal(calls(out, 'circle'), 0);
});

test('time and noise based values are evaluated into the program', () => {
  const src = HEAD + "export const make = () => paint(() => [circle({x: clock.loop(2000).lerp(10, 90), y: 5, radius: 4, fill: '#ff0000'})]);";
  const out = same(src, {name: 'make', args: []});
  assert.match(out, /paint(Const|Program)\(/);
});

test('a warp effect with fixed numbers is built by the compiler', () => {
  const src = HEAD + "export const make = () => warp.curl({fold: 80, radius: 12});";
  const out = same(src, {name: 'make', args: []});
  assert.match(out, /paint(Const|Program)\(/);
  assert.equal(calls(out, 'curl'), 0);
});

test('a drawing at the top of a file is a literal, not a call', () => {
  const src = HEAD + "export const card = paint(() => [circle({x: 1, y: 2, radius: 3, fill: '#ff0000'})]);";
  const out = compile(src);
  assert.match(out, /card = _loomPaint\d*\.paintProgram\(/);
  assert.deepStrictEqual(run(out).card, run(compile(src, {paint: false})).card);
});

test('in a component, the shapes that depend on nothing are built by the compiler and the rest stay code', () => {
  const src =
    HEAD +
    "export const make = ({color, n}) => paint(({w, h}) => [\n  roundRect({w, h, radius: 8, fill: '#ff0000'}),\n  circle({x: 5, y: 5, radius: n, fill: color}),\n  group({alpha: 0.5}, [circle({radius: 2, fill: '#00ff00'})]),\n]);";
  const out = same(src, {name: 'make', args: [{color: '#0000ff', n: 7}]});
  assert.equal(calls(out, 'circle'), 1); // the one that reads the props
  assert.equal(calls(out, 'roundRect'), 0);
  assert.equal(calls(out, 'group'), 0);
  // The folded parts are kept between renders.
  const made = run(out).make;
  assert.strictEqual(made({color: '#0000ff', n: 1}).below[0].t, 'roundRect');
});

test('a part that reads a hook result or a mutable value stays code', () => {
  const hook = compile(HEAD + "export function A() { const gesture = useGestureSource(); return paint(() => [circle({x: gesture.focalX, y: 1, radius: 3, fill: '#fff'})]); }");
  assert.equal(calls(hook, 'circle'), 1);
  const mutable = compile(HEAD + "let r = 3;\nexport const make = () => paint(() => [circle({radius: r, fill: '#ff0000'})]);\nr = 4;");
  assert.equal(calls(mutable, 'circle'), 1);
  const call = compile(HEAD + "import {radius} from './sizes';\nexport const make = () => paint(() => [circle({radius: radius(), fill: '#ff0000'})]);");
  assert.equal(calls(call, 'circle'), 1);
});

test('values that differ from run to run stay code', () => {
  const random = compile(HEAD + "export const make = () => paint(() => [circle({radius: Math.random() * 9, fill: '#ff0000'})]);");
  assert.equal(calls(random, 'circle'), 1);
  assert.doesNotMatch(random, /paint(Const|Program)/);
});

test('a drawing that reads only values from other files is built once, on first use', () => {
  const out = compile(HEAD + "import {SIZE} from './sizes';\nexport const make = () => paint(() => [circle({radius: SIZE, fill: '#ff0000'})]);");
  assert.match(out, /let _paint;/);
  assert.match(out, /_paint \|\| \(_paint = /);
});

test('an invalid drawing is left to report its error at run time', () => {
  const out = compile(HEAD + "export const make = () => paint(() => [circle({radius: 'x', fill: '#ff0000'})]);");
  assert.doesNotMatch(out, /paint(Const|Program)/);
  assert.equal(calls(out, 'circle'), 1);
});

test('colors are processed for the platform being built', () => {
  const src = HEAD + "export const make = () => paint(() => [circle({radius: 2, fill: '#ff0000'})]);";
  const ios = JSON.stringify(run(compile(src, {}, 'ios')).make());
  const android = JSON.stringify(run(compile(src, {}, 'android')).make());
  assert.match(ios, /4294901760/);
  assert.match(android, /-65536/);
});

test('without a platform nothing is built ahead of time, and the first-use caching still applies', () => {
  const out = compile(HEAD + "export const make = () => paint(() => [circle({radius: 2, fill: '#ff0000'})]);", {}, '');
  assert.doesNotMatch(out, /paint(Const|Program)/);
  assert.match(out, /let _paint;/);
});

test('a compiled drawing from another version is refused', () => {
  const rt = runtime('ios', __dirname);
  assert.throws(() => rt.paint.constant({v: 1}, rt.encoding + 1), /another version/);
});

test('the feature can be switched off', () => {
  const out = compile(HEAD + "export const make = () => paint(() => [circle({radius: 3, fill: '#ff0000'})]);", {paint: false});
  assert.doesNotMatch(out, /paint(Const|Program)|let _paint/);
});

test('TypeScript sources are built ahead of time too', () => {
  const src =
    "import {paint, roundRect, circle} from '@react-native-loom/paint';\nconst W: number = 240;\nconst COLORS = ['#ff0000', '#00ff00'] as const;\nexport const make = (): unknown => paint(({w, h}: {w: unknown; h: unknown}) => [roundRect({w, h, radius: (W / 20) as number, fill: COLORS[0]}), circle({x: 1, y: 2, radius: 3, fill: COLORS[1]!})]);";
  const compileTs = options =>
    babel.transformSync(src, {
      filename: '/app/src/Screen.tsx',
      babelrc: false,
      configFile: false,
      caller: {name: 'test', platform: 'ios'},
      plugins: [[PLUGIN, {listBind: false, fold: false, ...(options || {})}], ['@babel/plugin-transform-typescript', {isTSX: true}], '@babel/plugin-transform-modules-commonjs'],
    }).code;
  const out = compileTs();
  assert.match(out, /paint(Const|Program)\(/);
  assert.deepStrictEqual(run(out).make(), run(compileTs({paint: false})).make());
});

test('helper functions that build shapes are run by the compiler', () => {
  const arrow = same(
    HEAD + "const face = (label, x) => group({translate: [x, 0]}, [roundRect({w: 20, h: 10, radius: 3, fill: '#ff0000'}), text({text: label, x: 10, y: 8, size: 9, fill: '#fff'})]);\nexport const make = () => paint(() => [face('A', 0), face('B', 30)]);",
    {name: 'make', args: []},
  );
  assert.match(arrow, /paint(Const|Program)\(/);
  assert.doesNotMatch(arrow, /face\)?\('A'/); // the call to the helper is gone from the drawing
  const declaration = same(
    HEAD + "function dot(x) { return circle({x, y: 2, radius: 2, fill: '#00ff00'}); }\nexport const make = () => paint(() => [dot(1), dot(5)]);",
    {name: 'make', args: []},
  );
  assert.match(declaration, /paint(Const|Program)\(/);
});

test('a helper that reads a changing value keeps the drawing as code', () => {
  const out = compile(HEAD + "let n = 1;\nconst dot = x => circle({x, y: 2, radius: n, fill: '#00ff00'});\nexport const make = () => paint(() => [dot(1)]);\nn = 2;");
  assert.doesNotMatch(out, /paint(Const|Program)/);
});

test('a constant declared in the component counts as a constant', () => {
  const src =
    HEAD +
    "export function make({n}) {\n  const spin = clock.loop(1000).lerp(0, 90);\n  return paint(() => [circle({x: spin, y: 2, radius: 3, fill: '#ff0000'}), circle({x: 1, y: 2, radius: n, fill: '#00ff00'})]);\n}";
  const out = same(src, {name: 'make', args: [{n: 4}]});
  assert.equal(calls(out, 'circle'), 1); // only the one that reads the prop
});

test('a constant the file changes somewhere is not built ahead of time', () => {
  const out = compile(HEAD + "const list = [1, 2];\nlist.push(3);\nexport const make = () => paint(() => [circle({radius: list.length, fill: '#ff0000'})]);");
  assert.doesNotMatch(out, /paint(Const|Program)/);
});

test('it works on code the React Native preset has not yet changed: const stays const in the pass', () => {
  const src = HEAD + "const R = 4;\nexport const make = () => paint(() => [circle({radius: R, fill: '#ff0000'})]);";
  const out = babel.transformSync(src, {
    filename: '/app/src/Screen.js',
    babelrc: false,
    configFile: false,
    caller: {name: 'test', platform: 'ios'},
    plugins: [[PLUGIN, {listBind: false, fold: false}], '@babel/plugin-transform-block-scoping', '@babel/plugin-transform-modules-commonjs'],
  }).code;
  assert.match(out, /paint(Const|Program)\(/);
});

test('an svg drawing with fixed parts is built ahead of time', () => {
  const src =
    "import {paint, svg, clock} from '@react-native-loom/paint';\nconst ART = '<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 20 20\"><g id=\"wheel\"><circle cx=\"10\" cy=\"10\" r=\"5\" fill=\"#ff0000\"/></g><path id=\"wave\" d=\"M0 0 L10 10\" stroke=\"#00ff00\" fill=\"none\"/></svg>';\nexport const make = () => paint(() => svg(ART, {parts: {wheel: {rotate: clock.mul(90)}, wave: {trim: [0, 1]}}}));";
  const out = same(src, {name: 'make', args: []});
  assert.match(out, /paint(Const|Program)\(/);
});
