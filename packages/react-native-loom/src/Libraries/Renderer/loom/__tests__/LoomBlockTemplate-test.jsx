/** A block placed through a template creates its root with the props a library cloned onto the block element. */
import {View, Text} from 'react-native';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('react-native', () => ({View: 'RCTView', Text: 'LoomText'}));
jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  hidesWithDisplayNone: () => true, defineTemplate: jest.fn(() => 7), writeInstantiate: jest.fn(), writePropEntries: jest.fn(), INSTANTIATE_ROOT_EXTRAS: 1 << 30, writeWord: jest.fn(), writeStyle: jest.fn(), writeDynamicEntries: jest.fn(),
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  writeCreateText: jest.fn(), sameProps: (a, b) => Object.keys(a).length === Object.keys(b).length && Object.keys(a).every(key => a[key] === b[key]), hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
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
// The block runtime loads RN's own `View` and `Text` from the materialized tree; they are stand-ins here.
jest.mock('../../../Components/View/View', () => ({__esModule: true, default: function View() {}, loomHostViewProps: props => props}));
jest.mock('../../../Text/TextNativeComponent', () => ({NativeText: 'RCTText', NativeVirtualText: 'RCTVirtualText'}));
jest.mock('../../../Text/Text', () => ({__esModule: true, default: function Text() {}, loomHostTextProps: props => props, loomBlockTextProps: props => ({...props}), loomBlockTextStyle: style => style}));

const {setup} = require('../../../../../tests/helpers/eventsHarness');

// Components of module scope: the plugin makes nodes of them (see 'any element is a node').
function requireNativeComponent(name) {
  return name; // what React Native returns: the view config's name
}
const Badge = requireNativeComponent('LoomBadge');
function Child({label}) {
  return <View label={label} />;
}

const OP_TEXT = 8;
const OP_APPEND = 9;
const OP_INSERT = 10;
const OP_REMOVE = 11;
const OP_HIDE = 12;
const OP_UNHIDE = 13;


function build() {
  const h = setup(true, {settings: {jsRenderer: 'loom', jsFold: true}});
  const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
  Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
  Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
  h.Buffer = require('../LoomBuffer');
  return h;
}

describe('a block placed through a template', () => {
  it('creates the root with the props a library cloned onto the block element', async () => {
    jest.useFakeTimers();
    const React = require('react');
    const h = build();
    const tree = (
      <View>
        <Text>a</Text>
        <View opacity={0.5}>
          <Text>b</Text>
        </View>
      </View>
    );
    h.mount(React.cloneElement(tree, {accessible: true}));
    // One op: the instance's own words carry the root's cloned props (in its props block, or after its dynamic entries).
    expect(h.Buffer.writeInstantiate).toHaveBeenCalledTimes(1);
    expect(h.Buffer.writeUpdate).not.toHaveBeenCalled();
    const [typeId] = h.Buffer.writeInstantiate.mock.calls[0];
    const inProps = h.Buffer.writeProps.mock.calls[0][1].accessible === true;
    const inEntries = (typeId & (1 << 30)) !== 0 && h.Buffer.writePropEntries.mock.calls[0][1].accessible === true;
    expect(inProps || inEntries).toBe(true);
    jest.useRealTimers();
  });
});
