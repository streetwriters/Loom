/**
 * Differential fuzzer for folding: seeded random JSX (static and dynamic props, dynamic text, conditional holes, mapped
 * lists, components) is compiled twice, with and without `react-native-loom/babel`'s fold, and rendered through a
 * sequence of changing inputs. The native tree the folded blocks commit (the real commit buffer, decoded into a model of
 * the views, templates off) must equal React's own tree for the unfolded code, after every update.
 * LOOM_FUZZ_SEEDS=<from>-<to> (default 1-40) sets the seed range; LOOM_FUZZ_STEPS the updates per seed.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};
global.__LOOM_TEMPLATES = false;

jest.mock('react-native', () => ({View: 'RCTView', Text: 'RCTText'}));
jest.mock('../LoomBuffer', () => require('../../../../../tests/helpers/fuzzModel').recorder(jest.requireActual('../LoomBuffer')));
jest.mock('../LoomRNContract', () => require('../../../../../tests/helpers/rnContract'));
jest.mock('react-native/Libraries/Renderer/shims/ReactFabric', () => ({
  __esModule: true,
  default: new Proxy({}, {get: (_, key) => (...args) => require('../LoomRenderer')[key](...args)}),
}));
jest.mock('react-native/Libraries/Utilities/NativePlatformConstantsIOS', () => ({
  __esModule: true,
  default: {getConstants: () => ({isTesting: true, reactNativeVersion: {major: 0, minor: 89, patch: 0}, osVersion: '1', interfaceIdiom: 'phone', forceTouchAvailable: false, systemName: 'iOS'})},
}));
jest.mock('react-native/Libraries/Components/TextInput/TextInputState', () => ({__esModule: true, default: {}}));
jest.mock('react-native/Libraries/Components/View/ViewNativeComponent', () => ({__esModule: true, default: 'RCTView'}));
jest.mock('../../../../../../../node_modules/react-native/src/private/webapis/dom/nodes/specs/NativeDOM', () => ({
  __esModule: true,
  default: require('../../../../../tests/helpers/fakeNativeDOM'),
}));
jest.mock('../../../Components/View/View', () => ({__esModule: true, default: function View() {}, loomHostViewProps: props => props}));
jest.mock('../../../Text/TextNativeComponent', () => ({NativeText: 'RCTText', NativeVirtualText: 'RCTVirtualText'}));
jest.mock('../../../Text/Text', () => ({__esModule: true, default: function Text() {}, loomHostTextProps: props => props, loomBlockTextProps: props => ({...props}), loomBlockTextStyle: style => style}));

const babel = require('@babel/core');
const {model} = require('../../../../../tests/helpers/fuzzModel');
const {setup} = require('../../../../../tests/helpers/eventsHarness');

const [seedFrom, seedTo] = (process.env.LOOM_FUZZ_SEEDS ?? '1-40').split('-').map(Number);
const STEPS = Number(process.env.LOOM_FUZZ_STEPS ?? 8);

function mulberry32(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

/** Random JSX source over an input object `p` (t0-t3 texts, b0-b3 flags, a0-a3 ids, list, o opacity). */
function makeSource(random) {
  const pick = n => Math.floor(random() * n);
  const chance = q => random() < q;
  let counter = 0;
  const dynamicProp = () => `p.a${pick(4)}`;
  function props() {
    const parts = [`testID="s${++counter}"`];
    if (chance(0.4)) parts.push(`accessibilityLabel={${dynamicProp()}}`);
    if (chance(0.3)) parts.push(`accessibilityLabel="fixed${pick(3)}"`);
    if (chance(0.4)) parts.push(`style={{opacity: p.o, width: ${pick(50) + 1}}}`);
    if (chance(0.3)) parts.push(`style={{height: ${pick(50) + 1}}}`);
    return parts.join(' ');
  }
  function textNode() {
    const parts = [];
    for (let i = pick(3) + (chance(0.3) ? 0 : 1); i > 0; i--) parts.push(chance(0.5) ? `{p.t${pick(4)}}` : ['a', 'b c', '1'][pick(3)]);
    return `<Text ${props()}>${parts.join('')}</Text>`;
  }
  function node(depth) {
    if (depth >= 3 || chance(0.25)) return textNode();
    const kids = [];
    for (let i = pick(depth === 0 ? 5 : 4); i > 0; i--) kids.push(child(depth + 1));
    return `<View ${props()}>${kids.join('')}</View>`;
  }
  function child(depth) {
    const roll = pick(10);
    if (roll < 5) return node(depth);
    if (roll < 7) return `{p.b${pick(4)} && ${node(depth)}}`;
    if (roll < 8) return `{p.b${pick(4)} ? ${node(depth)} : ${node(depth)}}`;
    if (roll < 9) return `{p.list.map(i => <View key={i} testID={'i' + i}>${node(depth + 1)}</View>)}`;
    return `<Box id="c${++counter}">${node(depth)}</Box>`;
  }
  return `import {View, Text} from 'react-native';
export function Box({id, children}) { return <View testID={id}>{children}</View>; }
export default function App({p}) { return ${node(0)}; }`;
}

function makeInputs(random, steps) {
  const pick = n => Math.floor(random() * n);
  const words = ['', 'x', 'yz', 'a b', '7'];
  const one = () => ({
    t0: words[pick(5)], t1: words[pick(5)], t2: words[pick(5)], t3: words[pick(5)],
    b0: random() < 0.5, b1: random() < 0.5, b2: random() < 0.5, b3: random() < 0.5,
    a0: 'a' + pick(3), a1: 'a' + pick(3), a2: 'a' + pick(3), a3: 'a' + pick(3),
    o: pick(5) / 4,
    list: Array.from({length: pick(4)}, () => pick(6)).filter((v, i, all) => all.indexOf(v) === i).sort(() => random() - 0.5),
  });
  return Array.from({length: steps + 1}, one);
}

function compile(source, fold, React) {
  const result = babel.transformSync(source, {
    filename: 'fuzz.jsx',
    babelrc: false,
    configFile: false,
    sourceType: 'module',
    plugins: [
      ...(fold ? [[require.resolve('../../../../../babel'), {fold: true, signals: false}]] : []),
      [require.resolve('@babel/plugin-transform-react-jsx'), {runtime: 'automatic'}],
      require.resolve('@babel/plugin-transform-modules-commonjs'),
    ],
  });
  const exports = {};
  const load = name => require(name);
  new Function('require', 'exports', result.code)(load, exports);
  return exports;
}

function normalizeProps(props) {
  const flatten = style => (Array.isArray(style) ? Object.assign({}, ...style.map(flatten)) : style == null || style === false ? {} : style);
  const out = {};
  for (const key of Object.keys(props ?? {}).sort()) {
    if (key === 'children' || props[key] == null) continue;
    out[key] = key === 'style' ? flatten(props[key]) : props[key];
  }
  if (out.style !== undefined && Object.keys(out.style).length === 0) delete out.style;
  return JSON.stringify(out);
}

function fromJSON(json) {
  if (json === null) return [];
  return (Array.isArray(json) ? json : [json]).map(function convert(item) {
    return typeof item === 'string' ? item : [item.type, normalizeProps(item.props), ...(item.children ?? []).map(convert)];
  });
}

// A folded text slot holds an empty raw text where React creates none; a raw text is no native view, so the empty ones are dropped.
function fromModel(children) {
  return children
    .map(function convert(n) {
      if (n.type === null || n.text !== null) return n.text ?? '';
      return [n.type, normalizeProps(n.props), ...n.children.map(convert).filter(c => c !== '')];
    })
    .filter(c => c !== '');
}

describe('folded blocks against unfolded React', () => {
  for (let seed = seedFrom; seed <= seedTo; seed++) {
    it(`seed ${seed}`, () => {
      model.nodes.clear();
      model.roots.clear();
      model.side.clear();
      model.types.clear();
      const h = setup(true, {settings: {jsRenderer: 'loom', jsFold: true}, extra: {loomCommit: () => {}}});
      const {React, act} = h;
      const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
      Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
      Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
      const TestRenderer = require('react-test-renderer');
      const Renderer = require('../LoomRenderer');
      const random = mulberry32(seed);
      const generated = makeSource(random);
      // LOOM_FUZZ_SOURCE=<file>: fuzz the inputs of a fixed source (a shrunk reproduction).
      const source = process.env.LOOM_FUZZ_SOURCE ? require('fs').readFileSync(process.env.LOOM_FUZZ_SOURCE, 'utf8') : generated;
      const inputs = makeInputs(random, STEPS);
      const folded = compile(source, true, React);
      const plain = compile(source, false, React);
      const rootTag = 11;
      model.roots.set(rootTag, true);
      let reference;
      act(() => {
        reference = TestRenderer.create(null);
      });
      inputs.forEach((p, step) => {
        act(() => {
          reference.update(React.createElement(plain.default, {p}));
        });
        act(() => {
          Renderer.render(React.createElement(folded.default, {p}), rootTag, null, true);
        });
        const expected = fromJSON(reference.toJSON());
        const container = model.nodes.get(rootTag);
        const actual = fromModel(container === undefined ? [] : container.children);
        if (JSON.stringify(expected) !== JSON.stringify(actual)) {
          throw new Error(`seed ${seed} step ${step}\n${source}\ninputs ${JSON.stringify(p)}\nlists so far ${JSON.stringify(inputs.slice(0, step + 1).map(i => i.list))}\nexpected ${JSON.stringify(expected)}\nactual   ${JSON.stringify(actual)}`);
        }
      });
    });
  }
});
