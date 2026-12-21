/**
 * EventTarget dispatch with Loom's dispatch plans (`enableNativeEventTargetEventDispatching` on): a dispatch
 * skips the path nodes that have no listener for the event until the first listener runs. These tests hold it
 * to the DOM event dispatch algorithm (https://dom.spec.whatwg.org/#concept-event-dispatch): the order and
 * phases seen by listeners, `composedPath()`, propagation flags, `once`, and listeners or props that change
 * between dispatches or during one. The responder's common ancestor is computed without native `contains`.
 * The RN sources are Loom's overrides (tests/helpers/overlayResolver.js); only the natives are faked.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: () => true, hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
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

const {setup} = require('../../../../../tests/helpers/eventsHarness');

describe('EventTarget dispatch plans', () => {
  let h;
  let e;
  beforeEach(() => {
    jest.useFakeTimers();
    h = setup(true);
    e = h.React.createElement;
  });
  afterEach(() => {
    jest.useRealTimers();
  });

  // The public `addEventListener` on elements waits on the native `enableImperativeEvents` flag (off by
  // default), which Jest cannot set; the EventTarget methods themselves are what it would call.
  // `once` removes the listener through the element's own `removeEventListener`, which the flag also
  // hides; it is put back on the element for that, as the flag would.
  const listen = (node, type, listener, options) => {
    const {prototype} = require('../../../../src/private/webapis/dom/events/EventTarget').default;
    if (options != null && options.once === true) {
      node.removeEventListener = prototype.removeEventListener;
    }
    prototype.addEventListener.call(node, type, listener, options);
  };
  const unlisten = (node, type, listener) =>
    require('../../../../src/private/webapis/dom/events/EventTarget').default.prototype.removeEventListener.call(node, type, listener);

  /** root > a > b > c > target, every level a host view; returns the refs. */
  function chain(props = {}) {
    const refs = {root: h.React.createRef(), a: h.React.createRef(), b: h.React.createRef(), c: h.React.createRef(), target: h.React.createRef()};
    const view = (name, child) => e('RCTView', {ref: refs[name], ...(props[name] || {})}, child);
    h.mount(view('root', view('a', view('b', view('c', view('target'))))));
    return refs;
  }

  it('runs the overridden EventTarget', () => {
    const EventTarget = require('../../../../src/private/webapis/dom/events/EventTarget');
    expect(EventTarget.EVENT_TARGET_DECLARATIVE_LISTENERS_TOKEN_KEY).toBeDefined();
  });

  it('delivers to listeners on non-adjacent ancestors in capture, target, bubble order with their phase and currentTarget', () => {
    const log = [];
    let refs;
    const record = name => event => log.push([name, event.eventPhase, event.currentTarget === refs[name.split(' ')[0]].current]);
    refs = chain({
      root: {onTouchStartCapture: record('root capture'), onTouchStart: record('root bubble')},
      b: {onTouchStart: record('b bubble')},
      target: {onTouchStartCapture: record('target capture'), onTouchStart: record('target bubble')},
    });
    for (let round = 0; round < 3; round++) {
      log.length = 0;
      h.touch('topTouchStart', refs.target);
      h.touch('topTouchEnd', refs.target);
      expect(log).toEqual([
        ['root capture', 1, true],
        ['target capture', 2, true],
        ['target bubble', 2, true],
        ['b bubble', 3, true],
        ['root bubble', 3, true],
      ]);
    }
  });

  it('returns the whole path from composedPath(), with the nodes that have no listener', () => {
    let path = null;
    const refs = chain({target: {onTouchStart: event => (path = event.composedPath())}});
    h.touch('topTouchStart', refs.target);
    h.touch('topTouchEnd', refs.target);
    expect(path.slice(0, 5)).toEqual([refs.target.current, refs.c.current, refs.b.current, refs.a.current, refs.root.current]);
  });

  it('calls a handler a later render adds to an ancestor, and stops calling one it removes', () => {
    const calls = [];
    const target = h.React.createRef();
    const tree = middle =>
      e('RCTView', null, e('RCTView', middle, e('RCTView', null, e('RCTView', {ref: target}))));
    h.mount(tree(null));
    h.touch('topTouchStart', target);
    h.touch('topTouchEnd', target);
    expect(calls).toEqual([]);
    h.update(tree({onTouchStart: () => calls.push('added')}));
    h.touch('topTouchStart', target);
    h.touch('topTouchEnd', target);
    expect(calls).toEqual(['added']);
    h.update(tree({onTouchStart: () => calls.push('replaced')}));
    h.touch('topTouchStart', target);
    h.touch('topTouchEnd', target);
    expect(calls).toEqual(['added', 'replaced']);
    h.update(tree(null));
    h.touch('topTouchStart', target);
    h.touch('topTouchEnd', target);
    expect(calls).toEqual(['added', 'replaced']);
  });

  it('calls an addEventListener listener added after a cached dispatch, and not one removed', () => {
    const calls = [];
    const refs = chain();
    h.touch('topTouchStart', refs.target);
    h.touch('topTouchEnd', refs.target);
    const listener = () => calls.push('listener');
    listen(refs.b.current, 'touchstart', listener);
    h.touch('topTouchStart', refs.target);
    h.touch('topTouchEnd', refs.target);
    expect(calls).toEqual(['listener']);
    unlisten(refs.b.current, 'touchstart', listener);
    h.touch('topTouchStart', refs.target);
    h.touch('topTouchEnd', refs.target);
    expect(calls).toEqual(['listener']);
  });

  it('runs a listener that an earlier listener in the same dispatch added to a later node', () => {
    const calls = [];
    let refs;
    refs = chain({
      target: {
        onTouchStart: () => {
          calls.push('target');
          listen(refs.a.current, 'touchstart', () => calls.push('added to a'), {once: true});
        },
      },
    });
    h.touch('topTouchStart', refs.target);
    h.touch('topTouchEnd', refs.target);
    expect(calls).toEqual(['target', 'added to a']);
  });

  it('does not run a listener that an earlier listener in the same dispatch removed from a later node', () => {
    const calls = [];
    let refs;
    const later = () => calls.push('later');
    refs = chain({
      target: {
        onTouchStart: () => {
          calls.push('target');
          unlisten(refs.a.current, 'touchstart', later);
        },
      },
    });
    listen(refs.a.current, 'touchstart', later);
    h.touch('topTouchStart', refs.target);
    h.touch('topTouchEnd', refs.target);
    expect(calls).toEqual(['target']);
  });

  it('honours stopPropagation and stopImmediatePropagation across skipped nodes', () => {
    const calls = [];
    const refs = chain({
      root: {onTouchStart: () => calls.push('root')},
      b: {
        onTouchStart: event => {
          calls.push('b prop');
          event.stopImmediatePropagation();
        },
      },
    });
    listen(refs.b.current, 'touchstart', () => calls.push('b listener'));
    h.touch('topTouchStart', refs.target);
    h.touch('topTouchEnd', refs.target);
    expect(calls).toEqual(['b prop']);
  });

  it('runs a once listener once', () => {
    const calls = [];
    const refs = chain();
    listen(refs.c.current, 'touchstart', () => calls.push('once'), {once: true});
    for (let i = 0; i < 3; i++) {
      h.touch('topTouchStart', refs.target);
      h.touch('topTouchEnd', refs.target);
    }
    expect(calls).toEqual(['once']);
  });

  it('dispatches a non-bubbling direct event to its target only, with ancestors listening', () => {
    const onLayout = jest.fn();
    const outer = jest.fn();
    const target = h.React.createRef();
    h.mount(e('RCTView', {onLayout: outer}, e('RCTView', null, e('RCTView', {ref: target, onLayout}))));
    const handle = require('react-native/react-private-interface').getInternalInstanceHandleFromPublicInstance(target.current);
    for (let i = 0; i < 2; i++) {
      h.act(() => {
        h.ui.handler(handle, 'topLayout', {layout: {x: 0, y: 0, width: 5, height: 6}}, 0);
      });
    }
    expect(onLayout).toHaveBeenCalledTimes(2);
    expect(outer).not.toHaveBeenCalled();
  });

  it('transfers the responder to the common ancestor that asks for it on move, with one native contains', () => {
    const NativeDOM = require('../../../../../tests/helpers/fakeNativeDOM');
    const compare = jest.spyOn(NativeDOM, 'compareDocumentPosition');
    const log = [];
    const left = h.React.createRef();
    const right = h.React.createRef();
    h.mount(
      e(
        'RCTView',
        {onMoveShouldSetResponder: () => true, onResponderGrant: () => log.push('parent grant'), onResponderMove: () => log.push('parent move')},
        e('RCTView', {ref: left, onStartShouldSetResponder: () => true, onResponderGrant: () => log.push('left grant'), onResponderTerminate: () => log.push('left terminate')}),
        e('RCTView', {ref: right}),
      ),
    );
    h.touch('topTouchStart', left);
    h.touch('topTouchMove', right, {x: 30});
    h.touch('topTouchEnd', right, {x: 30});
    expect(log).toEqual(['left grant', 'parent grant', 'left terminate', 'parent move']);
    // The move negotiated once (from the common ancestor of left and right); the cached parents gave the
    // candidate and one native `contains` confirmed it.
    expect(compare).toHaveBeenCalledTimes(1);
    compare.mockRestore();
  });

  it('finds no common ancestor for a responder that left the document', () => {
    const NativeDOM = require('../../../../../tests/helpers/fakeNativeDOM');
    const log = [];
    const left = h.React.createRef();
    const right = h.React.createRef();
    h.mount(
      e(
        'RCTView',
        {onMoveShouldSetResponder: () => true, onResponderGrant: () => log.push('parent grant')},
        e('RCTView', {ref: left, onStartShouldSetResponder: () => true, onResponderGrant: () => log.push('left grant')}),
        e('RCTView', {ref: right}),
      ),
    );
    h.touch('topTouchStart', left);
    // Native reports every pair disconnected (left the document): `contains` is false for all of them, so
    // there is no common ancestor and no transfer, as RN's walk over native `contains` decides.
    const compare = jest.spyOn(NativeDOM, 'compareDocumentPosition').mockImplementation(() => 1);
    h.touch('topTouchMove', right, {x: 30});
    expect(log).toEqual(['left grant']);
    compare.mockRestore();
  });
});
