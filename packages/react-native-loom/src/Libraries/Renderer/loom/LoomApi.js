/**
 * The Loom API in JavaScript: props and style keys a library adds to React Native's host components (`defineProp`, `defineStyle`).
 *
 * A definition is an attribute config in React Native's own form (`{process, diff}`) plus `expand`, which turns the
 * prop's value into other props and style keys. The commit buffer writer resolves a name through the type's
 * `validAttributes`, so a defined prop is added there, to the view configs of the host types it targets.
 */
'use strict';

/** The host type names each short target stands for; any other target is a host type name itself. */
const GROUPS = {
  host: null,
  View: ['RCTView'],
  Text: ['RCTText', 'RCTVirtualText'],
  Image: ['RCTImageView'],
  ScrollView: ['RCTScrollView', 'RCTScrollContentView', 'AndroidHorizontalScrollView'],
  TextInput: ['AndroidTextInput', 'RCTSinglelineTextInputView', 'RCTMultilineTextInputView'],
};

const props = new Map();
/** The configs with a callback a library gave (`process`, `diff`, `expand`), and whether any prop or style key has one. */
const callbacks = new WeakSet();
/** The names of the props and style keys with such a callback, and a version that changes when one is added (`LoomBuffer.checkProps`). */
const check = {version: 0, props: [], styles: []};
const styleKeys = Object.create(null);
const listeners = new Set();
let version = 0;

/** The attribute config for a definition: React Native's `true` when it has no options. */
function configOf(name, options) {
  if (options == null || typeof options !== 'object') {
    return true;
  }
  const {process, diff, expand, cache, precedence} = options;
  if (process != null && typeof process !== 'function') {
    throw new TypeError(`Loom: the "process" of "${name}" must be a function.`);
  }
  if (expand != null && typeof expand !== 'function') {
    throw new TypeError(`Loom: the "expand" of "${name}" must be a function.`);
  }
  if (precedence != null && precedence !== 'below' && precedence !== 'above') {
    throw new TypeError(`Loom: the "precedence" of "${name}" must be 'below' or 'above'.`);
  }
  if (process == null && diff == null && expand == null) {
    return true;
  }
  const config = {};
  if (process != null) {
    config.process = process;
  }
  if (diff != null) {
    config.diff = diff;
  }
  if (expand != null) {
    config.expand = expand;
    config.cache = cache !== false;
    config.above = precedence === 'above';
  }
  callbacks.add(config);
  return config;
}

function matchesName(targets, typeName) {
  for (let i = 0; i < targets.length; i++) {
    const group = GROUPS[targets[i]];
    if (group === null) {
      return true;
    }
    if (group === undefined ? targets[i] === typeName : group.includes(typeName)) {
      return true;
    }
  }
  return false;
}

/** True when `targets` take in a host type, by its name or by the native view it mounts as (`uiViewClassName`). */
function matches(targets, typeName, host) {
  return matchesName(targets, typeName) || (host !== undefined && host !== typeName && matchesName(targets, host));
}

function targetsOf(name, on) {
  const targets = on == null ? ['host'] : Array.isArray(on) ? on : [on];
  for (let i = 0; i < targets.length; i++) {
    if (typeof targets[i] !== 'string') {
      throw new TypeError(`Loom: the "on" of "${name}" must be a host type name or a list of them.`);
    }
  }
  return targets;
}

/**
 * Adds a prop to React Native's host components, and its type to the props of `react-native-loom/props`.
 *
 *   defineProp('css', {on: 'host', expand: css => ({backgroundColor: css.bg})});
 *
 * `on` is `'host'` (every host component, the default), `'View'`, `'Text'`, `'Image'`, `'ScrollView'`, `'TextInput'`,
 * a host type name, or a list of them. `process` and `diff` are React Native's attribute options. `expand(value, env)`
 * returns the props and style keys the value stands for. Its style keys are a style layer under the element's `style`
 * (`precedence: 'below'`, the default) or over it (`precedence: 'above'`); its other props sit under the props the
 * element sets itself.
 * Defining a name twice is an error unless the second one has `takesOver: true`: it then takes the prop over, and
 * the app that installed both libraries owns the choice.
 */
function defineProp(name, options) {
  if (typeof name !== 'string' || name === '' || name === 'style' || name === 'children') {
    throw new TypeError('Loom: defineProp takes a prop name.');
  }
  const targets = targetsOf(name, options != null ? options.on : null);
  const existing = props.get(name);
  if (existing !== undefined && !(options != null && options.takesOver === true)) {
    throw new Error(
      `Loom: the prop "${name}" is already defined. Pass {takesOver: true} to take it over.`,
    );
  }
  const entry = {name, targets, config: configOf(name, options)};
  props.set(name, entry);
  if (callbacks.has(entry.config)) {
    if (!check.props.includes(name)) {
      check.props.push(name);
    }
    check.version++;
  }
  version++;
  listeners.forEach(listener => listener('prop', entry));
}

/**
 * Adds a key to the style object of every host component.
 *
 *   defineStyle('glow', {process: processColor});
 *   defineStyle('size', {expand: size => ({width: size, height: size})});
 */
function defineStyle(name, options) {
  if (typeof name !== 'string' || name === '') {
    throw new TypeError('Loom: defineStyle takes a style key.');
  }
  if (styleKeys[name] !== undefined && !(options != null && options.takesOver === true)) {
    throw new Error(
      `Loom: the style key "${name}" is already defined. Pass {takesOver: true} to take it over.`,
    );
  }
  styleKeys[name] = configOf(name, options);
  if (callbacks.has(styleKeys[name])) {
    if (!check.styles.includes(name)) {
      check.styles.push(name);
    }
    check.version++;
  }
  version++;
  listeners.forEach(listener => listener('style', {name, config: styleKeys[name]}));
}

/** Adds the props that target `typeName` to its `validAttributes`; the base config's own entries stay when not overridden. */
function extend(typeName, valid, host) {
  props.forEach(entry => {
    if (matches(entry.targets, typeName, host)) {
      valid[entry.name] = entry.config;
    }
  });
}

/** Calls `listener(kind, entry)` for each later definition; returns its unsubscribe. */
function onDefine(listener) {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

/**
 * A channel of ordered messages to a native library (`loom::Api::defineChannel`). Returns the function that sends
 * one: `send(target, numbers, values)`, where `target` is a host view's ref, a node's tag or 0, `numbers` are numbers and
 * `values` any values Loom can pass natively. Messages travel with the next commit: of the ref's own surface, or, for a
 * tag, of the surface that commits next.
 *
 *   const scrollTo = defineChannel('acme.pager.scrollTo');
 *   scrollTo(tag, [page], []);
 */
function defineChannel(name) {
  if (typeof name !== 'string' || name === '') {
    throw new TypeError('Loom: defineChannel takes a channel name.');
  }
  const Buffer = require('./LoomBuffer');
  const id = Buffer.defineChannel(name);
  return function send(target, numbers = [], values = []) {
    let tag = target;
    if (target !== null && typeof target === 'object') {
      tag = target.__nativeTag;
      const handle = target.__internalInstanceHandle;
      const container = handle != null && handle.stateNode != null ? handle.stateNode.container : undefined;
      if (container != null) {
        Buffer.switchRoot(typeof container === 'number' ? container : container.containerTag);
      }
    }
    Buffer.writeChannel(id, tag, numbers, values);
    Buffer.queueFlush();
  };
}

/** The environment `expand` may read: each field is read when asked for. */
const env = {
  get colorScheme() {
    return require('../../Utilities/Appearance').getColorScheme() ?? 'light';
  },
  get fontScale() {
    return require('../../Utilities/PixelRatio').default.getFontScale();
  },
  get window() {
    return require('../../Utilities/Dimensions').default.get('window');
  },
};

module.exports = {
  defineProp,
  defineStyle,
  defineChannel,
  extend,
  onDefine,
  matches,
  env,
  styleKeys,
  isEmpty: () => props.size === 0 && version === 0,
  callbacks,
  check,
  GROUPS,
};
