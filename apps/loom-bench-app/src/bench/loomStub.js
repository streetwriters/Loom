// The `stock` build (LOOM_BENCH_STOCK=1) bundles plain React Native, which has no Loom. The bench's imports of
// `react-native-loom` resolve to this file there (see metro.config.js), so the
// same app source bundles for both. Nothing here runs on the timed screens: snapshots do not exist in
// stock (`isReplayed` is false, `capture` does nothing) and the signals screen is not one of them.
const noop = () => {};

const React = require('react');
const {View} = require('react-native');

const stub = {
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

// Names the stock build has no use for (paint, native sources, ...) are inert: any property or call on them gives another one,
// so module-level calls in unused screens (`clock.loop(2000)`) do not throw.
const inert = new Proxy(function () {}, {
  get: (_, key) => (typeof key === 'symbol' ? undefined : inert),
  apply: () => inert,
});
module.exports = new Proxy(stub, {get: (target, key) => (key in target || typeof key === 'symbol' ? target[key] : inert)});
