/**
 * Loom's JS renderer: the `ReactFabric` module's exports on top of
 * react-reconciler and our host config.
 */
'use strict';

const createReconciler = require('react-reconciler');
const RNContract = require('./LoomRNContract');
const {onFirstCall} = require('./LoomFirstCall');
const {UIManager} = RNContract;
const createPublicRootInstance = onFirstCall(RNContract, 'createPublicRootInstance');
const getNodeFromPublicInstance = onFirstCall(RNContract, 'getNodeFromPublicInstance');
const getNativeTagFromPublicInstance = onFirstCall(RNContract, 'getNativeTagFromPublicInstance');
const getInternalInstanceHandleFromPublicInstance = onFirstCall(RNContract, 'getInternalInstanceHandleFromPublicInstance');
const {
  hostConfig,
  getPublicInstance,
  getPublicTextInstance,
  createHydratable,
  onBoundariesClaimed,
} = require('./LoomHostConfig');
const Replay = require('./LoomReplay');
// The installed packages fill the renderer's hooks (LoomReplay, LoomBoundaryAnimator) before the first root renders.
require('react-native-loom/packages-setup');
const {registerRoot, unregisterRoot} = require('./LoomTypes');
const {createDispatch} = require('./LoomEvents');
const {takeProfile} = require('./LoomBuffer');
const {clearContainer} = require('./LoomBind');

const HOST_TEXT = 6;
const CONCURRENT_ROOT = 1;

const reconciler = createReconciler(
  __DEV__ ? {...hostConfig, extraDevToolsConfig: require('./LoomInspector')} : hostConfig,
);
reconciler.injectIntoDevTools();
require('./LoomHost').setDefaultEventHandler(createDispatch(reconciler));
require('./LoomListHost').setSyncFlush(reconciler.flushSyncFromReconciler ?? reconciler.flushSync);

const roots = require('./LoomRoots'); // root tag -> {container, root}

const SUSPENSE_COMPONENT = 13;

/**
 * A hydrating root's first pass leaves every Suspense boundary it claims dehydrated, for an idle pass (OffscreenLane):
 * right for streamed server HTML, but a replay holds the whole screen, and react-freeze wraps each screen in one. Left
 * there, the screen hydrates time-sliced behind every other update, and its handlers (`onLayout`, presses) attach
 * long after a normal render would have. The replayed screen is on display and takes touches, so each boundary a
 * commit left dehydrated hydrates right after that commit in one blocking pass, like a normal first render (a
 * default-priority hydration would still wait behind every ordinary update: DefaultLane is batched with SyncLane).
 * Boundaries nested in it come back here from the commit that claims them.
 */
function hydrateClaimedBoundaries(container) {
  queueMicrotask(() => {
    const entry = roots.get(container.containerTag);
    if (entry === undefined || entry.container !== container) {
      return;
    }
    // Collected first: each hydration commits, which swaps the tree being walked.
    const boundaries = [];
    let fiber = entry.root.current;
    while (fiber !== null) {
      const state = fiber.tag === SUSPENSE_COMPONENT ? fiber.memoizedState : null;
      const dehydrated = state != null ? state.dehydrated : null;
      if (dehydrated != null) {
        // Its child is the dehydrated fragment: nothing below it is a fiber yet.
        if (dehydrated.scheduled !== true) {
          dehydrated.scheduled = true;
          boundaries.push(fiber);
        }
      } else if (fiber.child !== null) {
        fiber = fiber.child;
        continue;
      }
      while (fiber !== null && fiber.sibling === null) {
        fiber = fiber.return;
      }
      fiber = fiber !== null ? fiber.sibling : null;
    }
    for (let i = 0; i < boundaries.length; i++) {
      reconciler.attemptSynchronousHydration(boundaries[i]);
    }
  });
}
onBoundariesClaimed(hydrateClaimedBoundaries);

function reportGlobalError(error) {
  if (typeof reportError === 'function') {
    reportError(error);
  } else {
    console.error(error);
  }
}

function onUncaughtError(error, info) {
  if (RNContract.ErrorDialog.showErrorDialog({errorBoundary: null, error, componentStack: info.componentStack != null ? info.componentStack : ''}) !== false) {
    reportGlobalError(error);
  }
}

function onCaughtError(error, info) {
  if (RNContract.ErrorDialog.showErrorDialog({errorBoundary: info.errorBoundary, error, componentStack: info.componentStack != null ? info.componentStack : ''}) !== false) {
    console.error(error);
  }
}

function noop() {}

/**
 * The recoverable-error handler of a root: the host's own handler still runs. A hydration mismatch is not
 * detected here: React's messages differ between development and production builds (production reports
 * `Minified React error #418`), so the host config reports it where React gives up on the replayed
 * tree (`clearContainer`, `clearSuspenseBoundary`; see `reportHydrationMismatch` in LoomHostConfig).
 */
function recoverableFor(options) {
  const user =
    options != null && options.onRecoverableError !== undefined ? options.onRecoverableError : reportGlobalError;
  return (error, errorInfo) => {
    if (Replay.tracing()) {
      // React wraps what a component threw (`Minified React error #423`); the cause is the error itself.
      const cause = error != null && error.cause != null ? ' cause=' + String(error.cause.message || error.cause) : '';
      Replay.trace('recoverable error: ' + (String(error && error.message ? error.message : error).slice(0, 200) + cause).slice(0, 500));
    }
    user(error, errorInfo);
  };
}

// Capture reads the Suspense boundaries from the root fiber (see LoomSnapshot).
Replay.setRootFiberGetter(rootTag => {
  const entry = roots.get(rootTag);
  return entry !== undefined && entry.root != null ? entry.root.current : null;
});

/** `concurrentRoot` is ignored: roots are always concurrent. */
function render(element, rootTag, callback, concurrentRoot, options) {
  let entry = roots.get(rootTag);
  if (entry === undefined) {
    const container = {containerTag: rootTag, publicInstance: createPublicRootInstance(rootTag)};
    const ui = global.nativeFabricUIManager;
    const onRecoverableError = recoverableFor(options);
    // A replayed surface: the native tree is already there and React hydrates it. A miss (or the
    // setting off) takes the normal path and arms capture for this launch.
    const replayed =
      ui != null && typeof ui.loomSnapshotReplayed === 'function' && ui.loomSnapshotReplayed(rootTag) === true;
    if (replayed) {
      // Apps with a JS splash read this to keep it off the replayed screen (see LoomSnapshot).
      Replay.setReplayed(true);
    }
    let tree = replayed && typeof ui.loomHydrationTree === 'function' ? ui.loomHydrationTree(rootTag) : null;
    let hydratable = tree != null ? createHydratable(tree, container) : null;
    if (Replay.tracing()) {
      Replay.trace('render replayed=' + replayed + ' hydratable=' + (hydratable != null));
    }
    if (hydratable != null) {
      container.hydratable = hydratable;
      Replay.setHydrating(true);
      const root = reconciler.createHydrationContainer(
        element,
        callback,
        container,
        CONCURRENT_ROOT,
        null,
        false,
        null,
        '',
        options != null && options.onUncaughtError !== undefined ? options.onUncaughtError : onUncaughtError,
        options != null && options.onCaughtError !== undefined ? options.onCaughtError : onCaughtError,
        onRecoverableError,
        noop, // onDefaultTransitionIndicator (0.34 has this slot before the two below)
        null,
        null,
      );
      entry = {container, root};
      roots.set(rootTag, entry);
      registerRoot(rootTag, container);
      return reconciler.getPublicRootInstance(entry.root);
    }
    // A launch screen disabled for this build (repeated mismatches, `LoomSnapshot.disable`) records nothing: the
    // capture would be thrown away, and recording costs a digest per node of the first render.
    if (ui == null || typeof ui.loomSnapshotCaptures !== 'function' || ui.loomSnapshotCaptures(rootTag) !== false) {
      Replay.arm(rootTag);
    }
    const root = reconciler.createContainer(
      container,
      CONCURRENT_ROOT,
      null,
      false,
      null,
      '',
      options != null && options.onUncaughtError !== undefined ? options.onUncaughtError : onUncaughtError,
      options != null && options.onCaughtError !== undefined ? options.onCaughtError : onCaughtError,
      onRecoverableError,
      noop,
    );
    entry = {container, root};
    roots.set(rootTag, entry);
    registerRoot(rootTag, container);
  }
  reconciler.updateContainer(element, entry.root, null, callback);
  return reconciler.getPublicRootInstance(entry.root);
}

function stopSurface(rootTag) {
  const entry = roots.get(rootTag);
  if (entry !== undefined) {
    reconciler.updateContainer(null, entry.root, null, () => {
      entry.container.publicInstance = null;
      roots.delete(rootTag);
      unregisterRoot(rootTag);
      clearContainer(rootTag);
    });
  }
}

function createPortal(children, rootTag, key) {
  return reconciler.createPortal(children, rootTag, null, key !== undefined ? key : null);
}

function dispatchCommand(handle, command, args) {
  const node = getNodeFromPublicInstance(handle);
  if (node != null) {
    UIManager.dispatchCommand(node, command, args);
  }
}

function sendAccessibilityEvent(handle, eventType) {
  const node = getNodeFromPublicInstance(handle);
  if (node != null) {
    UIManager.sendAccessibilityEvent(node, eventType);
  }
}

function findHostInstance_DEPRECATED(componentOrHandle) {
  if (componentOrHandle == null) {
    return null;
  }
  const canonical = componentOrHandle.canonical;
  return canonical != null && canonical.publicInstance != null
    ? canonical.publicInstance
    : reconciler.findHostInstance(componentOrHandle);
}

function findNodeHandle(componentOrHandle) {
  if (componentOrHandle == null) {
    return null;
  }
  if (typeof componentOrHandle === 'number') {
    return componentOrHandle;
  }
  const canonical = componentOrHandle.canonical;
  if (canonical != null && canonical.nativeTag != null) {
    return canonical.nativeTag;
  }
  const tag = getNativeTagFromPublicInstance(componentOrHandle);
  if (tag) {
    return tag;
  }
  const host = reconciler.findHostInstance(componentOrHandle);
  return host == null ? host : getNativeTagFromPublicInstance(host);
}

function getNodeFromInternalInstanceHandle(handle) {
  return handle && handle.stateNode && handle.stateNode.node;
}

function getPublicInstanceFromInternalInstanceHandle(handle) {
  const instance = handle.stateNode;
  if (instance == null) {
    return null;
  }
  return handle.tag === HOST_TEXT ? getPublicTextInstance(instance) : getPublicInstance(instance);
}

function getPublicInstanceFromRootTag(rootTag) {
  const entry = roots.get(rootTag);
  return entry !== undefined ? entry.container.publicInstance : null;
}

function isChildPublicInstance(parent, child) {
  if (!__DEV__) {
    throw new Error('isChildPublicInstance() is not available in production.');
  }
  const parentFiber = getInternalInstanceHandleFromPublicInstance(parent);
  for (let fiber = getInternalInstanceHandleFromPublicInstance(child); fiber != null; fiber = fiber.return) {
    if (fiber === parentFiber || fiber === parentFiber.alternate) {
      return true;
    }
  }
  return false;
}

if (takeProfile() !== null) {
  global.__loomProfile = () => {
    return {js: takeProfile(), native: UIManager.loomCommitStats()};
  };
}

module.exports = {
  render,
  stopSurface,
  unmountComponentAtNode: stopSurface,
  createPortal,
  dispatchCommand,
  sendAccessibilityEvent,
  findHostInstance_DEPRECATED,
  findNodeHandle,
  getNodeFromInternalInstanceHandle,
  getPublicInstanceFromInternalInstanceHandle,
  getPublicInstanceFromRootTag,
  isChildPublicInstance,
  reconciler,
};
