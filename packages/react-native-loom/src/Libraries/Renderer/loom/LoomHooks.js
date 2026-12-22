/**
 * The Loom hooks: React's binding to the signal core (LoomSignals.js). Every hook keeps its
 * identity stable, so a component may call them unconditionally like any other hook.
 *
 * A signal never schedules a render by itself. Read in JSX (`<Text>{count.value * 2}</Text>`), the compiler
 * (react-native-loom/babel, `reactive`) makes it a binding that updates the view with no render. Read in a
 * component's body (`if (user.value == null) ...`), the compiler's `useLoomTrack` re-renders the component when
 * it changes, as React state would.
 */
'use strict';

const React = require('react');
const {signal, computed, effect, observerCount, setRenderProbe, renderTracker, beginTrack, stopTrack} = require('./LoomSignals');
const {createStore} = require('./LoomStore');

const {useContext, useDebugValue, useEffect, useLayoutEffect, useRef, useSyncExternalStore} = React;

// LoomList cells (Lists/LoomListBind.js): inside a cell, a signal belongs to the item the cell shows.
let ListBind = null;
function listBind() {
  if (ListBind === null) {
    ListBind = require('../../Lists/LoomListBind');
  }
  return ListBind;
}

/**
 * The cell this component renders in, or null. Until a LoomList has rendered a cell no component can be inside one, so a
 * production build skips the context read; development always reads it, which keeps the hooks' order checks stable.
 */
function readItemScope() {
  const lists = listBind();
  if (!__DEV__ && !lists.listsActive()) {
    return null;
  }
  return useContext(lists.ItemScope); // eslint-disable-line react-hooks/rules-of-hooks
}

/**
 * The cell this component renders in and this hook's site in it: inside a LoomList cell, with the call site id the
 * Babel plugin injects (`loomId`). The occurrence is fixed at mount, so every cell of a type (and every render) gives
 * the same id. `cellScope`: the signal belongs to the cell (`scope: 'cell'`), reset when it shows another item.
 */
function useItemSite(options, ref) {
  const cell = readItemScope();
  if (cell == null || options == null || options.loomId === undefined) {
    return null;
  }
  if (ref.current === null || ref.current.site === undefined) {
    ref.current = {site: cell.siteFor(options.loomId)};
  }
  return {cell, site: ref.current.site, cellScope: options.scope === 'cell'};
}

// Development only (LoomDevtools.js); production bundles drop the require.
const Devtools = __DEV__ ? require('./LoomDevtools') : null;

if (__DEV__) {
  // While a component renders, React's `H` is a real hooks dispatcher. Outside a component it is null,
  // or the "context only" dispatcher whose every hook is the same throwing function (so two different
  // hooks being one function means no component is rendering).
  const internals = React.__CLIENT_INTERNALS_DO_NOT_USE_OR_WARN_USERS_THEY_CANNOT_UPGRADE;
  // React's async dispatcher `A` knows the component rendering now (`getOwner`, development builds).
  const nameOf = type =>
    type == null
      ? null
      : typeof type === 'function'
        ? type.displayName || type.name || null
        : typeof type === 'object'
          ? type.displayName || nameOf(type.type) || nameOf(type.render)
          : null;
  setRenderProbe(
    () => {
      const dispatcher = internals != null ? internals.H : null;
      return dispatcher != null && dispatcher.useState !== dispatcher.useReducer;
    },
    () => {
      const dispatcher = internals != null ? internals.A : null;
      const fiber = dispatcher != null && typeof dispatcher.getOwner === 'function' ? dispatcher.getOwner() : null;
      return fiber != null ? nameOf(fiber.type) : null;
    },
  );
}

function debugValue(sig) {
  return {value: sig.peek(), bindings: observerCount(sig)};
}

/**
 * A writable signal owned by this component: created on the first render and kept for its lifetime.
 * Read and write `.value`; `.peek()` reads without tracking. Writing never re-renders the component.
 * `options.native` lets a binding skip the JS commit (LoomSignalTable); `options.name` names it in
 * devtools.
 */
function useLoomSignal(initial, options) {
  const ref = useRef(null);
  const scope = useItemSite(options, ref);
  if (scope !== null) {
    // Per item: the item's signal, whichever cell shows it (`options.loomInit` is the initial value as a program). Per
    // cell with `scope: 'cell'`: the cell's own, starting over when it shows another item.
    const value = typeof initial === 'function' ? initial() : initial;
    const sig = scope.cellScope
      ? listBind().cellSignal(scope.cell, scope.site, value, options.loomInit)
      : listBind().itemSignal(scope.cell, scope.site, value, options.loomInit);
    if (__DEV__) {
      useDebugValue(sig, debugValue); // eslint-disable-line react-hooks/rules-of-hooks
    }
    return sig;
  }
  if (ref.current === null) {
    ref.current = signal(typeof initial === 'function' ? initial() : initial, options);
  }
  if (__DEV__) {
    useDebugValue(ref.current, debugValue); // eslint-disable-line react-hooks/rules-of-hooks
  }
  return ref.current;
}

/**
 * Several `useLoomSignal` calls as one hook (the compiler merges consecutive ones): `(initial, options, initial,
 * options, ...)`, the signals as a stable array. One ref and one list-scope read for all of them.
 */
function useLoomSignals() {
  const ref = useRef(null);
  const cell = readItemScope();
  const count = arguments.length >> 1;
  let state = ref.current;
  if (state === null) {
    state = ref.current = {signals: new Array(count), sites: null};
  }
  const signals = state.signals;
  for (let i = 0; i < count; i++) {
    const initial = arguments[2 * i];
    const options = arguments[2 * i + 1];
    if (cell == null || options == null || options.loomId === undefined) {
      if (signals[i] === undefined) {
        signals[i] = signal(typeof initial === 'function' ? initial() : initial, options);
      }
    } else {
      const sites = state.sites !== null ? state.sites : (state.sites = []);
      let site = sites[i];
      if (site === undefined) {
        site = sites[i] = cell.siteFor(options.loomId);
      }
      const value = typeof initial === 'function' ? initial() : initial;
      signals[i] = options.scope === 'cell' ? listBind().cellSignal(cell, site, value, options.loomInit) : listBind().itemSignal(cell, site, value, options.loomInit);
    }
  }
  return signals;
}

/**
 * Several signals as one hook: `useLoomState({name: 'Ada', count: 0})` makes a signal per key, once, and returns them as
 * an object (`state.count.value`). Not scoped to a LoomList item: inside a row use `useLoomSignal`.
 */
function useLoomState(initial) {
  const ref = useRef(null);
  if (ref.current === null) {
    const values = typeof initial === 'function' ? initial() : initial;
    const state = {};
    for (const key in values) {
      state[key] = signal(values[key], {name: key});
    }
    ref.current = state;
  }
  return ref.current;
}

/** A computed value created once; `fn` reads through a ref so it always sees the latest closure. */
function useLoomComputed(fn, options) {
  const ref = useRef(null);
  ref.latest = fn; // the computed calls the latest closure through the ref object: one hook, not two
  const scope = useItemSite(options, ref);
  if (scope !== null) {
    // Per item; native evaluates `options.loomProgram`, the compiler's translation of `fn`.
    const sig = listBind().itemComputed(scope.cell, scope.site, fn, options.loomProgram);
    if (__DEV__) {
      useDebugValue(sig, debugValue); // eslint-disable-line react-hooks/rules-of-hooks
    }
    return sig;
  }
  if (ref.current === null) {
    ref.current = computed(() => ref.latest(), options);
  }
  if (__DEV__) {
    useDebugValue(ref.current, debugValue); // eslint-disable-line react-hooks/rules-of-hooks
  }
  return ref.current;
}

/**
 * An effect with no dependency array: it runs after commit and re-runs whenever a signal it read
 * changes. Created once, disposed on unmount (and recreated by StrictMode's second mount).
 */
function useLoomEffect(fn) {
  const latest = useRef(fn);
  latest.current = fn;
  useEffect(() => {
    return effect(() => latest.current());
  }, []);
}

/**
 * `useLoomEffect` before paint: it runs after the commit's views are in place but before the frame is drawn (for
 * measuring, or a value that must be right in the first frame), and again whenever a signal it read changes.
 */
function useLoomLayoutEffect(fn) {
  const latest = useRef(fn);
  latest.current = fn;
  useLayoutEffect(() => {
    return effect(() => latest.current());
  }, []);
}

/** `useEffect(fn, [])`: runs once after the first commit; a cleanup `fn` returns runs on unmount. */
function useLoomMount(fn) {
  const latest = useRef(fn);
  latest.current = fn;
  useEffect(() => {
    return latest.current();
  }, []);
}

/** A store owned by this component (see LoomStore.js): created on the first render and kept for its lifetime. */
function useLoomStore(initial, options) {
  const ref = useRef(null);
  if (ref.current === null) {
    ref.current = createStore(typeof initial === 'function' ? initial() : initial, options);
  }
  return ref.current;
}

/** A component's tracker with the `subscribe` and `getVersion` React's external store reads. */
function createRenderTracker(component, place) {
  const tracker = renderTracker();
  if (__DEV__ && Devtools !== null) {
    tracker.name = component;
    tracker.place = place;
    Devtools.renderTracked(component, place);
  }
  tracker.subscribe = notify => {
    tracker.notify = __DEV__ && Devtools !== null
      ? () => {
          Devtools.signalRendered(component, place, tracker.cause);
          notify();
        }
      : notify;
    if (tracker.unlinked === true) {
      // StrictMode's second mount, after an unsubscribe dropped the reads: render again to record them.
      tracker.unlinked = false;
      tracker.version++;
      notify();
    }
    return () => {
      stopTrack(tracker);
      tracker.unlinked = true;
    };
  };
  tracker.getVersion = () => tracker.version;
  return tracker;
}

/**
 * The compiler's render subscription (react-native-loom/babel injects it at the top of a component or a hook that
 * reads a signal, and calls `end()` in a `finally`): every signal read while the body runs subscribes this component,
 * and a write to one of them renders it again. Each render records its reads afresh.
 */
function useLoomTrack(component, place) {
  const ref = useRef(null);
  if (ref.current === null) {
    ref.current = createRenderTracker(component, place);
  }
  const tracker = ref.current;
  useSyncExternalStore(tracker.subscribe, tracker.getVersion);
  beginTrack(tracker);
  return tracker;
}

const NO_LAYOUT = Object.freeze({x: 0, y: 0, width: 0, height: 0});

/**
 * `[layout, onLayout]`: a signal of the view's layout (`{x, y, width, height}`, zeros until the first layout) and the
 * handler to pass as its `onLayout`. Reading `layout.value` in render re-renders on change; binding it (or a computed
 * of it) to a prop or a text child updates only that, without re-rendering.
 */
function useLayout() {
  const layout = useLoomSignal(NO_LAYOUT);
  const handler = useRef(null);
  if (handler.current === null) {
    handler.current = event => {
      const next = event?.nativeEvent?.layout;
      if (next == null) {
        return;
      }
      const previous = layout.peek();
      if (
        previous.x !== next.x ||
        previous.y !== next.y ||
        previous.width !== next.width ||
        previous.height !== next.height
      ) {
        layout.value = {x: next.x, y: next.y, width: next.width, height: next.height};
      }
    };
  }
  return [layout, handler.current];
}

module.exports = {
  useLayout,
  useLoomSignal,
  useLoomSignals,
  useLoomState,
  useLoomComputed,
  useLoomEffect,
  useLoomLayoutEffect,
  useLoomMount,
  useLoomStore,
  createRenderTracker,
  useLoomTrack,
};
