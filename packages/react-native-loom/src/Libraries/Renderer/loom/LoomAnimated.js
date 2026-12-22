/**
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 *
 * Animated values on any host view, as on `Animated.View`. Each Animated node in a view's props or
 * style becomes a signal that mirrors it, so a JS-driven frame writes the view directly with no React
 * render. An `AnimatedProps` node connects the view, so native-driver animations run as they do on
 * `Animated.View`. Inert until the first `Animated.Value` exists (AnimatedValue.js sets the flag).
 */
'use strict';

const {signal} = require('./LoomSignals');
const {STYLE_ID_KEY} = require('./LoomStyleIds');

let AnimatedNode = null;
let AnimatedProps = null;

function isUsed() {
  return global.__loomAnimatedUsed === true;
}

function isNode(value) {
  if (AnimatedNode === null) {
    AnimatedNode = require('../../Animated/nodes/AnimatedNode').default;
  }
  return value instanceof AnimatedNode;
}

/** Copies `value` with its Animated nodes replaced by signals; returns `value` itself when it has none. */
function replace(value, path, state, depth) {
  if (value === null || typeof value !== 'object') {
    return value;
  }
  if (isNode(value)) {
    let sig = state.previous?.get(value);
    if (sig === undefined) {
      sig = signal(value.__getValue());
    } else {
      // A native animation may have moved it since; a re-render must not show a stale value.
      sig.value = value.__getValue();
    }
    state.signals.set(value, sig);
    state.paths.push(path);
    state.nodes.push(value);
    return sig;
  }
  if (depth > 4 || (!Array.isArray(value) && Object.getPrototypeOf(value) !== Object.prototype)) {
    return value;
  }
  let out = value;
  for (const key in value) {
    const item = value[key];
    if (item === null || typeof item !== 'object') {
      continue;
    }
    const next = replace(item, path + '.' + key, state, depth + 1);
    if (next !== item) {
      if (out === value) {
        out = Array.isArray(value) ? value.slice() : {...value};
      }
      out[key] = next;
    }
  }
  return out;
}

/**
 * Whether an Animated node can drive the prop `key` of a host view: one its view config sends to native (`valid`, the
 * type's validAttributes), never `children` or Loom's metadata. A list's `data` or a `ref` is not looked through.
 */
function isViewProp(key, valid) {
  if (key === 'children' || key === 'loomBind' || key === 'loomProps' || key === 'loomCell') {
    return false;
  }
  return valid == null || valid[key] !== undefined;
}

function holdsInProps(props, valid) {
  if (AnimatedNode === null) {
    AnimatedNode = require('../../Animated/nodes/AnimatedNode').default;
  }
  for (const key in props) {
    const value = props[key];
    if (value !== null && typeof value === 'object' && isViewProp(key, valid) && holds(value, 0)) {
      return true;
    }
  }
  return false;
}

// Set by `proven` on a host element's props: the compiler proved they hold no Animated node (babel/noAnimated.js). It
// points at the props object itself, so a copy (a spread, `cloneElement`) carries no proof.
const PROVEN = Symbol('loomNoAnimated');

/** A host element whose props the compiler proved hold no Animated node: the renderer skips their walk. */
function proven(element) {
  const props = element.props;
  if (typeof element.type === 'string' && Object.isExtensible(props)) {
    Object.defineProperty(props, PROVEN, {value: props});
  }
  return element;
}

// Registered styles (`StyleSheet.create`) already walked and found to hold no Animated node, by ID.
const stillStyles = [];

function holds(value, depth) {
  if (Array.isArray(value)) {
    if (depth > 4) {
      return false;
    }
    for (let i = 0; i < value.length; i++) {
      const item = value[i];
      if (item !== null && typeof item === 'object' && holds(item, depth + 1)) {
        return true;
      }
    }
    return false;
  }
  if (value instanceof AnimatedNode) {
    return true;
  }
  if (depth > 4 || Object.getPrototypeOf(value) !== Object.prototype) {
    return false;
  }
  const id = value[STYLE_ID_KEY];
  if (id !== undefined && stillStyles[id] === true) {
    return false;
  }
  for (const key in value) {
    if (key === 'children') {
      continue;
    }
    const item = value[key];
    if (item !== null && typeof item === 'object' && holds(item, depth + 1)) {
      return true;
    }
  }
  // A deeper walk can stop at the depth limit short of a `transform` entry: not remembered then.
  if (id !== undefined && depth <= 1) {
    stillStyles[id] = true;
  }
  return false;
}

/** Development: whether `props` holds an Animated node, which must not be frozen (it changes as it animates). */
function holdsNode(props) {
  if (!isUsed() || props === null || typeof props !== 'object') {
    return false;
  }
  if (AnimatedNode === null) {
    AnimatedNode = require('../../Animated/nodes/AnimatedNode').default;
  }
  return holds(props, -1);
}

function sameNodes(previous, state) {
  if (previous == null || previous.nodes.length !== state.nodes.length) {
    return false;
  }
  for (let i = 0; i < state.nodes.length; i++) {
    if (previous.nodes[i] !== state.nodes[i] || previous.paths[i] !== state.paths[i]) {
      return false;
    }
  }
  return true;
}

const pendingConnects = [];

/** Resolves the Animated nodes in `props` to signals and keeps the view's `AnimatedProps` in step. */
function resolveAnimated(instance, props) {
  const previous = instance.loomAnimated ?? null;
  const valid = instance.type != null ? instance.type.valid : null;
  if (previous === null && (props[PROVEN] === props || !holdsInProps(props, valid))) {
    return props; // no Animated node in the props: nothing to resolve or allocate
  }
  const state = {previous: previous?.signals, signals: new Map(), paths: [], nodes: []};
  let out = props;
  for (const key in props) {
    if (!isViewProp(key, valid)) {
      continue;
    }
    const value = props[key];
    if (value === null || typeof value !== 'object') {
      continue;
    }
    const next = replace(value, key, state, 0);
    if (next !== value) {
      if (out === props) {
        out = {...props};
      }
      out[key] = next;
    }
  }
  if (state.nodes.length === 0) {
    if (previous !== null) {
      dispose(instance);
    }
    return props;
  }
  if (sameNodes(previous, state)) {
    previous.signals = state.signals;
    return out;
  }
  if (AnimatedProps === null) {
    AnimatedProps = require('../../Animated/nodes/AnimatedProps').default;
  }
  const signals = state.signals;
  const entry = {node: null, signals, paths: state.paths, nodes: state.nodes, tag: instance.nativeTag};
  entry.node = new AnimatedProps(props, () => {
    for (const [node, sig] of entry.signals) {
      sig.value = node.__getValue();
    }
  });
  // The new node attaches before the old one detaches, so a running native animation keeps its graph.
  entry.node.__attach();
  if (previous !== null) {
    previous.node.__detach();
  }
  instance.loomAnimated = entry;
  // Connected once the view is committed, as `Animated.View` does from a layout effect.
  pendingConnects.push(entry);
  return out;
}

/** After a commit: connects the views whose Animated props changed in it. */
function flushConnects() {
  if (pendingConnects.length === 0) {
    return;
  }
  const entries = pendingConnects.splice(0);
  for (let i = 0; i < entries.length; i++) {
    const entry = entries[i];
    if (entry.node !== null) {
      entry.node.setNativeView(entry.tag);
    }
  }
}

function dispose(instance) {
  const entry = instance.loomAnimated;
  if (entry == null) {
    return;
  }
  instance.loomAnimated = null;
  const node = entry.node;
  entry.node = null;
  node.__detach();
}

/** Whether `value` is an Animated node (false until Animated is used). */
function isAnimatedNode(value) {
  return isUsed() && isNode(value);
}

module.exports = {isUsed, isAnimatedNode, holdsNode, resolveAnimated, flushConnects, dispose, proven};
