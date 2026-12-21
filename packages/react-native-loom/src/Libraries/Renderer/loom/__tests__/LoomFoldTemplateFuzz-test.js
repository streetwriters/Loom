/**
 * Differential fuzzer for block templates: the same seeded random JSX (static and dynamic props and text, conditional holes,
 * mapped lists, components) is mounted and updated twice, with templates off (every node written by its own ops) and on
 * (one INSTANTIATE per block), and the real commit buffer of each run is decoded by tests/helpers/wireModel.js, a reader
 * that follows LoomCommitReader.cpp. The two decoded view trees must be equal after every update.
 * LOOM_FUZZ_SEEDS=<from>-<to> (default 1-40) sets the seed range; LOOM_FUZZ_STEPS the updates per seed.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('react-native', () => ({View: 'RCTView', Text: 'RCTText'}));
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
const {createReader} = require('../../../../../tests/helpers/wireModel');
const {setup} = require('../../../../../tests/helpers/eventsHarness');

const [seedFrom, seedTo] = (process.env.LOOM_FUZZ_SEEDS ?? '1-40').split('-').map(Number);
const STEPS = Number(process.env.LOOM_FUZZ_STEPS ?? 8);

const READ = {text: i => `p.t${i}`, flag: i => `p.b${i}`, id: i => `p.a${i}`, opacity: 'p.o', list: 'p.list', clones: true, nestedText: true};


const dumpDir = process.env.LOOM_FUZZ_DUMP;

function run(seed, templates, totals) {
  const dump = [];
  let pending = [];
  global.__LOOM_TEMPLATES = templates;
  const reader = createReader();
  const h = setup(true, {settings: {jsRenderer: 'loom', jsFold: true}, extra: {
    loomCommit: (rootTag, defs, defsLength, ops, opsLength, side) => {
      if (dumpDir) {
        pending.push({rootTag, defs: Array.from(new Float64Array(defs, 0, defsLength)), ops: Array.from(new Float64Array(ops, 0, opsLength)), side: side.map(v => (v !== null && typeof v === 'object' && Object.getPrototypeOf(v) !== Object.prototype && !Array.isArray(v) ? null : typeof v === 'function' ? null : v))});
      }
      reader.commit(rootTag, defs, defsLength, ops, opsLength, side);
    },
  }});
  const {React, act} = h;
  const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
  const attributes = {style: require('react-native/Libraries/Components/View/ReactNativeStyleAttributes').default, testID: true, nativeID: true, accessible: true, accessibilityLabel: true, importantForAccessibility: true};
  Object.assign(Registry.get('RCTView').validAttributes, attributes);
  Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: attributes}));
  Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: attributes}));
  const Renderer = require('../LoomRenderer');
  const random = mulberry32(seed);
  const source = makeSource(random, READ);
  const inputs = makeInputs(random, STEPS);
  const folded = compile(source, {fold: true, reactive: true}, name => (name === 'react/jsx-runtime' ? require('../LoomJsxRuntime') : require(name)));
  const rootTag = 11;
  const trees = [];
  inputs.forEach(p => {
    act(() => {
      Renderer.render(React.createElement(folded.default, {p}), rootTag, null, true);
    });
    trees.push(reader.tree(rootTag));
    if (dumpDir) {
      dump.push({commits: pending, tree: reader.snapshot(rootTag)});
      pending = [];
    }
  });
  for (const [key, value] of Object.entries(reader.counts)) totals[key] = (totals[key] ?? 0) + value;
  return {source, inputs, trees, dump};
}

describe('block templates against per-node writes', () => {
  const totals = {};
  for (let seed = seedFrom; seed <= seedTo; seed++) {
    it(`seed ${seed}`, () => {
      const plain = run(seed, false, {});
      const templated = run(seed, true, totals);
      if (dumpDir) {
        const fs = require('fs');
        fs.mkdirSync(dumpDir, {recursive: true});
        const expected = plain.dump.map(commit => commit.tree);
        const write = (name, run) => fs.writeFileSync(`${dumpDir}/${name}-${seed}.json`, JSON.stringify(run.dump.map((commit, i) => ({...commit, tree: expected[i]}))));
        write('plain', plain);
        write('templates', templated);
      }
      plain.trees.forEach((tree, step) => {
        if (JSON.stringify(tree) !== JSON.stringify(templated.trees[step])) {
          throw new Error(`seed ${seed} step ${step}\n${plain.source}\ninputs ${JSON.stringify(plain.inputs[step])}\nper node ${JSON.stringify(tree)}\ntemplates ${JSON.stringify(templated.trees[step])}`);
        }
      });
    });
  }
  afterAll(() => {
    if (process.env.LOOM_FUZZ_REPORT) {
      require('fs').appendFileSync(process.env.LOOM_FUZZ_REPORT, JSON.stringify({seeds: [seedFrom, seedTo], steps: STEPS, templated: totals}) + '\n');
    }
  });
});
