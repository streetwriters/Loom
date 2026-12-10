/**
 * The public Loom API for apps on the Loom JS renderer.
 *
 *   import {useLoomSignal, signal} from 'react-native/Libraries/Loom';
 *
 * Everything here lives in the renderer's own modules, so an app and the renderer share one signal graph.
 */
'use strict';

const {
  IS_SIGNAL,
  signal,
  computed,
  effect,
  batch,
  untracked,
  isSignal,
  isSignalsUsed,
  derive,
  read,
  noteCompiled,
} = require('../Renderer/loom/LoomSignals');
const {createStore, isStore, snapshot, setKey, deleteKey} = require('../Renderer/loom/LoomStore');
const {loomComponent} = require('../Renderer/loom/LoomComponent');
const Snapshot = require('../Renderer/loom/LoomSnapshot');
const {LoomShell} = require('../Renderer/loom/LoomShell');
const {LoomSnapshotSplash} = require('../Renderer/loom/LoomSnapshotSplash');
const LoomScreenSnapshot = require('./LoomScreenSnapshot');
const LoomScreenPrerender = require('./LoomScreenPrerender');
const {LoomDevOverlay} = require('../Renderer/loom/LoomDevOverlay');
const {measureText} = require('../Renderer/loom/LoomMeasureText');
const {defineProp, defineStyle, defineChannel, callNativeFunction, onNativeEvent} = require('../Renderer/loom/LoomExtensions');
const {registerViewTransitionClass} = require('../Renderer/loom/LoomViewTransition');
const {LoomPerformance} = require('../Renderer/loom/LoomPerformance');
const Sources = require('../Renderer/loom/LoomSources');
const Paint = require('../Renderer/loom/LoomPaint');
const {svg} = require('../Renderer/loom/LoomPaintSvg');
const React = require('react');

/** A scroll offset source for this component's lifetime: pass it to a ScrollView as `onScroll`. */
function useScrollSource() {
  const ref = React.useRef(null);
  if (ref.current === null) {
    ref.current = Sources.createScrollSource();
  }
  return ref.current;
}

/** `createSource(name, channels)` for this component's lifetime. */
function useSource(name, channels) {
  const ref = React.useRef(null);
  if (ref.current === null || ref.current.name !== name) {
    ref.current = Sources.createSource(name, channels);
  }
  return ref.current;
}

/**
 * A kind of per-view source for a native library (`loom::SourceKind` in C++). Returns the kind with `create()` and a
 * `use()` hook for a source for the component's lifetime; the source goes in the kind's `prop` of a view.
 */
function defineSourceKind(name, options) {
  const kind = Sources.defineSourceKind(name, options);
  return {
    ...kind,
    use() {
      const ref = React.useRef(null);
      if (ref.current === null) {
        ref.current = kind.create();
      }
      return ref.current;
    },
  };
}

/** A pan source for this component's lifetime: pass it to a View as `onTouchStart`. */
function usePanSource(options) {
  const ref = React.useRef(null);
  if (ref.current === null) {
    ref.current = Sources.createPanSource(options);
  }
  return ref.current;
}

/** A gesture source (pinch, rotation, press) for this component's lifetime: pass it to a View as `onTouchStart`. */
function useGestureSource(options) {
  const ref = React.useRef(null);
  if (ref.current === null) {
    ref.current = Sources.createGestureSource(options);
  }
  return ref.current;
}

/** A pointer source (mouse, trackpad, stylus hover) for this component's lifetime: pass it to a View as `onPointerMove`. */
function usePointerSource() {
  const ref = React.useRef(null);
  if (ref.current === null) {
    ref.current = Sources.createPointerSource();
  }
  return ref.current;
}

/** The touch on the View that holds a `paint`: its position, velocity, taps and trail, as native values. */
function useTouchSource() {
  const ref = React.useRef(null);
  if (ref.current === null) {
    ref.current = Paint.createTouchSource();
  }
  return ref.current;
}

/** Gravity, rotation rate and shake as native values; the sensors run while a style, a watch or a `paint` reads them. */
function useMotionSource() {
  const ref = React.useRef(null);
  if (ref.current === null) {
    ref.current = Paint.createMotionSource();
  }
  return ref.current;
}

// Development only: the event stream the DevTools panel and the overlay read. Production bundles drop it.
const LoomDevtools = __DEV__ ? require('../Renderer/loom/LoomDevtools') : null;
const {
  useLayout,
  useLoomSignal,
  useLoomState,
  useLoomComputed,
  useLoomEffect,
  useLoomLayoutEffect,
  useLoomMount,
  useLoomStore,
  useLoomTrack,
} = require('../Renderer/loom/LoomHooks');

/**
 * What code compiled by react-native-loom/babel (the `reactive` feature) calls. Not an API for apps: the compiler
 * writes these calls, and their shape may change with it.
 */
const __loom = {
  derive,
  read,
  snapshot,
  track: useLoomTrack,
  report: (file, entries) => {
    if (__DEV__) {
      noteCompiled(entries);
      LoomDevtools.reactiveCompiled(file, entries);
    }
  },
};

const DEFAULT_DELAY = 500;

/**
 * `<LoomSnapshot route="home">`: captures the screen under `route` once, `delay` ms after it mounts; the next
 * launch of that route replays it, with every `LoomShell` in it shown as placeholders. Renders its children
 * and no view of its own. The methods are the imperative API.
 */
function LoomSnapshot(props) {
  const {route, delay, sensitive, maxAgeMs} = props;
  React.useEffect(() => {
    const timer = setTimeout(() => Snapshot.capture(route, {sensitive, maxAgeMs}), delay !== undefined ? delay : DEFAULT_DELAY);
    return () => clearTimeout(timer);
  }, [route, delay, sensitive, maxAgeMs]);
  return props.children !== undefined ? props.children : null;
}
LoomSnapshot.capture = Snapshot.capture;
LoomSnapshot.disable = Snapshot.disable;
LoomSnapshot.clearAll = Snapshot.clearAll;
LoomSnapshot.setVariant = Snapshot.setVariant;
LoomSnapshot.invalidate = Snapshot.invalidate;
LoomSnapshot.status = Snapshot.status;
LoomSnapshot.isHydrating = Snapshot.isHydrating;
LoomSnapshot.isReplayed = Snapshot.isReplayed;

module.exports = {
  IS_SIGNAL,
  signal,
  computed,
  effect,
  batch,
  untracked,
  isSignal,
  isSignalsUsed,
  createStore,
  isStore,
  snapshot,
  setKey,
  deleteKey,
  useLayout,
  useLoomSignal,
  useLoomState,
  useLoomComputed,
  useLoomEffect,
  useLoomLayoutEffect,
  useLoomMount,
  useLoomStore,
  __loom,
  loomComponent,
  LoomShell,
  LoomDevOverlay,
  LoomDevtools,
  LoomSnapshot,
  LoomSnapshotSplash,
  LoomScreenSnapshot,
  LoomScreenPrerender,
  measureText,
  defineProp,
  defineStyle,
  defineChannel,
  callNativeFunction,
  onNativeEvent,
  registerViewTransitionClass,
  LoomPerformance,
  useScrollSource,
  usePanSource,
  useGestureSource,
  usePointerSource,
  useSource,
  createSource: Sources.createSource,
  defineSourceKind,
  isNativeValue: Sources.isNativeValue,
  toSpec: Sources.toSpec,
  asProp: Sources.asProp,
  createScrollSource: Sources.createScrollSource,
  createPanSource: Sources.createPanSource,
  createGestureSource: Sources.createGestureSource,
  createPointerSource: Sources.createPointerSource,
  keyboard: Sources.keyboard,
  useEnv: Sources.useEnv,
  paint: Paint.paint,
  bleed: Paint.bleed,
  above: Paint.above,
  group: Paint.group,
  each: Paint.each,
  rect: Paint.rect,
  roundRect: Paint.roundRect,
  circle: Paint.circle,
  oval: Paint.oval,
  line: Paint.line,
  arc: Paint.arc,
  warp: Paint.warp,
  path: Paint.path,
  text: Paint.text,
  svg,
  linear: Paint.linear,
  radial: Paint.radial,
  sweep: Paint.sweep,
  color: Paint.color,
  clock: Paint.clock,
  noise: Paint.noise,
  size: Paint.size,
  useTouchSource,
  useMotionSource,
  createTouchSource: Paint.createTouchSource,
  toImage: Paint.toImage,
};
