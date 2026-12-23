/**
 * First-screen snapshots, JS side: the props digest, the hydration walk/compare, the Adopt op and
 * the render fallback when there is no native tree.
 */
'use strict';

// The renderer's dev path pulls in the inspector; these fixtures are the production shape.
global.__DEV__ = false;

jest.mock('../../../react-native-loom/src/Libraries/Renderer/loom/LoomBuffer', () => ({
  OP_CREATE: 5,
  OP_CREATE_TEXT: 6,
  OP_TEXT: 8,
  OP_APPEND: 9,
  OP_INSERT: 10,
  OP_REMOVE: 11,
  OP_HIDE: 12,
  OP_UNHIDE: 13,
  OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value,
  writeProps: jest.fn(() => 0),
  writeUpdate: jest.fn(),
  writeOp: jest.fn(),
  writeCreate: jest.fn(),
  endOp: jest.fn(),
  checkProps: jest.fn(),
  writeCreateText: jest.fn(),
  sameProps: () => true,
  hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0,
  commit: jest.fn(),
  takeProfile: () => null,
  defineKey: name => name,
  defineType: name => name,
  styleTable: {attrs: {}, process: {}},
}));

const mockTransitionCalls = [];
jest.mock('react-native', () => ({
  TurboModuleRegistry: {
    get: name =>
      name === 'LoomTransitions'
        ? {
            beginViewTransition: (...args) => mockTransitionCalls.push(['beginViewTransition', args]),
            endViewTransition: (...args) => mockTransitionCalls.push(['endViewTransition', args]),
          }
        : null,
  },
}));
jest.mock('../../../react-native-loom/src/Libraries/Renderer/loom/LoomRNContract', () => ({
  createPublicInstance: jest.fn(),
  createPublicTextInstance: jest.fn(),
  createPublicRootInstance: jest.fn(() => null),
  deepFreezeAndThrowOnMutationInDev: () => {},
  ViewConfigRegistry: {
    get: name => {
      if (name === 'UnregisteredThing') {
        throw new Error('no view config for ' + name);
      }
      return {validAttributes: {opacity: true}};
    },
  },
  insetsDiffer: () => false,
  pointsDiffer: () => false,
  sizesDiffer: () => false,
  matricesDiffer: () => false,
  deepDiffer: () => true,
  processColor: value => value,
  UIManager: {registerEventHandler: jest.fn()},
  RawEventEmitter: {},
  FeatureFlags: {},
  ErrorDialog: {showErrorDialog: () => false},
  dispatchNativeEvent: jest.fn(),
  getNodeFromPublicInstance: jest.fn(),
  getNativeTagFromPublicInstance: jest.fn(),
  getInternalInstanceHandleFromPublicInstance: jest.fn(),
}));

const mockReconciler = {
  injectIntoDevTools: jest.fn(),
  createContainer: jest.fn(() => ({})),
  createHydrationContainer: jest.fn(() => ({})),
  updateContainer: jest.fn(),
  getPublicRootInstance: jest.fn(() => null),
  findHostInstance: jest.fn(),
  createPortal: jest.fn(),
};
jest.mock('react-reconciler', () => jest.fn(() => mockReconciler));

const LoomBuffer = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomBuffer');
const SnapshotModule = require('../LoomSnapshot');
require('../../setup');
require('../../../transitions/setup');
const {digestProps} = SnapshotModule;
const {signal} = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomSignals');
const {hostConfig, createHydratable} = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomHostConfig');

function mirrorTree(propsHash) {
  // [tag, jsType, nativeType, propsHash, text|null, children]
  return [[2, 'RCTView', 'RCTView', propsHash, null, [[4, 'RCTText', 'RCTText', 0, null, []]]]];
}

describe('LoomSnapshot', () => {
  beforeEach(() => {
    LoomBuffer.writeOp.mockClear();
    LoomBuffer.writeUpdate.mockClear();
  });

  it('digests the same props to the same hash, whatever the style shape', () => {
    expect(digestProps({opacity: 1, style: [{width: 10}, {height: 20}]}))
      .toBe(digestProps({opacity: 1, style: {width: 10, height: 20}}));
    expect(digestProps({onPress: () => {}})).toBe(digestProps({onPress: () => {}}));
    expect(digestProps({children: 'x', a: 1})).toBe(digestProps({a: 1}));
    expect(digestProps({a: 1})).not.toBe(digestProps({a: 2}));
    expect(digestProps({a: 'x'})).not.toBe(digestProps({a: 'y'}));
  });

  it('digests only the props a view config sends to native', () => {
    const valid = {opacity: true, style: {width: true}};
    const data = Array.from({length: 3}, (_, i) => ({id: i}));
    expect(digestProps({opacity: 1, data, controller: {rows: data}}, valid)).toBe(digestProps({opacity: 1}, valid));
    expect(digestProps({opacity: 1, style: {width: 10}}, valid)).not.toBe(digestProps({opacity: 1}, valid));
    expect(digestProps({opacity: 1}, valid)).not.toBe(digestProps({opacity: 2}, valid));
  });

  it('digests a signal as the value it holds', () => {
    expect(digestProps({opacity: signal(0.5)})).toBe(digestProps({opacity: 0.5}));
  });

  it('places a node with capture off and on without throwing', () => {
    const container = {containerTag: 1, publicInstance: null};
    const props = {opacity: 1};
    // Off: no records, no native call.
    global.nativeFabricUIManager = {};
    const off = hostConfig.createInstance('RCTView', props, container, {isInAParentText: false}, null);
    hostConfig.appendChildToContainer(container, off);
    hostConfig.resetAfterCommit(container);
    // On: arming records the placed node and capture hands the records to native.
    const capture = jest.fn();
    global.nativeFabricUIManager = {loomSettings: {snapshot: true}, loomSnapshotCapture: capture};
    SnapshotModule.arm(1);
    const on = hostConfig.createInstance('RCTView', props, container, {isInAParentText: false}, null);
    hostConfig.appendChildToContainer(container, on);
    hostConfig.resetAfterCommit(container);
    SnapshotModule.capture('home');
    expect(capture).toHaveBeenCalledTimes(1);
    const [rootTag, routeKey, records] = capture.mock.calls[0];
    expect(rootTag).toBe(1);
    expect(routeKey).toBe('home');
    expect(records.length).toBeGreaterThan(0);
    expect(records[0][1]).toBe('RCTView');
    delete global.nativeFabricUIManager;
  });

  it('records a LoomShell marker and sends it as the row shell', () => {
    const capture = jest.fn();
    global.nativeFabricUIManager = {loomSettings: {snapshot: true}, loomSnapshotCapture: capture};
    SnapshotModule.arm(1);
    const container = {containerTag: 1, publicInstance: null};
    const shell = hostConfig.createInstance(
      'RCTView',
      {loomShell: 'messages', loomShellColor: 4293453285, style: {flex: 1}},
      container,
      {isInAParentText: false},
      null,
    );
    const plain = hostConfig.createInstance('RCTView', {opacity: 1}, container, {isInAParentText: false}, null);
    const splash = hostConfig.createInstance('RCTView', {loomSplash: true}, container, {isInAParentText: false}, null);
    hostConfig.appendChildToContainer(container, shell);
    hostConfig.appendChildToContainer(container, plain);
    hostConfig.appendChildToContainer(container, splash);
    SnapshotModule.capture('chats');
    const records = capture.mock.calls[0][2];
    const byTag = new Map(records.map(row => [row[0], row]));
    // Every row has the sixth slot (shell) and the Suspense open/close counts; only the shell root
    // carries a marker, and the color is null when the app gave none (native applies the scheme default).
    expect(records.every(row => row.length === 10)).toBe(true); // ... the props left out (null: none), the splash mark
    expect(byTag.get(shell.nativeTag)[5]).toEqual({id: 'messages', color: 4293453285});
    expect(byTag.get(plain.nativeTag)[5]).toBeNull();
    // A `<LoomSnapshotSplash>` root is marked so native leaves it out of the route snapshot.
    expect(byTag.get(splash.nativeTag)[9]).toBe(true);
    expect(byTag.get(plain.nativeTag)[9]).toBe(false);
    delete global.nativeFabricUIManager;
  });

  it('never hands records over for a sensitive screen', () => {
    const capture = jest.fn();
    global.nativeFabricUIManager = {loomSettings: {snapshot: true}, loomSnapshotCapture: capture};
    SnapshotModule.arm(1);
    const container = {containerTag: 1, publicInstance: null};
    const on = hostConfig.createInstance('RCTView', {opacity: 1}, container, {isInAParentText: false}, null);
    hostConfig.appendChildToContainer(container, on);
    SnapshotModule.capture('home', {sensitive: true});
    expect(capture).not.toHaveBeenCalled();
    delete global.nativeFabricUIManager;
  });

  it('setVariant passes the key to the host (an empty string for null) and is safe without one', () => {
    const setVariant = jest.fn();
    global.nativeFabricUIManager = {loomSettings: {snapshot: true}, loomSnapshotSetVariant: setVariant};
    SnapshotModule.setVariant('pro');
    SnapshotModule.setVariant(null);
    expect(setVariant.mock.calls).toEqual([['pro'], ['']]);
    delete global.nativeFabricUIManager;
    expect(() => SnapshotModule.setVariant('pro')).not.toThrow();
  });

  it('captures a screen holding a prop a JSON snapshot cannot carry, without that prop', () => {
    const container = {containerTag: 1, publicInstance: null};
    const place = props => {
      const capture = jest.fn();
      const disable = jest.fn();
      global.nativeFabricUIManager = {
        loomSettings: {snapshot: true},
        loomSnapshotCapture: capture,
        loomSnapshotDisable: disable,
      };
      SnapshotModule.arm(1);
      const node = hostConfig.createInstance('RCTView', props, container, {isInAParentText: false}, null);
      hostConfig.appendChildToContainer(container, node);
      SnapshotModule.capture('home');
      delete global.nativeFabricUIManager;
      expect(capture).toHaveBeenCalledTimes(1);
      expect(disable).not.toHaveBeenCalled();
      const row = capture.mock.calls[0][2][0];
      return {drop: row[8]};
    };
    // A host-object-like prop (an object holding functions), as a Nitro image is: left out of the capture.
    const hybrid = {width: 128, toEncodedImageData: () => {}};
    const image = place({opacity: hybrid, backgroundColor: 5});
    expect(image.drop).toEqual(['opacity']);
    // A class instance.
    class Handle {}
    expect(place({opacity: new Handle()}).drop).toEqual(['opacity']);
    // An event handler (top level function), plain objects, arrays: kept, and the digest is the render's.
    const good = place({onPress: () => {}, source: {uri: 'x', width: 3}, list: [1, {a: 2}], opacity: 1});
    expect(good.drop).toBe(null);
    // A JS-only prop the view config does not declare is never sent to native: nothing to leave out.
    expect(SnapshotModule.unsafeKeys({refreshControl: {type: () => {}}, opacity: 1}, {opacity: true})).toBe(null);
    expect(SnapshotModule.unsafeKeys({image: {f: () => {}}, opacity: 1}, {image: true, opacity: true})).toEqual(['image']);
  });

  it('answers the dev-only hydration validators without throwing', () => {
    const props = {opacity: 1};
    const container = {containerTag: 1, publicInstance: null};
    container.hydratable = createHydratable(mirrorTree(digestProps(props)), container);
    const view = container.hydratable.first;
    // react-reconciler 0.34 calls these as (type, props, hostContext) / (text, hostContext); null is
    // "nothing to warn about".
    expect(hostConfig.validateHydratableInstance('RCTView', props, {})).toBe(false);
    expect(hostConfig.validateHydratableTextInstance('hello', {})).toBe(false);
    expect(hostConfig.describeHydratableInstanceForDevWarnings(view)).toBeNull();
    expect(hostConfig.flushHydrationEvents()).toBeUndefined();
  });

  it('matches a replayed node on its element type and flags a props difference for patching', () => {
    const props = {opacity: 1};
    const container = {containerTag: 1, publicInstance: null};
    container.hydratable = createHydratable(mirrorTree(digestProps(props)), container);
    const view = container.hydratable.first;
    expect(view.nativeTag).toBe(2);
    expect(view.hostType).toBe('RCTView');
    expect(hostConfig.canHydrateInstance(view, 'RCTView', props)).toBe(view);
    expect(view.propsDiffer).toBe(false);
    expect(hostConfig.canHydrateInstance(view, 'RCTView', {opacity: 2})).toBe(view);
    expect(view.propsDiffer).toBe(true);
    expect(hostConfig.canHydrateInstance(view, 'RCTView', {opacity: 1, nativeID: '9'})).toBe(view);
    expect(view.propsDiffer).toBe(false); // nativeID is not part of the digest
    expect(hostConfig.canHydrateInstance(view, 'LoomText', props)).toBeNull();
    expect(hostConfig.getFirstHydratableChildWithinContainer(container)).toBe(view);
    expect(hostConfig.getFirstHydratableChild(view)).toBe(view.firstHydratable);
    expect(hostConfig.getNextHydratableSibling(view)).toBeNull();
    expect(view.firstHydratable.hostType).toBe('RCTText');
  });

  it('adopts the instance with exactly one Adopt op on hydrate', () => {
    const props = {opacity: 1};
    const container = {containerTag: 1, publicInstance: null};
    container.hydratable = createHydratable(mirrorTree(digestProps(props)), container);
    const view = container.hydratable.first;
    const handle = {tag: 'fiber'};
    expect(hostConfig.hydrateInstance(view, 'RCTView', props, {}, handle)).toBe(true);
    expect(view.currentProps).toBe(props);
    expect(view.internalInstanceHandle).toBe(handle);
    expect(view.propCount).toBe(1);
    expect(LoomBuffer.writeOp.mock.calls).toEqual([[14, 2, handle]]);
  });

  it('builds the mirror without resolving types and resolves them at hydrate time', () => {
    const props = {opacity: 1};
    const hash = digestProps(props);
    const container = {containerTag: 1, publicInstance: null};
    // The root record has an empty nativeType (the capture's hint is not needed) and the child's
    // view config is not registered yet.
    const tree = [
      [2, 'RCTView', '', hash, null, [[4, 'UnregisteredThing', '', 0, null, []]]],
    ];
    const hydratable = createHydratable(tree, container); // must not call getType
    expect(hydratable).not.toBeNull();
    const view = hydratable.first;
    expect(view.type).toBeNull();
    expect(hostConfig.hydrateInstance(view, 'RCTView', props, {}, {})).toBe(true);
    expect(view.type.name).toBe('RCTView');
    const child = view.firstHydratable;
    expect(hostConfig.hydrateInstance(child, 'UnregisteredThing', {}, {}, {})).toBe(false);
  });

  it('resolves an elided Text to its text host at hydrate time', () => {
    const props = {style: {color: '#000000'}};
    const container = {containerTag: 1, publicInstance: null};
    const tree = [[2, 'LoomText', '', digestProps(props), null, []]];
    const hydratable = createHydratable(tree, container);
    const node = hydratable.first;
    expect(hostConfig.canHydrateInstance(node, 'LoomText', props)).toBe(node);
    expect(hostConfig.hydrateInstance(node, 'LoomText', props, {isInAParentText: true}, {})).toBe(true);
    expect(node.type.name).toBe('RCTVirtualText');
  });

  it('keeps unadopted mirror children while React appends only plain views, and drops them when content arrives', () => {
    const props = {opacity: 1};
    const hash = digestProps(props);
    const container = {containerTag: 1, publicInstance: null};
    const tree = [[2, 'RCTView', '', hash, null, [
      [4, 'RCTView', '', hash + 1, null, []],
      [6, 'RCTView', '', hash + 1, null, []],
      [8, 'RCTView', '', hash + 1, null, []],
    ]]];
    container.hydratable = createHydratable(tree, container);
    const parent = container.hydratable.first;
    hostConfig.hydrateInstance(parent, 'RCTView', props, {}, {});
    LoomBuffer.writeOp.mockClear();
    const plain = hostConfig.createInstance('RCTView', props, container, {isInAParentText: false}, null);
    hostConfig.appendChild(parent, plain);
    expect(LoomBuffer.writeOp.mock.calls.filter(call => call[0] === 11)).toEqual([]);
    expect(parent.firstHydratable).not.toBeNull();
    const text = hostConfig.createInstance('RCTText', props, container, {isInAParentText: false}, null);
    hostConfig.appendChild(parent, text);
    const removes = LoomBuffer.writeOp.mock.calls.filter(call => call[0] === 11);
    expect(removes.map(call => call[2])).toEqual([4, 6, 8]);
    expect(parent.firstHydratable).toBeNull();
    const ops = LoomBuffer.writeOp.mock.calls.filter(call => call[1] === plain.nativeTag).map(call => call[0]);
    expect(ops.length).toBe(2); // hidden while held, shown when content arrived
    expect(ops[0]).not.toBe(ops[1]);
    // The append/place follows the removes.
    expect(LoomBuffer.writeCreate).toHaveBeenCalled();
  });

  it('adopts the replayed view a view React appends after hydration is the same as', () => {
    const props = {opacity: 1};
    const hash = digestProps(props);
    const container = {containerTag: 1, publicInstance: null};
    const tree = [[2, 'RCTView', '', hash, null, [
      [4, 'RCTView', '', hash, null, [[6, 'RCTView', '', hash, null, []]]],
      [8, 'RCTView', '', hash, null, []],
    ]]];
    container.hydratable = createHydratable(tree, container);
    const parent = container.hydratable.first;
    hostConfig.hydrateInstance(parent, 'RCTView', props, {}, {});
    LoomBuffer.writeOp.mockClear();
    LoomBuffer.writeCreate.mockClear();
    const outer = hostConfig.createInstance('RCTView', props, container, {isInAParentText: false}, null);
    const inner = hostConfig.createInstance('RCTView', props, container, {isInAParentText: false}, null);
    hostConfig.appendInitialChild(outer, inner);
    hostConfig.appendChild(parent, outer);
    expect(outer.nativeTag).toBe(4);
    expect(inner.nativeTag).toBe(6);
    expect(LoomBuffer.writeCreate).not.toHaveBeenCalled();
    expect(LoomBuffer.writeOp.mock.calls.filter(call => call[0] === 11)).toEqual([]);
    const other = hostConfig.createInstance('RCTView', {opacity: 0.5}, container, {isInAParentText: false}, null);
    hostConfig.appendChild(parent, other);
    expect(LoomBuffer.writeCreate).toHaveBeenCalledTimes(1);
    hostConfig.appendChild(parent, hostConfig.createInstance('RCTText', props, container, {isInAParentText: false}, null));
    expect(LoomBuffer.writeOp.mock.calls.filter(call => call[0] === 11).map(call => call[2])).toEqual([8]);
  });

  it('removes unadopted root-level mirror nodes before a container child is appended', () => {
    const container = {containerTag: 1, publicInstance: null};
    container.hydratable = createHydratable([[2, 'RCTView', '', 0, null, []]], container);
    hostConfig.commitHydratedContainer(container);
    expect(container.staleRoots.length).toBe(1);
    LoomBuffer.writeOp.mockClear();
    const child = hostConfig.createInstance('RCTView', {}, container, {isInAParentText: false}, null);
    hostConfig.appendChildToContainer(container, child);
    expect(LoomBuffer.writeOp.mock.calls[0]).toEqual([11, 1, 2]);
    expect(container.staleRoots).toBeNull();
  });

  it('a LoomShell root claims no mirror children and drops its placeholders on the first real child', () => {
    const container = {containerTag: 1, publicInstance: null};
    // [tag, jsType, nativeType, hash, text, children, placeholderTags]
    container.hydratable = createHydratable([[2, 'RCTView', '', 0, null, [], [4, 6]]], container);
    const root = container.hydratable.first;
    expect(root.firstHydratable).toBeNull();
    expect(root.shellPlaceholders).toEqual([4, 6]);
    root.hydrated = true;
    LoomBuffer.writeOp.mockClear();
    const child = hostConfig.createInstance('RCTView', {}, container, {isInAParentText: false}, null);
    hostConfig.appendChild(root, child);
    const removes = LoomBuffer.writeOp.mock.calls.filter(call => call[0] === 11);
    expect(removes).toEqual([
      [11, 2, 4],
      [11, 2, 6],
    ]);
    expect(root.shellPlaceholders).toBeNull();
    // A second child removes nothing more.
    LoomBuffer.writeOp.mockClear();
    hostConfig.appendChild(root, hostConfig.createInstance('RCTView', {}, container, {isInAParentText: false}, null));
    expect(LoomBuffer.writeOp.mock.calls.filter(call => call[0] === 11)).toEqual([]);
  });

  it('a LoomShell root fades its placeholder layer out through the view transition exit', () => {
    const container = {containerTag: 1, publicInstance: null};
    container.hydratable = createHydratable([[2, 'RCTView', '', 0, null, [], [4]]], container);
    const root = container.hydratable.first;
    root.hydrated = true;
    const calls = mockTransitionCalls;
    calls.length = 0;
    {
      hostConfig.prepareForCommit(container);
      const child = hostConfig.createInstance('RCTView', {}, container, {isInAParentText: false}, null);
      hostConfig.appendChild(root, child);
      expect(calls).toEqual([
        ['beginViewTransition', [1, [['loom-placeholder-4', 4, null, [180, 0, 0, 0, 1, 1]]]]],
        ['endViewTransition', [1, []]],
      ]);
      // A second child fades nothing again.
      hostConfig.appendChild(root, hostConfig.createInstance('RCTView', {}, container, {isInAParentText: false}, null));
      expect(calls).toHaveLength(2);
    }
  });

  it('removes the root-level replay nodes when the client-render fallback runs', () => {
    const container = {containerTag: 1, publicInstance: null};
    container.hydratable = createHydratable(mirrorTree(1), container);
    hostConfig.clearContainer(container);
    expect(LoomBuffer.writeOp).toHaveBeenCalledWith(11, 1, 2);
    expect(container.hydratable).toBeNull();
  });

  it('commits a hydrated container through the native counter and stops hydrating', () => {
    const hydrated = jest.fn();
    global.nativeFabricUIManager = {loomSnapshotHydrated: hydrated};
    const container = {containerTag: 7, publicInstance: null, hydratable: createHydratable([], {})};
    hostConfig.commitHydratedContainer(container);
    expect(hydrated).toHaveBeenCalledWith(7);
    expect(container.hydratable).toBeNull();
    delete global.nativeFabricUIManager;
  });

  it('renders without a hydration tree through createContainer', () => {
    const LoomRenderer = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomRenderer');
    global.nativeFabricUIManager = {};
    mockReconciler.createContainer.mockClear();
    mockReconciler.createHydrationContainer.mockClear();
    LoomRenderer.render({}, 11, undefined, false, undefined);
    expect(mockReconciler.createContainer).toHaveBeenCalledTimes(1);
    expect(mockReconciler.createHydrationContainer).not.toHaveBeenCalled();

    global.nativeFabricUIManager = {
      loomSnapshotReplayed: () => true,
      loomHydrationTree: () => mirrorTree(1),
    };
    LoomRenderer.render({}, 12, undefined, false, undefined);
    expect(mockReconciler.createHydrationContainer).toHaveBeenCalledTimes(1);
    // 0.34's argument list: index 11 is onDefaultTransitionIndicator, and it must be a function.
    expect(mockReconciler.createHydrationContainer.mock.calls[0][11]).toEqual(expect.any(Function));
    delete global.nativeFabricUIManager;
  });
  it('collects the host tags directly inside each settled Suspense boundary', () => {
    const host = tag => ({tag: 5, stateNode: {nativeTag: tag}, child: null, sibling: null});
    const a = host(10);
    const b = host(11);
    a.sibling = b;
    const inner = host(12);
    // Suspense > Offscreen > [a, b > (a nested boundary > inner)]
    const nested = {tag: 13, memoizedState: null, child: {tag: 22, child: inner, sibling: null}, sibling: null};
    b.child = nested;
    const suspense = {tag: 13, memoizedState: null, child: {tag: 22, child: a, sibling: null}, sibling: null};
    const root = {child: suspense};
    expect(SnapshotModule.collectBoundaries(root)).toEqual([[10, 11], [12]]);
    suspense.memoizedState = {};
    expect(SnapshotModule.collectBoundaries(root)).toEqual([[12]]);
  });
  it('hydrates through Suspense boundaries: a boundary token, and the node after it', () => {
    const container = {containerTag: 1, publicInstance: null};
    // [tag, jsType, nativeType, hash, text, children, placeholders, [open, close]]
    const row = (tag, open, close) => [tag, 'RCTView', 'RCTView', 0, null, [], [], [open, close]];
    // a (opens boundary 1) b (closes 1, opens 2 and 3 which both close here) c (plain) d (outer boundary around d only)
    const tree = [row(20, 1, 0), row(21, 0, 1), row(22, 2, 2), row(23, 0, 0), row(24, 1, 1)];
    container.hydratable = createHydratable(tree, container);
    const [a, b, c, d, e] = [20, 21, 22, 23, 24].map(tag => {
      let node = container.hydratable.first;
      while (node.nativeTag !== tag) node = node.nextHydratable;
      return node;
    });
    const outer = hostConfig.canHydrateSuspenseInstance(a);
    expect(outer).not.toBeNull();
    expect(hostConfig.getFirstHydratableChildWithinSuspenseInstance(outer)).toBe(a);
    expect(hostConfig.getNextHydratableInstanceAfterSuspenseInstance(outer)).toBe(c);
    expect(hostConfig.canHydrateSuspenseInstance(a)).toBeNull(); // its one boundary is claimed
    const two = hostConfig.canHydrateSuspenseInstance(c);
    const one = hostConfig.canHydrateSuspenseInstance(c);
    expect(hostConfig.getNextHydratableInstanceAfterSuspenseInstance(two)).toBe(d);
    // `one` is inside `two` and both end at c: after it comes the end of `two`'s content, not d.
    expect(hostConfig.getNextHydratableInstanceAfterSuspenseInstance(one)).toBeNull();
    // A node that closes a boundary has no next sibling inside it.
    expect(hostConfig.getNextHydratableSibling(c)).toBeNull();
    expect(hostConfig.getNextHydratableSibling(d)).toBe(e);
    expect(hostConfig.canHydrateSuspenseInstance(d)).toBeNull();
    const last = hostConfig.canHydrateSuspenseInstance(e);
    expect(hostConfig.getNextHydratableInstanceAfterSuspenseInstance(last)).toBeNull();
    expect(b).toBeDefined();
  });
});
