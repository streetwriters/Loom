/**
 * Loom's View (src/Libraries/Components/View/View.js) against React Native's: the host view gets the same props from
 * the component and from `loomHostViewProps` (what the Loom JSX runtime gives the host element directly).
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('../../Renderer/loom/LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  writeCreateText: jest.fn(), sameProps: () => false, hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
  defineKey: name => name, defineType: name => name, styleTable: {attrs: {}, process: {}}, checkProps: () => {}, beginOp: () => {}, endOp: () => {},
}));
jest.mock('../../Renderer/loom/LoomRNContract', () => require('../../../../tests/helpers/rnContract'));
jest.mock('react-native/Libraries/Renderer/shims/ReactFabric', () => ({
  __esModule: true,
  default: new Proxy({}, {get: (_, key) => (...args) => require('../../Renderer/loom/LoomRenderer')[key](...args)}),
}));
jest.mock('react-native/Libraries/Utilities/NativePlatformConstantsIOS', () => ({
  __esModule: true,
  default: {getConstants: () => ({isTesting: true, reactNativeVersion: {major: 0, minor: 89, patch: 0}, osVersion: '1', interfaceIdiom: 'phone', forceTouchAvailable: false, systemName: 'iOS'})},
}));
jest.mock('react-native/Libraries/Components/TextInput/TextInputState', () => ({__esModule: true, default: {}}));
jest.mock('react-native/Libraries/Components/View/ViewNativeComponent', () => ({__esModule: true, default: 'RCTView'}));
jest.mock('../View/ViewNativeComponent', () => ({__esModule: true, default: 'RCTView'}));
jest.mock('../../../../../../node_modules/react-native/src/private/webapis/dom/nodes/specs/NativeDOM', () => ({
  __esModule: true,
  default: require('../../../../tests/helpers/fakeNativeDOM'),
}));

const {setup} = require('../../../../tests/helpers/eventsHarness');

const CASES = [
  ['plain', {testID: 'a', style: {padding: 2}}],
  ['aria', {'aria-label': 'x', 'aria-hidden': true, 'aria-live': 'off', 'aria-modal': true, 'aria-labelledby': 'a, b', id: 'i', tabIndex: 0}],
  ['state object', {accessibilityState: {checked: true, foo: 1}}],
  ['state with aria', {accessibilityState: {checked: true}, 'aria-busy': true, 'aria-selected': false}],
  ['value object', {accessibilityValue: {now: 1}, 'aria-valuemax': 5}],
];

function plain(props) {
  const out = {};
  for (const key of Object.keys(props)) {
    if (key !== 'children' && key !== 'ref') {
      out[key] = props[key];
    }
  }
  return out;
}

describe('View override', () => {
  let h;
  let Upstream;
  let Loom;
  let loomHostViewProps;
  beforeEach(() => {
    h = setup(true);
    Upstream = require('react-native/Libraries/Components/View/View').default;
    const loomView = require('../View/View');
    Loom = loomView.default;
    loomHostViewProps = loomView.loomHostViewProps;
  });

  function hostOf(ref) {
    const {getInternalInstanceHandleFromPublicInstance} = require('react-native/react-private-interface');
    return getInternalInstanceHandleFromPublicInstance(ref.current).memoizedProps;
  }

  it.each(CASES)('gives the host the same props as React Native: %s', (_label, props) => {
    const upstreamRef = h.React.createRef();
    const loomRef = h.React.createRef();
    h.mount(
      h.React.createElement(
        'RCTView',
        null,
        h.React.createElement(Upstream, {...props, ref: upstreamRef}),
        h.React.createElement(Loom, {...props, ref: loomRef}),
      ),
    );
    const upstream = plain(hostOf(upstreamRef));
    expect(plain(hostOf(loomRef))).toEqual(upstream);
    expect(plain(loomHostViewProps(props))).toEqual(upstream);
  });
});
