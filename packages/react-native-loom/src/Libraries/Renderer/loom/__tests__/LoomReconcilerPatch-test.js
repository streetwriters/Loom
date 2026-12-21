/**
 * Loom's react-reconciler patch (lib/reconcilerPatch.js): a context walk that found no changed provider marks the
 * ancestors it passed, so the next bailed-out sibling stops early. A context consumer must still update when its
 * provider's value changes in the same render as updates elsewhere in the tree: in siblings outside the provider (whose
 * walks find no change and mark ancestors above it) and inside it (whose walks find the change). The scenarios run on
 * the patched reconciler and on the original, with the same results.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

const path = require('path');

jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: () => true, hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
  defineKey: name => name, defineType: name => name, styleTable: {attrs: {}, process: {}},
}));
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

const {setup} = require('../../../../../tests/helpers/eventsHarness');

// The patched copy, next to the workspace's own install (so it shares the tests' `react`).
const WORKSPACE = path.resolve(__dirname, '../../../../../../..');
const patchedDir = () =>
  require('../../../../../lib/reconcilerPatch').patchedReconcilerDir(WORKSPACE, require('../../../../../lib/jsRenderer').resolveReconcilerDir());

let mockLoaded = null;

describe.each([['patched', true], ['original', false]])('context propagation, %s reconciler', (_name, patched) => {
  let h;
  afterEach(() => {
    // The renderer ran on the reconciler this block is for.
    expect(mockLoaded).toBe(patched ? 'patched' : null);
    mockLoaded = null;
  });
  beforeEach(() => {
    if (patched) {
      const dir = patchedDir();
      jest.doMock('react-reconciler', () => {
        mockLoaded = 'patched';
        const source = require('fs').readFileSync(path.join(dir, 'cjs', 'react-reconciler.development.js'), 'utf8');
        if (!source.includes('loomCleared')) {
          throw new Error('the copy is not patched');
        }
        return require(dir);
      });
      jest.doMock('react-reconciler/constants', () => require(path.join(dir, 'constants.js')));
    } else {
      jest.dontMock('react-reconciler');
      jest.dontMock('react-reconciler/constants');
    }
    h = setup(true);
  });

  function build() {
    const {React} = h;
    const Ctx = React.createContext('a');
    const seen = [];
    const setters = {};
    const Leaf = React.memo(function Leaf() {
      seen.push(React.useContext(Ctx));
      return null;
    });
    function Counter({name}) {
      const [count, setCount] = React.useState(0);
      setters[name] = setCount;
      return React.createElement('RCTView', {nativeID: name + count});
    }
    // Memo walls, so the consumer is reached only by context propagation.
    const Wall = React.memo(function Wall({children}) {
      return React.createElement('RCTView', null, children);
    });
    let setValue;
    function App() {
      const [value, set] = React.useState('a');
      setValue = set;
      return React.createElement(
        'RCTView',
        null,
        React.createElement(Counter, {name: 'outside1'}),
        React.createElement(Counter, {name: 'outside2'}),
        React.createElement(
          Ctx.Provider,
          {value},
          React.createElement(
            Wall,
            null,
            React.createElement(Counter, {name: 'inside1'}),
            React.createElement(Wall, null, React.createElement(Leaf)),
            React.createElement(Counter, {name: 'inside2'}),
          ),
        ),
        React.createElement(Counter, {name: 'outside3'}),
      );
    }
    h.mount(React.createElement(App));
    return {seen, setters, setValue: v => setValue(v)};
  }

  it('updates a memoized consumer when the value changes with siblings outside the provider updating', () => {
    const {seen, setters, setValue} = build();
    expect(seen).toEqual(['a']);
    h.act(() => {
      setters.outside1(n => n + 1);
      setters.outside3(n => n + 1);
      setValue('b');
    });
    expect(seen).toEqual(['a', 'b']);
  });

  it('updates it with siblings inside the provider updating in the same render', () => {
    const {seen, setters, setValue} = build();
    h.act(() => {
      setters.inside1(n => n + 1);
      setters.inside2(n => n + 1);
      setters.outside2(n => n + 1);
      setValue('c');
    });
    expect(seen).toEqual(['a', 'c']);
  });

  it('does not render the consumer when only siblings update, then still sees a later change', () => {
    const {seen, setters, setValue} = build();
    h.act(() => {
      setters.outside1(n => n + 1);
      setters.inside1(n => n + 1);
    });
    expect(seen).toEqual(['a']);
    h.act(() => {
      setters.inside2(n => n + 1);
      setValue('d');
    });
    expect(seen).toEqual(['a', 'd']);
  });
});
