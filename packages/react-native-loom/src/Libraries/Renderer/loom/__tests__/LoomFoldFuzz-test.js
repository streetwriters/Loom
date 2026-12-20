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

const {mulberry32, makeSource, makeInputs, compile, fromJSON, fromModel} = require('../../../../../tests/helpers/fuzzKit');
const {model} = require('../../../../../tests/helpers/fuzzModel');
const {setup} = require('../../../../../tests/helpers/eventsHarness');

const [seedFrom, seedTo] = (process.env.LOOM_FUZZ_SEEDS ?? '1-40').split('-').map(Number);
const STEPS = Number(process.env.LOOM_FUZZ_STEPS ?? 8);

const READ = {text: i => `p.t${i}`, flag: i => `p.b${i}`, id: i => `p.a${i}`, opacity: 'p.o', list: 'p.list', clones: true};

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
      const generated = makeSource(random, READ);
      // LOOM_FUZZ_SOURCE=<file>: fuzz the inputs of a fixed source (a shrunk reproduction).
      const source = process.env.LOOM_FUZZ_SOURCE ? require('fs').readFileSync(process.env.LOOM_FUZZ_SOURCE, 'utf8') : generated;
      const inputs = makeInputs(random, STEPS);
      const folded = compile(source, {fold: true, reactive: true}, name => (name === 'react/jsx-runtime' ? require('../LoomJsxRuntime') : require(name)));
      const plain = compile(source, {fold: false, reactive: false}, require);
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
