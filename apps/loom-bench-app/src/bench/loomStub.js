// The `stock` build (LOOM_BENCH_STOCK=1) bundles plain React Native, which has no Loom. The bench's imports of
// `react-native-loom` resolve to this file there (see metro.config.js), so the
// same app source bundles for both. Nothing here runs on the timed screens: snapshots do not exist in
// stock (`isReplayed` is false, `capture` does nothing) and the signals screen is not one of them.
const noop = () => {};

const React = require('react');
const {View} = require('react-native');

const nothing = () => null;
// A native value: any method (loop, interpolate, multiply, ...) gives another one, and it reads as 0.
const zero = new Proxy(function () {}, {
  get: (target, key) => (key === 'value' ? 0 : key === Symbol.toPrimitive || key === 'peek' ? () => 0 : () => zero),
  apply: () => zero,
});
const source = () => ({x: zero, y: zero, active: zero});
const passthrough = ({children}) => children ?? null;

const exported = {
  // Paint, warp and the native value sources do nothing without the Loom renderer; screens call them at module level.
  paint: nothing,
  bleed: nothing,
  group: nothing,
  circle: nothing,
  line: nothing,
  rect: nothing,
  roundRect: nothing,
  path: nothing,
  text: nothing,
  linear: nothing,
  warp: new Proxy({}, {get: () => nothing}),
  clock: zero,
  size: {w: zero, h: zero},
  keyboard: {height: zero, progress: zero},
  useEnv: () => zero,
  useLayout: () => ({}),
  useTouchSource: source,
  useScrollSource: source,
  usePanSource: source,
  usePointerSource: source,
  useGestureSource: source,
  measureText: () => ({width: 0, height: 0}),
  LoomPerformance: {enableReporter: noop, memoryCounters: () => ({})},
  LoomScreenSnapshot: passthrough,
  LoomScreenPrerender: nothing,
  // Stock React Native has no LoomList: the screens fall back to Legend List.
  LoomList: null,
  // LoomShell is a plain View in stock: it has no snapshot to be a placeholder in.
  LoomShell: ({id, ready, color, ...props}) => React.createElement(View, props, ready === false ? null : props.children),
  LoomSnapshot: {isReplayed: () => false, capture: noop},
  LoomDevOverlay: () => null,
  registerViewTransitionClass: noop,
  batch: fn => fn(),
  loomComponent: component => component,
  useLoomSignal: initial => ({value: initial, peek: () => initial}),
  useLoomComputed: compute => ({value: compute(), peek: compute}),
  // Module-level calls on screens that are not timed (reactive): values only, no reactivity.
  signal: initial => ({value: initial, peek() { return this.value; }}),
  computed: compute => ({get value() { return compute(); }, peek: compute}),
  effect: fn => {
    fn();
    return noop;
  },
  createStore: initial => initial,
};

// Names the stub does not list: a function returning a native value, so a screen's module-level calls cannot throw.
module.exports = new Proxy(exported, {get: (target, key) => (key in target || typeof key === 'symbol' || key === '__esModule' ? target[key] : zero)});
