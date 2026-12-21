/**
 * A screen that commits every frame (an animation loop, a timer) must still put each new subtree on the host within
 * a frame or two: a plain update, one behind useEffect, and one in a transition.
 */
'use strict';

global.__DEV__ = false;
global.IS_REACT_ACT_ENVIRONMENT = false;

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

jest.useFakeTimers();
const path = require('path');
const React = require('react');
const {hostConfig} = require('../LoomHostConfig');
const {hooks} = require('../LoomReactVersion');
const LoomBuffer = require('../LoomBuffer');

const repoRoot = path.resolve(__dirname, '../../../../../../..');
const createReconciler = require(path.join(repoRoot, 'node_modules/react-reconciler'));

const FRAME = 16;
const SUBTREE = 300;

function Subtree({tag}) {
  return React.createElement(
    'RCTView',
    {testID: tag},
    Array.from({length: SUBTREE}, (_, i) => React.createElement('RCTView', {key: i, opacity: 1})),
  );
}

function App({mode, mountAt}) {
  const [frame, setFrame] = React.useState(0);
  const [shown, setShown] = React.useState(false);
  const [, startTransition] = React.useTransition();
  React.useEffect(() => {
    const id = setInterval(() => setFrame(f => f + 1), FRAME);
    return () => clearInterval(id);
  }, []);
  React.useEffect(() => {
    if (frame !== mountAt) {
      return;
    }
    if (mode === 'effect') {
      Promise.resolve().then(() => setShown(true));
    } else if (mode === 'transition') {
      startTransition(() => setShown(true));
    } else {
      setShown(true);
    }
  }, [frame]);
  return React.createElement(
    'RCTView',
    {opacity: 1 - (frame % 10) / 20},
    React.createElement('RCTText', null, String(frame)),
    shown ? React.createElement(Subtree, {tag: 'late'}) : null,
  );
}

describe('a tree that commits every frame', () => {
  beforeEach(() => {
    LoomBuffer.writeCreate.mockClear();
  });

  for (const mode of ['plain', 'effect', 'transition']) {
    it(`mounts a ${SUBTREE}-view subtree within two frames (${mode})`, async () => {
      const reconciler = createReconciler({...hostConfig, ...hooks});
      const container = {containerTag: 1, publicInstance: null};
      const root = reconciler.createContainer(container, 1, null, false, null, '', () => {}, () => {}, () => {}, () => {});
      reconciler.updateContainer(React.createElement(App, {mode, mountAt: 5}), root, null, null);
      let created = 0;
      let mountedAt = -1;
      for (let frame = 1; frame <= 12; ++frame) {
        jest.advanceTimersByTime(FRAME);
        await Promise.resolve();
        jest.advanceTimersByTime(0);
        if (mountedAt < 0 && LoomBuffer.writeCreate.mock.calls.length - created >= 0 && LoomBuffer.writeCreate.mock.calls.length > SUBTREE) {
          mountedAt = frame;
        }
        created = LoomBuffer.writeCreate.mock.calls.length;
      }
      expect(mountedAt).toBeGreaterThan(0);
      // The update is made in frame 5's effect: it must be on the host by frame 7.
      expect(mountedAt).toBeLessThanOrEqual(7);
    });
  }
});
