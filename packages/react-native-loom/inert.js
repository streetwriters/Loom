'use strict';

/**
 * The Loom API for an app that is not running the Loom renderer (stock React Native, `loom.renderer`
 * false). Everything imports and behaves as plain JavaScript, so shared code and libraries need no
 * guard:
 *
 *   - signals, computed values, effects, stores and the hooks are the real implementations (pure JS);
 *   - code compiled by react-native-loom/babel (`reactive`) reads a signal in JSX as its value, and the component
 *     re-renders when it changes (nothing binds a host prop here);
 *   - `LoomShell` is a `View` that shows its children when `ready`;
 *   - `LoomSnapshot` and `LoomSnapshotSplash` render their children and the methods do nothing.
 *
 * Nothing binds a signal to a host prop here: `<Text>{sig}</Text>` needs the Loom renderer.
 */

const React = require('react');
const signals = require('./src/Libraries/Renderer/loom/LoomSignals');
const hooks = require('./src/Libraries/Renderer/loom/LoomHooks');
const stores = require('./src/Libraries/Renderer/loom/LoomStore');
const {loomComponent} = require('./src/Libraries/Renderer/loom/LoomComponent');

function LoomShell(props) {
  const {id, ready, color, children, ...viewProps} = props;
  // Required lazily: this module also loads where React Native is not installed (tooling, tests).
  const {View} = require('react-native');
  return React.createElement(View, viewProps, ready === false ? null : children);
}

const noop = () => {};

function LoomSnapshot(props) {
  return props.children !== undefined ? props.children : null;
}
LoomSnapshot.capture = noop;
LoomSnapshot.disable = noop;
LoomSnapshot.clearAll = noop;
LoomSnapshot.invalidate = noop;
LoomSnapshot.setVariant = noop;
LoomSnapshot.status = () => null;
LoomSnapshot.isHydrating = () => false;
LoomSnapshot.isReplayed = () => false;

function LoomSnapshotSplash(props) {
  // `play` needs the Loom renderer's capture-free path; here the splash simply ends.
  React.useEffect(() => {
    if (props.play) {
      props.onFinish?.();
    }
  }, []); // eslint-disable-line react-hooks/exhaustive-deps
  if (props.play) {
    return null;
  }
  return props.children !== undefined ? props.children : null;
}
LoomSnapshotSplash.Target = function Target(props) {
  const {View} = require('react-native');
  return React.createElement(View, {nativeID: props.id, style: props.style, pointerEvents: props.pointerEvents}, props.children);
};
function LoomScreenPrerender() {
  return null;
}

function LoomScreenSnapshot(props) {
  const {id, sensitive, ...rest} = props;
  const {View} = require('react-native');
  return React.createElement(View, rest);
}

LoomSnapshotSplash.presets = require('./src/Libraries/Renderer/loom/LoomSplashPresets');

function inertDefine() {
  throw new TypeError('defineProp, defineStyle, defineChannel, callNativeFunction and onNativeEvent need the Loom renderer, which this app is not running.');
}

function measureText() {
  throw new TypeError('measureText: it needs the Loom renderer, which this app is not running.');
}

function needsLoom(method) {
  return () => {
    throw new TypeError(`LoomPerformance.${method}: it needs the Loom renderer, which this app is not running.`);
  };
}

const LoomPerformance = {
  start: () => false,
  stop: () => {},
  isRunning: () => false,
  takeLongFrames: () => ({frames: [], dropped: 0}),
  launchTimings: needsLoom('launchTimings'),
  memoryCounters: needsLoom('memoryCounters'),
  mark: () => {},
  markReady: () => {},
  startProfiling: () => false,
  isProfiling: () => false,
  report: needsLoom('report'),
  enableReporter: () => {},
};

// Without the Loom renderer nothing produces native values: every source stays at 0, so an expression is its
// first-frame number (`scroll.y.interpolate([0, 100], [1, 0])` is 1).
function inertValue(value) {
  const number = () => value;
  return {
    interpolate: (input, output) => (value <= input[0] ? output[0] : output[output.length - 1]),
    add: other => value + (typeof other === 'number' ? other : 0),
    subtract: other => value - (typeof other === 'number' ? other : 0),
    multiply: other => value * (typeof other === 'number' ? other : 0),
    divide: other => (typeof other === 'number' && other !== 0 ? value / other : 0),
    min: other => Math.min(value, typeof other === 'number' ? other : 0),
    max: other => Math.max(value, typeof other === 'number' ? other : 0),
    clamp: (low, high) => Math.min(Math.max(value, low), high),
    valueOf: number,
  };
}
const createScrollSource = () => ({x: inertValue(0), y: inertValue(0)});
// Without the Loom renderer nothing is native: a source keeps what was set, its channels are plain inert values.
const createSource = (name, channels) => {
  const names = typeof channels === 'number' ? Array.from({length: channels}, (_, i) => String(i)) : channels;
  const values = {};
  const made = {
    name,
    id: 0,
    channels: names,
    set(channel, value) {
      if (channel !== null && typeof channel === 'object') {
        Object.assign(values, channel);
      } else {
        values[names[channel] ?? channel] = value;
      }
    },
    read: channel => values[names[channel] ?? channel] ?? 0,
    settle() {},
    halt() {},
  };
  for (const channel of names) {
    made[channel] = inertValue(0);
  }
  return made;
};
const createPanSource = () => ({x: inertValue(0), y: inertValue(0), active: inertValue(0)});
const keyboard = {height: inertValue(0), progress: inertValue(0)};
const useEnv = () => inertValue(0);
// `paint` needs the Loom renderer: elsewhere the prop is ignored and the helpers build nothing.
const nothing = () => null;
const inertList = {max: () => inertList, life: () => inertList};
const createTouchSource = () => ({
  x: inertValue(0),
  y: inertValue(0),
  down: inertValue(0),
  vx: inertValue(0),
  vy: inertValue(0),
  taps: inertList,
  trail: inertList,
});

const createMotionSource = () => ({
  gravity: {x: inertValue(0), y: inertValue(0), z: inertValue(0)},
  rotation: {x: inertValue(0), y: inertValue(0), z: inertValue(0)},
  shake: inertValue(0),
});

module.exports = {
  measureText,
  defineProp: inertDefine,
  defineStyle: inertDefine,
  defineChannel: inertDefine,
  callNativeFunction: inertDefine,
  onNativeEvent: inertDefine,
  registerViewTransitionClass: () => {},
  LoomPerformance,
  createSource,
  defineSourceKind: (name, options) => {
    const channels = options?.channels ?? [];
    const make = () => {
      const made = () => {};
      for (const channel of channels) {
        made[channel] = inertValue(0);
      }
      return made;
    };
    return {name, id: 0, channels, prop: options?.prop, create: make, use: () => require('react').useState(make)[0]};
  },
  useSource: (name, channels) => require('react').useState(() => createSource(name, channels))[0],
  isNativeValue: () => false,
  asProp: value => value,
  toSpec: value => {
    throw new TypeError(`Loom: toSpec() needs the Loom renderer; without it ${String(value)} is not a native value.`);
  },
  createScrollSource,
  createPanSource,
  useScrollSource: () => require('react').useState(createScrollSource)[0],
  usePanSource: () => require('react').useState(createPanSource)[0],
  keyboard,
  useEnv,
  paint: nothing,
  bleed: nothing,
  above: nothing,
  group: nothing,
  each: nothing,
  rect: nothing,
  roundRect: nothing,
  circle: nothing,
  oval: nothing,
  line: nothing,
  arc: nothing,
  warp: new Proxy({}, {get: () => nothing}),
  path: nothing,
  text: nothing,
  svg: Object.assign(() => null, {info: () => ({width: 0, height: 0, ids: []})}),
  linear: nothing,
  radial: nothing,
  sweep: nothing,
  color: nothing,
  clock: inertValue(0),
  noise: () => inertValue(0),
  size: {w: inertValue(0), h: inertValue(0)},
  createTouchSource,
  useTouchSource: () => require('react').useState(createTouchSource)[0],
  useMotionSource: () => require('react').useState(createMotionSource)[0],
  toImage: () => Promise.reject(new Error('Loom paint: toImage() needs the Loom renderer.')),
  IS_SIGNAL: signals.IS_SIGNAL,
  signal: signals.signal,
  computed: signals.computed,
  effect: signals.effect,
  batch: signals.batch,
  untracked: signals.untracked,
  isSignal: signals.isSignal,
  isSignalsUsed: signals.isSignalsUsed,
  createStore: stores.createStore,
  isStore: stores.isStore,
  snapshot: stores.snapshot,
  setKey: stores.setKey,
  deleteKey: stores.deleteKey,
  useLayout: hooks.useLayout,
  useLoomSignal: hooks.useLoomSignal,
  useLoomState: hooks.useLoomState,
  useLoomComputed: hooks.useLoomComputed,
  useLoomEffect: hooks.useLoomEffect,
  useLoomLayoutEffect: hooks.useLoomLayoutEffect,
  useLoomMount: hooks.useLoomMount,
  useLoomStore: hooks.useLoomStore,
  // No host binds a signal here: an expression is its value, read while the tracked render runs.
  __loom: {
    derive: fn => fn(),
    read: target => target.value,
    snapshot: stores.snapshot,
    track: hooks.useLoomTrack,
    report: noop,
  },
  loomComponent,
  LoomShell,
  // The overlay and the devtools stream exist only under the Loom renderer.
  LoomDevOverlay: () => null,
  LoomDevtools: null,
  LoomSnapshot,
  LoomSnapshotSplash,
  LoomScreenSnapshot,
  LoomScreenPrerender,
};
