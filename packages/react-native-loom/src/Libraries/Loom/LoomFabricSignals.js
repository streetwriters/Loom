/**
 * Signals under React Native's own JS renderer: it cannot bind them, so View and Text read their value and render again
 * when it changes, like React state. Only bundles built with `jsRenderer: 'fabric'` call this.
 */
'use strict';

const {isSignal} = require('../Renderer/loom/LoomSignals');
const {useLoomTrack} = require('../Renderer/loom/LoomHooks');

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

/** `props` with every signal in a prop, a style leaf or the children replaced by its value; the same object when none is. */
function useSignalValues(props) {
  const tracker = useLoomTrack('View/Text', '');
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
