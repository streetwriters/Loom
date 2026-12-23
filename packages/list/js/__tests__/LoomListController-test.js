/**
 * LoomList v2 in JS (.local/loom-list-v2-plan.md 5): the binding runtime (LoomListBind.js), the pool and the cells, the
 * fields native evaluates bindings over, item-scoped signals, values mode and the events native sends. Rows are compiled
 * by the Loom Babel plugin exactly as an app's are. The commit buffer is mocked and records every write, so assertions
 * are about the ops LoomList hands to native.
 *
 * @format
 */

'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

const mockCalls = [];

jest.mock('../../../react-native-loom/src/Libraries/Renderer/loom/LoomBuffer', () => {
  const record = name => jest.fn((...args) => mockCalls.push([name, ...args]));
  return {
    OP_CREATE: 5,
    OP_CREATE_TEXT: 6,
    OP_TEXT: 8,
    OP_APPEND: 9,
    OP_INSERT: 10,
    OP_REMOVE: 11,
    OP_HIDE: 12,
    OP_UNHIDE: 13,
    OP_ADOPT: 14,
    sideIndex: value => value,
    writeProps: jest.fn(() => 1),
    writeUpdate: jest.fn(),
    writeOp: jest.fn(),
    writeCreate: jest.fn(),
    writeCreateText: jest.fn(),
    writeWord: jest.fn(),
    writeStyle: jest.fn(),
    writeDynamicEntries: jest.fn(),
    sameProps: () => false,
    defineTemplate: jest.fn(() => 0),
    writeInstantiate: jest.fn(),
    hasOps: () => true,
    commit: record('commit'),
    processValue: (process, value) => process(value),
    resolveKey: (type, key) => (type.attrs[key] = 0),
    resolveStyleKey: key => 0,
    styleTable: {attrs: {backgroundColor: 1, height: 2, display: 3, color: 4, opacity: 5, width: 6}, process: {backgroundColor: value => (value === 'red' ? 0xffff0000 : 7), color: value => 9}},
  };
});
jest.mock('../LoomListWire', () => {
  const record = name => jest.fn((...args) => mockCalls.push([name, ...args]));
  return {
    writeListConfig: record('config'),
    writeListSplice: record('splice'),
    writeListFields: record('fields'),
    writeListTemplate: record('template'),
    writeListCell: record('cell'),
    writeListSignal: record('signal'),
    writeListCommand: record('command'),
  };
});

jest.mock('../../../react-native-loom/src/Libraries/Renderer/loom/LoomRNContract', () => require('../../../react-native-loom/tests/helpers/rnContract'));
jest.mock('react-native/Libraries/Utilities/NativePlatformConstantsIOS', () => ({
  __esModule: true,
  default: {getConstants: () => ({isTesting: true, reactNativeVersion: {major: 0, minor: 89, patch: 0}, osVersion: '1', interfaceIdiom: 'phone', forceTouchAvailable: false, systemName: 'iOS'})},
}));
jest.mock('react-native/Libraries/Components/TextInput/TextInputState', () => ({__esModule: true, default: {}}));
jest.mock('react-native', () => {
  const jsx = require('react/jsx-runtime').jsx;
  return {
    I18nManager: {isRTL: false},
    TurboModuleRegistry: {get: () => null},
    processColor: value => value,
    findNodeHandle: () => null,
    View: props => jsx('RCTView', props),
    Text: props => jsx('RCTText', props),
    // What RN's Image renders: its native view with the source in an array and the source's size before the style.
    Image: props => jsx('RCTImageView', {...props, source: [props.source], style: [{}, null, props.style]}),
    StyleSheet: {
      create: styles => styles,
      flatten: style => (Array.isArray(style) ? Object.assign({}, ...style.filter(Boolean)) : style),
      absoluteFillObject: {},
    },
    Dimensions: {get: () => ({width: 400, height: 800})},
    useWindowDimensions: () => ({width: 400, height: 800}),
  };
});
jest.mock('react-native/Libraries/Image/Image', () => ({__esModule: true, default: require('react-native').Image}));
jest.mock(
  'react-native/Libraries/Image/resolveAssetSource',
  () => ({__esModule: true, default: source => (typeof source === 'number' ? {uri: 'asset:' + source, width: 8, height: 8} : source)})
);
jest.mock('../LoomListNativeComponent', () => 'LoomListView');

const babel = require('@babel/core');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

// The Babel plugin compiles LoomList rows for an app that declares the package.
const appRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'loom-list-app-'));
fs.writeFileSync(path.join(appRoot, 'package.json'), JSON.stringify({dependencies: {'@react-native-loom/list': '*'}}));
process.env.LOOM_PROJECT_ROOT = appRoot;
const React = require('react');

/** Rows the way an app writes them; the plugin compiles them (fold off: test-renderer hosts are plain elements). */
const SOURCE = `
import React from 'react';
import {View, Text} from 'react-native';
import {useLoomSignal, useLoomComputed} from 'react-native-loom';
export function Action({label, fill}) {
  return <View style={{backgroundColor: fill}}><Text>{label}</Text></View>;
}
export function Row({item, previous}) {
  return (
    <View style={{height: item.h}}>
      <Text>{item.title + '!'}</Text>
      {previous?.day !== item.day ? <Text>{item.day}</Text> : null}
      <Action label={item.likes} fill="red" />
    </View>
  );
}
export function Like({item}) {
  const liked = useLoomSignal(item.liked);
  const tint = useLoomComputed(() => (liked.value ? 'red' : 'blue'));
  return <View style={{backgroundColor: tint}}><Text>{item.title}</Text></View>;
}
export function Helper({item}) {
  const [title] = React.useState(item.title);
  return <View><Text>{format(title)}</Text></View>;
}
function format(x) {
  return String(x);
}
// Shaped like React Native's Pressable: props as a rest object, destructured, a hook given one of them.
function useRipple(config) {
  return React.useMemo(() => (config ? {color: config.color} : null), [config]);
}
export function Press({ref: forwarded, ...props}) {
  const {ripple, children, testID, ...restProps} = props;
  const rippleConfig = useRipple(ripple);
  const style = [restProps.style, rippleConfig ? {borderColor: rippleConfig.color} : null];
  return <View testID={testID} style={style}>{children}</View>;
}
export function renderPress({item}) {
  return <Press testID={'row-' + item.id}><Text>{item.title}</Text></Press>;
}
// Shaped like Pressable's press config: built from a prop's type and a handler, then given to a hook.
function usePressConfig(config) {
  return React.useMemo(() => ({onClick: config.onPress, flag: config.functionStyle}), [config]);
}
export function Tap({ref: forwarded, ...props}) {
  const {style, onPress, children, ...restProps} = props;
  const functionStyle = typeof style === 'function';
  const config = React.useMemo(() => ({onPress, functionStyle}), [onPress, functionStyle]);
  const handlers = usePressConfig(config);
  return <View style={style} accessible={handlers.flag} {...restProps}>{children}</View>;
}
export function renderTap({item}) {
  return <Tap style={{height: item.h}} onPress={() => String(item.id)}><Text>{item.title}</Text></Tap>;
}
// A hook given an item value that differs per item: its value would be one item's.
function useDoubled(value) {
  return React.useMemo(() => value * 2, [value]);
}
export function Count({item}) {
  const doubled = useDoubled(item.likes);
  return <View><Text>{String(doubled)}</Text></View>;
}
export function renderCount({item}) {
  return <Count item={item} />;
}
// A hook given item data whose value only a handler reads: it reaches no view.
function useTracker(id) {
  return React.useCallback(() => String(id), [id]);
}
export function Tracked({item}) {
  const track = useTracker(item.id);
  return <View style={{height: item.h}} onTouchEnd={() => track()}><Text>{item.title}</Text></View>;
}
export function renderTracked({item}) {
  return <Tracked item={item} />;
}
export function renderRow({item, previous}) {
  return <Row item={item} previous={previous} />;
}
export function renderLike({item}) {
  return <Like item={item} />;
}
export function renderHelper({item}) {
  return <Helper item={item} />;
}
`;

function compile(source) {
  return babel.transformSync(source, {
    filename: '/t/Rows.js',
    babelrc: false,
    configFile: false,
    plugins: [
      [path.join(__dirname, '../../../react-native-loom/babel'), {signals: false, fold: false}],
      ['@babel/plugin-transform-react-jsx', {runtime: 'automatic'}],
      '@babel/plugin-transform-modules-commonjs',
    ],
  }).code;
}

function evaluate(code) {
  const module = {exports: {}};
  const needs = name => {
    if (name === 'react-native') {
      return require('react-native');
    }
    if (name === 'react' || name === 'react/jsx-runtime') {
      return require(name);
    }
    if (name === 'react-native-loom') {
      // The hooks, and what code compiled by the `reactive` feature calls (Libraries/Loom/index.js `__loom`).
      const hooks = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomHooks');
      const core = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomSignals');
      const {snapshot} = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomStore');
      return {...hooks, __loom: {derive: core.derive, read: core.read, snapshot, track: hooks.useLoomTrack, report: () => {}}};
    }
    if (name === '@react-native-loom/list/runtime') {
      return require('../LoomListBind');
    }
    return require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomBlockRuntime');
  };
  new Function('module', 'exports', 'require', code)(module, module.exports, needs);
  return module.exports;
}

function calls(name) {
  return mockCalls.filter(call => call[0] === name);
}

beforeEach(() => {
  jest.resetModules();
  jest.useFakeTimers();
  global.__DEV__ = false;
  mockCalls.length = 0;
  global.nativeFabricUIManager = {loomSettings: {jsRenderer: 'loom'}, loomCommit: () => {}};
});

afterEach(() => {
  jest.clearAllTimers();
  jest.useRealTimers();
});

const make = (n, extra) => Array.from({length: n}, (_, i) => ({id: 'k' + i, h: 10 + i, title: 't' + i, day: i < 2 ? 'mon' : 'tue', likes: i * 100, liked: i === 1, ...(extra ? extra(i) : null)}));

/**
 * Mounts a LoomList with the test renderer and does what the Loom host config does with its host views: each view of a
 * cell registers its `loomBind` with the cell (fake tags), the cell roots attach. Returns the list's controller.
 */
function mount(element) {
  const TestRenderer = require('react-test-renderer');
  const LoomListHost = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomListHost');
  let tree;
  TestRenderer.act(() => {
    tree = TestRenderer.create(element);
  });
  const host = tree.root.findByType('LoomListView');
  const controller = host.props.loomListController;
  const register = () => {
    let tag = 100;
    for (const node of tree.root.findAll(n => typeof n.type === 'string')) {
      tag += 4;
      if (node.props.loomCell != null) {
        node.props.loomCell.attachRoot(tag);
      }
      // A host type that takes every prop (the view configs are not loaded here).
      LoomListHost.registerHostBind(tag, tag + 2, node.props, {process: {}, attrs: new Proxy({}, {get: () => true})});
    }
  };
  register();
  controller.placed({nativeTag: 5, container: {containerTag: 1}, currentProps: host.props});
  return {tree, host, controller, register, LoomListHost};
}

describe('the binding runtime', () => {
  it('resolves a prop with provenance to an item path and folds what is constant', () => {
    const {hb} = require('../LoomListBind');
    const cell = {values: false, fail: jest.fn()};
    const lp = {cell, args: {item: ['p', 0, []]}};
    const out = hb(lp, [['text', ['+', ['get', ['a', 'item', 0], 'title'], ['v', 1]]], ['style.height', ['v', 1]]], [{}, '!'], [], 0);
    expect(out.cell).toBe(cell);
    expect(out.entries).toEqual([['text', ['+', ['p', 0, ['title']], ['l', '!']]]]); // the constant height is dropped
    expect(hb(undefined, [['text', ['a', 'x', 0]]], ['v'], [], 0)).toBeUndefined(); // outside a cell: nothing
  });

  it('passes provenance to a compiled child and makes an unknown one a values-mode reason', () => {
    const {lp, mark} = require('../LoomListBind');
    const cell = {values: false, fail: jest.fn()};
    const parent = {cell, args: {item: ['p', 0, []]}};
    const Child = mark(function Child() {}, {label: true, __root: true});
    const child = lp(parent, [['label', ['get', ['a', 'item', 0], 'likes']]], [{}], [], Child, 0);
    expect(child).toEqual({cell, args: {label: ['p', 0, ['likes']]}, show: undefined});
    function Library() {}
    expect(lp(parent, [['label', ['a', 'item', 0]]], [{}], [], Library, 0)).toBeUndefined();
    expect(cell.fail).toHaveBeenCalledWith(expect.stringContaining('not compiled for LoomList'));
    const Strict = mark(function Strict() {}, {label: 'it decides control flow at Row.js:3'});
    lp(parent, [['label', ['a', 'item', 0]]], [{}], [], Strict, 0);
    expect(cell.fail).toHaveBeenLastCalledWith('`Strict`: it decides control flow at Row.js:3');
  });

  it("forwards a parent's visibility to a root view, and a native component gets host provenance", () => {
    const {hb, lp} = require('../LoomListBind');
    const cell = {values: false, fail: jest.fn()};
    const shown = {cell, args: {}, show: ['p', 0, ['media']]};
    expect(hb(shown, [], [], [], 1).entries).toEqual([['style.display', ['?', ['p', 0, ['media']], ['l', 'flex'], ['l', 'none']]]]);
    expect(hb(shown, [], [], [], 0)).toBeUndefined(); // not a root: the parent's visibility is not its own
    const native = lp({cell, args: {item: ['p', 0, []]}}, [['tint', ['get', ['a', 'item', 0], 'c']]], [{}], [], 'RCTImageView', 0);
    expect(native.host).toBe(true);
  });
});

/** Programs with each field slot written as its path key, for reading. */
function namedPrograms(controller, programs) {
  const name = node =>
    Array.isArray(node)
      ? node[0] === 'p' && typeof node[2] === 'number'
        ? ['p', node[1], controller.pathList[node[2]].key]
        : node.map(name)
      : node;
  return JSON.stringify(name(programs));
}

/** One item's `[slot, value, ...]` fields as `{pathKey: value}`. */
function namedFields(controller, change) {
  const out = {};
  for (let i = 0; i < change.length; i += 2) {
    out[controller.pathList[change[i]].key] = change[i + 1];
  }
  return out;
}

describe('the pool and the first commit', () => {
  it('renders the first cells with real items and sends programs, fields and cells in one commit', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller, LoomListHost} = mount(
      React.createElement(LoomList, {data: make(5), keyExtractor: item => item.id, renderItem: rows.renderRow}),
    );
    expect(controller.cells.length).toBe(5); // one per row of the first window (spares come when native asks)
    expect(calls('config').length).toBe(1);
    expect(calls('splice')[0].slice(2, 4)).toEqual([0, 0]);
    LoomListHost.flushLists({containerTag: 1});
    const template = calls('template')[0];
    const programs = namedPrograms(controller, template[3]);
    expect(programs).toContain('["+",["p",0,"title"],["l","!"]]');
    expect(programs).toContain('["p",0,"h"]');
    expect(programs).toContain('["!==",["p",1,"day"],["p",0,"day"]]'); // previous-based grouping
    expect(programs).toContain('["p",0,"likes"]'); // through Action's label
    // Fields: only the paths the bindings read, for every item.
    const fields = calls('fields')[0];
    expect(fields[2]).toEqual(['k0', 'k1', 'k2', 'k3', 'k4'].map(name => controller.interner.intern(name)));
    expect(namedFields(controller, fields[3][1])).toEqual({title: 't1', h: 11, day: 'mon', likes: 100});
    // Cells: their root, type, bound mode, the key they rendered and their bindings.
    const cell = calls('cell')[0];
    expect(cell[5]).toBe(0);
    expect(cell[6].k).toBe(controller.interner.intern('k0'));
    expect(cell[6].b.length).toBeGreaterThan(3);
    expect(cell[6].b.some(binding => binding[1] === 1)).toBe(true); // a text binding
    // The constant fill of Action is processed once, never a binding.
    expect(programs).not.toContain('"red"');
  });

  it('sends only the fields that changed when an item changes, and a splice for new items', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const data = make(4);
    const {tree, controller, LoomListHost} = mount(React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderRow}));
    LoomListHost.flushLists({containerTag: 1});
    mockCalls.length = 0;
    const next = data.slice();
    next[2] = {...next[2], title: 'changed'};
    next.push({id: 'k9', h: 1, title: 'new', day: 'wed', likes: 0});
    const TestRenderer = require('react-test-renderer');
    TestRenderer.act(() => {
      tree.update(React.createElement(LoomList, {data: next, keyExtractor: item => item.id, renderItem: rows.renderRow}));
    });
    controller.updated(null, {loomListState: tree.root.findByType('LoomListView').props.loomListState});
    LoomListHost.flushLists({containerTag: 1});
    expect(calls('splice').map(call => call.slice(2, 4))).toEqual([[4, 0]]);
    const fields = calls('fields')[0];
    const byKey = new Map(fields[2].map((key, i) => [controller.interner.nameOf(key), namedFields(controller, fields[3][i])]));
    expect(byKey.get('k2')).toEqual({title: 'changed'}); // the other paths of k2 are unchanged
    expect(byKey.get('k9')).toEqual({title: 'new', h: 1, day: 'wed', likes: 0});
    expect(byKey.has('k0')).toBe(false);
  });

  it('grows the pool when native asks, rendered with the keys it waits for', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(60), keyExtractor: item => item.id, renderItem: rows.renderRow}));
    const before = controller.cells.length;
    const TestRenderer = require('react-test-renderer');
    const wanted = controller.interner.intern('k50');
    TestRenderer.act(() => controller.handleEvent({type: 'grow', itemType: controller.cells[0].type, count: 2, keys: [wanted]}));
    expect(controller.cells.length).toBe(before + 2);
    expect(controller.cells[before].firstKey).toBe(wanted);
    expect(controller.cells[before + 1].firstKey).not.toBe(wanted);
  });
});

describe('values mode', () => {
  it('puts a type whose row is not bindable in values mode, with the reason', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const info = jest.spyOn(console, 'info').mockImplementation(() => {});
    global.__DEV__ = true;
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data: make(3), keyExtractor: item => item.id, renderItem: rows.renderHelper}));
    // Checked per item as the fields are sent: an item gives useState another initial value than the cell's.
    LoomListHost.flushLists({containerTag: 1});
    global.__DEV__ = false;
    expect(controller.valuesTypes.size).toBe(1);
    expect([...controller.valuesTypes.values()][0]).toMatch(/hook `useState`/);
    expect(info).toHaveBeenCalled();
    LoomListHost.flushLists({containerTag: 1});
    for (const cell of calls('cell')) {
      expect(cell[5]).toBe(1); // values mode: native assigns, JS renders
      expect(cell[6].b).toEqual([]);
    }
    info.mockRestore();
  });

  it('binds a row whose component reads its props as a rest object and gives a hook only another prop', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(3), keyExtractor: item => item.id, renderItem: rows.renderPress}));
    expect([...controller.valuesTypes.values()]).toEqual([]);
  });

  it('gives every cell of a row the same getter when an item prop sets a getter prop, so each item runs it once', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(6), keyExtractor: item => item.id, renderItem: rows.renderPress}));
    require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomListHost').flushLists({containerTag: 1});
    expect(controller.cells.length).toBeGreaterThan(1);
    expect(controller.getters.size).toBe(1);
    expect(controller.getterSiteNames.size).toBe(1);
  });

  it('binds a row whose hook arguments are the same for every item, though built from item props and handlers', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(4), keyExtractor: item => item.id, renderItem: rows.renderTap}));
    controller.flushFields?.();
    const LoomListHost = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomListHost');
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()]).toEqual([]);
  });

  it('binds a row whose hook is given item data but only a handler reads its value', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(4), keyExtractor: item => item.id, renderItem: rows.renderTracked}));
    require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomListHost').flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()]).toEqual([]);
  });

  it('puts a type in values mode when an item gives a hook other arguments than the cell', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(4), keyExtractor: item => item.id, renderItem: rows.renderCount}));
    const LoomListHost = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomListHost');
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()].join()).toMatch(/hook `useDoubled`/);
  });

  it('renders a values-mode cell again with the item native assigned it', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(10), keyExtractor: item => item.id, renderItem: rows.renderHelper}));
    const cell = controller.cells[0];
    const key = controller.interner.intern('k7');
    global.nativeFabricUIManager.loomListCellKey = (tag, slot) => (slot === cell.slot ? key : 0);
    controller.cellKeyRead = global.nativeFabricUIManager.loomListCellKey;
    const TestRenderer = require('react-test-renderer');
    TestRenderer.act(() => controller.handleEvent({type: 'assign', slots: [cell.slot], keys: [key]}));
    expect(cell.renderedKey).toBe(key);
  });
});

describe('item-scoped signals and the catch-up render', () => {
  it('gives each item its own signal, stable whichever cell shows it, written through to native', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data: make(3), keyExtractor: item => item.id, renderItem: rows.renderLike}));
    LoomListHost.flushLists({containerTag: 1});
    const k1 = controller.interner.intern('k1');
    // The signal of `useLoomSignal(item.liked)` (the computed `tint` is the other one of the item).
    const ids = [...controller.itemSignals.keys()].filter(id => id.startsWith(k1 + '|Rows.js:'));
    expect(ids.length).toBe(2);
    const signal = ids.map(id => controller.itemSignals.get(id)).find(sig => sig.loomItem.program[0] === 's');
    expect(signal).toBeDefined();
    expect(signal.peek()).toBe(true); // its initial value from the item
    expect(signal.loomItem.program).toEqual(['s', signal.loomItem.site, ['p', 0, ['liked']]]);
    // The tint binding is the computed's program over the signal.
    const programs = namedPrograms(controller, calls('template')[0][3]);
    expect(programs).toContain('["?",["s","' + signal.loomItem.site + '",["p",0,"liked"]]');
    mockCalls.length = 0;
    signal.value = false;
    jest.runAllTicks();
    expect(calls('signal')[0].slice(2)).toEqual([k1, [signal.loomItem.site, false, false]]);
  });

  it('frees the signals of a deleted item', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const data = make(3);
    const {tree, controller} = mount(React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderLike}));
    const k1 = controller.interner.intern('k1');
    expect([...controller.itemSignals.keys()].some(id => id.startsWith(k1 + '|'))).toBe(true);
    const TestRenderer = require('react-test-renderer');
    const next = [data[0], data[2]];
    TestRenderer.act(() => {
      tree.update(React.createElement(LoomList, {data: next, keyExtractor: item => item.id, renderItem: rows.renderLike}));
    });
    controller.updated(null, {loomListState: tree.root.findByType('LoomListView').props.loomListState});
    expect([...controller.itemSignals.keys()].some(id => id.startsWith(k1 + '|'))).toBe(false);
  });

  it('asks for a catch-up render only when native shows another item in the cell', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(10), keyExtractor: item => item.id, renderItem: rows.renderRow}));
    const cell = controller.cells[0];
    let shown = cell.renderedKey;
    controller.cellKeyRead = () => shown;
    expect(cell.needsCatchUp()).toBe(false);
    shown = controller.interner.intern('k8');
    expect(cell.needsCatchUp()).toBe(true);
    const TestRenderer = require('react-test-renderer');
    TestRenderer.act(() => cell.render());
    expect(cell.renderedKey).toBe(shown);
    expect(cell.needsCatchUp()).toBe(false);
  });
});

describe('native events and commands', () => {
  it('answers a need with the fields of the keys native asks for', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data: make(4), keyExtractor: item => item.id, renderItem: rows.renderRow}));
    LoomListHost.flushLists({containerTag: 1});
    mockCalls.length = 0;
    const key = controller.interner.intern('k3');
    controller.handleEvent({type: 'need', keys: [key]});
    expect(calls('fields')[0][2]).toEqual([key]);
  });

  it('marks animated scrolls in the command word', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(4), keyExtractor: item => item.id, renderItem: rows.renderRow}));
    mockCalls.length = 0;
    controller.scrollToIndex(3, 'end', 4, true);
    controller.scrollToIndex(1, 'start', 0, false);
    expect(calls('command').map(call => call.slice(2))).toEqual([
      [1, 3, 2 + 8, 4],
      [1, 1, 0, 0],
    ]);
  });

  it('reports items shown once a scroll settles, by key name', () => {
    const rows = evaluate(compile(SOURCE));
    const LoomList = require('../LoomList');
    const shown = jest.fn();
    const {controller} = mount(
      React.createElement(LoomList, {data: make(4), keyExtractor: item => item.id, renderItem: rows.renderRow, onItemsShown: shown}),
    );
    controller.handleEvent({type: 'shown', keys: [controller.interner.intern('k2')]});
    expect(shown).toHaveBeenCalledWith(['k2']);
  });
});

describe('props getters', () => {
  // An image component written the way RN's Image is: a helper resolves the source, the native props are built up
  // statement by statement and spread into the native view, with a context hook and an effect around it.
  const GETTERS = `
import React, {useContext, useMemo, useEffect} from 'react';
import {View, Text} from 'react-native';
const ImageViewNative = 'RCTImageView';
const Theme = React.createContext({fit: 'cover'});
function resolveSource(source) {
  return typeof source === 'number' ? {uri: 'asset:' + source, width: 8} : source;
}
function format(n) {
  return n >= 1000 ? (n / 1000).toFixed(1) + 'k' : String(n);
}
export function FakeImage({source, style, resizeMode, ...rest}) {
  const theme = useContext(Theme);
  useEffect(() => {}, [source]);
  const resolved = resolveSource(source) || {};
  const nativeProps = rest;
  nativeProps.style = [{width: resolved.width}, style];
  nativeProps.source = [resolved];
  if (resolved.headers != null) {
    nativeProps.headers = resolved.headers;
  }
  nativeProps.resizeMode = resizeMode || theme.fit;
  return <ImageViewNative {...nativeProps} />;
}
export function Post({item}) {
  const label = useMemo(() => format(item.likes), [item.likes]);
  return (
    <View>
      <FakeImage source={item.photo} style={{height: 80}} />
      <Text>{label}</Text>
    </View>
  );
}
export function renderPost({item}) {
  return <Post item={item} />;
}
export function Hooked({item}) {
  const [likes] = React.useState(item.likes);
  return <View><Text>{format(likes)}</Text></View>;
}
export function renderHooked({item}) {
  return <Hooked item={item} />;
}
`;

  it('binds what a component computes from its props in JS: per item, while fields are sent, never while scrolling', () => {
    const rows = evaluate(compile(GETTERS));
    const LoomList = require('../LoomList');
    const data = [
      {id: 'a', likes: 1200, photo: {uri: 'https://x/a.jpg'}},
      {id: 'b', likes: 7, photo: 7},
      {id: 'c', likes: 50, photo: {uri: 'https://x/c.jpg', headers: {k: 'v'}}},
    ];
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderPost}));
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()]).toEqual([]);
    expect(rows.Post.loomBindable.__getter).toBe(true);
    expect(rows.FakeImage.loomBindable.__getter).toBe(true);
    // The image's native view and the text are bound to getter values.
    const names = calls('cell')[0][6].b.map(binding => binding[2]);
    expect(names).toEqual(expect.arrayContaining(['source', 'resizeMode', 'width', 'height']));
    expect(calls('cell')[0][6].b.some(binding => binding[1] === 1)).toBe(true); // the text
    // Per item, the values the components compute: the resolved source (an asset too), the formatted count.
    const fields = calls('fields')[0];
    const byKey = new Map(fields[2].map((key, i) => [controller.interner.nameOf(key), namedFields(controller, fields[3][i])]));
    const valueOf = (key, suffix) => {
      const entry = Object.entries(byKey.get(key)).find(([path]) => path.endsWith(suffix));
      return entry === undefined ? undefined : entry[1];
    };
    expect(valueOf('a', '|source')).toEqual([{uri: 'https://x/a.jpg'}]);
    expect(valueOf('b', '|source')).toEqual([{uri: 'asset:7', width: 8}]);
    expect(valueOf('b', '|style.width')).toBe(8);
    expect(valueOf('a', '|text')).toBe('1.2k');
    expect(valueOf('b', '|text')).toBe('7');
    // `c` shows a prop the other items lack (`headers`): its cell rendered it, so every cell binds it.
    for (const call of calls('cell')) {
      expect(call[6].b.map(binding => binding[2])).toContain('headers');
    }
  });

  it('binds the text of a Text whose item text is followed by an element (`{m.text}<Spacer/>`)', () => {
    const rows = evaluate(compile(`
import React from 'react';
import {View, Text} from 'react-native';
export function Spacer({r}) {
  return <Text>{'  ' + r.time}</Text>;
}
export function Bubble({r}) {
  const {m} = r;
  const me = m.author === 'me';
  return (
    <View style={me ? {padding: 1} : {padding: 2}}>
      <Text>{m.text}<Spacer r={r} /></Text>
    </View>
  );
}
export function renderBubble({item}) {
  return <Bubble r={item} />;
}
`));
    const LoomList = require('../LoomList');
    const data = [
      {id: 'a', time: '1:00', m: {author: 'me', text: 'first'}},
      {id: 'b', time: '2:00', m: {author: 'you', text: 'second'}},
    ];
    const {tree, controller, LoomListHost} = mount(React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderBubble}));
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()]).toEqual([]);
    expect(rows.Bubble.loomBindable.__getter).toBe(true);
    // React still shows the text before the spacer.
    expect(tree.root.findAll(node => [].concat(node.props.children).includes('first')).length).toBeGreaterThan(0);
    // Each item's own text is a field native writes into the cell, not what the cell rendered.
    const fields = calls('fields')[0];
    for (const [name, text] of [['a', 'first'], ['b', 'second']]) {
      const index = fields[2].findIndex(key => controller.interner.nameOf(key) === name);
      expect(Object.values(namedFields(controller, fields[3][index]))).toContain(text);
    }
    expect(calls('cell')[0][6].b.filter(binding => binding[1] === 1).length).toBe(2); // the message and the spacer
  });

  it('binds a prop only an item outside the rendered cells shows, from the next flush', () => {
    const rows = evaluate(compile(GETTERS));
    const LoomList = require('../LoomList');
    const data = Array.from({length: 40}, (_, i) => ({id: 'k' + i, likes: i, photo: i === 39 ? {uri: 'https://x/c.jpg', headers: {k: 'v'}} : {uri: 'https://x/' + i}}));
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderPost}));
    LoomListHost.flushLists({containerTag: 1});
    expect(calls('cell').flatMap(call => call[6].b.map(binding => binding[2]))).not.toContain('headers');
    controller.flushFields?.();
    controller._writeFields([controller.state.keyIds[39]]);
    mockCalls.length = 0;
    LoomListHost.flushLists({containerTag: 1});
    expect(calls('cell').flatMap(call => call[6].b.map(binding => binding[2]))).toContain('headers');
  });

  it('makes a type whose hook is given item data a values-mode type: the hook\'s value would be one item\'s', () => {
    const rows = evaluate(compile(GETTERS));
    const LoomList = require('../LoomList');
    const {controller} = mount(React.createElement(LoomList, {data: make(3), keyExtractor: item => item.id, renderItem: rows.renderHooked}));
    require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomListHost').flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()][0]).toMatch(/hook `useState`/);
  });
});

describe('root choices', () => {
  const CHOICE = `
import React from 'react';
import {View, Text} from 'react-native';
export function Big({item}) {
  return <View style={{height: item.h}}><Text>{item.title}</Text></View>;
}
export function renderRow({item}) {
  return item.big ? <Big item={item} /> : <View><Text>{item.title}</Text></View>;
}
`;

  it('makes a type whose items take different roots a values-mode type, before native binds them', () => {
    const rows = evaluate(compile(CHOICE));
    const LoomList = require('../LoomList');
    const data = make(6, i => ({big: i % 2 === 0}));
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderRow}));
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()][0]).toMatch(/chooses its root by `item\.big`, and items of one type differ on it/);
    // Every cell went to native as a values-mode cell, with no bindings, in the commit that sent the fields.
    const cells = calls('cell');
    expect(cells.length).toBe(controller.cells.length);
    expect(cells.every(call => call[5] === 1 && call[6].b.length === 0)).toBe(true);
  });

  it('keeps the types bound when getItemType decides the root', () => {
    const rows = evaluate(compile(CHOICE));
    const LoomList = require('../LoomList');
    const data = make(6, i => ({big: i % 2 === 0}));
    const {controller, LoomListHost} = mount(
      React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderRow, getItemType: item => (item.big ? 'big' : 'small')}),
    );
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()]).toEqual([]);
    expect(controller.rootChoices.size).toBe(2);
  });
});

describe('cell-scoped signals', () => {
  const PRESS = `
import React from 'react';
import {View, Text} from 'react-native';
import {useLoomSignal, useLoomComputed} from 'react-native-loom';
export function Row({item}) {
  const pressed = useLoomSignal(false, {scope: 'cell'});
  const fill = useLoomComputed(() => (pressed.value ? 'red' : 'blue'));
  return <View style={{backgroundColor: fill}}><Text>{item.title}</Text></View>;
}
export function renderRow({item}) {
  return <Row item={item} />;
}
`;

  it('binds natively as the cell\'s own value, written with its slot and item, and starts over for another item', () => {
    const rows = evaluate(compile(PRESS));
    const LoomList = require('../LoomList');
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data: make(3), keyExtractor: item => item.id, renderItem: rows.renderRow}));
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()]).toEqual([]);
    const cell = controller.cells[0];
    const [entry] = [...cell.cellSignals.values()];
    expect(entry.sig.loomItem.program).toEqual(['c', entry.sig.loomItem.site, ['l', false]]);
    expect(namedPrograms(controller, calls('template')[0][3])).toContain('["?",["c","' + entry.sig.loomItem.site + '",["l",false]],');
    mockCalls.length = 0;
    entry.sig.value = true;
    jest.runAllTicks();
    expect(calls('signal')[0].slice(2)).toEqual([cell.renderedKey, [entry.sig.loomItem.site, true, false, cell.slot]]);
    // The cell renders for another item (a catch-up render): the value starts over, and nothing is written for it.
    mockCalls.length = 0;
    const TestRenderer = require('react-test-renderer');
    controller.cellKeyRead = () => controller.interner.intern('k2');
    controller.tag = 5;
    TestRenderer.act(() => cell.render());
    jest.runAllTicks();
    expect(entry.sig.peek()).toBe(false);
    expect(calls('signal')).toEqual([]);
  });
});

describe('per-item calls', () => {
  const CALLS = `
import React from 'react';
import {View, Text} from 'react-native';
const fmt = {unit: 'k', short(n) { return n >= 1000 ? Math.round(n / 100) / 10 + this.unit : String(n); }};
function label(n) {
  if (n > 5) {
    return 'many';
  }
  return 'few';
}
export function Row({item}) {
  return <View><Text>{label(item.likes)}</Text><Text>{fmt.short(item.likes)}</Text></View>;
}
export function renderRow({item}) {
  return <Row item={item} />;
}
`;

  it('calls only the helpers per item (a method keeps its this); the row stays native, no getter', () => {
    const rows = evaluate(compile(CALLS));
    const LoomList = require('../LoomList');
    const data = [{id: 'a', likes: 1200}, {id: 'b', likes: 3}];
    const {controller, LoomListHost} = mount(React.createElement(LoomList, {data, keyExtractor: item => item.id, renderItem: rows.renderRow}));
    LoomListHost.flushLists({containerTag: 1});
    expect([...controller.valuesTypes.values()]).toEqual([]);
    expect(rows.Row.loomBindable.__getter).toBeUndefined();
    const fields = calls('fields')[0];
    const byKey = new Map(fields[2].map((key, i) => [controller.interner.nameOf(key), Object.values(namedFields(controller, fields[3][i]))]));
    expect(byKey.get('a')).toEqual(expect.arrayContaining(['many', '1.2k']));
    expect(byKey.get('b')).toEqual(expect.arrayContaining(['few', '3']));
  });
});
