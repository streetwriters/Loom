/**
 * The runtime half of the compile-time fold (`react-native-loom/babel`, feature `fold`). The Babel plugin hoists one
 * descriptor per host tree to module scope (`define`) and replaces the JSX with `block(descriptor, ...)`: one
 * `LoomBlock` element holding a flat array of the dynamic values and the holes (components and expressions), with
 * the static props already inside the descriptor. Nothing is analysed at runtime.
 *
 * A descriptor is `[name, props, children, needsHandle, host, bound, kind, component]` per node (see LoomBlock.js
 * `defineBlock`): a prop value is `s(n)` for the n-th dynamic value, a child is a node, `h(k)` for the k-th hole or a
 * string. `kind` is 1 for a Text and 2 for a component the plugin could not type; `component` is the index of the
 * node's component in the module's `types` (a native component, or that component), read at the first render
 * (`bindTypes`): a string there is a native component and the node one of the tree's host nodes, anything else is
 * rendered as an element at the node's place, like a hole (`placeComponents`).
 *
 * Without the Loom JS renderer, or with `jsFold` off, `block` builds the host elements the JSX would have made,
 * so the same compiled code runs under every renderer. It does the same for good when the module's `View` or `Text`
 * is not React Native's: another Babel plugin replaced it with its own component (Unistyles links styled views
 * through its View), which must render.
 */
'use strict';

const real = require('react/jsx-runtime');
const {defineBlock, slot, signalSlot, textSlot, hole, isSlotValue, setTextMapper} = require('./LoomBlock');
const JsxRuntime = require('./LoomJsxRuntime');
const {isSignal} = require('./LoomSignals');
const Devtools = __DEV__ ? require('./LoomDevtools') : null;

// Fold counters, read by LoomPerformance.foldStats(): trees compiled and used, then renders folded or not (and why).
let statTrees = 0;
let statFolded = 0;
let statUnfoldedComponent = 0;
let statUnfoldedOff = 0;
let statUnfoldedText = 0;

function foldStats() {
  return {
    trees: statTrees,
    folded: statFolded,
    unfolded: statUnfoldedComponent + statUnfoldedOff + statUnfoldedText,
    unfoldedByReason: {component: statUnfoldedComponent, folding: statUnfoldedOff, text: statUnfoldedText},
  };
}

let nextId = 1;
let View = null;
let Text = null;
let NativeView = null;
let Pressable = null;

/**
 * The module-level descriptor of one tree; `spec` is the node array the plugin writes. Besides the block's own
 * description it records the indices of the text slots whose value the plugin could not type (`textValues`) and the
 * holes that sit inside a Text (`textHoles`: they get the text host context).
 */
function define(spec, types, place) {
  const desc = defineBlock(spec);
  desc.types = types; // `() => [View, Text]` as the module names them; undefined when nothing is checked
  desc.view = null; // the components an unfolded render uses, set at the first render
  desc.text = null;
  desc.unfold = false; // a component is not React Native's: the tree always renders unfolded
  desc.viewHost = null; // `loomHost` of a replaced View / Text (below): what the tree's nodes run instead of unfolding
  desc.textHost = null;
  desc.place = place; // development: file:line of the tree
  desc.type = 'LoomBlock:' + nextId++;
  desc.ready = false;
  desc.textValues = [];
  desc.textHoles = [];
  desc.hasText = false;
  desc.holeCount = 0; // the plugin's holes; the components that are not native come after them
  desc.typed = []; // {node, parent, at}: the nodes whose component is read at the first render
  desc.components = null; // {hole, type, props}: those that are not native
  if (spec[7] !== undefined) {
    desc.typed.push({node: spec, parent: null, at: -1});
  }
  scan(spec, desc, false);
  return desc;
}

function scan(node, desc, inText) {
  const isText = node[6] === 1;
  desc.hasText = desc.hasText || isText;
  const children = node[2];
  for (let i = 0; i < children.length; i++) {
    const child = children[i];
    if (Array.isArray(child)) {
      if (child[7] !== undefined) {
        desc.typed.push({node: child, parent: node, at: i});
      }
      scan(child, desc, isText);
    } else if (isSlotValue(child)) {
      if (child.text) {
        desc.textValues.push(child.index);
      }
    } else if (typeof child === 'object') {
      desc.holeCount = Math.max(desc.holeCount, child.hole + 1);
      if (isText) {
        desc.textHoles.push(child.hole);
      }
    }
  }
}

function load() {
  View = require('../../Components/View/View').default;
  NativeView = require('../../Components/View/ViewNativeComponent').default;
  Text = require('../../Text/Text').default;
  Pressable = require('../../Components/Pressable/Pressable').default;
}

function bindHost(node) {
  // The host type an unfolded render passes for the node: what its snapshot record carries.
  node[4] = node[6] === 1 ? 'LoomText' : typeof node[8] === 'string' ? node[8] : NativeView;
  const children = node[2];
  for (let i = 0; i < children.length; i++) {
    if (Array.isArray(children[i])) {
      bindHost(children[i]);
    }
  }
}

/** Once per tree: the components the module names, and whether both are React Native's. */
let adaptersLoaded = false;

function bindTypes(desc) {
  if (!adaptersLoaded) {
    adaptersLoaded = true;
    // The JavaScript adapters of the libraries installed (adapters/js.json): they put `loomHost` on a library's components.
    require('react-native-loom/js-adapters');
  }
  if (View === null) {
    load();
  }
  const named = desc.types === undefined ? undefined : desc.types();
  desc.view = named === undefined || named[0] === undefined ? View : named[0];
  desc.text = named === undefined || named[1] === undefined ? Text : named[1];
  // A replaced View or Text that carries `loomHost` (a function a library puts on its component, called with a node's
  // props and `{ref, read}` and returning the ref callback it would pass to the host) keeps the tree folded: the block
  // runs it for the nodes of that type. Without it, the library's own component renders the tree unfolded.
  desc.viewHost = desc.view !== View && typeof desc.view.loomHost === 'function' ? desc.view.loomHost : null;
  desc.textHost = desc.text !== Text && typeof desc.text.loomHost === 'function' ? desc.text.loomHost : null;
  desc.unfold = (desc.view !== View && desc.viewHost === null) || (desc.text !== Text && desc.textHost === null);
  if (__DEV__ && desc.unfold) {
    Devtools.foldCompileFallback('View or Text is replaced by another module', desc.place);
  }
  const typed = desc.typed;
  for (let i = 0; i < typed.length; i++) {
    const {node, parent, at} = typed[i];
    const component = named === undefined ? undefined : named[node[7]];
    node[7] = undefined; // read once: a joined tree that copies the node finds it resolved
    if (node[6] === 4) {
      // A Pressable: a View node whose props its host function makes (Pressable `loomHost`). Another module's
      // Pressable renders as it is.
      node[8] = component;
      if (component !== Pressable) {
        desc.unfold = true;
        if (__DEV__) {
          Devtools.foldCompileFallback('Pressable is replaced by another module', desc.place);
        }
      }
    } else if (typeof component === 'string') {
      // A native component (what `requireNativeComponent` returns): a host node of the tree, of that view config.
      node[0] = component;
      node[6] = 0;
      node[8] = component;
    } else if (node[6] === 2) {
      if (desc.components === null) {
        desc.components = [];
      }
      const index = desc.holeCount++;
      parent[2][at] = hole(index);
      desc.components.push({hole: index, type: component, props: node[1]});
    } else {
      // The plugin read a native component with children, which the module no longer names: render it as it is.
      node[8] = component;
      desc.unfold = true;
      if (__DEV__) {
        Devtools.foldCompileFallback('a native component is not native at runtime', desc.place);
      }
    }
  }
  desc.typed = none;
}

/**
 * The elements of the components that are not native, at their holes: `holes` is the plugin's fresh array (or null
 * when it has none), so it takes them in place.
 */
function placeComponents(desc, values, holes) {
  const components = desc.components;
  const all = holes === null || holes === undefined ? new Array(desc.holeCount) : holes;
  for (let i = 0; i < components.length; i++) {
    const component = components[i];
    const own = component.props;
    const props = {};
    for (const name in own) {
      props[name] = isSlotValue(own[name]) ? values[own[name].index] : own[name];
    }
    all[component.hole] = JsxRuntime.jsx(component.type, props, undefined);
  }
  return all;
}

/** The element of a hole-less or holey tree, as the JSX would have made it: `jsx` for one child, `jsxs` for a list. */
function interpret(desc, node, values, holes, key) {
  const props = {};
  const own = node[1];
  for (const name in own) {
    props[name] = isSlotValue(own[name]) ? values[own[name].index] : own[name];
  }
  const type = node[6] === 1 ? desc.text : node[8] !== undefined ? node[8] : desc.view;
  const kids = node[2];
  if (kids.length === 0) {
    return JsxRuntime.jsx(type, props, key);
  }
  const children = new Array(kids.length);
  for (let i = 0; i < kids.length; i++) {
    const kid = kids[i];
    children[i] = Array.isArray(kid) ? interpret(desc, kid, values, holes, undefined) : typeof kid === 'string' ? kid : isSlotValue(kid) ? values[kid.index] : holes[kid.hole];
  }
  if (children.length === 1) {
    props.children = children[0];
    return JsxRuntime.jsx(type, props, key);
  }
  props.children = children;
  return JsxRuntime.jsxs(type, props, key);
}

/**
 * The text slots the plugin could not type hold a string or a number (the block writes it), nothing (written as an
 * empty text), a signal (the block binds the text to it), or, rarely, an element or an array: those render unfolded
 * this time. Returns whether the values can go to the block; numbers and nothing become strings, in place (the
 * plugin's array is fresh).
 */
function normalizeText(desc, values) {
  const indices = desc.textValues;
  for (let i = 0; i < indices.length; i++) {
    const value = values[indices[i]];
    if (typeof value === 'object' && value !== null && !isSignal(value)) {
      return false;
    }
  }
  for (let i = 0; i < indices.length; i++) {
    const value = values[indices[i]];
    if (typeof value !== 'string' && !(typeof value === 'object' && value !== null)) {
      values[indices[i]] = value == null || typeof value === 'boolean' ? '' : '' + value;
    }
  }
  return true;
}

const none = Object.freeze([]);

/** Once per tree: the text mapper and the host types an element render would use. */
function prepare(desc) {
  if (desc.hasText) {
    const Text = require('../../Text/Text');
    setTextMapper(Text.loomBlockTextProps, Text.loomBlockTextStyle);
  }
  bindHost(desc.spec);
  desc.ready = true;
  statTrees++;
  if (__DEV__) {
    Devtools.foldCompiled(desc.type, desc.place);
  }
}

/** The element for one render of a compiled tree. `holes` is null when the tree has none. */
function block(desc, key, values, holes) {
  if (desc.view === null) {
    bindTypes(desc);
  }
  if (desc.components !== null) {
    holes = placeComponents(desc, values, holes);
  }
  if (desc.unfold || !JsxRuntime.isFolding()) {
    if (desc.unfold) {
      statUnfoldedComponent++;
    } else {
      statUnfoldedOff++;
    }
    if (__DEV__) {
      Devtools.foldUnfolded();
    }
    return interpret(desc, desc.spec, values, holes, key);
  }
  if (!desc.ready) {
    prepare(desc);
  }
  if (desc.textValues.length !== 0 && !normalizeText(desc, values)) {
    statUnfoldedText++;
    if (__DEV__) {
      Devtools.foldUnfolded();
    }
    return interpret(desc, desc.spec, values, holes, key);
  }
  statFolded++;
  for (let i = 0; i < desc.textHoles.length; i++) {
    const at = desc.textHoles[i];
    holes[at] = real.jsx('LoomTextSlot', {children: holes[at]}); // the text host context for what the hole holds
  }
  // `h` is the holes the element was made with: a clone that gives it other children differs from it (`plainViewOf`).
  return holes === null ? real.jsx(desc.type, {desc, v: values, h: null}, key) : real.jsxs(desc.type, {desc, v: values, h: holes, children: holes}, key);
}

/** Development: the plugin could not compile a tree, which stays unfolded (reported once, with the place). */
function fallback(reason, place) {
  if (__DEV__) {
    Devtools.foldCompileFallback(reason, place);
  }
}

module.exports = {define, block, fallback, foldStats, proven: require('./LoomAnimated').proven, s: slot, ss: signalSlot, x: textSlot, h: hole, none, paintConst: (value, encoding) => require('./LoomPaint').constant(value, encoding), paintProgram: (value, encoding) => require('./LoomPaint').program(value, encoding)};
