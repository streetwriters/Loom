/**
 * The hydration test helper (tests/helpers/fakeUIManager.js): a fake `nativeFabricUIManager` that
 * returns a replay mirror, driven through the real host config. Later snapshot tests build on it.
 */
'use strict';

jest.mock('../LoomBuffer', () => ({
  OP_REMOVE: 11,
  OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value,
  writeUpdate: jest.fn(),
  writeOp: jest.fn(),
  hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0,
  commit: jest.fn(),
  takeProfile: () => null,
  defineKey: name => name,
  defineType: name => name,
  styleTable: {attrs: {}, process: {}},
}));

jest.mock('../LoomRNContract', () => ({
  createPublicInstance: jest.fn(),
  createPublicTextInstance: jest.fn(),
  createPublicRootInstance: jest.fn(() => null),
  ViewConfigRegistry: {get: () => ({validAttributes: {}})},
  processColor: value => value,
  UIManager: {registerEventHandler: jest.fn()},
  RawEventEmitter: {},
  FeatureFlags: {},
  ErrorDialog: {showErrorDialog: () => false},
  dispatchNativeEvent: jest.fn(),
}));

const {installFakeUIManager, node, text} = require('../../../../../tests/helpers/fakeUIManager');
const {createHydratable, hostConfig} = require('../LoomHostConfig');

describe('fake nativeFabricUIManager', () => {
  let fake;
  afterEach(() => fake.uninstall());

  it('answers the snapshot queries with the mirror it was given', () => {
    const tree = [node(11, 'RCTView', [text(12, 'hello')])];
    fake = installFakeUIManager({tree});
    expect(global.nativeFabricUIManager.loomSnapshotReplayed(1)).toBe(true);
    expect(global.nativeFabricUIManager.loomHydrationTree(1)).toBe(tree);
    expect(fake.calls.replayedQueries).toEqual([1]);
  });

  it('reports a miss when there is no tree, and records what JS reports back', () => {
    fake = installFakeUIManager({tree: null});
    expect(global.nativeFabricUIManager.loomSnapshotReplayed(1)).toBe(false);
    global.nativeFabricUIManager.loomSnapshotHydrated(1);
    global.nativeFabricUIManager.loomSnapshotMismatch(1, 1);
    expect(fake.calls.hydrated).toEqual([1]);
    expect(fake.calls.mismatch).toEqual([[1, 1]]);
  });

  it('restores the previous global on uninstall', () => {
    global.nativeFabricUIManager = 'before';
    fake = installFakeUIManager({});
    fake.uninstall();
    expect(global.nativeFabricUIManager).toBe('before');
    delete global.nativeFabricUIManager;
    fake = installFakeUIManager({});
  });

  it('builds a hydratable the host config walks parent first', () => {
    const container = {containerTag: 1, publicInstance: null};
    fake = installFakeUIManager({tree: [node(11, 'RCTView', [text(12, 'hello'), node(13, 'RCTView')])]});
    container.hydratable = createHydratable(global.nativeFabricUIManager.loomHydrationTree(1), container);
    const root = hostConfig.getFirstHydratableChildWithinContainer(container);
    expect(root.nativeTag).toBe(11);
    const first = hostConfig.getFirstHydratableChild(root);
    expect(first.nativeTag).toBe(12);
    expect(first.text).toBe('hello');
    expect(hostConfig.getNextHydratableSibling(first).nativeTag).toBe(13);
  });
});
