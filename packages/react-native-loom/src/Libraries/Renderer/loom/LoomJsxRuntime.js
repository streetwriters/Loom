/**
 * W1: elides the wrapper fibers of RN's `View` and `Text`. The Metro integration routes `react/jsx-runtime`
 * here; every element goes to the real runtime, except a `View` or `Text` element whose props the component
 * would turn into native props (`loomHostViewProps` / `loomHostTextProps`, next to the components), which
 * becomes the host element directly: one fiber instead of a ForwardRef or function component plus the host
 * component. The ref goes to the host element and yields the same public instance. Active with the Loom JS
 * renderer.
 */
'use strict';

const real = require('react/jsx-runtime');
const LoomSelect = require('./LoomSelect');
const {isSignal, isSignalsUsed, notePassedTo} = require('./LoomSignals');
const LoomStore = require('./LoomStore');

// The props `View.js` rewrites (its VIEW_OWN_PROPS): a View with any of them keeps its wrapper.
const VIEW_OWN_PROPS = {
  'accessibilityState': true,
  'accessibilityValue': true,
  'aria-busy': true,
  'aria-checked': true,
  'aria-disabled': true,
  'aria-expanded': true,
  'aria-hidden': true,
  'aria-label': true,
  'aria-labelledby': true,
  'aria-live': true,
  'aria-selected': true,
  'aria-valuemax': true,
  'aria-valuemin': true,
  'aria-valuenow': true,
  'aria-valuetext': true,
  'id': true,
  'tabIndex': true,
};

let View = null;
let NativeView = null;
let Text = null;
let hostTextProps = null;
let hostViewProps = null;
// Valid only with the Loom JS renderer (a host type the Fabric renderer does not know must never reach it).
// Decided once the native binding exists, then cached.
let enabled = null;
// `jsFold`: host-only subtrees the Babel plugin compiled (`react-native-loom/babel`, LoomBlockRuntime.js) become one
// block fiber. Only the compiler folds: a tree it cannot decide stays plain elements.
let folding = false;
function isEnabled() {
  if (enabled === null) {
    const native = global.nativeFabricUIManager;
    if (native == null) {
      return false;
    }
    enabled = LoomSelect.isEnabled();
    folding = enabled && native.loomSettings != null && native.loomSettings.jsFold === true;
  }
  return enabled;
}

/**
 * Replaces a signal child with the host element that renders it (`LoomSignalText`, LoomBind.js), so
 * a value change is one text op and never a render. Inert until an app creates its first signal.
 */
function bindChildren(children) {
  if (Array.isArray(children)) {
    let copy = null;
    for (let i = 0; i < children.length; i++) {
      if (isSignal(children[i])) {
        if (copy === null) {
          copy = children.slice();
        }
        copy[i] = real.jsx('LoomSignalText', {signal: children[i]}, undefined);
      }
    }
    return copy === null ? children : copy;
  }
  if (isSignal(children)) {
    return real.jsx('LoomSignalText', {signal: children}, undefined);
  }
  return children;
}

/** Development only: remembers which component Loom state went to as a prop, for the untracked-read error. */
function noteSignalProps(type, props) {
  for (const name in props) {
    const value = props[name];
    if (isSignal(value)) {
      notePassedTo(value, type.displayName || type.name || 'Anonymous');
    } else if (LoomStore.isStore(value)) {
      LoomStore.notePassedTo(value, type.displayName || type.name || 'Anonymous');
    }
  }
}

const warnedNativeStores = new Set();

/**
 * Development only: a store part given to a native view. Its props are read when the view is committed, outside any
 * render, so nothing would update it: the compiler snapshots what it can see, and this catches the rest.
 */
function checkNativeStoreProps(type, props) {
  for (const name in props) {
    if (name !== 'children' && LoomStore.isStore(props[name]) && !warnedNativeStores.has(type + '.' + name)) {
      warnedNativeStores.add(type + '.' + name);
      console.error(
        'Loom: a store was passed to the `' + name + '` prop of the native view <' + type + '>. A native view reads ' +
          'its props when it is committed, so it would not update when the store changes. Pass snapshot(value), or ' +
          'the fields it needs.',
      );
    }
  }
}

/** Loads the modules the elision needs; only with the Loom JS renderer, so the Fabric arm never reads them. */
function load() {
  View = require('../../Components/View/View').default;
  const ViewModule = require('../../Components/View/View');
  hostViewProps = ViewModule.loomHostViewProps;
  NativeView = require('../../Components/View/ViewNativeComponent').default;
  // Evaluating these registers the host components' view configs, which the elided paths no longer touch.
  const TextNative = require('../../Text/TextNativeComponent');
  TextNative.NativeText; // eslint-disable-line no-unused-expressions
  TextNative.NativeVirtualText; // eslint-disable-line no-unused-expressions
  const TextModule = require('../../Text/Text');
  Text = TextModule.default;
  hostTextProps = TextModule.loomHostTextProps;
}

/**
 * Elements of a block's type made outside the block (a clone with new children, a copy of its props): the plain view of
 * the block's root when the children are not its holes (LoomBlock `plainViewOf`).
 */
function cloneGuard(Block) {
  const React = require('react');
  const {cloneElement, createElement} = React;
  const plain = (type, props, key) => {
    const view = Block.plainViewOf(props);
    if (view === null) {
      return null;
    }
    return createElement(view.type, key == null ? view.props : {...view.props, key});
  };
  React.cloneElement = function (element, config, ...children) {
    if (element != null && typeof element.type === 'string' && Block.isBlockType(element.type) && (children.length !== 0 || (config != null && config.children !== undefined))) {
      const props = {...element.props};
      let key = element.key;
      if (config != null) {
        for (const name in config) {
          if (name === 'key') {
            key = '' + config[name];
          } else {
            props[name] = config[name];
          }
        }
      }
      if (children.length !== 0) {
        props.children = children.length === 1 ? children[0] : children;
      }
      const made = plain(element.type, props, key);
      if (made !== null) {
        return made;
      }
    }
    return cloneElement.apply(this, arguments);
  };
  React.createElement = function (type, config, ...children) {
    if (typeof type === 'string' && config != null && config.desc !== undefined && Block.isBlockType(type) && (children.length !== 0 || config.children !== config.h)) {
      const props = {...config};
      if (children.length !== 0) {
        props.children = children.length === 1 ? children[0] : children;
      }
      const made = plain(type, props, config.key);
      if (made !== null) {
        return made;
      }
    }
    return createElement.apply(this, arguments);
  };
}

let guarded = false;

function build(create, type, props, key) {
  if (guarded === false && isEnabled()) {
    guarded = true;
    cloneGuard(require('./LoomBlock'));
  }
  if (typeof type === 'string' && props != null && props.desc !== undefined && guarded && require('./LoomBlock').isBlockType(type)) {
    const view = require('./LoomBlock').plainViewOf(props);
    if (view !== null) {
      return create(view.type, view.props, key);
    }
  }
  if (__DEV__ && typeof type === 'string' && props != null && isSignalsUsed() === true) {
    checkNativeStoreProps(type, props);
  }
  if (isEnabled()) {
    if (View === null) {
      load();
    }
    if (isSignalsUsed() === true && props != null && props.children !== undefined) {
      const children = bindChildren(props.children);
      if (children !== props.children) {
        props = {...props, children};
      }
    }
    if (type === View) {
      let hostProps = props;
      for (const name in props) {
        if (VIEW_OWN_PROPS[name] === true) {
          // View.js rewrites these props: apply the same mapping here (null: the wrapper stays).
          hostProps = hostViewProps(props);
          if (hostProps === null) {
            return create(type, props, key);
          }
          break;
        }
      }
      return create(NativeView, hostProps, key);
    }
    if (type === Text) {
      const host = hostTextProps(props);
      if (host !== null) {
        // Not 'RCTText': the host config decides between RCTText and RCTVirtualText from the host context.
        return create('LoomText', host, key);
      }
    }
  }
  if (__DEV__ && typeof type === 'function' && props != null && isSignalsUsed() === true) {
    noteSignalProps(type, props); // a View or Text took its signals above; anything reaching here reads them itself
  }
  return create(type, props, key);
}

function jsx(type, props, key) {
  return build(real.jsx, type, props, key);
}

// `jsxs` is the call Babel emits for static children: the real one skips the list-key check for them.
function jsxs(type, props, key) {
  return build(real.jsxs, type, props, key);
}

/**
 * `react/jsx-dev-runtime` (babel-preset-expo in development) routes here too: `jsxDEV` is the same call
 * with a static-children flag (React 19 ignores the source and self arguments), so wrapper elision,
 * signal children and folding behave the same in development.
 */
function jsxDEV(type, props, key, isStaticChildren) {
  return build(isStaticChildren === true ? real.jsxs : real.jsx, type, props, key);
}

/** Whether host subtrees become blocks now: the Loom JS renderer with `jsFold` (a replayed launch too: blocks hydrate). */
function isFolding() {
  if (!isEnabled()) {
    return false;
  }
  if (View === null) {
    load();
  }
  return folding;
}

module.exports = {Fragment: real.Fragment, jsx, jsxs, jsxDEV, isFolding};
