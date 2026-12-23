/**
 * Snapshots and folding, with blocks the compiler makes (this file's JSX goes through `react-native-loom/babel`).
 * A folded block records the nodes an unfolded render would have (same host type, native type, props digest and
 * text) plus where its holes' nodes end, so a capture hydrates a folded launch and an unfolded one alike. A launch
 * that replays a snapshot folds its first render: each block adopts its replayed nodes as one unit.
 */
import {Pressable, View, Text} from 'react-native';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('react-native', () => ({View: 'RCTView', Text: 'LoomText', Pressable: require('../../../Components/Pressable/Pressable').default}));
jest.mock('../../../Components/Pressable/Pressable', () => ({__esModule: true, default: (global.testPressable ??= function Pressable() {}), loomHost: (props, env) => ({props: {opacity: env.state === undefined ? 0 : 1}})}));
// One function across the module registries `build` resets: the block runtime folds only React Native's own Pressable.
jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: (a, b) => Object.keys(a).length === Object.keys(b).length && Object.keys(a).every(key => a[key] === b[key]),
  hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
  defineKey: name => name, defineType: name => name, styleTable: {attrs: {}, process: {}},
}));
// The reconciler as apps get it (lib/reconcilerPatch.js), next to the workspace's install so it shares the tests' `react`.
jest.mock('react-reconciler', () => {
  const {patchedReconcilerDir} = require('../../../../../lib/reconcilerPatch');
  const workspace = require('path').resolve(__dirname, '../../../../../../..');
  return jest.requireActual(patchedReconcilerDir(workspace, require('../../../../../lib/jsRenderer').resolveReconcilerDir()));
});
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
// The block runtime and the JSX runtime load RN's own `View` and `Text`; they are stand-ins here.
jest.mock('../../../Components/View/View', () => ({__esModule: true, default: function View() {}, loomHostViewProps: props => props}));
jest.mock('../../../Text/TextNativeComponent', () => ({NativeText: 'RCTText', NativeVirtualText: 'RCTVirtualText'}));
jest.mock('../../../Text/Text', () => ({__esModule: true, default: function Text() {}, loomHostTextProps: props => props, loomBlockTextProps: props => ({...props})}));

const {setup} = require('../../../../../tests/helpers/eventsHarness');

const OP_TEXT = 8;
const OP_APPEND = 9;
const OP_INSERT = 10;
const OP_REMOVE = 11;
const OP_HIDE = 12;
const OP_ADOPT = 14;
const HOLE_COUNTS = '\u001f';

/**
 * A fresh registry with snapshots on and folding `fold`. `replay` is a native tree (`nativeTree`) the launch
 * replays; without it the launch renders and arms capture, and `captured` collects what JS hands native.
 */
function build({fold = true, replay = null} = {}) {
  const captured = [];
  const calls = {hydrated: [], mismatch: []};
  const h = setup(true, {
    settings: {snapshot: true, snapshotTrace: !!process.env.TRACE, jsRenderer: 'loom', jsFold: fold},
    extra: {
      loomSnapshotReplayed: () => replay !== null,
      loomHydrationTree: () => replay,
      loomSnapshotHydrated: tag => calls.hydrated.push(tag),
      loomSnapshotMismatch: (...args) => calls.mismatch.push(args),
      loomSnapshotCapture: (rootTag, route, list) => captured.push({route, list}),
      loomSnapshotTrace: message => process.env.TRACE && console.log(message),
    },
  });
  const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
  Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
  Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
  const Buffer = require('../LoomBuffer');
  require('../../../../../../startup/setup');
  Object.assign(h, {captured, calls, Buffer, Snapshot: require('../../../../../../startup/js/LoomSnapshot'), ops: code => Buffer.writeOp.mock.calls.filter(call => call[0] === code)});
  return h;
}

/** The rows a capture sends, without the tags (which differ between a folded and an unfolded tree) and the hole counts, in a stable order. */
function rows(list) {
  return list.map(row => JSON.stringify([typeof row[1] === 'string' ? row[1].split(HOLE_COUNTS)[0] : row[1], row[2], row[3], row[4]])).sort();
}

/**
 * The native tree the commit ops of `h` built, as a replay hands it to JS: `[tag, jsType, nativeType, propsHash, text,
 * children]`, with each node's type and digest from the capture `list`.
 */
function nativeTree(h, list) {
  const records = new Map(list.map(row => [row[0], row]));
  const nodes = new Map();
  const nodeOf = tag => {
    let node = nodes.get(tag);
    if (node === undefined) {
      node = {tag, text: null, children: []};
      nodes.set(tag, node);
    }
    return node;
  };
  const root = nodeOf(1);
  const detach = child => {
    for (const node of nodes.values()) {
      const at = node.children.indexOf(child);
      if (at >= 0) {
        node.children.splice(at, 1);
      }
    }
  };
  const events = [];
  for (const [name, mock] of [['create', h.Buffer.writeCreate], ['text', h.Buffer.writeCreateText], ['op', h.Buffer.writeOp]]) {
    mock.mock.calls.forEach((args, i) => events.push({name, args, order: mock.mock.invocationCallOrder[i]}));
  }
  events.sort((a, b) => a.order - b.order);
  for (const {name, args} of events) {
    if (name === 'create') {
      const [tag, , , parent, inline] = args;
      const node = nodeOf(tag);
      if (parent !== 0) {
        nodeOf(parent).children.push(tag);
      }
      if (inline !== -1 && inline !== undefined) {
        nodeOf(tag + 2).text = inline;
        node.children.push(tag + 2);
      }
    } else if (name === 'text') {
      const [tag, text, parent] = args;
      nodeOf(tag).text = text;
      if (parent !== 0) {
        nodeOf(parent).children.push(tag);
      }
    } else if (args[0] === OP_APPEND) {
      detach(args[2]);
      nodeOf(args[1]).children.push(args[2]);
    } else if (args[0] === OP_INSERT) {
      detach(args[2]);
      const children = nodeOf(args[1]).children;
      children.splice(children.indexOf(args[3]), 0, args[2]);
    } else if (args[0] === OP_REMOVE) {
      detach(args[2]);
    } else if (args[0] === OP_TEXT) {
      nodeOf(args[1]).text = args[2];
    }
  }
  const entry = tag => {
    const node = nodes.get(tag);
    if (node.text !== null) {
      return [tag, '', '', 0, node.text, []];
    }
    const record = records.get(tag);
    return [tag, record[1], record[2], record[3], null, node.children.map(entry)];
  };
  return root.children.map(entry);
}

function Part({n}) {
  return (
    <View opacity={0.25}>
      <Text>inner {n}</Text>
    </View>
  );
}

/** A text component a row renders (Title, Body, Sub): the compiler joins it, so each use is a block. */
function Line({children}) {
  return <Text style={{fontSize: 13}}>{children}</Text>;
}

/** What a hole holds: a View, or a Text in its place. */
function HoleContent({kind}) {
  if (kind === 'view') {
    return <View name="a" />;
  }
  return <Text>t</Text>;
}

/** A screen with Text, nested Text, a hole followed by a static node, and a list hole. */
function Screen({text, n, items}) {
  return (
  <View style={{flex: 1}} nativeID="x">
    <Text style={{fontSize: 14}}>
      Title <Text style={{fontWeight: 'bold'}}>{text}</Text>
    </Text>
    <View opacity={0.5} onTouchStart={() => {}}>
      <Part n={n} />
      <Text>plain text</Text>
    </View>
    <View>{items.map(item => <View key={item} name={item} />)}</View>
  </View>
  );
}
const screen = (text, n, items) => Screen({text, n, items});

/** A list row that folds, with a text of its own. */
function Row({id}) {
  return (
    <View nativeID={id}>
      <Text>row {id}</Text>
    </View>
  );
}
/** The rows under a host view that is not folded, as a ScrollView's content view. */
const list = ids => require('react').createElement('RCTView', null, ids.map(id => <Row key={id} id={id} />));

/** A row with a Pressable, a node whose props come from its host function. */
function PressRow({title}) {
  return (
    <View nativeID="row">
      <Pressable nativeID={title} onPress={() => {}}>
        <Text>plain</Text>
      </Pressable>
    </View>
  );
}

/**
 * Mounts `make()` with capture armed and returns what the capture sent plus the native tree the ops built. Elements
 * are made after `build`: a block element belongs to the module registry it was made in.
 */
function captureOf(make, fold) {
  const h = build({fold});
  h.mount(make());
  h.Snapshot.capture('route');
  expect(h.captured.length).toBe(1);
  const list = h.captured[0].list;
  return {list, tree: nativeTree(h, list), creates: h.Buffer.writeCreate.mock.calls.length};
}

describe('capture from a folded block', () => {
  beforeEach(() => jest.useFakeTimers());
  afterEach(() => jest.useRealTimers());

  it('records the same host types, native types, prop digests and texts as an unfolded render', () => {
    const folded = captureOf(() => screen('hello', 1, ['a', 'b']), true);
    const plain = captureOf(() => screen('hello', 1, ['a', 'b']), false);
    expect(folded.list.length).toBeGreaterThan(8);
    expect(rows(folded.list)).toEqual(rows(plain.list));
  });

  it('records the replayed node count of each hole on the node that holds it', () => {
    const {list} = captureOf(() => screen('hello', 1, ['a', 'b', 'c']), true);
    const counted = list.map(row => row[1]).filter(type => typeof type === 'string' && type.includes(HOLE_COUNTS));
    // The View with Part (1 node) before its Text, and the View with the list (3 nodes).
    expect(counted.sort()).toEqual(['RCTView' + HOLE_COUNTS + '1', 'RCTView' + HOLE_COUNTS + '3']);
  });

  it('keeps the records equal after the folded text and props change', () => {
    const record = fold => {
      const h = build({fold});
      h.mount(screen('one', 1, ['a']));
      h.update(screen('two', 2, ['a', 'b']));
      h.Snapshot.capture('route');
      return h.captured[0].list;
    };
    expect(rows(record(true))).toEqual(rows(record(false)));
  });
});

describe('a launch that replays a snapshot', () => {
  beforeEach(() => jest.useFakeTimers());
  afterEach(() => jest.useRealTimers());

  /** The elements and texts of a replayed tree. */
  const count = tree => tree.reduce((sum, entry) => sum + 1 + count(entry[5]), 0);
  const elements = tree => tree.reduce((sum, entry) => sum + (entry[4] === null ? 1 : 0) + elements(entry[5]), 0);

  it('shows a folded row with a text at once, in place of the replayed rows React left out', () => {
    const {tree} = captureOf(() => list(['a', 'b']), true);
    const h = build({replay: tree});
    h.mount(list(['a']));
    h.Buffer.writeOp.mockClear();
    h.update(list(['a', 'c']));
    const stale = tree[0][5][1][0];
    expect(h.ops(OP_HIDE)).toEqual([]);
    expect(h.ops(OP_REMOVE).map(call => call[2])).toContain(stale);
  });

  it('adopts a block with a Pressable, whose props its host function makes', () => {
    const {tree} = captureOf(() => PressRow({title: 'hello'}), true);
    const h = build({replay: tree});
    const element = PressRow({title: 'hello'});
    expect(element.type.startsWith('LoomBlock')).toBe(true);
    h.mount(element);
    expect(h.calls.mismatch).toEqual([]);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
  });

  it('folds its first render: every block adopts its replayed nodes and nothing is created', () => {
    const {tree} = captureOf(() => screen('hello', 1, ['a', 'b']), true);
    const h = build({fold: true, replay: tree});
    const element = screen('hello', 1, ['a', 'b']);
    expect(element.type.startsWith('LoomBlock')).toBe(true);
    h.mount(element);
    expect(h.Buffer.writeCreate.mock.calls.map(call => call.slice(0, 2))).toEqual([]);
    expect(h.Buffer.writeCreateText.mock.calls.length).toBe(0);
    expect(h.ops(OP_ADOPT).length).toBe(elements(tree));
    expect(h.ops(OP_REMOVE)).toEqual([]);
    expect(h.calls.mismatch).toEqual([]);
    expect(h.calls.hydrated).toEqual([1]);
  });

  it('updates the hydrated block under the replayed tags', () => {
    const {tree} = captureOf(() => screen('hello', 1, ['a']), true);
    const h = build({fold: true, replay: tree});
    h.mount(screen('hello', 1, ['a']));
    const bold = tree[0][5][0][5][1][5][0][0]; // the raw text inside the bold Text
    h.Buffer.writeOp.mockClear();
    h.update(screen('bye', 1, ['a']));
    expect(h.ops(OP_TEXT)).toEqual([[OP_TEXT, bold, 'bye']]);
    h.Buffer.writeCreate.mockClear();
    h.update(screen('bye', 1, ['a', 'b']));
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(1);
    const listTag = tree[0][5][2][0];
    expect(h.Buffer.writeCreate.mock.calls[0][3]).toBe(listTag); // the new item goes into the replayed list View
  });

  it('writes the text a slot holds now when the screen moved on since the capture', () => {
    const {tree} = captureOf(() => screen('hello', 1, []), true);
    const h = build({fold: true, replay: tree});
    h.mount(screen('later', 1, []));
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    expect(h.ops(OP_TEXT).map(call => call[2])).toEqual(['later']);
    expect(h.calls.mismatch).toEqual([]);
  });

  it('hydrates an unfolded launch from a folded capture, node for node', () => {
    const {tree} = captureOf(() => screen('hello', 1, ['a']), true);
    const h = build({fold: false, replay: tree});
    h.mount(screen('hello', 1, ['a']));
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    expect(h.calls.mismatch).toEqual([]);
    expect(h.calls.hydrated).toEqual([1]);
  });

  it('hydrates a folded launch from an unfolded capture when each parent has one hole', () => {
    const {tree} = captureOf(() => screen('hello', 1, ['a', 'b']), false);
    const h = build({fold: true, replay: tree});
    h.mount(screen('hello', 1, ['a', 'b']));
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    expect(h.calls.mismatch).toEqual([]);
    expect(count(tree)).toBeGreaterThan(8);
  });

  it('attaches refs in the commit, delivers events, and adopts a component inside a Text', () => {
    function Label() {
      return 'inner';
    }
    const press = jest.fn();
    const make = ref => (
      <View>
        <Text>
          a <Label />
        </Text>
        <View ref={ref} onTouchStart={press} />
      </View>
    );
    const {tree} = captureOf(() => make(null), true);
    const h = build({fold: true, replay: tree});
    const ref = h.React.createRef();
    h.mount(make(ref));
    expect(h.Buffer.writeCreate).toHaveBeenCalledTimes(0);
    expect(h.Buffer.writeCreateText).toHaveBeenCalledTimes(0);
    expect(h.calls.mismatch).toEqual([]);
    expect(ref.current).not.toBeNull();
    expect(require('react-native/react-private-interface').getNativeTagFromPublicInstance(ref.current)).toBe(tree[0][5][1][0]);
    h.touch('topTouchStart', ref);
    expect(press).toHaveBeenCalledTimes(1);
  });

  it('shows a LoomList host\'s replayed rows as placeholders until its cells mount, and starts its controller', () => {
    // LoomList's render rule (Lists/LoomList.js): no cells while hydrating, the cells in the next commit.
    const make = (h, controller, rows) => {
      const React = h.React;
      function List() {
        const [hydrating] = React.useState(h.Snapshot.isHydrating);
        const [revealed, setRevealed] = React.useState(false);
        React.useLayoutEffect(() => {
          if (hydrating && !revealed) {
            setRevealed(true);
          }
        }, [hydrating, revealed]);
        const cells = hydrating && !revealed ? [] : rows.map(row => React.createElement('RCTView', {key: row, name: row}));
        return React.createElement('LoomListView', {loomListController: controller}, ...cells);
      }
      require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry').register('LoomListView', () => ({
        uiViewClassName: 'LoomListView',
        validAttributes: {},
      }));
      return React.createElement('RCTView', null, React.createElement(List));
    };
    const capture = build({fold: true});
    const fakeController = () => ({placed: jest.fn(), updated: jest.fn(), disposed: jest.fn()});
    capture.mount(make(capture, fakeController(), ['a', 'b']));
    capture.Snapshot.capture('route');
    const tree = nativeTree(capture, capture.captured[0].list);
    const listEntry = tree[0][5][0];
    expect(listEntry[1]).toBe('LoomListView');
    const rowTags = listEntry[5].map(entry => entry[0]);
    expect(rowTags.length).toBe(2);

    const h = build({fold: true, replay: tree});
    const controller = fakeController();
    h.mount(make(h, controller, ['c', 'd', 'e']));
    expect(h.calls.mismatch).toEqual([]);
    expect(h.calls.hydrated).toEqual([1]);
    expect(controller.placed).toHaveBeenCalledTimes(1);
    expect(controller.placed.mock.calls[0][0].nativeTag).toBe(listEntry[0]);
    expect(h.ops(OP_REMOVE)).toEqual(rowTags.map(tag => [OP_REMOVE, listEntry[0], tag]));
    expect(h.Buffer.writeCreate.mock.calls.filter(call => call[3] === listEntry[0]).length).toBe(3);
  });

  it('hydrates a Text whose hole holds an empty string', () => {
    function Sub({children}) {
      return <Text style={{fontSize: 13}}>{children}</Text>;
    }
    const make = tags => (
      <View>
        <Sub>
          {'2d'} {tags.join(' ')}
        </Sub>
      </View>
    );
    const {tree} = captureOf(() => make([]), true);
    const h = build({fold: true, replay: tree});
    h.mount(make([]));
    expect(h.calls.mismatch).toEqual([]);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
  });

  it('hydrates a component that reads a store without a server value', () => {
    function Clock() {
      const time = require('react').useSyncExternalStore(() => () => {}, () => 'now');
      return <Text>{time}</Text>;
    }
    const make = () => (
      <View>
        <Clock />
      </View>
    );
    const {tree} = captureOf(make, true);
    const h = build({fold: true, replay: tree});
    h.mount(make());
    expect(h.calls.mismatch).toEqual([]);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
  });

  it('creates a block that renders past the captured children, as a capture pruned below the window leaves it', () => {
    // A plain host row (not folded): its last line was below the prune cut, so the replay holds the first two.
    const make = () => require('react').createElement('RCTView', {name: 'row'}, <Line>title</Line>, <Line>body</Line>, <Line>{'2d'} {'#a #b'}</Line>);
    const {tree} = captureOf(make, true);
    const row = tree[0];
    const pruned = [[row[0], row[1], row[2], row[3], row[4], row[5].slice(0, 2)]];
    const h = build({fold: true, replay: pruned});
    h.mount(make());
    expect(h.calls.mismatch).toEqual([]);
    expect(h.calls.hydrated).toEqual([1]);
    // Only the pruned line is created, under the replayed row, with the texts its holes hold.
    const created = h.Buffer.writeCreate.mock.calls;
    expect(created.length).toBe(1);
    expect(created[0][3]).toBe(row[0]);
    const texts = h.Buffer.writeCreateText.mock.calls.map(call => call[1]);
    expect(texts.join('')).toBe('2d #a #b');
  });

  it('writes a prop the capture left out (a native object) when the view is adopted', () => {
    // An image handle: an object holding functions, which a snapshot cannot carry.
    const image = {width: 128, toEncodedImageData: () => {}};
    const make = () => {
      // A third-party image view (registered per module registry: each `build` starts a fresh one).
      const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
      Registry.register('TestImageView', () => ({uiViewClassName: 'TestImageView', validAttributes: {image: true, width: true}}));
      return require('react').createElement('TestImageView', {image, width: 40});
    };
    const {list, tree} = captureOf(make, true);
    expect(list[0][8]).toEqual(['image']);
    const h = build({fold: true, replay: tree});
    h.mount(make());
    expect(h.calls.mismatch).toEqual([]);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    // Adopted, then its props written: the replay never had the image.
    expect(h.ops(OP_ADOPT).map(call => call[1])).toEqual([tree[0][0]]);
    const written = h.Buffer.writeUpdate.mock.calls.map(call => call[2]);
    expect(written).toEqual([expect.objectContaining({image, width: 40})]);
  });

  it('drops the replayed nodes a hole no longer renders, as a plain parent drops its unclaimed children', () => {
    const {tree} = captureOf(() => screen('hello', 1, ['a', 'b']), true);
    const h = build({fold: true, replay: tree});
    h.mount(screen('hello', 1, ['a']));
    const list = tree[0][5][2];
    expect(h.calls.mismatch).toEqual([]);
    expect(h.Buffer.writeCreate).not.toHaveBeenCalled();
    expect(h.ops(OP_REMOVE)).toEqual([[OP_REMOVE, list[0], list[5][1][0]]]);
    expect(h.calls.hydrated).toEqual([1]);
  });

  it('falls back to a client render when a hole renders other nodes than the capture recorded', () => {
    const make = kind => (
      <View>
        <HoleContent kind={kind} />
      </View>
    );
    const {tree} = captureOf(() => make('view'), true);
    const h = build({fold: true, replay: tree});
    const error = jest.spyOn(console, 'error').mockImplementation(() => {});
    h.mount(make('text'));
    error.mockRestore();
    expect(h.calls.mismatch.length + h.Buffer.writeCreate.mock.calls.length).toBeGreaterThan(0);
  });
});
