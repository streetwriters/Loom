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
const {LoomShell} = require('../Renderer/loom/LoomShell');
const {LoomDevOverlay} = require('../Renderer/loom/LoomDevOverlay');
const {measureText} = require('../Renderer/loom/LoomMeasureText');
const {defineProp, defineStyle, defineChannel} = require('../Renderer/loom/LoomApi');
const {LoomPerformance} = require('../Renderer/loom/LoomPerformance');
const Sources = require('../Renderer/loom/LoomSources');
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
  measureText,
  defineProp,
  defineStyle,
  defineChannel,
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
  linkSource: Sources.linkSource,
  createScrollSource: Sources.createScrollSource,
  createPanSource: Sources.createPanSource,
  createGestureSource: Sources.createGestureSource,
  createPointerSource: Sources.createPointerSource,
  keyboard: Sources.keyboard,
  useEnv: Sources.useEnv,
  noise: Sources.noise,
};
