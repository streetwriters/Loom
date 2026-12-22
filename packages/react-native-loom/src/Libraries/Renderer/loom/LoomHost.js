/**
 * The host API: Loom's native tree as plain function calls, with no React in it. The React renderer
 * (LoomHostConfig.js) writes the same commit buffer through LoomBuffer.js; another renderer builds on these.
 *
 * Writes go into the buffer of the next `commit(rootTag)`; nothing reaches native before it. A node is
 * created with its props, then placed with `append`/`insert` in the same or a later commit. Tags are shared
 * with React's, so both renderers can work in one surface.
 *
 * @format
 */
'use strict';

const {
  OP_CREATE_TEXT,
  OP_TEXT,
  OP_APPEND,
  OP_INSERT,
  OP_REMOVE,
  OP_HIDE,
  OP_UNHIDE,
  PROTOCOL_VERSION,
  sideIndex,
  writeProps,
  endOp,
  writeUpdate,
  writeOp,
  writeCreate,
  hasOps,
  commit: commitBuffer,
} = require('./LoomBuffer');
const {allocateTags, getType} = require('./LoomTypes');
const LoomRNContract = require('./LoomRNContract');

/**
 * A node of the native tree. `type` is null for a raw text node. `onEvent(node, topLevelType, payload, category)`
 * receives every native event targeted at it; `bubble` walks the parents for a framework that bubbles.
 */
function HostNode(tag, type, props, text) {
  this.nativeTag = tag;
  this.type = type;
  this.currentProps = props;
  this.propCount = 0;
  this.text = text;
  this.parent = null;
  this.onEvent = null;
}

/** A surface root (`rootTag` from `AppRegistry.registerRunnable`), or an existing native view to render into. */
function createRoot(rootTag, viewTag) {
  const root = new HostNode(viewTag !== undefined ? viewTag : rootTag, null, null, undefined);
  root.rootTag = rootTag;
  return root;
}

/** A host view of a registered native component (`'RCTView'`, `'RCTText'`, `'RCTImageView'`, a library's view). */
function createNode(name, props) {
  const type = getType(name);
  const tag = allocateTags(1);
  const node = new HostNode(tag, type, props, undefined);
  writeCreate(tag, type.id, sideIndex(node), 0, -1);
  node.propCount = writeProps(type, props, true);
  endOp();
  return node;
}

/** A raw text node; its parent is an `RCTText` (or `RCTVirtualText` inside one). */
function createText(text) {
  const tag = allocateTags(1);
  const node = new HostNode(tag, null, null, text);
  writeOp(OP_CREATE_TEXT, tag, sideIndex(text) * 2);
  return node;
}

/** Replaces a view's props; only what changed is written. */
function setProps(node, props) {
  const previous = node.currentProps;
  node.currentProps = props;
  writeUpdate(node, previous, props);
}

function setText(node, text) {
  node.text = text;
  writeOp(OP_TEXT, node.nativeTag, sideIndex(text));
}

function append(parent, child) {
  child.parent = parent;
  writeOp(OP_APPEND, parent.nativeTag, child.nativeTag);
}

function insert(parent, child, before) {
  child.parent = parent;
  writeOp(OP_INSERT, parent.nativeTag, child.nativeTag, before.nativeTag);
}

/** Removes `child` and its subtree from the native tree; the nodes can't be placed again. */
function remove(parent, child) {
  child.parent = null;
  writeOp(OP_REMOVE, parent.nativeTag, child.nativeTag);
}

function setHidden(node, hidden) {
  writeOp(hidden ? OP_HIDE : OP_UNHIDE, node.nativeTag);
}

/** Sends what was written since the last commit as one commit of `root`'s surface. */
function commit(root) {
  if (hasOps()) {
    commitBuffer(root.rootTag);
  }
}

/** The prop names an event type reaches (`'topTouchEnd'` -> `{bubbled: 'onTouchEnd', captured: ...}` or `{direct}`). */
function eventNames(topLevelType) {
  const bubbling = LoomRNContract.ViewConfigRegistry.customBubblingEventTypes[topLevelType];
  if (bubbling !== undefined) {
    return bubbling.phasedRegistrationNames;
  }
  const direct = LoomRNContract.ViewConfigRegistry.customDirectEventTypes[topLevelType];
  return direct !== undefined ? {direct: direct.registrationName} : null;
}

/** Calls `visit(node)` from `node` up to its root; stops when `visit` returns true. */
function bubble(node, visit) {
  for (let current = node; current !== null; current = current.parent) {
    if (visit(current) === true) {
      return;
    }
  }
}

// Native has one event handler per runtime. Events of host API nodes go to their node; the rest to the renderer
// that registered with `setDefaultEventHandler` (React's handles are fibers).
let defaultHandler = null;
let registered = false;

function route(handle, topLevelType, payload, category) {
  if (handle instanceof HostNode) {
    if (handle.onEvent !== null) {
      handle.onEvent(handle, topLevelType, payload != null && typeof payload === 'object' ? payload : {}, category);
    }
  } else if (defaultHandler !== null) {
    defaultHandler(handle, topLevelType, payload, category);
  }
}

function registerRoute() {
  if (!registered) {
    registered = true;
    LoomRNContract.UIManager.registerEventHandler(route);
  }
}

function setDefaultEventHandler(handler) {
  defaultHandler = handler;
  registerRoute();
}

/** `node.onEvent = handler`, and routing turned on for a runtime without the React renderer. */
function setEventHandler(node, handler) {
  node.onEvent = handler;
  registerRoute();
}

module.exports = {
  PROTOCOL_VERSION,
  HostNode,
  createRoot,
  createNode,
  createText,
  setProps,
  setText,
  append,
  insert,
  remove,
  setHidden,
  commit,
  eventNames,
  bubble,
  setEventHandler,
  setDefaultEventHandler,
};
