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
  hidesWithDisplayNone: () => true,
  sideIndex: value => value,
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
const {signal, observerCount} = require('../LoomSignals');
const LoomBuffer = require('../LoomBuffer');

const repoRoot = path.resolve(__dirname, '../../../../../../..');
const createReconciler = require(path.join(repoRoot, 'node_modules/react-reconciler'));

const reconciler = createReconciler({...hostConfig, ...hooks});

function mount(element, containerTag) {
  const container = {containerTag: containerTag || 1, publicInstance: null};
  const root = reconciler.createContainer(container, 1, null, false, null, '', () => {}, () => {}, () => {}, () => {});
  act(() => {
    reconciler.updateContainer(element, root, null, null);
  });
  return {
    container,
    update(next) {
      act(() => {
        reconciler.updateContainer(next, root, null, null);
      });
    },
    unmount() {
      act(() => {
        reconciler.updateContainer(null, root, null, null);
      });
    },
  };
}

function view(props, children) {
  return React.createElement('RCTView', props, children);
}

// Bound writes in the JS lane reach the commit buffer once per flush (a scheduler task after two microtasks).
const flushBound = () => new Promise(resolve => setTimeout(resolve, 0));

describe('signal binding lifetime under the real reconciler', () => {
  beforeEach(() => {
    LoomBuffer.writeUpdate.mockClear();
  });

  it('StrictMode double mount leaves one live binding', async () => {
    const fade = signal(1);
    const root = mount(React.createElement(React.StrictMode, null, view({opacity: fade})));
    expect(observerCount(fade)).toBe(1);
    fade.value = 0.5;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(1);
    root.unmount();
    expect(observerCount(fade)).toBe(0);
    fade.value = 0.2;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(1);
  });

  it('keeps bindings while an Activity hides and shows the views, and drops them on unmount', async () => {
    const fade = signal(1);
    const tree = mode => React.createElement(React.Activity, {mode}, view({opacity: fade}));
    const root = mount(tree('visible'));
    root.update(tree('hidden'));
    expect(observerCount(fade)).toBe(1);
    LoomBuffer.writeUpdate.mockClear();
    fade.value = 0.4; // written while hidden: the view must hold the new value when it shows again
    await flushBound(); // JS-lane writes apply once per flush
    root.update(tree('visible'));
    expect(observerCount(fade)).toBe(1);
    fade.value = 0.3;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate.mock.calls.pop()[2].opacity).toBe(0.3);
    root.unmount();
    expect(observerCount(fade)).toBe(0);
  });

  it('binds a view in a portal and releases it with the portal', async () => {
    const fade = signal(1);
    const portalContainer = {containerTag: 2, publicInstance: null};
    const tree = withPortal =>
      view({}, withPortal ? reconciler.createPortal(view({opacity: fade}), portalContainer, null, null) : null);
    const root = mount(tree(true));
    expect(observerCount(fade)).toBe(1);
    root.update(tree(false));
    expect(observerCount(fade)).toBe(0);
    root.unmount();
  });

  it('a recycled row swaps its signal: the old one is released, the new one bound', async () => {
    const first = signal(1);
    const second = signal(0.5);
    const Row = ({item}) => view({opacity: item});
    const root = mount(React.createElement(Row, {item: first}));
    expect(observerCount(first)).toBe(1);
    root.update(React.createElement(Row, {item: second}));
    expect(observerCount(first)).toBe(0);
    expect(observerCount(second)).toBe(1);
    LoomBuffer.writeUpdate.mockClear();
    first.value = 0.9;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
    second.value = 0.25;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(1);
    root.unmount();
    expect(observerCount(second)).toBe(0);
  });
});
