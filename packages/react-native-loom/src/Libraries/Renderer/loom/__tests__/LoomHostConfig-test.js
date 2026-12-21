/**
 * The host config against the reconciler the *bundle* resolves (react-reconciler 0.34 from the
 * workspace root — not the 0.31 copy under apps/loom-bench-app/node_modules). A non-hydrating
 * render must complete without React calling any host method we do not implement: the guard below
 * throws with the missing name, which is exactly how `flushHydrationEvents` broke every commit.
 */
'use strict';

global.__DEV__ = false;
global.IS_REACT_ACT_ENVIRONMENT = true;

jest.mock('../LoomBuffer', () => ({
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
  hidesWithDisplayNone: () => true,
  writeProps: jest.fn(() => 0),
  writeUpdate: jest.fn(),
  writeOp: jest.fn(),
  writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(),
  sameProps: () => true,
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
  deepFreezeAndThrowOnMutationInDev: () => {},
  ViewConfigRegistry: {get: () => ({validAttributes: {}})},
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

const path = require('path');
const React = require('react');
const {act} = require('react');
const {hostConfig} = require('../LoomHostConfig');
const {hooks} = require('../LoomReactVersion');

const repoRoot = path.resolve(__dirname, '../../../../../../..');
const reconcilerPath = path.join(repoRoot, 'node_modules/react-reconciler');
const createReconciler = require(reconcilerPath);

/** Any host method React calls that we do not implement throws with its name. */
function guarded(config) {
  return new Proxy(config, {
    get(target, prop) {
      if (prop in target) {
        return target[prop];
      }
      if (typeof prop !== 'string' || prop === 'then' || prop === 'toJSON') {
        return undefined;
      }
      if (prop.slice(0, 8) === 'supports') {
        return false; // capability flags are read, not called
      }
      return function missingHostMethod() {
        throw new Error('host method not implemented: ' + prop);
      };
    },
  });
}

describe('LoomHostConfig host context', () => {
  it('treats a selectable text as a text, so text nested in it stays virtual', () => {
    const root = hostConfig.getRootHostContext();
    for (const type of ['RCTText', 'RCTSelectableText']) {
      expect(hostConfig.getChildHostContext(root, type).isInAParentText).toBe(true);
    }
  });
});

describe('LoomHostConfig against react-reconciler 0.34', () => {
  it('renders, updates and unmounts a non-hydrating root with no unknown host method', () => {
    const reconciler = createReconciler(guarded({...hostConfig, ...hooks}));
    const container = {containerTag: 1, publicInstance: null};
    const root = reconciler.createContainer(
      container,
      1,
      null,
      false,
      null,
      '',
      () => {},
      () => {},
      () => {},
      () => {},
    );
    expect(() => {
      act(() => {
        reconciler.updateContainer(
          React.createElement('RCTView', {opacity: 1}, React.createElement('RCTText', null, 'hello')),
          root,
          null,
          null,
        );
      });
      act(() => {
        reconciler.updateContainer(React.createElement('RCTView', {opacity: 0.5}), root, null, null);
      });
      act(() => {
        reconciler.updateContainer(null, root, null, null);
      });
    }).not.toThrow();
  });
});
