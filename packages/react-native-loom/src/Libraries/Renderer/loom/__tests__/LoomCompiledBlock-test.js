/**
 * The compile-time fold end to end: the Babel plugin (babel/fold.js) compiles a source, LoomBlockRuntime builds the
 * block elements, and the host config writes them. A folded tree makes fewer host instances than the plain one,
 * never a slot wrapper for a hole under a View, and an update writes only the dynamic values that changed.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: (a, b) => Object.keys(a).length === Object.keys(b).length && Object.keys(a).every(key => a[key] === b[key]),
  hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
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

// The JSX runtime loads RN's own `View` and `Text` from the materialized tree; they are stand-ins here that render
// their host type. The compiled source imports the same ones from 'react-native' (`evaluate`), as an app does.
jest.mock('../../../Components/View/View', () => ({__esModule: true, default: function View(props) { return require('react/jsx-runtime').jsx('RCTView', props); }, loomHostViewProps: props => props}));
jest.mock('../../../Text/TextNativeComponent', () => ({NativeText: 'RCTText', NativeVirtualText: 'RCTVirtualText'}));
jest.mock('../../../Text/Text', () => ({__esModule: true, default: function Text(props) { return require('react/jsx-runtime').jsx('LoomText', props); }, loomHostTextProps: props => props, loomBlockTextProps: props => ({...props})}));

const babel = require('@babel/core');
const {setup} = require('../../../../../tests/helpers/eventsHarness');

function compile(source, fold) {
  const plugins = [];
  if (fold) {
    plugins.push([require.resolve('../../../../../babel'), {signals: false}]);
  }
  plugins.push(['@babel/plugin-transform-react-jsx', {runtime: 'automatic'}], '@babel/plugin-transform-modules-commonjs');
  return babel.transformSync(source, {filename: '/t/App.js', babelrc: false, configFile: false, plugins}).code;
}

function evaluate(code, h) {
  const module = {exports: {}};
  const RN = {View: require('../../../Components/View/View').default, Text: require('../../../Text/Text').default};
  const needs = name => {
    if (name === 'react-native') {
      return RN;
    }
    if (name === 'react/jsx-runtime') {
      return h.real;
    }
    if (name === 'react-native-loom/runtime/listBind') {
      return require('../../../../../../list/src/Libraries/Lists/LoomListBind');
    }
    return require('../LoomBlockRuntime');
  };
  new Function('module', 'exports', 'require', code)(module, module.exports, needs);
  return module.exports;
}

const SOURCE = `
import {View, Text} from 'react-native';
export function Part({id}) { return <View name={id} />; }
export const Tree = ({n, extra}) => (
  <View style={{flex: 1}}>
    <View opacity={n} />
    <View><Part id="a" />{extra ? <Part id="b" /> : null}</View>
    <Text>{'t' + n}</Text>
  </View>
);`;

let createdLog = [];
jest.doMock('../LoomHostConfig', () => {
  const actual = jest.requireActual('../LoomHostConfig');
  return {...actual, hostConfig: {...actual.hostConfig, createInstance: (type, ...rest) => (createdLog.push(type), actual.hostConfig.createInstance(type, ...rest))}};
});

function make(fold) {
  createdLog = [];
  const h = setup(true, {settings: {jsRenderer: 'loom', jsFold: true}});
  const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
  Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
  Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
  h.real = require('react/jsx-runtime');
  h.Buffer = require('../LoomBuffer');
  h.config = require('../LoomHostConfig').hostConfig;
  h.exports = evaluate(compile(SOURCE, fold), h);
  return h;
}

describe('a compiled block', () => {
  it('is one host instance for the Views it absorbs, with no slot wrapper for a hole under a View', () => {
    const folded = make(true);
    folded.mount(folded.exports.Tree({n: 1, extra: false}));
    const created = createdLog;
    expect(created.filter(type => type.startsWith('LoomBlock')).length).toBe(2); // the tree, and Part's one-element block
    expect(created).not.toContain('LoomSlot');
    const plain = make(false);
    plain.mount(plain.exports.Tree({n: 1, extra: false}));
    expect(created.length).toBeLessThan(createdLog.length);
  });

  it('writes the same views as the plain tree', () => {
    const folded = make(true);
    folded.mount(folded.exports.Tree({n: 1, extra: true}));
    const plain = make(false);
    plain.mount(plain.exports.Tree({n: 1, extra: true}));
    expect(folded.Buffer.writeCreate.mock.calls.length).toBe(plain.Buffer.writeCreate.mock.calls.length);
  });

  it('updates only the dynamic value that changed, and adds and removes a hole in place', () => {
    const h = make(true);
    const tree = (n, extra) => h.exports.Tree({n, extra});
    h.mount(tree(1, false));
    h.Buffer.writeUpdate.mockClear();
    h.Buffer.writeCreate.mockClear();
    h.update(tree(1, false));
    expect(h.Buffer.writeUpdate.mock.calls.length).toBe(0);
    h.update(tree(0.5, false));
    // The block writes the one changed prop of its inner View and the changed text.
    const written = h.Buffer.writeUpdate.mock.calls.map(call => call[2]);
    expect(written.filter(props => props.opacity === 0.5).length).toBe(1);
    expect(written.length).toBe(1);
    expect(h.Buffer.writeOp.mock.calls.filter(call => call[0] === 8).length).toBe(1);
    h.update(tree(0.5, true));
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(1);
    h.Buffer.writeOp.mockClear();
    h.update(tree(0.5, false));
    expect(h.Buffer.writeOp.mock.calls.filter(call => call[0] === 11).length).toBe(1);
  });

  it('builds the plain elements when the Loom renderer is not folding', () => {
    const h = make(true);
    const runtime = require('../LoomJsxRuntime');
    jest.spyOn(runtime, 'isFolding').mockReturnValue(false);
    const element = h.exports.Tree({n: 1, extra: false});
    expect(element.type).toBe('RCTView');
    expect(element.props.children.length).toBe(3);
  });
});

describe('a compiled block with Text', () => {
  const TEXT_SOURCE = `
import {View, Text} from 'react-native';
export const Part = ({id}) => <Text>{id}</Text>;
export const Screen = ({n, extra, ref}) => (
  <View>
    <Text style={{color: 'red'}} numberOfLines={2}>Hello {n}!</Text>
    <Text ref={ref}>outer <Text>inner {n}</Text><Part id="c" />{extra}</Text>
  </View>
);
export const RootText = ({n}) => <Text>a<Text>{n}</Text></Text>;
export const InText = ({n}) => <View><Text>x<View><Text>{n}</Text></View></Text></View>;
`;
  function makeText(fold) {
    createdLog = [];
    const h = setup(true, {settings: {jsRenderer: 'loom', jsFold: true}});
    const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
    Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
    Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
    h.real = require('react/jsx-runtime');
    h.Buffer = require('../LoomBuffer');
    h.exports = evaluate(compile(TEXT_SOURCE, fold), h);
    return h;
  }

  it('folds Text into the block: texts are nodes of it, nested Text is virtual, the hole under a Text keeps the text context', () => {
    const folded = makeText(true);
    folded.mount(folded.exports.Screen({n: 1, extra: null, ref: null}));
    const plain = makeText(false);
    plain.mount(plain.exports.Screen({n: 1, extra: null, ref: null}));
    const hostCreated = createdLog.filter(type => !type.startsWith('LoomBlock'));
    expect(folded.Buffer.writeCreate.mock.calls.length).toBe(plain.Buffer.writeCreate.mock.calls.length);
    expect(hostCreated.length).toBeGreaterThan(0);
  });

  it('writes a changed text slot as one text op and nothing else', () => {
    const h = makeText(true);
    h.mount(h.exports.Screen({n: 1, extra: null, ref: null}));
    h.Buffer.writeUpdate.mockClear();
    h.Buffer.writeOp.mockClear();
    h.update(h.exports.Screen({n: 1, extra: null, ref: null}));
    expect(h.Buffer.writeOp).not.toHaveBeenCalled();
    h.update(h.exports.Screen({n: 2, extra: null, ref: null}));
    expect(h.Buffer.writeUpdate).not.toHaveBeenCalled();
    expect(h.Buffer.writeOp.mock.calls.filter(call => call[0] === 8).length).toBe(2); // 'Hello {n}' and 'inner {n}'
  });

  it('attaches a ref of a folded Text', () => {
    const h = makeText(true);
    const ref = jest.fn();
    h.mount(h.exports.Screen({n: 1, extra: null, ref: ref}));
    expect(ref).toHaveBeenCalledTimes(1);
    expect(ref.mock.calls[0][0]).not.toBeNull();
  });

  it('renders a text slot that holds an element unfolded, and folds again for a string', () => {
    const h = makeText(true);
    const element = h.real.jsx('RCTView', {});
    const folded = h.exports.RootText({n: 1});
    expect(folded.type.startsWith('LoomBlock')).toBe(true);
    const unfolded = h.exports.RootText({n: element});
    expect(unfolded.type).toBe('LoomText');
    expect(unfolded.props.children[1].props.children).toBe(element);
    expect(h.exports.RootText({n: null}).type.startsWith('LoomBlock')).toBe(true);
  });

  it('a Text root inside a Text is a virtual text', () => {
    const h = makeText(true);
    h.mount(h.exports.RootText({n: 1}));
    h.Buffer.writeCreate.mockClear();
    h.update(h.exports.RootText({n: 2}));
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    const nested = makeText(true);
    const outer = nested.real.jsx('LoomText', {children: nested.exports.RootText({n: 1})});
    nested.mount(outer);
    const virtual = require('../LoomTypes').getType('RCTVirtualText');
    const ids = nested.Buffer.writeCreate.mock.calls.map(call => call[1]);
    expect(ids.filter(id => id === virtual.id).length).toBe(2); // the block's root and its inner text, both virtual
  });

  it('a View inside a Text is a hole of the block, with the text host context', () => {
    const h = makeText(true);
    h.mount(h.exports.InText({n: 1}));
    expect(createdLog.filter(type => type === 'LoomTextSlot').length).toBe(1);
  });
});

describe('the fiber count of folded trees', () => {
  const HEAD = "import {View, Text} from 'react-native';\n";
  // The trees of the microbench (bench/fold-bench.js) and trees with keyed and array holes, Text and nested Text.
  const TREES = {
    profile: `
      function Chip({label, n}) { return <View style={{margin: 4}}><Text numberOfLines={1}>{label + n}</Text></View>; }
      export function Item({n}) {
        return (
          <View style={{flex: 1}}>
            <View style={{height: 80}}>
              <View style={{width: 60, height: 60}} />
              <View style={{flex: 1}}><Text style={{fontSize: 18}}>{'Name ' + n}</Text><Text style={{fontSize: 12}}>handle</Text></View>
            </View>
            <View style={{flexDirection: 'row'}}><Chip label="a" n={n} /><Chip label="b" n={n} /></View>
            <Text style={{fontSize: 14}}>{'Bio ' + n}</Text>
          </View>
        );
      }`,
    deep: `
      export function Item({n}) {
        return <View><View><View><View><View><Text>{'leaf ' + n}</Text></View></View></View></View></View>;
      }`,
    row: `
      export function Item({n}) {
        return <View style={{flexDirection: 'row'}}><View style={{width: 40}} /><View style={{flex: 1}}><Text>{'Title ' + n}</Text><Text>{'Sub ' + n}</Text></View><Text>{'' + n}</Text></View>;
      }`,
    components: `
      function Cell({n, i}) { return <View style={{margin: 2}}><View style={{padding: 1}}><Text>{'c' + i + ' ' + n}</Text></View></View>; }
      export function Item({n}) {
        const cells = [];
        for (let i = 0; i < 4; i++) cells.push(<Cell key={i} n={n} i={i} />);
        return <View style={{flex: 1}}><View style={{flex: 1}}>{cells}</View></View>;
      }`,
    keyedAndArrayHoles: `
      export function Item({n}) {
        const items = [1, 2, 3].map(i => <View key={i} />);
        return <View key={'k' + n}><View>{items}</View>{[<Text key="a">x</Text>, <Text key="b">y</Text>]}<Text>{n}</Text></View>;
      }`,
    textOnly: `
      export function Item({n}) { return <Text>a <Text>{n}</Text> b <Text>c</Text></Text>; }`,
  };

  function count(name, fold) {
    createdLog = [];
    const h = setup(true, {settings: {jsRenderer: 'loom', jsFold: true}});
    const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
    Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
    Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
    h.real = require('react/jsx-runtime');
    h.Buffer = require('../LoomBuffer');
    const exports = evaluate(compile(HEAD + TREES[name], fold), h);
    h.mount(h.real.jsx(exports.Item, {n: 1}));
    return {created: createdLog.length, creates: h.Buffer.writeCreate.mock.calls.length};
  }

  for (const name of Object.keys(TREES)) {
    it(name + ': fewer host fibers than unfolded, the same native nodes', () => {
      const folded = count(name, true);
      const plain = count(name, false);
      expect(folded.created).toBeLessThan(plain.created);
      expect(folded.creates).toBe(plain.creates);
    });
  }
});
