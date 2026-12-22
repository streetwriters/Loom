/**
 * Signals under React Native's own JS renderer: it cannot bind them, so View and Text read their value and render again
 * when it changes, like React state. Only bundles built with `jsRenderer: 'fabric'` call this.
 */
'use strict';

const {useRef, useSyncExternalStore} = require('react');
const {isSignal, isSignalsUsed, beginTrack} = require('../Renderer/loom/LoomSignals');
const {createRenderTracker} = require('../Renderer/loom/LoomHooks');

const noSubscribe = () => () => {};
// A tracker starts at version 0 too, so a view that starts tracking later has not "changed".
const noVersion = () => 0;

function holds(value) {
  if (Array.isArray(value)) {
    for (let i = 0; i < value.length; i++) {
      if (holds(value[i])) {
        return true;
      }
    }
    return false;
  }
  return isSignal(value);
}

function styleHolds(style) {
  if (Array.isArray(style)) {
    for (let i = 0; i < style.length; i++) {
      if (styleHolds(style[i])) {
        return true;
      }
    }
  } else if (style != null && typeof style === 'object') {
    for (const key in style) {
      if (isSignal(style[key])) {
        return true;
      }
    }
  }
  return false;
}

function holdsSignal(props) {
  for (const key in props) {
    const value = props[key];
    if (key === 'style' ? styleHolds(value) : key === 'children' ? holds(value) : isSignal(value)) {
      return true;
    }
  }
  return false;
}

function plain(value) {
  if (isSignal(value)) {
    return value.value;
  }
  if (Array.isArray(value)) {
    let copy = null;
    for (let i = 0; i < value.length; i++) {
      const item = plain(value[i]);
      if (item !== value[i] && copy === null) {
        copy = value.slice();
      }
      if (copy !== null) {
        copy[i] = item;
      }
    }
    return copy ?? value;
  }
  return value;
}

function plainStyle(style) {
  if (style == null || typeof style !== 'object') {
    return style;
  }
  if (Array.isArray(style)) {
    let copy = null;
    for (let i = 0; i < style.length; i++) {
      const item = plainStyle(style[i]);
      if (item !== style[i] && copy === null) {
        copy = style.slice();
      }
      if (copy !== null) {
        copy[i] = item;
      }
    }
    return copy ?? style;
  }
  let copy = null;
  for (const key in style) {
    const value = style[key];
    const item = isSignal(value) ? value.value : value;
    if (item !== value && copy === null) {
      copy = {...style};
    }
    if (copy !== null) {
      copy[key] = item;
    }
  }
  return copy ?? style;
}

/**
 * `props` with every signal in a prop, a style leaf or the children replaced by its value; the same object when none is.
 * The hooks are the same on every render; a view that has not held a signal tracks nothing.
 */
function useSignalValues(props) {
  const ref = useRef(null);
  if (ref.current === null && (!isSignalsUsed() || !holdsSignal(props))) {
    useSyncExternalStore(noSubscribe, noVersion);
    return props;
  }
  if (ref.current === null) {
    ref.current = createRenderTracker('View/Text', '');
  }
  const tracker = ref.current;
  useSyncExternalStore(tracker.subscribe, tracker.getVersion);
  beginTrack(tracker);
  let out = props;
  for (const key in props) {
    const value = props[key];
    if (value == null || typeof value !== 'object' && typeof value !== 'function') {
      continue;
    }
    const next = key === 'style' ? plainStyle(value) : key === 'children' ? plain(value) : isSignal(value) ? value.value : value;
    if (next !== value) {
      if (out === props) {
        out = {...props};
      }
      out[key] = next;
    }
  }
  tracker.end();
  return out;
}

module.exports = {useSignalValues};
