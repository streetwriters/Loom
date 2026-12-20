/**
 * Differential fuzzer for signal reads without a hook: seeded random JSX reads signals in props, styles, text, conditions and
 * lists, goes through `react-native-loom/babel` (reactive reads, then the fold) and mounts under Loom's renderer, with updates
 * that bind to the native view and skip the render. After every batch of signal writes, the native tree (the real commit
 * buffer, decoded into a model of the views) must equal what React renders for the same code with no compiler, reading the
 * same signal values. A `Text` bound inside a user component needs React Native's own `Text`, which this setup replaces with a
 * host stand-in, so user components are left out. LOOM_FUZZ_SEEDS=<from>-<to> (default 1-40) sets the seed range; LOOM_FUZZ_STEPS the write batches per seed.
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

jest.mock('../LoomShell', () => ({LoomShell: 'RCTView'}));
jest.mock('../LoomDevOverlay', () => ({LoomDevOverlay: () => null}));
jest.mock('react-native-loom', () => new Proxy({}, {get: (_, key) => require('../../../Loom/index.js')[key]}));

const {mulberry32, makeSource, compile, fromJSON, fromModel} = require('../../../../../tests/helpers/fuzzKit');
const {model} = require('../../../../../tests/helpers/fuzzModel');
const {setup} = require('../../../../../tests/helpers/eventsHarness');

const [seedFrom, seedTo] = (process.env.LOOM_FUZZ_SEEDS ?? '1-40').split('-').map(Number);
const STEPS = Number(process.env.LOOM_FUZZ_STEPS ?? 8);
const WORDS = ['', 'x', 'yz', 'a b', '7'];

const READ = {text: i => `sT${i}.value`, flag: i => `sB${i}.value`, id: i => `sA${i}.value`, opacity: 'sO.value', list: 'sList.value', components: false};

const flushBound = async () => {
  for (let i = 0; i < 3; i++) {
    await Promise.resolve();
    jest.runAllTicks();
  }
  jest.runOnlyPendingTimers();
  await Promise.resolve();
};

function withSignals(source, random) {
  const pick = n => Math.floor(random() * n);
  const initial = {};
  const names = [];
  const declare = (name, value) => {
    initial[name] = value;
    names.push(name);
    return `const ${name} = signal(${JSON.stringify(value)});`;
  };
  const lines = [];
  for (let i = 0; i < 4; i++) {
    lines.push(declare(`sT${i}`, WORDS[pick(5)]), declare(`sB${i}`, random() < 0.5), declare(`sA${i}`, 'a' + pick(3)));
  }
  lines.push(declare('sO', pick(5) / 4), declare('sList', [pick(6), pick(6) + 6]));
  const head = `import {View, Text} from 'react-native';\nimport {signal} from 'react-native-loom';\n${lines.join('\n')}\nexport const sigs = {${names.join(', ')}};`;
  return source.replace("import {View, Text} from 'react-native';", head);
}

function nextValue(random, name) {
  const pick = n => Math.floor(random() * n);
  if (name.startsWith('sT')) return WORDS[pick(5)];
  if (name.startsWith('sB')) return random() < 0.5;
  if (name.startsWith('sA')) return 'a' + pick(3);
  if (name === 'sO') return pick(5) / 4;
  return Array.from({length: pick(4)}, () => pick(8)).filter((v, i, all) => all.indexOf(v) === i).sort(() => random() - 0.5);
}

// A raw text is no native view: the empty ones a folded text slot holds are dropped on both sides.
const clean = tree => JSON.stringify(tree);

describe('signal reads against plain React', () => {
  beforeEach(() => jest.useFakeTimers());
  afterEach(() => jest.useRealTimers());
  for (let seed = seedFrom; seed <= seedTo; seed++) {
    it(`seed ${seed}`, async () => {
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
      // LOOM_FUZZ_SOURCE=<file>: a fixed source (with its own signals and `sigs` export) instead of a generated one.
      const generated = withSignals(makeSource(random, READ), mulberry32(seed + 100000));
      const source = process.env.LOOM_FUZZ_SOURCE ? require('fs').readFileSync(process.env.LOOM_FUZZ_SOURCE, 'utf8') : generated;
      // Metro serves Loom's JSX runtime in place of React's; the reference code uses React's.
      const loomLoad = name => (name === 'react/jsx-runtime' ? require('../LoomJsxRuntime') : require(name));
      const loom = compile(source, {fold: true, reactive: true}, loomLoad);
      const plain = compile(source, {fold: false, reactive: false}, require);
      const rootTag = 11;
      model.roots.set(rootTag, true);
      let reference;
      act(() => {
        reference = TestRenderer.create(null);
      });
      const check = async step => {
        await flushBound();
        act(() => {
          reference.update(React.createElement(plain.default, {key: step}));
        });
        const expected = fromJSON(reference.toJSON());
        const container = model.nodes.get(rootTag);
        const actual = fromModel(container === undefined ? [] : container.children);
        if (clean(expected) !== clean(actual)) {
          throw new Error(`seed ${seed} step ${step}\n${source}\nvalues ${JSON.stringify(Object.fromEntries(Object.entries(loom.sigs).map(([k, v]) => [k, v.value])))}\nexpected ${clean(expected)}\nactual   ${clean(actual)}`);
        }
      };
      try {
        act(() => {
          Renderer.render(React.createElement(loom.default), rootTag, null, true);
        });
        await check(0);
      } catch (error) {
        error.message += `\nseed ${seed}\n${source}`;
        throw error;
      }
      const names = Object.keys(loom.sigs);
      for (let step = 1; step <= STEPS; step++) {
        const writes = 1 + Math.floor(random() * 3);
        for (let w = 0; w < writes; w++) {
          const name = names[Math.floor(random() * names.length)];
          const value = nextValue(random, name);
          act(() => {
            loom.sigs[name].value = value;
            plain.sigs[name].value = value;
          });
        }
        await check(step);
      }
    });
  }
});
