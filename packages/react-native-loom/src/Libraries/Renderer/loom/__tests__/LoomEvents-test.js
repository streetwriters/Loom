/**
 * Event dispatch with both values of `enableNativeEventTargetEventDispatching`.
 *
 * Native calls the registered handler with (fiber, topLevelType, payload, category). With the flag on (React
 * Native 0.89's default) the handler hands the event to RN's own `dispatchNativeEvent`, which reads the
 * public instances Loom creates and walks the tree through `NativeDOM`; with the flag off Loom's listeners,
 * responder and synthetic events run. The same scenarios run against both: bubble and capture,
 * `stopPropagation`, the responder (grant, move, release), a `PanResponder` gesture and `Pressable`'s
 * `onPress`. The RN sources are the real ones (transformed by tests/helpers/rn-transform.js); only the
 * natives are faked: the commit buffer, `NativeDOM` (parent and position queries over the fiber tree) and
 * the UI manager.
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
// In an app the shim resolves to Loom's renderer; here each member forwards to it at call time (the renderer is
// still loading when RendererImplementation copies the members).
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

describe.each([['on', true], ['off', false]])('events with enableNativeEventTargetEventDispatching %s', (_name, flagOn) => {
  let h;
  beforeEach(() => {
    jest.useFakeTimers();
    h = setup(flagOn);
  });
  afterEach(() => {
    jest.useRealTimers();
  });

  it('runs the flag the test asked for', () => {
    const flags = require('react-native/react-private-interface').ReactNativeFeatureFlags;
    expect(flags.enableNativeEventTargetEventDispatching()).toBe(flagOn);
  });

  it('delivers capture from the root down, then bubble from the target up', () => {
    const log = [];
    const inner = h.React.createRef();
    const mark = name => () => log.push(name);
    h.mount(
      h.React.createElement(
        'RCTView',
        {onTouchStartCapture: mark('outer capture'), onTouchStart: mark('outer bubble')},
        h.React.createElement('RCTView', {ref: inner, onTouchStartCapture: mark('inner capture'), onTouchStart: mark('inner bubble')}),
      ),
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['outer capture', 'inner capture', 'inner bubble', 'outer bubble']);
  });

  it('stops a bubbling event at stopPropagation and still ran the capture phase', () => {
    const log = [];
    const inner = h.React.createRef();
    h.mount(
      h.React.createElement(
        'RCTView',
        {onTouchStartCapture: () => log.push('outer capture'), onTouchStart: () => log.push('outer bubble')},
        h.React.createElement('RCTView', {
          ref: inner,
          onTouchStart: event => {
            log.push('inner bubble');
            event.stopPropagation();
          },
        }),
      ),
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['outer capture', 'inner bubble']);
  });

  it('stops the capture phase at a capture listener that stops propagation', () => {
    const log = [];
    const inner = h.React.createRef();
    h.mount(
      h.React.createElement(
        'RCTView',
        {
          onTouchStartCapture: event => {
            log.push('outer capture');
            event.stopPropagation();
          },
        },
        h.React.createElement('RCTView', {ref: inner, onTouchStartCapture: () => log.push('inner capture'), onTouchStart: () => log.push('inner bubble')}),
      ),
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['outer capture']);
  });

  it('calls a direct event on its target only', () => {
    const inner = h.React.createRef();
    const onLayout = jest.fn();
    const outerLayout = jest.fn();
    h.mount(
      h.React.createElement('RCTView', {onLayout: outerLayout}, h.React.createElement('RCTView', {ref: inner, onLayout})),
    );
    const handle = require('react-native/react-private-interface').getInternalInstanceHandleFromPublicInstance(inner.current);
    h.act(() => {
      h.ui.handler(handle, 'topLayout', {layout: {x: 0, y: 0, width: 5, height: 6}}, 0);
    });
    expect(onLayout).toHaveBeenCalledTimes(1);
    expect(outerLayout).not.toHaveBeenCalled();
  });

  it('negotiates the responder: the deepest start-should-set view is granted and released, bubbling to native', () => {
    const log = [];
    const inner = h.React.createRef();
    h.mount(
      h.React.createElement(
        'RCTView',
        {onStartShouldSetResponder: () => (log.push('outer should set'), false)},
        h.React.createElement('RCTView', {
          ref: inner,
          onStartShouldSetResponder: () => (log.push('inner should set'), true),
          onResponderGrant: () => log.push('grant'),
          onResponderRelease: () => log.push('release'),
          onResponderTerminate: () => log.push('terminate'),
        }),
      ),
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['inner should set', 'grant']);
    expect(h.ui.setIsJSResponder).toHaveBeenLastCalledWith(expect.anything(), true, expect.anything());
    h.touch('topTouchEnd', inner);
    expect(log).toEqual(['inner should set', 'grant', 'release']);
    expect(h.ui.setIsJSResponder).toHaveBeenLastCalledWith(expect.anything(), false, expect.anything());
  });

  it('lets an ancestor with a capture should-set steal the responder before the child', () => {
    const log = [];
    const inner = h.React.createRef();
    h.mount(
      h.React.createElement(
        'RCTView',
        {
          onStartShouldSetResponderCapture: () => (log.push('outer capture'), true),
          onResponderGrant: () => log.push('outer grant'),
        },
        h.React.createElement('RCTView', {ref: inner, onStartShouldSetResponder: () => (log.push('inner should set'), true), onResponderGrant: () => log.push('inner grant')}),
      ),
    );
    h.touch('topTouchStart', inner);
    expect(log).toEqual(['outer capture', 'outer grant']);
  });

  it('drives a PanResponder through grant, move and release', () => {
    const {default: PanResponder} = require('react-native/Libraries/Interaction/PanResponder');
    const log = [];
    const pan = PanResponder.create({
      onStartShouldSetPanResponder: () => true,
      onPanResponderGrant: () => log.push('grant'),
      onPanResponderMove: (_event, gesture) => log.push('move dx=' + gesture.dx + ' dy=' + gesture.dy),
      onPanResponderRelease: (_event, gesture) => log.push('release dx=' + gesture.dx),
    });
    const view = h.React.createRef();
    h.mount(h.React.createElement('RCTView', {ref: view, ...pan.panHandlers}));
    h.touch('topTouchStart', view, {x: 10, y: 10});
    h.touch('topTouchMove', view, {x: 25, y: 14});
    h.touch('topTouchEnd', view, {x: 25, y: 14});
    expect(log).toEqual(['grant', 'move dx=15 dy=4', 'release dx=15']);
  });

  it('presses a Pressable: onPressIn on touch start, onPress on release', () => {
    const {default: Pressable} = require('react-native/Libraries/Components/Pressable/Pressable');
    const log = [];
    const ref = h.React.createRef();
    h.mount(
      h.React.createElement(Pressable, {
        ref,
        onPressIn: () => log.push('in'),
        onPressOut: () => log.push('out'),
        onPress: () => log.push('press'),
      }),
    );
    h.tap(ref);
    h.act(() => {
      jest.runAllTimers();
    });
    expect(log).toEqual(['in', 'press', 'out']);
  });
});
