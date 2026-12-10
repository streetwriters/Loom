'use strict';

/**
 * Loom's runtime settings. See index.d.ts for the settings and
 * website/reference/configuration.md for what each one does.
 *
 *   import {Loom} from 'react-native-loom';
 *   Loom.asyncText = false;
 *   Loom.jankBudgetMs = 30;
 *   Loom.jsOnMainThread; // read-only build info
 *
 * Under the Loom renderer the values live in native atomics (the registry in
 * LoomSettings.h), reached through `nativeFabricUIManager.loomSettings`. Under
 * stock React Native (Fabric) there is nothing to configure: `renderer` is
 * 'fabric', the others report their defaults, and writes do nothing (with a
 * development warning).
 */

const version = require('./package.json').version;

// name -> [default on stock RN]. Order is the documented order.
const WRITABLE = {
  asyncText: true,
  asyncTextFirstDraw: true,
  asyncTextResize: true,
  earlyCreate: false,
  parallelText: false,
  jankReporter: true,
  jankBudgetMs: 50,
  profileWorker: false,
  asyncMeasure: false,
  deferHiddenViews: true,
  computeAhead: false,
  inlineCommits: false,
  presentFirst: false,
  snapshot: false,
  snapshotTrace: false,
  snapshotIgnoreSystemScheme: false,
  propCheck: false,
  transitions: true,
};
const READ_ONLY = ['renderer', 'jsRenderer', 'jsFold', 'jsOnMainThread', 'worker', 'version'];

let cached = null;

/** The native settings object, or null under stock Fabric. Looked up lazily: the binding may install after this module loads. */
function host() {
  if (cached != null) {
    return cached;
  }
  const ui = global.nativeFabricUIManager;
  const settings = ui != null ? ui.loomSettings : null;
  if (settings != null && typeof settings === 'object') {
    cached = settings;
  }
  return cached;
}

const warned = new Set();
function warnInert(name) {
  if (__DEV__ && !warned.has(name)) {
    warned.add(name);
    console.warn(
      `Loom.${name} was set, but this app is not running the Loom renderer; the setting has no effect.`,
    );
  }
}

const Loom = {};

Object.keys(WRITABLE).forEach(name => {
  Object.defineProperty(Loom, name, {
    enumerable: true,
    get() {
      const native = host();
      return native != null ? native[name] : WRITABLE[name];
    },
    set(value) {
      const native = host();
      if (native == null) {
        warnInert(name);
        return;
      }
      native[name] = value;
    },
  });
});

// The JS renderer the app was bundled with (Loom's by default); optional, for a bundle of stock React Native.
function bundledLoomRenderer() {
  try {
    return require('react-native/Libraries/Renderer/loom/LoomSelect').isEnabled();
  } catch {
    return false;
  }
}

READ_ONLY.forEach(name => {
  Object.defineProperty(Loom, name, {
    enumerable: true,
    get() {
      if (name === 'version') {
        return version;
      }
      const native = host();
      if (name === 'jsRenderer') {
        return native != null && bundledLoomRenderer() ? 'loom' : 'fabric';
      }
      if (name === 'renderer') {
        return native != null ? native[name] : 'fabric';
      }
      return native != null ? native[name] : false;
    },
    set(_value) {
      throw new TypeError(`Loom.${name} is read-only`);
    },
  });
});

/**
 * The rest of the public API: signals, stores, hooks, `loomComponent`, `LoomShell`, `LoomSnapshot`. Under the
 * Loom renderer these are the renderer's own modules (`react-native/Libraries/Loom`), so an app and the
 * renderer share one signal graph. Without it (stock React Native) the inert versions in `inert.js`
 * stand in (runtime/api.js).
 */
const api = require('./runtime/api');

module.exports = {
  Loom,
  IS_SIGNAL: api.IS_SIGNAL,
  signal: api.signal,
  computed: api.computed,
  effect: api.effect,
  batch: api.batch,
  untracked: api.untracked,
  isSignal: api.isSignal,
  isSignalsUsed: api.isSignalsUsed,
  createStore: api.createStore,
  isStore: api.isStore,
  snapshot: api.snapshot,
  setKey: api.setKey,
  deleteKey: api.deleteKey,
  useLoomSignal: api.useLoomSignal,
  useLoomState: api.useLoomState,
  useLoomComputed: api.useLoomComputed,
  useLoomEffect: api.useLoomEffect,
  useLoomLayoutEffect: api.useLoomLayoutEffect,
  useLayout: api.useLayout,
  useLoomMount: api.useLoomMount,
  useLoomStore: api.useLoomStore,
  // What code compiled by react-native-loom/babel calls (`reactive`): not an API for apps.
  __loom: api.__loom,
  loomComponent: api.loomComponent,
  LoomShell: api.LoomShell,
  LoomDevOverlay: api.LoomDevOverlay,
  LoomDevtools: api.LoomDevtools,
  LoomSnapshot: api.LoomSnapshot,
  LoomSnapshotSplash: api.LoomSnapshotSplash,
  LoomScreenSnapshot: api.LoomScreenSnapshot,
  LoomScreenPrerender: api.LoomScreenPrerender,
  measureText: api.measureText,
  defineProp: api.defineProp,
  defineStyle: api.defineStyle,
  defineChannel: api.defineChannel,
  callNativeFunction: api.callNativeFunction,
  onNativeEvent: api.onNativeEvent,
  registerViewTransitionClass: api.registerViewTransitionClass,
  LoomPerformance: api.LoomPerformance,
  useScrollSource: api.useScrollSource,
  usePanSource: api.usePanSource,
  useGestureSource: api.useGestureSource,
  usePointerSource: api.usePointerSource,
  useSource: api.useSource,
  createSource: api.createSource,
  defineSourceKind: api.defineSourceKind,
  isNativeValue: api.isNativeValue,
  toSpec: api.toSpec,
  asProp: api.asProp,
  createScrollSource: api.createScrollSource,
  createPanSource: api.createPanSource,
  createGestureSource: api.createGestureSource,
  createPointerSource: api.createPointerSource,
  keyboard: api.keyboard,
  useEnv: api.useEnv,
  paint: api.paint,
  bleed: api.bleed,
  above: api.above,
  group: api.group,
  each: api.each,
  rect: api.rect,
  roundRect: api.roundRect,
  circle: api.circle,
  oval: api.oval,
  line: api.line,
  arc: api.arc,
  warp: api.warp,
  path: api.path,
  text: api.text,
  svg: api.svg,
  linear: api.linear,
  radial: api.radial,
  sweep: api.sweep,
  color: api.color,
  clock: api.clock,
  noise: api.noise,
  size: api.size,
  useTouchSource: api.useTouchSource,
  useMotionSource: api.useMotionSource,
  createTouchSource: api.createTouchSource,
  toImage: api.toImage,
  // LoomList: the list primitive (needs the Loom renderer; stock React Native has no native component for it, and this
  // is null there).
  get LoomList() {
    return listModule();
  },
  // Makes a library component (an image view) bindable in LoomList rows: see LoomListBind.js `registerListAdapter`.
  get registerListAdapter() {
    const bind = listBindModule();
    return bind !== null ? bind.registerListAdapter : null;
  },
  get registerListProcessor() {
    const bind = listBindModule();
    return bind !== null ? bind.registerProcessor : null;
  },
};

// Each is null on stock React Native (runtime/*.js).
function listModule() {
  return require('./runtime/list');
}

function listBindModule() {
  return require('./runtime/listBindOptional');
}
