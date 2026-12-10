/**
 * Extensions: props and style keys a library adds to React Native's host components (`defineProp`, `defineStyle`).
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
const styleKeys = Object.create(null);
const listeners = new Set();
let version = 0;

/** The attribute config for a definition: React Native's `true` when it has no options. */
function configOf(name, options) {
  if (options == null || typeof options !== 'object') {
    return true;
  }
  const {process, diff, expand, cache} = options;
  if (process != null && typeof process !== 'function') {
    throw new TypeError(`Loom: the "process" of "${name}" must be a function.`);
  }
  if (expand != null && typeof expand !== 'function') {
    throw new TypeError(`Loom: the "expand" of "${name}" must be a function.`);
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
  }
  return config;
}

function matches(targets, typeName) {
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
 * returns the props and style keys the value stands for; they sit under the props the element sets itself.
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
  version++;
  listeners.forEach(listener => listener('style', {name, config: styleKeys[name]}));
}

/** Adds the props that target `typeName` to its `validAttributes`; the base config's own entries stay when not overridden. */
function extend(typeName, valid) {
  props.forEach(entry => {
    if (matches(entry.targets, typeName)) {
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
 * A channel of ordered messages to a native extension (`Extension::messageChannel`). Returns the function that sends
 * one: `send(tag, numbers, values)`, where `tag` is a node's tag (or 0), `numbers` are numbers and `values` any values
 * Loom can pass natively. Messages travel with the next commit.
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
  return function send(tag, numbers = [], values = []) {
    Buffer.writeChannel(id, tag, numbers, values);
    Buffer.queueFlush();
  };
}

/** Calls a function a native extension defined with `Extension::callableFromJs`, and returns its result. */
function callNativeFunction(name, ...args) {
  const call = global.nativeFabricUIManager?.loomCall;
  if (typeof call !== 'function') {
    throw new Error('Loom: callNativeFunction needs the Loom renderer.');
  }
  return call(name, args);
}

const nativeEventHandlers = new Map();

/** Runs `handler(...args)` when a native extension calls `loom::emitToJs(name, args)`. Returns a function that stops it. */
function onNativeEvent(name, handler) {
  let handlers = nativeEventHandlers.get(name);
  if (handlers === undefined) {
    handlers = new Set();
    nativeEventHandlers.set(name, handlers);
  }
  handlers.add(handler);
  global.__loomNativeEvent = (eventName, args) => {
    const set = nativeEventHandlers.get(eventName);
    if (set !== undefined) {
      for (const fn of [...set]) {
        fn(...args);
      }
    }
  };
  return () => {
    handlers.delete(handler);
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
  callNativeFunction,
  onNativeEvent,
  extend,
  onDefine,
  matches,
  env,
  styleKeys,
  isEmpty: () => props.size === 0 && version === 0,
  GROUPS,
};
