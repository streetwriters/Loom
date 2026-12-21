/**
 * Folded blocks under the real reconciler and Loom's renderer. The JSX in this file is compiled by
 * `react-native-loom/babel` (tests/helpers/fold-transform.js), so every block here is one the compiler makes: what a
 * block writes on mount and on each kind of update, keyed children inside a block, holes that come and go, refs,
 * events, Suspense and Activity, and the instance handle libraries read. The commit buffer is mocked, so each test
 * reads the operations the block wrote.
 */
import {View, Text} from 'react-native';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('react-native', () => ({View: 'RCTView', Text: 'LoomText'}));
jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: (a, b) => Object.keys(a).length === Object.keys(b).length && Object.keys(a).every(key => a[key] === b[key]), hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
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

/** A harness with folding on (the Loom JS renderer with `jsFold`). */
function build(flagOn) {
  const h = setup(flagOn === undefined ? true : flagOn, {settings: {jsRenderer: 'loom', jsFold: true}});
  const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
  Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
  Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
  const Buffer = require('../LoomBuffer');
  Object.assign(h, {
    real: require('react/jsx-runtime'),
    Buffer,
    ops: code => Buffer.writeOp.mock.calls.filter(call => call[0] === code),
    clear() {
      for (const name of ['writeOp', 'writeCreate', 'writeCreateText', 'writeUpdate']) {
        Buffer[name].mockClear();
      }
    },
  });
  return h;
}

const isBlock = element => typeof element.type === 'string' && element.type.startsWith('LoomBlock');
/** The holes of a block element: its React children (none when it has no hole). */
const holesOf = element => element.props.children;
/** The element a component returns, made through its type so the component is only ever used as `<Tree />`. */
const render = element => element.type(element.props);

// Bound writes in the JS lane reach the commit buffer once per flush (a scheduler task after two microtasks).
// Some suites here fake the timers: their scheduler task runs when the fake clock does.
const flushBound = async () => {
  // The flush is queued two microtask hops after the write, then runs as a scheduler task. With fake timers both
  // the microtasks (`queueMicrotask`) and the task are faked.
  for (let i = 0; i < 3; i++) {
    await Promise.resolve();
    jest.runAllTicks();
  }
  jest.runOnlyPendingTimers();
  await Promise.resolve();
};

describe('a folded block', () => {
  let h;
  beforeEach(() => {
    jest.useFakeTimers();
    h = build();
  });
  afterEach(() => jest.useRealTimers());

  it('is one fiber: a View with a Text and a View inside makes one block element', async () => {
    const ElementC1 = () => (<View>
        <Text>hi</Text>
        <View opacity={1} />
      </View>);
    const element = render(<ElementC1 />);
    expect(isBlock(element)).toBe(true);
    expect(element.props.desc.spec[2].length).toBe(2);
  });

  it("renders unfolded through the module's View when another module replaced it (Unistyles), on every render", async () => {
    const Runtime = require('../LoomBlockRuntime'); // the real runtime: the compiled-test shim checks no names
    const styles = [];
    function Replaced({style, children}) {
      styles.push(style);
      return h.real.jsx('RCTView', {style, children});
    }
    const desc = Runtime.define(['RCTView', {style: Runtime.s(0)}, [['RCTView', {}, [], false, 0, false]], false, 0, false], () => [Replaced, undefined]);
    const first = Runtime.block(desc, undefined, [{width: 100}], null);
    expect(isBlock(first)).toBe(false);
    h.mount(first);
    expect(styles).toEqual([{width: 100}, undefined]); // both nodes went through it
    expect(h.Buffer.writeCreate.mock.calls.length).toBe(2);
    h.clear();
    const second = Runtime.block(desc, undefined, [{width: 200}], null);
    expect(isBlock(second)).toBe(false);
    h.update(second);
    expect(styles.slice(2)).toEqual([{width: 200}, undefined]);
    expect(h.Buffer.writeUpdate).toHaveBeenCalled();
  });

  it("folds when the module's View and Text are React Native's", async () => {
    const Runtime = require('../LoomBlockRuntime');
    const View = require('../../../Components/View/View').default;
    const desc = Runtime.define(['RCTView', {}, [['RCTView', {}, [], false, 0, false]], false, 0, false], () => [View, undefined]);
    expect(isBlock(Runtime.block(desc, undefined, Runtime.none, null))).toBe(true);
  });

  it('any element is a node: a native component is a host node of the block, another component an element at its place', async () => {
    const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
    Registry.register('LoomBadge', () => ({uiViewClassName: 'LoomBadge', validAttributes: {count: true}}));
    const Tree = ({label}) => (
      <View>
        <Badge count={1}>
          <View />
        </Badge>
        <Child label={label} />
      </View>
    );
    const element = render(<Tree label="a" />);
    expect(isBlock(element)).toBe(true);
    expect(holesOf(element)[0].type).toBe(Child);
    h.mount(<Tree label="a" />);
    // The block's three nodes, then what the component rendered, inside the block's root.
    const calls = h.Buffer.writeCreate.mock.calls;
    expect(calls.map(call => call[1])).toEqual(['RCTView', 'LoomBadge', 'RCTView', 'RCTView']);
    expect(calls[2][3]).toBe(calls[1][0]);
    expect(calls[3][3]).toBe(calls[0][0]);
    h.clear();
    h.update(<Tree label="b" />);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled(); // the component is the same fiber, updated
    expect(h.Buffer.writeUpdate).toHaveBeenCalled();
  });

  it('writes every inner node once on mount, each linked to its parent', async () => {
    const T1 = () => (<View>
        <Text>hi</Text>
        <View opacity={1} />
      </View>);
    h.mount(
      <T1 />,
    );
    const creates = h.Buffer.writeCreate.mock.calls;
    expect(creates.length).toBe(3);
    const [root, text, inner] = creates;
    expect(root[3]).toBe(1); // the surface root
    expect(text[3]).toBe(root[0]);
    expect(inner[3]).toBe(root[0]);
    expect(text[4]).toBe('hi'); // the text view's only child is carried in its CREATE
    expect(h.Buffer.writeCreateText).not.toHaveBeenCalled();
  });

  it('writes only the text of a changed text slot', async () => {
    const TreeC = ({text}) => (
      <View>
        <Text>{text}</Text>
        <View opacity={1} />
      </View>
    );
    h.mount(<TreeC text={'a'} />);
    const base = h.Buffer.writeCreate.mock.calls[0][0];
    h.clear();
    h.update(<TreeC text={'b'} />);
    expect(h.ops(OP_TEXT)).toEqual([[OP_TEXT, base + 4, 'b']]);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    expect(h.Buffer.writeUpdate).not.toHaveBeenCalled();
  });

  it('writes only the changed props of a prop slot, and nothing when nothing changed', async () => {
    const TreeC = ({opacity}) => (
      <View>
        <View opacity={opacity} />
        <View opacity={0.5} />
      </View>
    );
    h.mount(<TreeC opacity={1} />);
    const target = h.Buffer.writeCreate.mock.calls[1][0];
    h.clear();
    h.update(<TreeC opacity={1} />);
    expect(h.Buffer.writeUpdate).not.toHaveBeenCalled();
    expect(h.Buffer.writeOp).not.toHaveBeenCalled();
    h.update(<TreeC opacity={0.25} />);
    expect(h.Buffer.writeUpdate).toHaveBeenCalledTimes(1);
    const [node, before, after] = h.Buffer.writeUpdate.mock.calls[0];
    expect(node.nativeTag).toBe(target);
    expect(before.opacity).toBe(1);
    expect(after.opacity).toBe(0.25);
  });

  it('renders the plain view of its root when a clone gives it children, on every update', async () => {
    const React = require('react');
    const tree = opacity => (
      <View opacity={opacity}>
        <View testID="static" />
      </View>
    );
    const ExtraC2 = () => (<View testID="extra" />);
    const extra = render(<ExtraC2 />);
    h.mount(React.cloneElement(tree(1), {accessible: true}, extra));
    const created = h.Buffer.writeCreate.mock.calls.map(call => call[0]);
    expect(created).toHaveLength(2); // the root and the cloned child: the static child is not made
    h.clear();
    h.update(React.cloneElement(tree(0.5), {accessible: true}, extra));
    expect(h.Buffer.writeUpdate).toHaveBeenCalledTimes(1);
    expect(h.Buffer.writeUpdate.mock.calls[0][2].opacity).toBe(0.5);
  });

  it('replaces the block when the tree is another one', async () => {
    const T2 = () => (<View>
        <View />
        <View />
      </View>);
    h.mount(
      <T2 />,
    );
    h.clear();
    const T3 = () => (<View>
        <View />
        <View />
        <View />
      </View>);
    h.update(
      <T3 />,
    );
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(4);
    expect(h.ops(OP_REMOVE).length).toBe(1);
  });

  it('keeps hole components as ordinary fibers and reorders their keyed children inside the block', async () => {
    function List({order}) {
      return order.map(name => <View key={name} name={name} />);
    }
    const TreeC = ({order}) => (
      <View>
        <View />
        <View>
          <List order={order} />
        </View>
      </View>
    );
    h.mount(<TreeC order={['a', 'b', 'c']} />);
    const created = h.Buffer.writeCreate.mock.calls.length;
    expect(created).toBe(3 + 3); // root, static child, the child holding the list, three list items
    const parent = h.Buffer.writeCreate.mock.calls[2][0];
    const items = h.Buffer.writeCreate.mock.calls.slice(3).map(call => call[0]);
    expect(h.Buffer.writeCreate.mock.calls.slice(3).every(call => call[3] === parent)).toBe(true);
    h.clear();
    h.update(<TreeC order={['c', 'a', 'b']} />);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    const moves = h.ops(OP_INSERT).concat(h.ops(OP_APPEND));
    expect(moves.length).toBeGreaterThan(0);
    expect(moves.every(call => call[1] === parent && items.includes(call[2]))).toBe(true);
  });

  it("adds and removes a hole component's children in place", async () => {
    function Maybe({show}) {
      return show ? <View name="x" /> : null;
    }
    const TreeC = ({show}) => (
      <View>
        <View />
        <View>
          <Maybe show={show} />
        </View>
      </View>
    );
    h.mount(<TreeC show={false} />);
    const parent = h.Buffer.writeCreate.mock.calls[2][0];
    h.clear();
    h.update(<TreeC show={true} />);
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(1);
    expect(h.Buffer.writeCreate.mock.calls[0][3]).toBe(parent);
    const child = h.Buffer.writeCreate.mock.calls[0][0];
    h.clear();
    h.update(<TreeC show={false} />);
    expect(h.ops(OP_REMOVE)).toEqual([[OP_REMOVE, parent, child]]);
  });

  it("puts a hole's late child before the static node that follows the hole", async () => {
    function Maybe({show}) {
      return show ? <View name="x" /> : null;
    }
    const TreeC = ({show}) => (
      <View>
        <View>
          <Maybe show={show} />
          <View name="after" />
        </View>
        <View />
      </View>
    );
    h.mount(<TreeC show={false} />);
    const after = h.Buffer.writeCreate.mock.calls[2][0];
    const parent = h.Buffer.writeCreate.mock.calls[1][0];
    h.clear();
    h.update(<TreeC show={true} />);
    const child = h.Buffer.writeCreate.mock.calls[0][0];
    expect(h.ops(OP_INSERT)).toEqual([[OP_INSERT, parent, child, after]]);
  });

  it('unmounts: the block leaves the surface root once', async () => {
    const T4 = () => (<View>
        <View />
        <View />
      </View>);
    h.mount(
      <T4 />,
    );
    const root = h.Buffer.writeCreate.mock.calls[0][0];
    h.clear();
    h.update(null);
    expect(h.ops(OP_REMOVE)).toEqual([[OP_REMOVE, 1, root]]);
  });
});

describe('holes that come after the block exists (host config)', () => {
  let h;
  let config;
  let container;
  let context;
  let block;
  let views;
  let blockFiber;

  // A host child of hole `index`: the fiber chain says which child of the block it is under.
  function newView(name, index) {
    return config.createInstance('RCTView', {name}, container, context, {index, return: blockFiber});
  }
  function createBlock(initialHoles) {
    // A View holding a View with two holes, and a View with another hole: three holes in two parents.
    const ElementC3 = () => (<View>
        <View>
          {null}
          {null}
        </View>
        <View>{null}</View>
      </View>);
    const element = render(<ElementC3 />);
    blockFiber.type = element.type;
    block = config.createInstance(element.type, element.props, container, context, {});
    blockFiber.stateNode = block;
    for (let i = 0; i < initialHoles; i++) {
      config.appendInitialChild(block, views[i]);
    }
    config.appendChildToContainer(container, block);
  }

  beforeEach(() => {
    h = build();
    config = require('../LoomHostConfig').hostConfig;
    container = {containerTag: 1, publicInstance: null};
    context = config.getRootHostContext();
    blockFiber = {type: 'LoomBlock'};
    views = [newView('s0', 0), newView('s1', 1), newView('s2', 2)];
  });

  it('mounts a hole that arrives after the block was placed, where its index says', async () => {
    createBlock(1);
    expect(h.Buffer.writeCreate.mock.calls.length).toBe(3 + 1); // root, the two inner Views, and the view of the one hole there is
    h.clear();
    config.appendChild(block, views[1]);
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(1);
    const [tag, , , parent] = h.Buffer.writeCreate.mock.calls[0];
    expect(tag).toBe(views[1].nativeTag);
    expect(parent).toBe(block.nativeTag + 2); // the first inner View, the parent of holes 0 and 1
  });

  it('inserts a host child before another one of the same hole', async () => {
    createBlock(2);
    h.clear();
    const inserted = newView('new', 0);
    config.insertBefore(block, inserted, views[0]);
    expect(h.Buffer.writeCreate.mock.calls.map(call => call[0])).toEqual([inserted.nativeTag]);
    expect(h.ops(OP_INSERT).map(call => call.slice(1))).toEqual([[block.nativeTag + 2, inserted.nativeTag, views[0].nativeTag]]);
  });

  it('removes a host child of a hole: it leaves the screen', async () => {
    createBlock(3);
    h.clear();
    config.removeChild(block, views[0]);
    expect(h.ops(OP_REMOVE).map(call => call[2])).toEqual([views[0].nativeTag]);
  });

  it('never throws in the mutation phase, even for a hole the description does not have', async () => {
    createBlock(3);
    const error = jest.spyOn(console, 'error').mockImplementation(() => {});
    const extra = newView('extra', 7);
    expect(() => config.appendChild(block, extra)).not.toThrow();
    expect(() => config.insertBefore(block, newView('x', 7), extra)).not.toThrow();
    expect(() => config.removeChild(block, extra)).not.toThrow();
    error.mockRestore();
  });

  it('keeps holes that mount before the block is placed with the block', async () => {
    createBlock(0);
    expect(h.Buffer.writeCreate.mock.calls.length).toBe(3);
    config.appendChild(block, views[0]);
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(4);
  });
});

describe('signals and folding: the block owns the bindings', () => {
  let h;
  let signals;
  const lastUpdate = () => h.Buffer.writeUpdate.mock.calls[h.Buffer.writeUpdate.mock.calls.length - 1];
  beforeEach(() => {
    jest.useFakeTimers();
    h = build();
    signals = require('../LoomSignals');
  });
  afterEach(() => jest.useRealTimers());

  it('folds an element with a signal prop with its siblings, and the binding updates that node with no render', async () => {
    const fade = signals.signal(1);
    const ElementC4 = () => (<View>
        <View style={{opacity: fade}} />
        <View name="plain" />
      </View>);
    const element = render(<ElementC4 />);
    expect(isBlock(element)).toBe(true);
    expect(holesOf(element)).toBeUndefined(); // nothing is left unfolded
    h.mount(element);
    const created = h.Buffer.writeCreate.mock.calls.map(call => call[0]);
    h.clear();
    fade.value = 0.25;
    await flushBound(); // JS-lane writes apply once per flush
    expect(h.Buffer.writeUpdate).toHaveBeenCalledTimes(1);
    expect(h.Buffer.writeUpdate.mock.calls[0][0].nativeTag).toBe(created[1]); // the bound child, not the root
    expect(h.Buffer.writeUpdate.mock.calls[0][2].style.opacity).toBe(0.25);
  });

  it('binds a signal in a style layer, a nested transform and a direct prop', async () => {
    const scale = signals.signal(1);
    const direct = signals.signal(1);
    const LayeredC5 = () => (<View>
        <View style={[{width: 1}, {transform: [{scale}]}]} />
        <View opacity={direct} />
      </View>);
    const layered = render(<LayeredC5 />);
    expect(isBlock(layered)).toBe(true);
    expect(holesOf(layered)).toBeUndefined();
    h.mount(layered);
    h.clear();
    scale.value = 2;
    await flushBound(); // JS-lane writes apply once per flush
    expect(lastUpdate()[2].style[1].transform[0].scale).toBe(2);
    direct.value = 0.5;
    await flushBound(); // JS-lane writes apply once per flush
    expect(lastUpdate()[2].opacity).toBe(0.5);
  });

  it('binds a bound root node too', async () => {
    const fade = signals.signal(1);
    const T5 = () => (<View opacity={fade}>
        <View />
        <View />
      </View>);
    h.mount(
      <T5 />,
    );
    const rootTag = h.Buffer.writeCreate.mock.calls[0][0];
    h.clear();
    fade.value = 0.5;
    await flushBound(); // JS-lane writes apply once per flush
    expect(lastUpdate()[0].nativeTag).toBe(rootTag);
    expect(lastUpdate()[2].opacity).toBe(0.5);
  });

  it('shows a signal text child and updates its raw text with one text op', async () => {
    const count = signals.signal(3);
    const ElementC6 = () => (<View>
        <Text>{count}</Text>
        <View />
      </View>);
    const element = render(<ElementC6 />);
    expect(isBlock(element)).toBe(true);
    expect(holesOf(element)).toBeUndefined();
    h.mount(element);
    // The text view's only child is its inline text: the CREATE carries '3'.
    expect(h.Buffer.writeCreate.mock.calls[1][4]).toBe('3');
    const textTag = h.Buffer.writeCreate.mock.calls[1][0] + 2;
    h.clear();
    count.value = 4;
    await flushBound(); // JS-lane writes apply once per flush
    expect(h.ops(OP_TEXT)).toEqual([[OP_TEXT, textTag, '4']]);
  });

  it('shows a signal text among strings in a Text', async () => {
    const name = signals.signal('Ada');
    const T6 = () => (<View>
        <Text>Hello {name}!</Text>
        <View />
      </View>);
    h.mount(
      <T6 />,
    );
    const created = h.Buffer.writeCreateText.mock.calls.map(call => call[1]);
    expect(created).toEqual(['Hello ', 'Ada', '!']);
    h.clear();
    name.value = 'Grace';
    await flushBound(); // JS-lane writes apply once per flush
    expect(h.ops(OP_TEXT).map(call => call[2])).toEqual(['Grace']);
  });

  it('binds a text slot that starts as a string and later holds a signal, and unbinds it again', async () => {
    const name = signals.signal('Ada');
    const TreeC = ({value}) => (
      <View>
        <Text>Hi {value}</Text>
        <View />
      </View>
    );
    h.mount(<TreeC value={'x'} />);
    h.clear();
    h.update(<TreeC value={name} />);
    expect(h.ops(OP_TEXT).map(call => call[2])).toEqual(['Ada']);
    expect(signals.observerCount(name)).toBe(1);
    h.clear();
    name.value = 'Grace';
    await flushBound(); // JS-lane writes apply once per flush
    expect(h.ops(OP_TEXT).map(call => call[2])).toEqual(['Grace']);
    h.clear();
    h.update(<TreeC value={'y'} />);
    expect(signals.observerCount(name)).toBe(0);
    expect(h.ops(OP_TEXT).map(call => call[2])).toEqual(['y']);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled(); // the same block throughout
  });

  it('binds natively when the signal asks for it: the raw text tag goes to the native table', async () => {
    h.ui.loomSignalSet = jest.fn();
    h.ui.loomSignalBind = jest.fn();
    h.ui.loomSignalUnbind = jest.fn();
    const count = signals.signal(3, {native: true});
    const T7 = () => (<View>
        <Text>{count}</Text>
        <View />
      </View>);
    h.mount(
      <T7 />,
    );
    const textTag = h.Buffer.writeCreate.mock.calls[1][0] + 2;
    expect(h.ui.loomSignalBind).toHaveBeenCalledWith(expect.anything(), textTag, 'text', count.signalId);
    h.update(null);
    // Deleted with its view: native drops a deleted node's bindings itself (LoomRenderer `dropSubtree`), so no call.
    expect(h.ui.loomSignalUnbind).not.toHaveBeenCalled();
  });

  it('keeps events and refs working on a bound view', async () => {
    const fade = signals.signal(1);
    const ref = h.React.createRef();
    const press = jest.fn();
    const T8 = () => (<View>
        <View ref={ref} onTouchStart={press} opacity={fade} />
        <View />
      </View>);
    h.mount(
      <T8 />,
    );
    expect(ref.current).not.toBeNull();
    h.touch('topTouchStart', ref);
    expect(press).toHaveBeenCalledTimes(1);
    h.clear();
    fade.value = 0.2;
    await flushBound(); // JS-lane writes apply once per flush
    expect(lastUpdate()[2].opacity).toBe(0.2);
    expect(ref.current).not.toBeNull();
  });

  it('keeps the committed props of a bound node current for libraries and for the next render', async () => {
    const fade = signals.signal(1);
    const ref = h.React.createRef();
    const TreeC = ({name}) => (
      <View>
        <View ref={ref} opacity={fade} name={name} />
        <View />
      </View>
    );
    h.mount(<TreeC name={'a'} />);
    fade.value = 0.5;
    await flushBound(); // JS-lane writes apply once per flush
    const handle = require('react-native/react-private-interface').getInternalInstanceHandleFromPublicInstance(ref.current);
    expect(handle.stateNode.currentProps.opacity).toBe(0.5);
    h.clear();
    h.update(<TreeC name={'b'} />);
    expect(h.Buffer.writeUpdate).toHaveBeenCalledTimes(1); // only the name changed: the bound value is not written again
    expect(lastUpdate()[2]).toMatchObject({opacity: 0.5, name: 'b'});
  });

  describe('lifecycle', () => {
    const count = () => signals.observerCount;

    it('subscribes on mount and disposes on unmount', async () => {
      const fade = signals.signal(1);
      const name = signals.signal('a');
      const T9 = () => (<View>
          <View opacity={fade} />
          <Text>{name}</Text>
        </View>);
    h.mount(
        <T9 />,
      );
      expect(count()(fade)).toBe(1);
      expect(count()(name)).toBe(1);
      h.update(null);
      expect(count()(fade)).toBe(0);
      expect(count()(name)).toBe(0);
      h.clear();
      fade.value = 0;
      await flushBound(); // JS-lane writes apply once per flush
      name.value = 'b';
      await flushBound(); // JS-lane writes apply once per flush
      expect(h.Buffer.writeUpdate).not.toHaveBeenCalled();
      expect(h.ops(OP_TEXT)).toEqual([]);
    });

    it('re-points a prop binding when the slot gets a different signal, and writes the new value once', async () => {
      const first = signals.signal(1);
      const second = signals.signal(0.5);
      const TreeC = ({signal}) => (
        <View>
          <View opacity={signal} />
          <View />
        </View>
      );
      h.mount(<TreeC signal={first} />);
      h.clear();
      h.update(<TreeC signal={second} />);
      expect(count()(first)).toBe(0);
      expect(count()(second)).toBe(1);
      expect(h.Buffer.writeUpdate).toHaveBeenCalledTimes(1);
      expect(lastUpdate()[2].opacity).toBe(0.5);
      h.clear();
      first.value = 0.9; // the old signal no longer reaches the view
      await flushBound(); // JS-lane writes apply once per flush
      expect(h.Buffer.writeUpdate).not.toHaveBeenCalled();
      second.value = 0.1;
      await flushBound(); // JS-lane writes apply once per flush
      expect(lastUpdate()[2].opacity).toBe(0.1);
    });

    it('does not rebind or write when a render passes the same signal', async () => {
      const fade = signals.signal(1);
      const TreeC = ({name}) => (
        <View>
          <View opacity={fade} name={name} />
          <View />
        </View>
      );
      h.mount(<TreeC name={'a'} />);
      h.update(<TreeC name={'a'} />);
      h.update(<TreeC name={'b'} />);
      expect(count()(fade)).toBe(1);
    });

    it('drops the binding when a prop stops being a signal', async () => {
      const fade = signals.signal(1);
      const TreeC = ({value}) => (
        <View>
          <View opacity={value} />
          <View />
        </View>
      );
      h.mount(<TreeC value={fade} />);
      expect(count()(fade)).toBe(1);
      h.update(<TreeC value={0.3} />);
      expect(count()(fade)).toBe(0);
    });

    it('re-points a text binding and disposes the old one', async () => {
      const first = signals.signal('a');
      const second = signals.signal('b');
      const TreeC = ({signal}) => (
        <View>
          <Text>x{signal}</Text>
          <View />
        </View>
      );
      h.mount(<TreeC signal={first} />);
      h.clear();
      h.update(<TreeC signal={second} />);
      expect(count()(first)).toBe(0);
      expect(count()(second)).toBe(1);
      expect(h.ops(OP_TEXT).map(call => call[2])).toEqual(['b']);
      h.clear();
      first.value = 'z';
      await flushBound(); // JS-lane writes apply once per flush
      expect(h.ops(OP_TEXT)).toEqual([]);
      second.value = 'c';
      await flushBound(); // JS-lane writes apply once per flush
      expect(h.ops(OP_TEXT).map(call => call[2])).toEqual(['c']);
    });

    it('keeps the binding while an Activity hides and shows the block, and drops it on unmount', async () => {
      const {React} = h;
      const fade = signals.signal(1);
      // The block is what a component returns: an element handed to Activity directly stays a plain view.
      function Faded() {
        return (
          <View>
            <View opacity={fade} />
            <View />
          </View>
        );
      }
      const TreeC = ({mode}) => (
        <React.Activity mode={mode}>
          <Faded />
        </React.Activity>
      );
      h.mount(<TreeC mode={'visible'} />);
      h.update(<TreeC mode={'hidden'} />);
      expect(count()(fade)).toBe(1);
      h.clear();
      fade.value = 0.4; // held while hidden: nothing is drawn, so nothing is written
      await flushBound(); // JS-lane writes apply once per flush
      expect(lastUpdate()).toBe(undefined);
      h.update(<TreeC mode={'visible'} />);
      expect(lastUpdate()[2].opacity).toBe(0.4); // written once, as the block shows again
      expect(count()(fade)).toBe(1);
      fade.value = 0.3;
      await flushBound(); // JS-lane writes apply once per flush
      expect(lastUpdate()[2].opacity).toBe(0.3);
      h.update(null);
      expect(count()(fade)).toBe(0);
    });

    it("drops the bindings of a block that a hole component's parent removes", async () => {
      const fade = signals.signal(1);
      function Panel() {
        return (
          <View>
            <View opacity={fade} />
            <View />
          </View>
        );
      }
      const T10 = () => (<View>
          <View />
          <View>
            <Panel />
          </View>
        </View>);
    h.mount(
        <T10 />,
      );
      expect(count()(fade)).toBe(1);
      const T11 = () => (<View>
          <View />
          <View />
        </View>);
    h.update(
        <T11 />,
      );
      expect(count()(fade)).toBe(0);
    });
  });
});

describe('what a block does with children it cannot own', () => {
  let h;
  beforeEach(() => {
    jest.useFakeTimers();
    h = build();
  });
  afterEach(() => jest.useRealTimers());

  it('makes an array child one keyed hole, and keyed items reorder inside it', async () => {
    const item = key => <View key={key} name={key} />;
    const Tree = ({keys}) => (
      <View>
        <View />
        <View>{keys.map(item)}</View>
      </View>
    );
    const first = render(<Tree keys={['a', 'b', 'c']} />);
    expect(isBlock(first)).toBe(true);
    expect(holesOf(first).length).toBe(1);
    h.mount(<Tree keys={['a', 'b', 'c']} />);
    expect(h.Buffer.writeCreate.mock.calls.length).toBe(3 + 3); // the block's three nodes plus the three items
    h.clear();
    h.update(<Tree keys={['c', 'a', 'b', 'd']} />);
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(1); // only `d` is new: the others moved, none remounted
    expect(first.type).toBe(render(<Tree keys={['a']} />).type); // the block does not depend on the list length
  });

  it('keeps a fragment as one hole', async () => {
    const {React} = h;
    const ElementC7 = () => (<View>
        <View />
        <>
          <View name="a" />
          <View name="b" />
        </>
        <React.Fragment key="k">
          <View />
        </React.Fragment>
      </View>);
    const element = render(<ElementC7 />);
    expect(isBlock(element)).toBe(true);
    expect(holesOf(element).length).toBe(2);
    h.mount(element);
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(5);
  });

  it('makes a component inside a Text a hole that holds the text host context', async () => {
    const warn = jest.spyOn(console, 'error').mockImplementation(() => {});
    function Label() {
      return 'inner'; // a string rendered by a component inside a Text
    }
    const ElementC8 = () => (<View>
        <Text>
          a <Label />
        </Text>
        <View />
      </View>);
    const element = render(<ElementC8 />);
    expect(isBlock(element)).toBe(true);
    expect(holesOf(element).length).toBe(1);
    expect(holesOf(element)[0].type).toBe('LoomTextSlot');
    h.mount(element);
    expect(h.Buffer.writeCreateText.mock.calls.map(call => call[1])).toEqual(['a ', 'inner']);
    expect(warn).not.toHaveBeenCalled(); // no "Text strings must be rendered within a <Text>"
    warn.mockRestore();
  });

  it('makes a lazy component a hole', async () => {
    const {React} = h;
    const Lazy = React.lazy(() => new Promise(() => {}));
    const ElementC9 = () => (<View>
        <View />
        <View>
          <Lazy />
        </View>
      </View>);
    const element = render(<ElementC9 />);
    expect(isBlock(element)).toBe(true);
    expect(holesOf(element).length).toBe(1);
    h.mount(element);
  });

  it('leaves a View with a string directly inside it unfolded, as a hole of the block around it', async () => {
    const ElementC10 = () => (<View>
        <View>oops</View>
        <View />
      </View>);
    const element = render(<ElementC10 />);
    expect(isBlock(element)).toBe(true);
    expect(holesOf(element).length).toBe(1);
  });
});

describe('refs on folded nodes', () => {
  let h;
  beforeEach(() => {
    jest.useFakeTimers();
    h = build();
  });
  afterEach(() => jest.useRealTimers());

  it('attaches a ref object and a callback on mount and detaches them on unmount', async () => {
    const object = h.React.createRef();
    const callback = jest.fn();
    const T12 = () => (<View>
        <View ref={object} />
        <View ref={callback} />
      </View>);
    h.mount(
      <T12 />,
    );
    expect(object.current).not.toBeNull();
    expect(callback).toHaveBeenCalledTimes(1);
    expect(callback.mock.calls[0][0]).not.toBeNull();
    h.update(null);
    expect(object.current).toBeNull();
    expect(callback).toHaveBeenLastCalledWith(null);
  });

  it('detaches the old ref and attaches the new one when the ref changes', async () => {
    const first = h.React.createRef();
    const second = h.React.createRef();
    const TreeC = ({ref}) => (
      <View>
        <View ref={ref} />
        <View />
      </View>
    );
    h.mount(<TreeC ref={first} />);
    const node = first.current;
    h.update(<TreeC ref={second} />);
    expect(first.current).toBeNull();
    expect(second.current).toBe(node);
  });

  it("runs a callback ref's cleanup instead of calling it with null", async () => {
    const cleanup = jest.fn();
    const callback = jest.fn(() => cleanup);
    const T13 = () => (<View>
        <View ref={callback} />
        <View />
      </View>);
    h.mount(
      <T13 />,
    );
    h.update(null);
    expect(cleanup).toHaveBeenCalledTimes(1);
    expect(callback).toHaveBeenCalledTimes(1);
  });

  it('gives the root node of a block its ref too', async () => {
    const root = h.React.createRef();
    const T14 = () => (<View ref={root}>
        <View />
        <View />
      </View>);
    h.mount(
      <T14 />,
    );
    expect(root.current).not.toBeNull();
  });
});

describe.each([['on', true], ['off', false]])('events on folded nodes with enableNativeEventTargetEventDispatching %s', (_name, flagOn) => {
  let h;
  beforeEach(() => {
    jest.useFakeTimers();
    h = build(flagOn);
  });
  afterEach(() => jest.useRealTimers());

  it('delivers capture from the outer node down, then bubble from the target up, through a block', async () => {
    const log = [];
    const inner = h.React.createRef();
    const mark = name => () => log.push(name);
    const T15 = () => (<View onTouchStartCapture={mark('outer capture')} onTouchStart={mark('outer bubble')}>
        <View ref={inner} onTouchStartCapture={mark('inner capture')} onTouchStart={mark('inner bubble')} />
        <View />
      </View>);
    h.mount(
      <T15 />,
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['outer capture', 'inner capture', 'inner bubble', 'outer bubble']);
  });

  it('reaches a handler on an ancestor when the touch lands on a node without one', async () => {
    const log = [];
    const plain = h.React.createRef();
    const T16 = () => (<View onTouchStart={() => log.push('outer')}>
        <View ref={plain} />
        <View />
      </View>);
    h.mount(
      <T16 />,
    );
    h.touch('topTouchStart', plain);
    expect(log).toEqual(['outer']);
  });

  it('bubbles from a block through the host and components above it', async () => {
    const log = [];
    const inner = h.React.createRef();
    function Wrapper({children}) {
      return <View onTouchStart={() => log.push('above')}>{children}</View>;
    }
    const T17 = () => (<Wrapper>
        <View onTouchStart={() => log.push('block')}>
          <View ref={inner} />
          <View />
        </View>
      </Wrapper>);
    h.mount(
      <T17 />,
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['block', 'above']);
  });

  it('stops bubbling at stopPropagation', async () => {
    const log = [];
    const inner = h.React.createRef();
    const T18 = () => (<View onTouchStart={() => log.push('outer')}>
        <View
          ref={inner}
          onTouchStart={event => {
            log.push('inner');
            event.stopPropagation();
          }}
        />
        <View />
      </View>);
    h.mount(
      <T18 />,
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['inner']);
  });

  it('calls a direct event on its target only', async () => {
    const inner = h.React.createRef();
    const onLayout = jest.fn();
    const outerLayout = jest.fn();
    const T19 = () => (<View onLayout={outerLayout}>
        <View ref={inner} onLayout={onLayout} />
        <View />
      </View>);
    h.mount(
      <T19 />,
    );
    const handle = require('react-native/react-private-interface').getInternalInstanceHandleFromPublicInstance(inner.current);
    h.act(() => {
      h.ui.handler(handle, 'topLayout', {layout: {x: 0, y: 0, width: 5, height: 6}}, 0);
    });
    expect(onLayout).toHaveBeenCalledTimes(1);
    expect(outerLayout).not.toHaveBeenCalled();
  });

  it('negotiates the responder: the deepest start-should-set node is granted and released', async () => {
    const log = [];
    const inner = h.React.createRef();
    const T20 = () => (<View onStartShouldSetResponder={() => (log.push('outer should set'), false)}>
        <View
          ref={inner}
          onStartShouldSetResponder={() => (log.push('inner should set'), true)}
          onResponderGrant={() => log.push('grant')}
          onResponderRelease={() => log.push('release')}
        />
        <View />
      </View>);
    h.mount(
      <T20 />,
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['inner should set', 'grant']);
    h.touch('topTouchEnd', inner);
    expect(log).toEqual(['inner should set', 'grant', 'release']);
  });

  it('lets an outer node steal the responder with a capture should-set', async () => {
    const log = [];
    const inner = h.React.createRef();
    const T21 = () => (<View onStartShouldSetResponderCapture={() => (log.push('outer capture'), true)} onResponderGrant={() => log.push('outer grant')}>
        <View ref={inner} onStartShouldSetResponder={() => true} onResponderGrant={() => log.push('inner grant')} />
        <View />
      </View>);
    h.mount(
      <T21 />,
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['outer capture', 'outer grant']);
  });

  it('reads the committed handlers after an update', async () => {
    const log = [];
    const inner = h.React.createRef();
    const TreeC = ({name}) => (
      <View>
        <View ref={inner} onTouchStart={() => log.push(name)} />
        <View />
      </View>
    );
    h.mount(<TreeC name={'first'} />);
    h.update(<TreeC name={'second'} />);
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['second']);
  });
});

describe('Suspense and Activity inside a block', () => {
  let h;
  beforeEach(() => {
    jest.useFakeTimers();
    h = build();
  });
  afterEach(() => jest.useRealTimers());

  it('hides and shows the host nodes of a hole that sits in an Activity', async () => {
    const {React} = h;
    const TreeC = ({mode}) => (
      <View>
        <View />
        <View>
          <React.Activity mode={mode}>
            <View name="held" />
          </React.Activity>
        </View>
      </View>
    );
    h.mount(<TreeC mode={'visible'} />);
    const held = h.Buffer.writeCreate.mock.calls[3][0];
    h.clear();
    h.update(<TreeC mode={'hidden'} />);
    expect(new Set(h.ops(OP_HIDE).map(call => call[1]))).toEqual(new Set([held]));
    h.clear();
    h.update(<TreeC mode={'visible'} />);
    expect(new Set(h.ops(OP_UNHIDE).map(call => call[1]))).toEqual(new Set([held]));
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
  });

  it('hides a whole block that an Activity holds by hiding its root', async () => {
    const {React} = h;
    const TreeC = ({mode}) => (
      <React.Activity mode={mode}>
        <View>
          <View />
          <View />
        </View>
      </React.Activity>
    );
    h.mount(<TreeC mode={'visible'} />);
    const root = h.Buffer.writeCreate.mock.calls[0][0];
    h.clear();
    h.update(<TreeC mode={'hidden'} />);
    expect(new Set(h.ops(OP_HIDE).map(call => call[1]))).toEqual(new Set([root]));
    h.update(<TreeC mode={'visible'} />);
    expect(new Set(h.ops(OP_UNHIDE).map(call => call[1]))).toEqual(new Set([root]));
  });

  it("mounts what a hole's Suspense boundary resolves to, inside the block", async () => {
    const {React} = h;
    let resolve;
    const promise = new Promise(done => {
      resolve = done;
    });
    let ready = false;
    function Slow() {
      if (!ready) {
        throw promise;
      }
      return <View name="ready" />;
    }
    const TreeC = () => (
      <View>
        <View />
        <View>
          <React.Suspense
            fallback={
              <View name="fallback">
                <View />
                <View />
              </View>
            }>
            <Slow />
          </React.Suspense>
        </View>
      </View>
    );
    h.mount(<TreeC />);
    expect(h.Buffer.writeCreate.mock.calls.length).toBeGreaterThanOrEqual(5);
    ready = true;
    h.clear();
    await h.act(async () => {
      resolve();
      await promise;
    });
    // The resolved content is created inside the block's hole.
    expect(h.Buffer.writeCreate.mock.calls.some(call => call[1] === 'RCTView')).toBe(true);
  });
});

describe('the handle libraries read', () => {
  let h;
  let PrivateInterface;
  beforeEach(() => {
    h = build();
    PrivateInterface = require('react-native/react-private-interface');
  });

  it('gives an inner node a public instance with its native tag, and the same one every time', async () => {
    const ref = h.React.createRef();
    const T22 = () => (<View>
        <View ref={ref} />
        <View />
      </View>);
    h.mount(
      <T22 />,
    );
    const tag = h.Buffer.writeCreate.mock.calls[1][0];
    expect(PrivateInterface.getNativeTagFromPublicInstance(ref.current)).toBe(tag);
    const handle = PrivateInterface.getInternalInstanceHandleFromPublicInstance(ref.current);
    expect(handle.stateNode.canonical.nativeTag).toBe(tag);
    expect(handle.stateNode.canonical.publicInstance).toBe(ref.current);
  });

  it('is shaped like a host-component fiber for the code that walks it', async () => {
    const ref = h.React.createRef();
    const root = h.React.createRef();
    const T23 = () => (<View ref={root}>
        <View ref={ref} />
        <View />
      </View>);
    h.mount(
      <T23 />,
    );
    const handle = PrivateInterface.getInternalInstanceHandleFromPublicInstance(ref.current);
    const rootHandle = PrivateInterface.getInternalInstanceHandleFromPublicInstance(root.current);
    expect(handle.tag).toBe(5);
    expect(handle.return).toBe(rootHandle);
    expect(handle.stateNode).toBe(handle);
    expect(Object.keys(handle.currentProps)).toEqual(['ref']);
  });

  it('answers findNodeHandle for a folded node', async () => {
    const Renderer = require('../LoomRenderer');
    const ref = h.React.createRef();
    const T24 = () => (<View>
        <View ref={ref} />
        <View />
      </View>);
    h.mount(
      <T24 />,
    );
    expect(Renderer.findNodeHandle(ref.current)).toBe(h.Buffer.writeCreate.mock.calls[1][0]);
  });

  it('gives the node object (`canonical.node`) the UI manager measures', async () => {
    const ref = h.React.createRef();
    const T25 = () => (<View>
        <View ref={ref} />
        <View />
      </View>);
    h.mount(
      <T25 />,
    );
    const handle = PrivateInterface.getInternalInstanceHandleFromPublicInstance(ref.current);
    const node = PrivateInterface.getNodeFromPublicInstance(ref.current);
    expect(node).toBe(handle.stateNode.node);
    expect(node.tag).toBe(h.Buffer.writeCreate.mock.calls[1][0]);
    expect(node.handle).toBe(handle);
  });

  it('reads the committed props of an inner node after an update', async () => {
    const ref = h.React.createRef();
    const TreeC = ({opacity}) => (
      <View>
        <View ref={ref} opacity={opacity} />
        <View />
      </View>
    );
    h.mount(<TreeC opacity={1} />);
    h.update(<TreeC opacity={0.5} />);
    const handle = PrivateInterface.getInternalInstanceHandleFromPublicInstance(ref.current);
    expect(handle.stateNode.currentProps.opacity).toBe(0.5);
  });
});
