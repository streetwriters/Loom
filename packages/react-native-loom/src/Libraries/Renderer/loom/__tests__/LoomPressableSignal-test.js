/**
 * Pressable's pressed style under the Loom JS renderer.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: () => true, hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
  defineKey: name => name, defineType: name => name, styleTable: {attrs: {}, process: {}},
}));
jest.mock('../LoomRNContract', () => require('../../../../../tests/helpers/rnContract'));
// In an app the shim resolves to Loom's renderer; here each member forwards to it at call time (the renderer is
// still loading when RendererImplementation copies the members).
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

/**
 * Loom's Pressable under the Loom JS renderer: a function `style` follows an internal pressed signal, so a press
 * updates the keys that differ between the two states with no React render. A style that cannot be bound that way,
 * a function `children`, or another renderer renders on press as React Native does.
 */
describe('Pressable pressed style', () => {
  let h;
  let e;
  let Pressable;
  const mountCounting = element => {
    let commits = 0;
    h.mount(e(h.React.Profiler, {id: 'p', onRender: () => commits++}, element));
    return () => commits;
  };
  const hostOf = ref =>
    require('react-native/react-private-interface').getInternalInstanceHandleFromPublicInstance(ref.current).stateNode;
  const press = (ref, phase) => {
    h.touch(phase === 'in' ? 'topTouchStart' : 'topTouchEnd', ref);
    h.act(() => {
      jest.runAllTimers();
    });
  };

  function start(settings) {
    // The JS renderer is chosen when the app is bundled: a Fabric bundle gets an empty choice module.
    if (settings.jsRenderer === 'loom') {
      jest.dontMock('../LoomJsRendererChoice');
    } else {
      jest.doMock('../LoomJsRendererChoice', () => ({}));
    }
    jest.useFakeTimers();
    h = setup(true, {settings});
    e = h.React.createElement;
    Pressable = require('../../../Components/Pressable/Pressable').default;
  }
  afterEach(() => {
    jest.useRealTimers();
  });

  it('updates the pressed keys without a render', () => {
    start({jsRenderer: 'loom'});
    const ref = h.React.createRef();
    const commits = mountCounting(
      e(Pressable, {ref, onPress: () => {}, style: ({pressed}) => [{padding: 2, backgroundColor: pressed ? 'red' : 'blue'}, pressed && {opacity: 0.5}]}),
    );
    const before = commits();
    expect(hostOf(ref).currentProps.style).toMatchObject({padding: 2, backgroundColor: 'blue'});
    expect(hostOf(ref).currentProps.style.opacity).toBeUndefined();
    press(ref, 'in');
    expect(hostOf(ref).currentProps.style).toMatchObject({padding: 2, backgroundColor: 'red', opacity: 0.5});
    press(ref, 'out');
    expect(hostOf(ref).currentProps.style).toMatchObject({padding: 2, backgroundColor: 'blue'});
    expect(hostOf(ref).currentProps.style.opacity).toBeUndefined();
    expect(commits()).toBe(before);
  });

  it('renders for a pressed value it cannot bind (a transform)', () => {
    start({jsRenderer: 'loom'});
    const ref = h.React.createRef();
    const commits = mountCounting(e(Pressable, {ref, style: ({pressed}) => ({transform: [{scale: pressed ? 0.9 : 1}]})}));
    const before = commits();
    press(ref, 'in');
    expect(commits()).toBeGreaterThan(before);
  });

  it('renders for function children', () => {
    start({jsRenderer: 'loom'});
    const ref = h.React.createRef();
    const commits = mountCounting(e(Pressable, {ref, style: ({pressed}) => ({opacity: pressed ? 0.5 : 1}), children: ({pressed}) => (pressed ? null : null)}));
    const before = commits();
    press(ref, 'in');
    expect(commits()).toBeGreaterThan(before);
  });

  it('renders on press under the Fabric JS renderer', () => {
    start({});
    const ref = h.React.createRef();
    const commits = mountCounting(e(Pressable, {ref, style: ({pressed}) => ({opacity: pressed ? 0.5 : 1})}));
    const before = commits();
    press(ref, 'in');
    expect(commits()).toBeGreaterThan(before);
    expect(hostOf(ref).currentProps.style).toMatchObject({opacity: 0.5});
  });
});
