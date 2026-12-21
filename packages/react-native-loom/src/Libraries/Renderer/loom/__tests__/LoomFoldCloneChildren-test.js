/**
 * An element folded into a block and later cloned with other children: React reconciles the new children as the element's own,
 * so the mounted views must be those of the unfolded tree, in either direction.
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

const {compile} = require('../../../../../tests/helpers/fuzzKit');
const {createReader} = require('../../../../../tests/helpers/wireModel');
const {setup} = require('../../../../../tests/helpers/eventsHarness');

const SOURCE = `import {View, Text} from 'react-native';
const React = require('react');
function Leaf({n}) { return <Text testID="leaf">{n}</Text>; }
export function Swap({mode, children}) {
  if (mode === 'clone') return React.cloneElement(children, {}, <Text testID="cloned">new</Text>);
  if (mode === 'create') return React.createElement(children.type, {...children.props}, <Text testID="made">new</Text>);
  if (mode === 'style') return React.cloneElement(children, {style: [children.props.style, {opacity: 0.5}]});
  if (mode === 'count') return <View testID="counted"><Text testID="count">{String(React.Children.count(children.props.children))}</Text>{children}</View>;
  if (mode === 'type') return <Text testID="isview">{String(children.type === View)}</Text>;
  if (mode === 'config') return React.cloneElement(children, {children: <Text testID="viaconfig">new</Text>});
  return children;
}
export default function App(props) {
  const p = props.p;
  return (
    <View testID="root">
      <Swap mode={p.mode}>
        <View testID="a" style={{width: 7, backgroundColor: 'red'}}><Text testID="inner">{p.label}</Text></View>
      </Swap>
      <Swap mode={p.mode}>
        <View testID="b"><Leaf n={p.n} /><Text testID="static">fixed</Text></View>
      </Swap>
      <Text testID="sibling">{p.sib}</Text>
    </View>
  );
}`;

function trees(fold, steps) {
  global.__LOOM_TEMPLATES = true;
  const reader = createReader();
  const h = setup(true, {
    settings: {jsRenderer: 'loom', jsFold: fold},
    extra: {loomCommit: (...args) => reader.commit(...args)},
  });
  const {React, act} = h;
  const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
  const attributes = {style: require('react-native/Libraries/Components/View/ReactNativeStyleAttributes').default, testID: true};
  Object.assign(Registry.get('RCTView').validAttributes, attributes);
  Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: attributes}));
  Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: attributes}));
  const Renderer = require('../LoomRenderer');
  const App = compile(SOURCE, {fold, reactive: true}, name => (name === 'react/jsx-runtime' ? require('../LoomJsxRuntime') : require(name))).default;
  return steps.map(p => {
    act(() => {
      Renderer.render(React.createElement(App, {p}), 11, null, true);
    });
    return reader.tree(11);
  });
}

const step = (mode, label = 'x', n = 1, sib = 's') => ({mode, label, n, sib});

describe('a folded element cloned with other children', () => {
  const cases = {
    'folded first, then cloned': [step('none'), step('clone'), step('clone', 'y', 2)],
    'cloned first, then plain': [step('clone'), step('none'), step('none', 'y', 2)],
    'flipped back and forth twice': [step('none'), step('clone'), step('none'), step('clone'), step('none', 'z', 3)],
    'a sibling changes in the commit that flips it': [step('none', 'a', 1, 's1'), step('clone', 'a', 1, 's2'), step('none', 'a', 1, 's3'), step('clone', 'b', 2, 's4')],
    'a copy of its props with new children': [step('none'), step('create'), step('none'), step('create', 'q', 4, 'r')],
    'children given through the config': [step('none'), step('config', 'm', 5), step('none', 'm', 6)],
    'a style read from the element it was given': [step('style'), step('none'), step('style', 'z')],
    'children counted on the element it was given': [step('count'), step('count', 'y', 2)],
    'the type of the element it was given': [step('type'), step('none')],
    'one kind into the other': [step('clone'), step('create'), step('config'), step('none'), step('clone')],
  };
  for (const [name, steps] of Object.entries(cases)) {
    it(`mounts the views of the unfolded tree: ${name}`, () => {
      const unfolded = trees(false, steps);
      const folded = trees(true, steps);
      if (process.env.DBG) console.log(JSON.stringify(unfolded[0]), '\n', JSON.stringify(folded[0]));
      expect(folded).toEqual(unfolded);
    });
  }
});
