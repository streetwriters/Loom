/**
 * The reconciler's host config (mutation mode). Instances are plain JS objects;
 * nothing reaches native during render. A commit's mutations are written into
 * the commit buffer and sent once from `resetAfterCommit`.
 */
'use strict';

const {DefaultEventPriority} = require('react-reconciler/constants');
const {flushConnects: flushAnimatedConnects, holdsNode: holdsAnimatedNode} = require('./LoomAnimated');
const RNContract = require('./LoomRNContract');
const {onFirstCall} = require('./LoomFirstCall');
const {deepFreezeAndThrowOnMutationInDev} = RNContract;
const createPublicInstance = onFirstCall(RNContract, 'createPublicInstance');
const createPublicTextInstance = onFirstCall(RNContract, 'createPublicTextInstance');
const {
  OP_CREATE,
  OP_CREATE_TEXT,
  OP_TEXT,
  OP_APPEND,
  OP_INSERT,
  OP_REMOVE,
  OP_HIDE,
  OP_UNHIDE,
  OP_ADOPT,
  sideIndex,
  hidesWithDisplayNone,
  writeProps,
  checkProps,
  endOp,
  writeUpdate,
  writeOp,
  writeCreate,
  writeCreateText,
  sameProps,
  hasOps,
  switchRoot,
  commit,
} = require('./LoomBuffer');
const {allocateTags, getType, Instance, TextInstance, resolveContainer} = require('./LoomTypes');
const {matchBlock, nextHoleOf, hydrateBlock, commitHydratedBlock, isBlockType, variantFor, setPublicInstanceGetter, detachBlock, createBlockInstance, placeBlock, updateBlock, flushHostLinks, createSlotInstance, slotAppend, slotInsert, slotRemove, blockAppendHole, blockInsertHole, blockRemoveHole} = require('./LoomBlock');
const {
  resolveProps,
  disposeBindings,
  createSignalText,
  updateSignalText,
  placedSignalText,
  hydrateSignalText,
  foldNativeSets,
  setSubtreeHidden,
  takePausedProps,
} = require('./LoomBind');
const Replay = require('./LoomReplay');
const BoundaryAnimator = require('./LoomBoundaryAnimator');
const {notePlaced, forgetPlaced, hostOwnsText, registerHostBind, flushLists, inBoundUpdates, setBoundUpdates} = require('./LoomListHost');

// Development only (LoomDevtools.js); production bundles drop the require.
const Devtools = __DEV__ ? require('./LoomDevtools') : null;
const PropCheck = __DEV__ ? require('./LoomPropCheck') : null;

// Hydration counters and trace state (snapshot trace only; no effect on behaviour). `misses` counts probes
// that found no matching node; React retries the next sibling once, so a miss is not by itself a mismatch.
const hydrateStats = {canCalls: 0, canHits: 0, misses: 0, instances: 0, texts: 0, patched: 0};

const ROOT_CONTEXT = {isInAParentText: false};
const TEXT_CONTEXT = {isInAParentText: true};
// 'LoomSignalText' is here for its host context: a signal text inside a text must get the text context (and so
// become RCTVirtualText), exactly as an elided Text does.
const TEXT_TYPES = new Set(['LoomText', 'LoomSignalText', 'AndroidTextInput', 'RCTMultilineTextInputView', 'RCTSinglelineTextInputView', 'RCTSelectableText', 'RCTText', 'RCTVirtualText']);

let updatePriority = 0;

function getCurrentUpdatePriority() {
  return updatePriority;
}

function setCurrentUpdatePriority(priority) {
  updatePriority = priority;
}

function resolveUpdatePriority() {
  // Every native event reaches JS through dispatch, which sets the priority.
  return updatePriority !== 0 ? updatePriority : DefaultEventPriority;
}

function getChildHostContext(parent, type) {
  // A hole of a block inside a Text (`LoomTextSlot`) holds what is inside that text.
  const isText = TEXT_TYPES.has(type) || type === 'LoomTextSlot';
  return parent.isInAParentText === isText ? parent : isText ? TEXT_CONTEXT : ROOT_CONTEXT;
}

/** The host element of an elided `Text` (see LoomJsxRuntime): a virtual text inside another text, without the top-level defaults. */
/**
 * A host view of a recycled cell (LoomListHost.js): the cell's root learns its tag, and a view with bindings
 * registers them with its cell. A text binding owns the view's text node (`loomTextOwned`): React's text child maps
 * onto that one node, which exists even while the text is empty (see `place`).
 */
function bindToCell(instance, props) {
  if (props.loomCell != null) {
    props.loomCell.attachRoot(instance.nativeTag);
  }
  if ((props.loomBind != null || props.loomProps != null) && registerHostBind(instance.nativeTag, instance.nativeTag + 2, props, instance.type)) {
    instance.loomTextOwned = true;
  }
}

/**
 * At creation, in the render phase, only what React's own child handling needs: whether the view owns its text node.
 * The cell learns the view at `place` (`bindToCell`), once the commit creates it: a render React throws away registers nothing.
 */
function markTextOwner(instance, props) {
  instance.bindProps = props;
  if ((props.loomBind != null || props.loomProps != null) && hostOwnsText(props)) {
    instance.loomTextOwned = true;
  }
}

function createText(props, container, hostContext, fiber) {
  if (!hostContext.isInAParentText) {
    const instance = new Instance(allocateTags(2), getType('RCTText'), props, fiber, container);
    instance.hostType = 'LoomText';
    instance.currentProps = resolveProps(instance, props);
    if (props.loomBind != null) {
      markTextOwner(instance, props);
    }
    return instance;
  }
  const virtualProps = {};
  for (const key in props) {
    if (key !== 'accessible' && key !== 'allowFontScaling' && key !== 'ellipsizeMode') {
      virtualProps[key] = props[key];
    }
  }
  const instance = new Instance(allocateTags(2), getType('RCTVirtualText'), virtualProps, fiber, container);
  instance.hostType = 'LoomText';
  instance.currentProps = resolveProps(instance, virtualProps);
  if (props.loomBind != null) {
    markTextOwner(instance, props);
  }
  return instance;
}

function createInstance(type, props, container, hostContext, fiber) {
  if (type === 'LoomSlot' || type === 'LoomTextSlot') {
    return createSlotInstance(fiber);
  }
  if (type === 'LoomText') {
    return createText(props, container, hostContext, fiber);
  }
  if (type === 'LoomSignalText') {
    return createSignalText(props, container, hostContext, fiber);
  }
  if (isBlockType(type)) {
    const desc = variantFor(props.desc, hostContext.isInAParentText);
    const block = createBlockInstance(desc, props.v, props, container, fiber);
    if (__DEV__) {
      require('./LoomNativeProblems').trackBlock(block);
    }
    return block;
  }
  if (__DEV__ && !holdsAnimatedNode(props)) {
    deepFreezeAndThrowOnMutationInDev(props);
  }
  // Stock `Text` chooses RCTText / RCTVirtualText from React's TextAncestorContext, which an elided `View`
  // (LoomJsxRuntime) no longer resets. The host context is authoritative: a text whose host parent is not a text
  // is top-level (what stock's View wrapper would have said).
  if (type === 'RCTVirtualText' && !hostContext.isInAParentText) {
    type = 'RCTText';
  }
  // A text view reserves a second tag: its single raw-text child can be created by the view's own CREATE.
  const instance = new Instance(allocateTags(TEXT_TYPES.has(type) ? 2 : 1), getType(type), props, fiber, container);
  instance.hostType = type;
  if (__DEV__) {
    require('./LoomNativeProblems').track(instance);
    if (props.style != null) {
      PropCheck.checkStyle(props.style, instance.type, fiber);
    }
    PropCheck.checkUnsupported(props, instance.type, fiber);
  }
  checkProps(instance.type, props);
  instance.currentProps = resolveProps(instance, props);
  if (props.loomCell != null || props.loomBind != null || props.loomProps != null) {
    markTextOwner(instance, props);
  }
  return instance;
}

function createTextInstance(text, container, hostContext, fiber) {
  if (__DEV__ && !hostContext.isInAParentText) {
    console.error('Text strings must be rendered within a <Text> component.');
  }
  return new TextInstance(allocateTags(1), text, fiber, container);
}

function appendInitialChild(parent, child) {
  if (parent.isSlot === true) {
    parent.children.push(child);
    return;
  }
  if (parent.block !== undefined) {
    blockAppendHole(parent, child, place);
    return;
  }
  if (parent.children === null) {
    parent.children = [child];
  } else {
    parent.children.push(child);
  }
}

/**
 * Writes a node and its pending subtree, linking each node to its parent in its own `CREATE`:
 * `parentTag` is the node's parent (0: none, the caller places it with an `INSERT`).
 */
function place(node, parentTag) {
  if (node.block !== undefined) {
    node.placed = true;
    placeBlock(node, place, parentTag);
    return;
  }
  const tag = node.nativeTag;
  if (node.bindProps !== undefined) {
    bindToCell(node, node.bindProps);
    notePlaced(tag);
  }
  if (node.type === undefined) {
    writeCreateText(tag, sideIndex(node.text), parentTag);
    if (node.hidden) {
      writeOp(OP_HIDE, tag);
    }
    node.placed = true;
    if (node.signalText === true) {
      placedSignalText(node);
    }
    Replay.record(node);
    return;
  }
  const children = node.children;
  let inlineText = -1;
  if (children !== null && children.length === 1 && children[0].type === undefined && !children[0].hidden && TEXT_TYPES.has(node.type.name)) {
    // The text view's only child is a string: it goes into this CREATE and gets the reserved tag `tag + 2`.
    const text = children[0];
    inlineText = sideIndex(text.text);
    text.nativeTag = tag + 2;
    text.placed = true;
    if (text.signalText === true) {
      placedSignalText(text);
    }
    node.children = null;
    Replay.record(text);
  } else if (node.loomTextOwned === true && TEXT_TYPES.has(node.type.name)) {
    // A LoomList text binding writes `tag + 2`: the leading raw text child when there is one (elements may follow
    // it), else an empty node, which exists even while the text is empty so native can write it.
    const first = children !== null && children.length > 0 ? children[0] : null;
    if (first !== null && first.type === undefined && !first.hidden) {
      inlineText = sideIndex(first.text);
      first.nativeTag = tag + 2;
      first.placed = true;
      if (first.signalText === true) {
        placedSignalText(first);
      }
      Replay.record(first);
    } else {
      inlineText = sideIndex('');
    }
  }
  writeCreate(tag, node.type.id, sideIndex(node.internalInstanceHandle), parentTag, inlineText);
  node.propCount = writeProps(node.type, node.currentProps, true);
  endOp();
  if (node.currentProps.loomListController !== undefined) {
    // A LoomList host: its settings and first data go out with its CREATE, in the same commit.
    node.list = node.currentProps.loomListController;
    node.list.placed(node);
  }
  Replay.record(node);
  if (node.hidden) {
    writeOp(OP_HIDE, tag);
  }
  node.placed = true;
  const pending = node.children;
  if (pending !== undefined && pending !== null) {
    node.children = null;
    for (let i = 0; i < pending.length; i++) {
      if (!pending[i].placed) {
        place(pending[i], tag);
      }
    }
  }
}

function containerTag(container) {
  return typeof container === 'number' ? container : container.containerTag;
}

/**
 * Drops the replayed children of a hydrated node that React did not adopt (they were rendered by
 * components that returned no children yet, e.g. SafeAreaProvider before its insets event). Without
 * this they would stay on screen next to the real children; the replay is pixel-identical, so the
 * swap is invisible.
 */
function dropStaleMirror(parent) {
  // A LoomShell root: its replayed placeholders go out in the commit that mounts the real children.
  if (parent.shellPlaceholders != null) {
    const placeholders = parent.shellPlaceholders;
    parent.shellPlaceholders = null;
    if (parent.shellFade === true) {
      fadeOutShellPlaceholders(placeholders);
    }
    for (let i = 0; i < placeholders.length; i++) {
      writeOp(OP_REMOVE, parent.nativeTag, placeholders[i]);
    }
    if (Replay.tracing()) {
      Replay.trace('shell placeholders removed parent=' + parent.nativeTag + ' count=' + placeholders.length);
    }
  }
  if (parent.firstHydratable == null) {
    return;
  }
  let node = parent.firstHydratable;
  let removed = 0;
  while (node != null) {
    if (node.hydrated === false && node.tail !== true) {
      writeOp(OP_REMOVE, parent.nativeTag, node.nativeTag);
      removed++;
    }
    node = node.nextHydratable;
  }
  parent.firstHydratable = null;
  if (removed > 0) {
    if (Replay.tracing()) {
      Replay.trace('stale mirror removed parent=' + parent.nativeTag + ' count=' + removed);
    }
  }
}

// The replayed children a hydrated parent keeps while React's first commits under it hold nothing to show yet (an app that
// gates its content on async state): React's new children stay hidden, and the replay is dropped when content arrives.
const HOLD_LIMIT_MS = 3000;
const heldParents = new Set();
const heldChildren = [];
let heldSince = 0;

const CONTENT_TYPE = /Image|Text|Scroll|Input|Svg|List|Video|Map|WebView/;

/** True when the subtree renders something visible by itself (text, an image, a list, an input), as against wrapper views. */
function hasContent(node) {
  if (node.type === undefined) {
    return true;
  }
  if (node.block !== undefined) {
    // A folded block: the views and texts inside it are its description's.
    const nodes = node.block.nodes;
    for (let i = 0; i < nodes.length; i++) {
      const type = nodes[i].type;
      if (type != null && CONTENT_TYPE.test(type.name)) {
        return true;
      }
    }
  } else if (node.isSlot !== true && CONTENT_TYPE.test(node.type.name)) {
    return true;
  }
  const children = node.children;
  if (children != null) {
    for (let i = 0; i < children.length; i++) {
      if (hasContent(children[i])) {
        return true;
      }
    }
  }
  return false;
}

function describe(node, out) {
  if (out.length < 14) {
    out.push(node.type === undefined ? '#text' : node.type.name);
    const children = node.children;
    if (children != null) {
      for (let i = 0; i < children.length; i++) {
        describe(children[i], out);
      }
    }
  }
  return out;
}

function releaseHeldMirrors() {
  if (heldParents.size === 0) {
    return;
  }
  const parents = [...heldParents];
  const children = heldChildren.splice(0);
  heldParents.clear();
  heldSince = 0;
  for (let i = 0; i < parents.length; i++) {
    dropStaleMirror(parents[i]);
  }
  for (let i = 0; i < children.length; i++) {
    unhide(children[i]);
  }
}

/** The hold ends at its limit even when React commits nothing more. */
function releaseAtLimit(container) {
  if (heldSince !== 0 && Date.now() - heldSince > HOLD_LIMIT_MS) {
    const rootTag = containerTag(container);
    switchRoot(rootTag);
    releaseHeldMirrors();
    if (hasOps()) {
      commit(rootTag);
    }
  }
}

/** A child is added to a hydrated parent: its un-adopted replayed children go now, or when React's content arrives. */
function dropOrHoldStaleMirror(parent, child) {
  if (parent.shellPlaceholders != null || firstUnadopted(parent.firstHydratable) == null) {
    releaseHeldMirrors();
    dropStaleMirror(parent);
    return;
  }
  if (hasContent(child) || (heldSince !== 0 && Date.now() - heldSince > HOLD_LIMIT_MS)) {
    if (Replay.tracing()) {
      Replay.trace('stale mirror release child=' + describe(child, []).join(','));
    }
    releaseHeldMirrors();
    dropStaleMirror(parent);
    return;
  }
  if (heldSince === 0) {
    heldSince = Date.now();
    setTimeout(releaseAtLimit, HOLD_LIMIT_MS + 1, parent.container);
  }
  if (!heldParents.has(parent)) {
    heldParents.add(parent);
    if (Replay.tracing()) {
      Replay.trace('stale mirror held parent=' + parent.nativeTag + ' child=' + describe(child, []).join(','));
    }
  }
  hide(child);
  heldChildren.push(child);
}

/** Content appended anywhere under the root ends the hold: the replay goes in the commit that shows the real content. */
function releaseHeldForContent(child) {
  if (heldParents.size !== 0 && hasContent(child)) {
    if (Replay.tracing()) {
      Replay.trace('stale mirror release child=' + describe(child, []).join(','));
    }
    releaseHeldMirrors();
  }
}

// A view React attaches under a replayed parent after hydration (content an app renders once its state is ready) takes
// over the replayed native view when both are the same, so the pixels already on screen stay and nothing is created.
function adoptable(node) {
  if (node.type === undefined) {
    return node.signalText !== true;
  }
  const props = node.currentProps;
  return (
    node.block === undefined &&
    node.isSlot !== true &&
    node.loomTextOwned !== true &&
    node.hidden !== true &&
    (props == null || (props.loomCell == null && props.loomBind == null && props.loomProps == null && props.loomListController === undefined))
  );
}

/** The first replayed node no React node took (a tail slot React did not fill stands for no native view). */
function firstUnadopted(node) {
  while (node != null && (node.hydrated !== false || node.tail === true)) {
    node = node.nextHydratable;
  }
  return node;
}

/** The replayed node stands for this one: same host type and, for a view, the same props (a text, the same string). */
function sameAsMirror(fresh, mirror) {
  if (fresh.type === undefined) {
    return mirror.isText === true && mirror.text === fresh.text;
  }
  if (mirror.isText === true || mirror.shellPlaceholders != null || mirror.hostType !== fresh.hostType) {
    return false;
  }
  const {hash, drop} = Replay.digestOf(fresh);
  return drop === null && mirror.propsHash === hash;
}

/** Same node, and the children React gave it start the way the replayed ones do (two views with the same props are told apart by what is inside). */
function plausible(fresh, mirror) {
  if (!sameAsMirror(fresh, mirror)) {
    return false;
  }
  const pending = fresh.children;
  if (fresh.type === undefined || pending == null || pending.length === 0) {
    return true;
  }
  const first = firstUnadopted(mirror.firstHydratable);
  return first === null || (adoptable(pending[0]) && plausible(pending[0], first));
}

// Adopted nodes that still wait for children: their replayed children go when React fills them, or after the hold limit.
const waitingParents = new Set();
let waitingSince = 0;

/** End of a commit: the replayed children a filled node did not take go, and so do those no children came for in time. */
function dropWaitingMirrors() {
  const expired = Date.now() - waitingSince > HOLD_LIMIT_MS;
  for (const parent of waitingParents) {
    if (parent.filled === true || expired) {
      waitingParents.delete(parent);
      dropStaleMirror(parent);
      parent.hydrated = undefined;
    }
  }
  if (waitingParents.size === 0) {
    waitingSince = 0;
  }
}

function adoptLate(fresh, mirror) {
  fresh.nativeTag = mirror.nativeTag;
  fresh.placed = true;
  mirror.hydrated = true;
  if (fresh.type === undefined) {
    Replay.record(fresh);
    return;
  }
  writeOp(OP_ADOPT, fresh.nativeTag, sideIndex(fresh.internalInstanceHandle));
  if (typeof fresh.currentProps.nativeID === 'string') {
    writeUpdate(fresh, EMPTY_PROPS, {nativeID: fresh.currentProps.nativeID});
  }
  fresh.propCount = countProps(fresh.currentProps);
  Replay.record(fresh);
  const pending = fresh.children;
  fresh.children = null;
  fresh.firstHydratable = mirror.firstHydratable;
  fresh.hydrated = true;
  if (pending !== null) {
    for (let i = 0; i < pending.length; i++) {
      const child = pending[i];
      const candidate = fresh.adoptClosed === true ? null : firstUnadopted(fresh.firstHydratable);
      if (candidate !== null && adoptable(child) && plausible(child, candidate)) {
        adoptLate(child, candidate);
      } else {
        fresh.adoptClosed = true;
        place(child, fresh.nativeTag);
      }
    }
  }
  if (firstUnadopted(fresh.firstHydratable) === null) {
    fresh.firstHydratable = null;
    fresh.hydrated = undefined;
  } else if (pending !== null && pending.length > 0) {
    // React gave this node its children: the replayed ones it did not take are not part of this screen.
    dropStaleMirror(fresh);
    fresh.hydrated = undefined;
  } else {
    if (waitingSince === 0) {
      waitingSince = Date.now();
    }
    waitingParents.add(fresh);
  }
}

function tryAdopt(parent, child) {
  if (parent.adoptClosed === true || child.placed || parent.shellPlaceholders != null || !adoptable(child)) {
    return false;
  }
  const candidate = firstUnadopted(parent.firstHydratable);
  if (candidate === null || !plausible(child, candidate)) {
    return false;
  }
  parent.filled = true;
  if (Replay.tracing()) {
    Replay.trace('late adopt parent=' + parent.nativeTag + ' tag=' + candidate.nativeTag + ' type=' + String(child.hostType));
  }
  adoptLate(child, candidate);
  return true;
}

function appendChild(parent, child) {
  if (parent.hydrated === true && parent.firstHydratable != null && tryAdopt(parent, child)) {
    return;
  }
  releaseHeldForContent(child);
  if (parent.isSlot === true) {
    slotAppend(parent, child, place);
    return;
  }
  if (parent.block !== undefined) {
    blockAppendHole(parent, child, place);
    return;
  }
  if (parent.hydrated === true) {
    parent.adoptClosed = true;
    dropOrHoldStaleMirror(parent, child);
  }
  if (parent.loomTextOwned === true && child.type === undefined) {
    ownText(parent, child);
    return;
  }
  if (!child.placed) {
    place(child, parent.nativeTag);
    return;
  }
  writeOp(OP_APPEND, parent.nativeTag, child.nativeTag);
}

/** A text child of a text-bound cell view becomes the view's own text node (`tag + 2`): one node, never removed. */
function ownText(parent, child) {
  child.nativeTag = parent.nativeTag + 2;
  child.placed = true;
  writeOp(OP_TEXT, child.nativeTag, sideIndex(child.text));
}

function dropStaleRoots(container) {
  const stale = container.staleRoots;
  if (stale == null || stale.length === 0) {
    return;
  }
  for (let i = 0; i < stale.length; i++) {
    if (stale[i].hydrated === false) {
      writeOp(OP_REMOVE, containerTag(container), stale[i].nativeTag);
    }
  }
  if (Replay.tracing()) {
    Replay.trace('stale mirror removed root count=' + stale.length);
  }
  container.staleRoots = null;
}

// The root whose commit is running: a container append into another root is a portal there, which Loom can't mount.
let committingContainer = null;
const warnedPortalRoots = new Set();
function checkPortalRoot(container) {
  const tag = containerTag(container);
  if (committingContainer !== null && tag !== containerTag(committingContainer) && !warnedPortalRoots.has(tag)) {
    warnedPortalRoots.add(tag);
    console.error(
      `Loom: a portal renders into root ${String(tag)} from root ` +
        `${String(containerTag(committingContainer))}. Portals into another root are not supported, and its ` +
        'children are not shown. Render them in that root instead, or portal into a view of this root.',
    );
  }
}

function appendChildToContainer(container, child) {
  releaseHeldForContent(child);
  if (__DEV__) {
    checkPortalRoot(container);
  }
  dropStaleRoots(container);
  if (!child.placed) {
    place(child, containerTag(container));
    return;
  }
  writeOp(OP_APPEND, containerTag(container), child.nativeTag);
}

function insertBefore(parent, child, before) {
  releaseHeldForContent(child);
  if (parent.isSlot === true) {
    slotInsert(parent, child, before, place);
    return;
  }
  if (parent.block !== undefined) {
    blockInsertHole(parent, child, before, place);
    return;
  }
  if (parent.hydrated === true) {
    dropOrHoldStaleMirror(parent, child);
  }
  if (parent.loomTextOwned === true && child.type === undefined) {
    ownText(parent, child);
    return;
  }
  if (!child.placed) {
    place(child, 0);
  }
  writeOp(OP_INSERT, parent.nativeTag, child.nativeTag, before.nativeTag);
}

function insertInContainerBefore(container, child, before) {
  if (__DEV__) {
    checkPortalRoot(container);
  }
  dropStaleRoots(container);
  if (!child.placed) {
    place(child, 0);
  }
  writeOp(OP_INSERT, containerTag(container), child.nativeTag, before.nativeTag);
}

function removeChild(parent, child) {
  if (child != null && child.hydrated === false) {
    if (Replay.tracing()) {
      Replay.trace('remove mirror tag=' + child.nativeTag + ' hydrated=false');
    }
  }
  disposeBindings(child, true);
  if (parent.isSlot === true) {
    slotRemove(parent, child);
    return;
  }
  if (parent.block !== undefined) {
    blockRemoveHole(parent, child);
    return;
  }
  if (parent.loomTextOwned === true && child.type === undefined && child.nativeTag === parent.nativeTag + 2) {
    writeOp(OP_TEXT, child.nativeTag, sideIndex('')); // the text node stays: native writes it for the next item
    return;
  }
  writeOp(OP_REMOVE, parent.nativeTag, child.nativeTag);
}

function removeChildFromContainer(container, child) {
  if (child != null && child.hydrated === false) {
    if (Replay.tracing()) {
      Replay.trace('remove mirror tag=' + child.nativeTag + ' hydrated=false');
    }
  }
  disposeBindings(child, true);
  writeOp(OP_REMOVE, containerTag(container), child.nativeTag);
}

function commitUpdate(instance, type, oldProps, newProps) {
  if (instance.isSlot === true) {
    return; // a slot has no props of its own; its children are updated by their own fibers
  }
  if (instance.signalText === true) {
    updateSignalText(instance, oldProps, newProps);
    return;
  }
  if (instance.block !== undefined) {
    updateBlock(instance, oldProps, newProps);
    return;
  }
  if (__DEV__) {
    if (!holdsAnimatedNode(newProps)) {
      deepFreezeAndThrowOnMutationInDev(newProps);
    }
    if (newProps.style !== oldProps.style && newProps.style != null) {
      PropCheck.checkStyle(newProps.style, instance.type, instance.internalInstanceHandle);
    }
    PropCheck.checkUnsupported(newProps, instance.type, instance.internalInstanceHandle);
  }
  if (instance.list !== undefined) {
    instance.list.updated(instance, newProps);
  }
  // React calls this whenever the props object changed identity, and most of the time nothing changed: the
  // values are identical, or fresh copies with the same contents (a style array of the same layers, an
  // object with the same members, a new function where there was one). One pass over the keys decides that
  // and nothing is written or touched; anything else goes to the writer, which makes the exact decision.
  // Bound paths are compared against the resolved previous props, so a signal's last value is never written
  // again by React.
  if (newProps.loomBind != null || newProps.loomProps != null || newProps.loomCell != null) {
    bindToCell(instance, newProps);
  }
  const previous = takePausedProps(instance);
  const resolved = resolveProps(instance, newProps);
  if (sameProps(previous, resolved, instance.propCount)) {
    instance.currentProps = resolved;
    return;
  }
  instance.currentProps = resolved;
  writeUpdate(instance, previous, resolved);
  Replay.refresh(instance);
}

function commitTextUpdate(text, oldText, newText) {
  text.text = newText;
  if (inBoundUpdates()) {
    return; // a LoomList catch-up: native already shows this text (LoomListHost.js `setBoundUpdates`)
  }
  writeOp(OP_TEXT, text.nativeTag, sideIndex(newText));
  Replay.refresh(text);
}

/** Hidden state is separate from props. An unplaced node is hidden when it is written. */
function hide(node) {
  if (node.isSlot === true) {
    node.children.forEach(hide);
    return;
  }
  if (node.type !== undefined && !hidesWithDisplayNone(node.type)) {
    return;
  }
  setSubtreeHidden(node, true);
  if (node.placed) {
    writeOp(OP_HIDE, node.nativeTag);
  } else {
    node.hidden = true;
  }
}

function unhide(node) {
  if (node.isSlot === true) {
    node.children.forEach(unhide);
    return;
  }
  if (node.type !== undefined && !hidesWithDisplayNone(node.type)) {
    return;
  }
  if (node.placed) {
    writeOp(OP_UNHIDE, node.nativeTag);
  } else {
    node.hidden = false;
  }
  setSubtreeHidden(node, false);
}

/**
 * Builds the hydration mirror from the native replay: linked lists of real instances, tagged with
 * the replay tags, parents before children, `nextHydratable`/`firstHydratable` for React's walk.
 */
function createHydratable(tree, container) {
  // A node the capture has no record for has no JS type to hydrate with.
  const valid = entry => entry[4] !== null || entry[1] !== '';
  for (let i = 0; i < tree.length; i++) {
    if (!valid(tree[i])) {
      const entry = tree[i];
      if (Replay.tracing()) {
        Replay.trace(
          'hydratable null root entry tag=' + entry[0] + ' jsType=' + entry[1] + ' text=' + String(entry[4]).slice(0, 12),
        );
      }
      return null;
    }
  }
  const build = (entry, parent) => {
    // [tag, jsType, nativeType, propsHash, text|null, children]
    const tag = entry[0];
    const jsType = entry[1];
    const propsHash = entry[3];
    const text = entry[4];
    const children = entry[5];
    let node;
    if (text !== null) {
      node = new TextInstance(tag, text, null, container);
      node.isText = true;
    } else {
      // No `getType` here: the element has not rendered yet, so an inline-required component's view
      // config may not be registered. `hydrateInstance` resolves the type, at the same lifecycle
      // point `createInstance` does.
      node = new Instance(tag, null, null, null, container);
      node.currentProps = null;
      node.propCount = 0;
    }
    // A block node's record carries the replayed node counts of its holes after a separator (LoomSnapshot `annotateBlocks`).
    const separator = typeof jsType === 'string' ? jsType.indexOf(HOLE_COUNTS) : -1;
    node.hostType = separator < 0 ? jsType : jsType.slice(0, separator);
    node.holeCounts = separator < 0 ? null : jsType.slice(separator + 1).split(',').map(Number);
    node.propsHash = propsHash;
    node.nativeType = entry[2];
    node.parentMirror = parent;
    node.placed = true;
    node.hydrated = false;
    node.nextHydratable = null;
    node.firstHydratable = null;
    // A LoomShell root: [.., children, placeholderTags]; React claims none of them.
    node.shellPlaceholders = entry.length > 6 && entry[6].length > 0 ? entry[6] : null;
    node.shellFade = node.shellPlaceholders !== null;
    if (entry[2] === LIST_HOST_TYPE || jsType === LIST_HOST_TYPE) {
      // A LoomList host: its replayed cells show the items native bound into them, which React's render of a cell
      // does not reproduce. They stay on screen as placeholders until the list mounts its cells (LoomList renders
      // none while hydrating), like a LoomShell region's.
      if (children.length > 0) {
        node.shellPlaceholders = children.map(child => child[0]);
        node.shellFade = false;
      }
      // A boundary that ends on the list's last row ends on the host now: none of the rows is hydrated.
      let closedInside = 0;
      const walk = items => {
        for (let i = 0; i < items.length; i++) {
          const marks = items[i].length > 7 ? items[i][7] : null;
          if (marks !== null) {
            closedInside += marks[1] - marks[0];
          }
          walk(items[i][5]);
        }
      };
      walk(children);
      if (Replay.tracing()) {
        Replay.trace('list host placeholders tag=' + tag + ' rows=' + children.length);
      }
      node.boundaryOpen = entry.length > 7 ? entry[7][0] : 0;
      node.boundaryClose = (entry.length > 7 ? entry[7][1] : 0) + Math.max(0, closedInside);
      node.boundaryUnclaimed = node.boundaryOpen;
      return node;
    }
    // [open, close]: Suspense boundaries that open before / close after this node (see canHydrateSuspenseInstance).
    node.boundaryOpen = entry.length > 7 ? entry[7][0] : 0;
    node.boundaryClose = entry.length > 7 ? entry[7][1] : 0;
    node.boundaryUnclaimed = node.boundaryOpen;
    let previous = null;
    for (let i = 0; i < children.length; i++) {
      const built = build(children[i], node);
      if (previous === null) {
        node.firstHydratable = built;
      } else {
        previous.nextHydratable = built;
      }
      previous = built;
    }
    return node;
  };
  const hydratable = {first: null};
  let previous = null;
  for (let i = 0; i < tree.length; i++) {
    const built = build(tree[i], null);
    if (previous === null) {
      hydratable.first = built;
    } else {
      previous.nextHydratable = built;
    }
    previous = built;
  }
  return hydratable;
}

/** The host type of a LoomList (Lists/LoomListNativeComponent.js). */
const LIST_HOST_TYPE = 'LoomListView';

function countProps(props) {
  let count = 0;
  for (const key in props) {
    count++;
  }
  return count;
}

function getFirstHydratableChildWithinContainer(container) {
  const first = container.hydratable != null ? container.hydratable.first : null;
  return first;
}

/**
 * A snapshot may hold fewer children than this render makes: capture prunes the part of a long list below the
 * fold, and a list can also have grown since. React then asks for a host node after the last replayed child.
 * That is not a mismatch: the node does not exist natively yet, so hydration hands React a tail slot that is
 * created like a client-rendered node and attached to its parent (see `hydrateInstance`). A parent that does
 * have a replayed child at that position still compares it (type, text), so a real mismatch is still one.
 */
function tailSlot(parent) {
  const slot = new Instance(0, null, null, null, parent.container);
  slot.tail = true;
  slot.isText = false;
  slot.hostType = null;
  slot.placed = false;
  slot.hydrated = false;
  slot.parentMirror = parent;
  slot.nextHydratable = null;
  slot.firstHydratable = null;
  slot.boundaryOpen = 0;
  slot.boundaryClose = 0;
  slot.boundaryUnclaimed = 0;
  slot.shellPlaceholders = null;
  return slot;
}

function getFirstHydratableChild(parent) {
  if (parent.firstHydratable != null) {
    return parent.firstHydratable;
  }
  if (parent.freshTail === true) {
    return tailSlot(parent); // a block or slot made past the captured children: its children are new too
  }
  return parent.parentMirror !== undefined && parent.block === undefined && parent.blockMatch === undefined && parent.isSlot !== true && parent.shellPlaceholders == null ? tailSlot(parent) : null;
}

function getNextHydratableSibling(node) {
  // The node that closes a Suspense boundary is the end of that boundary's content: React hydrates a
  // boundary on its own and expects nothing after its content (the siblings that follow belong to the
  // parent, which reaches them through getNextHydratableInstanceAfterSuspenseInstance).
  let next = null;
  if (node.boundaryClose <= 0) {
    // A hole's replayed nodes end where its capture ended: a hole that renders more is a mismatch, not a tail.
    if (node.nextHydratable == null && node.inBlockHole !== true && node.parentMirror != null && node.parentMirror.shellPlaceholders == null) {
      node.nextHydratable = tailSlot(node.parentMirror);
    }
    next = node.nextHydratable != null ? node.nextHydratable : null;
  }

  return next;
}

/**
 * A Suspense boundary: React hydrates its content in a later pass, but asks for the node that follows
 * it in this one. The capture marks the boundary on its first and last host nodes; the token is the
 * boundary's first node and how many boundaries nest inside it from there.
 */
function canHydrateSuspenseInstance(node) {
  if (node == null || node.boundaryUnclaimed === undefined || node.boundaryUnclaimed <= 0) {
    return null;
  }
  node.boundaryUnclaimed--;
  Replay.boundaryClaimed();
  // React leaves the claimed boundary for an idle pass (OffscreenLane); the commit that claimed it hands it on
  // at the priority of a normal first render (see `onBoundariesClaimed`).
  node.container.boundariesClaimed = true;
  return {node, nested: node.boundaryUnclaimed};
}

function getFirstHydratableChildWithinSuspenseInstance(boundary) {
  return boundary.node;
}

/** The first node after the boundary: the walk counts boundaries opening and closing until this one closes. */
function getNextHydratableInstanceAfterSuspenseInstance(boundary) {
  let depth = 1 + boundary.nested;
  let node = boundary.node;
  depth -= node.boundaryClose;
  while (depth > 0 && node.nextHydratable != null) {
    node = node.nextHydratable;
    depth += node.boundaryOpen - node.boundaryClose;
  }
  // A negative depth: boundaries enclosing this one end at the same node, so this one ends their content too.
  return depth !== 0 ? null : node.nextHydratable != null ? node.nextHydratable : null;
}

/**
 * A replayed region of this root that React did not adopt: it is client-rendering what the replay held. This is
 * the only place a mismatch is decided, from what React does to the host (production builds give no usable
 * error text). Reported once per root: the route's snapshot is wrong for the current JS, and a second line
 * for the same launch would count twice against its streak.
 */
function reportHydrationMismatch(container, where) {
  if (container.hydrationMismatch === true) {
    return;
  }
  container.hydrationMismatch = true;
  if (__DEV__) {
    Devtools.emit('snapshot:mismatch', {where, root: containerTag(container)});
    // The native store disables a route after two mismatches in a row: say so once it did.
    Promise.resolve().then(() => {
      const list = Devtools.nativeSnapshots();
      const launch = list != null ? list.launchRoute : null;
      const route = launch != null && list.routes != null ? list.routes.find(r => r.route === launch) : null;
      if (route != null && (route.disabled === true || (route.variants || []).some(v => v.disabled === true))) {
        Devtools.warnOnce(
          'snapshot-disabled:' + launch,
          'Loom: the snapshot route "' + launch + '" was disabled after repeated hydration mismatches (' + where + '). ' +
            'It launches normally until the app version or build changes; find the mismatch in the Snapshots tab, or call ' +
            '`LoomSnapshot.disable` deliberately.',
        );
      }
    });
  }
  if (Replay.tracing()) {
    Replay.trace('hydration mismatch (' + where + ') root=' + containerTag(container));
  }
  const ui = global.nativeFabricUIManager;
  if (ui != null && typeof ui.loomSnapshotMismatch === 'function') {
    ui.loomSnapshotMismatch(containerTag(container), 1);
  }
}

/**
 * The replay hydrated: the container committed and every Suspense boundary claimed from it has either
 * hydrated or been cleared. A mismatch anywhere in the root means it did not, and a route's streak of failed
 * hydrations must not be reset by a root that failed in a boundary after its container committed.
 */
function reportHydratedWhenSettled(container) {
  if (container.hydratedPending !== true || Replay.isHydrating() || container.hydrationMismatch === true) {
    return;
  }
  container.hydratedPending = false;
  const ui = global.nativeFabricUIManager;
  if (ui != null && typeof ui.loomSnapshotHydrated === 'function') {
    ui.loomSnapshotHydrated(containerTag(container));
  }
}

function commitHydratedSuspenseInstance(boundary) {
  Replay.boundaryResolved();
  reportHydratedWhenSettled(boundary.node.container);
}

/** React gave up hydrating this boundary (or deleted it before it hydrated): its replayed content is client-rendered. */
function clearBoundary(boundary) {
  Replay.boundaryResolved();
  const container = boundary.node.container;
  reportHydrationMismatch(container, 'suspense boundary');
}

const EMPTY_PROPS = {};
const HOLE_COUNTS = '\u001f';

/** Host types a tail slot can become: the ones `createInstance` makes from a type and props alone. */
/** Host types a tail node becomes in place; the others (blocks, slots, signal text) are built by `createInstance`. */
function isTailType(type) {
  return !isBlockType(type) && type !== 'LoomSlot' && type !== 'LoomTextSlot' && type !== 'LoomSignalText';
}

/**
 * The view config attributes of a replayed node's native type, for `digestProps` (the capture digested
 * with them). Null when the type is not registered: the digest then differs and the props are rewritten.
 */
function mirrorValidAttributes(node) {
  // An empty native type means the JS host type is the renderer type too (LoomSnapshot.h `SnapshotNode`).
  const name = typeof node.nativeType === 'string' && node.nativeType !== '' ? node.nativeType : node.hostType;
  if (typeof name !== 'string' || name === '') {
    return null;
  }
  try {
    return getType(name).viewConfig.validAttributes;
  } catch (error) {
    return null;
  }
}

function canHydrateInstance(node, type, props) {
  let candidate = node;
  for (;;) {
    const found = claimInstance(candidate, type, props);
    const next = found === null ? nextHoleOf(candidate) : null;
    if (next === null) {
      return found;
    }
    if (Replay.tracing()) {
      Replay.trace('claim retried at the next hole tag=' + next.nativeTag);
    }
    candidate = next;
  }
}

function claimInstance(node, type, props) {
  if (node != null && node.tail === true) {
    // Past the captured children (a capture pruned below the window, or a render that adds nodes): any host type is
    // created fresh, a compiled block and its holes included.
    node.hostType = type;
    node.propsDiffer = false;
    return node;
  }
  if (isBlockType(type)) {
    // A block adopts its replayed nodes as one unit: the whole description must match (LoomBlock `matchBlock`).
    const match = node != null && node.isText !== true && node.tail !== true && node.isSlot !== true ? matchBlock(props.desc, node) : null;
    if (match === null) {
      hydrateStats.misses++;
      if (__DEV__) {
        Devtools.emit('snapshot:miss', {expected: type, found: node == null ? 'none' : node.isText === true ? 'text:' + String(node.text).slice(0, 20) : node.hostType + '#' + node.nativeTag});
      }
      if (Replay.tracing()) {
        Replay.trace('canHydrateInstance block miss ' + type + ' found=' + (node == null ? 'none' : node.tail === true ? 'end of #' + node.parentMirror.nativeTag + ' (' + String(node.parentMirror.hostType) + ')' : String(node.hostType) + '#' + node.nativeTag));
      }
      return null;
    }
    node.blockMatch = match;
    return node;
  }
  if (type === 'LoomTextSlot' && node != null && node.isSlot === true && node.hydrating === true) {
    return node; // the slot a hydrating block made for a hole inside a Text (LoomBlock `matchBlock`)
  }
  if (type === 'LoomSignalText' && node != null && node.isText === true && node.tail !== true) {
    // A signal text is a raw text node: the replay holds it as one.
    node.propsDiffer = false;
    return node;
  }
  if (node == null || node.isText === true || node.hostType !== type) {
    hydrateStats.misses++;
    if (__DEV__) {
      Devtools.emit('snapshot:miss', {
        expected: type,
        found: node == null ? 'none' : node.isText === true ? 'text:' + String(node.text).slice(0, 20) : node.hostType + '#' + node.nativeTag,
      });
    }
    if (Replay.tracing()) {
      Replay.trace('canHydrateInstance miss expected=' + type + ' found=' + (node == null ? 'none' : node.isText === true ? 'text:' + String(node.text).slice(0, 20) : node.hostType + '#' + node.nativeTag));
    }
    return null;
  }
  // The structure matches; the props may not (a width a layout measured, a value a later render set). The
  // replayed view is adopted and the props this render holds are written over it in hydrateInstance.
  node.propsDiffer = node.propsHash !== Replay.digestProps(props, mirrorValidAttributes(node));
  return node;
}

function canHydrateTextInstance(node, text) {
  let candidate = node;
  for (;;) {
    const found = claimText(candidate, text);
    const next = found === null ? nextHoleOf(candidate) : null;
    if (next === null) {
      return found;
    }
    candidate = next;
  }
}

function claimText(node, text) {
  hydrateStats.canCalls++;
  if (node != null && node.tail === true) {
    const fresh = new TextInstance(allocateTags(1), text, null, node.container);
    fresh.tail = true;
    fresh.parentMirror = node.parentMirror;
    fresh.nextHydratable = null;
    fresh.boundaryClose = 0;
    return fresh;
  }
  if (node == null || node.isText !== true) {
    hydrateStats.misses++;
    if (__DEV__) {
      Devtools.emit('snapshot:miss', {expected: 'text:' + String(text).slice(0, 20), found: node == null ? 'none' : node.hostType + '#' + node.nativeTag});
    }
    if (Replay.tracing()) {
      Replay.trace('canHydrateTextInstance miss rendered=' + JSON.stringify(String(text).slice(0, 40)) + ' found=' + (node == null ? 'none' : node.hostType + '#' + node.nativeTag));
    }
    return null;
  }
  if (node.text !== text) {
    hydrateStats.misses++;
    if (Replay.tracing()) {
      Replay.trace('canHydrateTextInstance miss tag=' + node.nativeTag + ' replayed=' + JSON.stringify(String(node.text).slice(0, 40)) + ' rendered=' + JSON.stringify(String(text).slice(0, 40)));
    }
    if (__DEV__) {
      Devtools.emit('snapshot:miss', {expected: 'text:' + String(text).slice(0, 20), found: 'text:' + String(node.text).slice(0, 20), tag: node.nativeTag});
    }
    return null;
  }
  hydrateStats.canHits++;
  return node;
}

/** A tail slot's node joins its parent the way `createInstance` + `appendChild` would have put it there. */
function attachTail(node) {
  const parent = node.parentMirror;
  if (parent.placed) {
    place(node, parent.nativeTag);
  } else {
    appendInitialChild(parent, node);
  }
}

function hydrateInstance(node, type, props, hostContext, handle) {
  hydrateStats.instances++;
  if (node.tail === true && !isTailType(type)) {
    // A block, slot or signal text past the captured children: built exactly as a client render builds it. The
    // tail node is the instance React keeps, so it takes the new instance's fields; the children React hydrated
    // first (bottom-up) go where `appendInitialChild` puts them in that instance (a block's holes, a slot's list).
    const parentMirror = node.parentMirror;
    const pending = node.children;
    Object.assign(node, createInstance(type, props, node.container, hostContext, handle));
    node.parentMirror = parentMirror;
    node.freshTail = true;
    node.hydrated = true;
    if (pending != null) {
      for (let i = 0; i < pending.length; i++) {
        appendInitialChild(node, pending[i]);
      }
    }
    attachTail(node);
    return true;
  }
  if (type === 'LoomSignalText') {
    const ok = hydrateSignalText(node, props, handle);
    if (!ok && Replay.tracing()) {
      Replay.trace('hydrateInstance signal text failed tag=' + node.nativeTag);
    }
    return ok;
  }
  if (isBlockType(type)) {
    const ok = hydrateBlock(node, variantFor(props.desc, hostContext.isInAParentText), props, handle, Replay.digestProps);
    if (!ok && Replay.tracing()) {
      Replay.trace('hydrateInstance block failed tag=' + node.nativeTag);
    }
    return ok;
  }
  if (type === 'LoomTextSlot') {
    node.internalInstanceHandle = handle;
    return true;
  }
  if (node.tail === true) {
    if (type === 'RCTVirtualText' && !hostContext.isInAParentText) {
      type = 'RCTText';
    }
    const name = type === 'LoomText' ? (hostContext.isInAParentText ? 'RCTVirtualText' : 'RCTText') : type;
    try {
      node.type = getType(name);
    } catch (error) {
      if (Replay.tracing()) {
        Replay.trace('hydrate type unavailable ' + name + ': ' + String(error && error.message));
      }
      return false;
    }
    node.nativeTag = allocateTags(TEXT_TYPES.has(name) ? 2 : 1);
    node.currentProps = resolveProps(node, props);
    node.internalInstanceHandle = handle;
    node.hydrated = true;
    node.propCount = 0;
    attachTail(node);
    return true;
  }
  // The same rule as createInstance/createText/createSignalText, now that the element has rendered.
  const nativeName =
    type === 'LoomText' || type === 'LoomSignalText'
      ? hostContext.isInAParentText
        ? 'RCTVirtualText'
        : 'RCTText'
      : type;
  try {
    node.type = getType(nativeName);
  } catch (error) {
    // A component whose view config is still not registered: a clean fallback (React client-renders).
    if (Replay.tracing()) {
      Replay.trace('hydrate type unavailable ' + nativeName + ': ' + String(error && error.message));
    }
    return false;
  }
  node.currentProps = resolveProps(node, props);
  node.internalInstanceHandle = handle;
  node.hydrated = true;
  // The replayed node gets this instance's handle (and with it its event target).
  writeOp(OP_ADOPT, node.nativeTag, sideIndex(handle));
  if (props.loomListController !== undefined) {
    // An adopted LoomList host: its settings and data go out in this commit, as `place` sends them with a CREATE.
    node.list = props.loomListController;
    node.list.placed(node);
  }
  if (node.propsDiffer === true) {
    // Every prop this render holds over the replayed ones (same values rewrite to the same state).
    hydrateStats.patched++;
    writeUpdate(node, EMPTY_PROPS, node.currentProps);
  } else if (typeof props.nativeID === 'string') {
    // The digest leaves `nativeID` out (it is a render-order counter for animated views), so the replayed
    // view may carry another one: write this launch's.
    writeUpdate(node, EMPTY_PROPS, {nativeID: props.nativeID});
  }
  node.propCount = countProps(props);
  // React throws on a falsy return, whatever `currentProps` holds: this node was adopted, so true.
  return true;
}

/** A hydrated block attaches its inner refs in the commit (`commitHydratedInstance`). */
function finalizeHydratedChildren(instance) {
  return instance.block !== undefined && instance.freshTail !== true;
}

function commitHydratedInstance(instance) {
  // A fresh tail block attached its refs when it was placed.
  if (instance.block !== undefined && instance.freshTail !== true) {
    commitHydratedBlock(instance);
  }
}

function hydrateTextInstance(node, text, handle) {
  hydrateStats.texts++;
  node.internalInstanceHandle = handle;
  node.hydrated = true;
  if (node.tail === true) {
    attachTail(node);
    return true;
  }
  if (node.text !== text && Replay.tracing()) {
    Replay.trace('hydrateTextInstance mismatch tag=' + node.nativeTag + ' replayed=' + JSON.stringify(String(node.text).slice(0, 40)) + ' rendered=' + JSON.stringify(String(text).slice(0, 40)));
  }
  return node.text === text;
}

/** The client-render fallback: the root-level replay nodes are not adopted, so they are removed. */
function clearContainer(container) {
  if (container.hydratable == null) {
    return;
  }
  if (Replay.tracing()) {
    Replay.trace(
      'clearContainer first=' + (container.hydratable.first != null ? container.hydratable.first.nativeTag : 'none'),
    );
  }
  let node = container.hydratable.first;
  while (node != null) {
    writeOp(OP_REMOVE, containerTag(container), node.nativeTag);
    node = node.nextHydratable;
  }
  container.hydratable = null;
  Replay.setHydrating(false); // React client-renders this root: it will never reach commitHydratedContainer
  reportHydrationMismatch(container, 'root');
}

function commitHydratedContainer(container) {
  const hydratable = container.hydratable;
  let mirrorNodes = 0;
  const staleRoots = [];
  if (hydratable != null) {
    let node = hydratable.first;
    while (node != null) {
      mirrorNodes++;
      if (node.hydrated === false) {
        staleRoots.push(node);
      }
      node = node.nextHydratable;
    }
  }
  container.staleRoots = staleRoots.length === 0 ? null : staleRoots;
  if (Replay.tracing()) {
    Replay.trace(
      'commitHydratedContainer instances=' + hydrateStats.instances + ' texts=' + hydrateStats.texts + ' hits=' + hydrateStats.canHits + ' misses=' + hydrateStats.misses + ' patched=' + hydrateStats.patched + ' mirrorNodes=' + mirrorNodes + ' staleRoots=' + staleRoots.length,
    );
  }
  if (__DEV__) {
    Devtools.emit('snapshot:hydrate', {
      instances: hydrateStats.instances,
      texts: hydrateStats.texts,
      hits: hydrateStats.canHits,
      misses: hydrateStats.misses,
      patched: hydrateStats.patched,
      mirrorNodes,
      staleRoots: staleRoots.length,
    });
  }
  container.hydratable = null;
  Replay.setHydrating(false);
  container.hydratedPending = true;
  reportHydratedWhenSettled(container);
}

let boundariesClaimedHandler = null;

/** The renderer schedules the hydration of Suspense boundaries a commit left dehydrated (it owns the reconciler). */
function onBoundariesClaimed(handler) {
  boundariesClaimedHandler = handler;
}

// The first commit: Hermes allocates in its old generation until told TTI is reached (HermesInstance), and the
// launch-module polyfill (integration/launchModules.js) saves what this launch evaluated.
let ttiReported = false;

// `<ViewTransition>`: names applied before the commit are the old side, after it the new side.
let viewTransitionOld = [];
let viewTransitionNew = null;

// A LoomShell's placeholders dissolve instead of vanishing: before the batch that removes the placeholder layer the
// platform snapshots it, and afterwards fades the picture out over the new content (the exit animation of a view
// transition, without a React boundary). 120 ms, ease-out; reduced motion turns it off natively. Skipped while a
// React transition owns this commit.
const SHELL_FADE_TIMING = [180, 0, 0, 0, 1, 1];
let committingSurface = 0;

function fadeOutShellPlaceholders(placeholders) {
  if (
    !BoundaryAnimator.available ||
    committingSurface === 0 ||
    viewTransitionNew !== null ||
    viewTransitionOld.length > 0
  ) {
    return;
  }
  const old = [];
  for (let i = 0; i < placeholders.length; i++) {
    old.push(['loom-placeholder-' + placeholders[i], placeholders[i], null, SHELL_FADE_TIMING]);
  }
  BoundaryAnimator.begin(committingSurface, old);
  BoundaryAnimator.end(committingSurface, []);
}

function applyViewTransitionName(instance, name, className) {
  const classes = className == null ? null : String(className);
  const entry = [name, instance.nativeTag, classes, BoundaryAnimator.timingOfClass(classes)];
  (viewTransitionNew !== null ? viewTransitionNew : viewTransitionOld).push(entry);
}

function cancelViewTransitionName(instance) {
  if (viewTransitionNew !== null) {
    viewTransitionNew = viewTransitionNew.filter(entry => entry[1] !== instance.nativeTag);
  }
}

function startViewTransition(
  suspendedState,
  container,
  types,
  mutationCallback,
  layoutCallback,
  afterMutationCallback,
  spawnedWorkCallback,
  passiveCallback,
  errorCallback,
) {
  const surface = container.containerTag;
  const old = viewTransitionOld;
  viewTransitionOld = [];
  const native = BoundaryAnimator.available;
  if (native) {
    BoundaryAnimator.begin(surface, old);
  }
  viewTransitionNew = [];
  try {
    mutationCallback();
    layoutCallback();
    afterMutationCallback();
  } catch (error) {
    errorCallback(error);
  } finally {
    const next = viewTransitionNew;
    viewTransitionNew = null;
    if (native) {
      BoundaryAnimator.end(surface, next);
    }
  }
  spawnedWorkCallback();
  passiveCallback();
  return {surface};
}

// `<LoomScreenSnapshot>`: a placeholder view to fill with a stored screen, or a screen to capture, after this commit.
const screenSnapshotCalls = [];

// `LoomPerformance` profiling: the commit's duration (mutation through the native commit), only while recording.
let commitStartedAt = 0;
function prepareForCommit(container) {
  committingSurface = containerTag(container);
  switchRoot(committingSurface);
  if (__DEV__) {
    committingContainer = container;
  }
  if (global.__loomCommitRecorder !== undefined) {
    commitStartedAt = performance.now();
  }
  return null;
}

function resetAfterCommit(container) {
  if (waitingParents.size !== 0) {
    dropWaitingMirrors();
  }
  if (heldSince !== 0 && Date.now() - heldSince > HOLD_LIMIT_MS) {
    releaseHeldMirrors();
  }
  flushLists(container);
  if (hasOps()) {
    foldNativeSets(container);
    commit(container.containerTag);
    if (!ttiReported) {
      ttiReported = true;
      global.HermesInternal?.ttiReached?.();
      global.__loomLaunchCommitted?.();
    }
  }
  flushAnimatedConnects();
  flushHostLinks();
  if (screenSnapshotCalls.length > 0) {
    const ui = global.nativeFabricUIManager;
    for (const [method, surface, tag, id] of screenSnapshotCalls.splice(0)) {
      if (ui != null && typeof ui[method] === 'function') {
        ui[method](surface, tag, String(id));
      }
    }
  }
  const recordCommit = global.__loomCommitRecorder;
  if (recordCommit !== undefined && commitStartedAt > 0) {
    recordCommit(commitStartedAt, performance.now());
    commitStartedAt = 0;
  }
  // A catch-up mutes only its own commit: what its effects update afterwards is written as usual.
  setBoundUpdates(false);
  if (container.boundariesClaimed === true) {
    container.boundariesClaimed = false;
    if (boundariesClaimedHandler !== null) {
      boundariesClaimedHandler(container);
    }
  }
}

function getPublicInstance(instance) {
  if (instance.publicInstance === null) {
    if (instance.type == null) {
      return null; // a mirror node that was never hydrated (removed by the fallback)
    }
    instance.publicInstance = createPublicInstance(
      instance.nativeTag,
      instance.type.viewConfig,
      instance.internalInstanceHandle,
      instance.container.publicInstance,
    );
  }
  return instance.publicInstance;
}

setPublicInstanceGetter(getPublicInstance);

function getPublicTextInstance(instance) {
  if (instance.publicInstance === null) {
    instance.publicInstance = createPublicTextInstance(instance.internalInstanceHandle, instance.container.publicInstance);
  }
  return instance.publicInstance;
}

function detachDeletedInstance(instance) {
  if (instance.bindProps !== undefined) {
    forgetPlaced(instance.nativeTag);
  }
  if (__DEV__ && instance.nativeTag !== undefined) {
    require('./LoomNativeProblems').untrack(instance);
  }
  if (instance.list !== undefined) {
    instance.list.disposed();
    instance.list = undefined;
  }
  disposeBindings(instance, true);
  if (instance.block !== undefined) {
    detachBlock(instance);
  }
  instance.publicInstance = null;
  instance._node = null;
}

const {noop, returnFalse, returnNull, hooks: versionHooks} = require('./LoomReactVersion');

const hostConfig = {
  rendererVersion: '19.3.0',
  rendererPackageName: 'react-native-renderer',
  extraDevToolsConfig: null,
  supportsMutation: true,
  supportsPersistence: false,
  supportsHydration: true,
  supportsMicrotasks: true,
  supportsTestSelectors: false,
  isPrimaryRenderer: false,
  warnsIfNotActing: true,
  scheduleMicrotask: typeof queueMicrotask === 'function' ? queueMicrotask : setTimeout,
  scheduleTimeout: setTimeout,
  cancelTimeout: clearTimeout,
  noTimeout: -1,
  getPublicInstance,
  getRootHostContext: () => ROOT_CONTEXT,
  getChildHostContext,
  prepareForCommit,
  resetAfterCommit,
  createInstance: (type, props, container, hostContext, fiber) => {
    const instance = createInstance(type, props, container, hostContext, fiber);
    if (props.loomScreenShow != null) {
      screenSnapshotCalls.push(['loomScreenSnapshotShow', container.containerTag, instance.nativeTag, props.loomScreenShow]);
    }
    return instance;
  },
  createTextInstance,
  appendInitialChild,
  finalizeInitialChildren: returnFalse,
  shouldSetTextContent: returnFalse,
  appendChild,
  appendChildToContainer,
  insertBefore,
  insertInContainerBefore,
  removeChild,
  removeChildFromContainer,
  commitUpdate: (instance, type, oldProps, newProps) => {
    commitUpdate(instance, type, oldProps, newProps);
    if (newProps.loomScreenCapture != null && newProps.loomScreenCapture !== oldProps.loomScreenCapture) {
      screenSnapshotCalls.push(['loomScreenSnapshotCapture', instance.container.containerTag, instance.nativeTag, newProps.loomScreenCapture]);
    }
  },
  commitTextUpdate,
  commitMount: noop,
  resetTextContent: noop,
  hideInstance: hide,
  hideTextInstance: hide,
  unhideInstance: unhide,
  unhideTextInstance: unhide,
  clearContainer,
  detachDeletedInstance,
  // Hydration (first-screen snapshots). Suspense/Activity hydration is not used: the methods React
  // needs for a root without boundaries answer "nothing to hydrate", which makes it fall back.
  getFirstHydratableChildWithinContainer,
  getFirstHydratableChild,
  getNextHydratableSibling,
  // The reconciler the bundle resolves is react-reconciler 0.34 (React 19.3), not the 0.31 copy under
  // apps/loom-bench-app/node_modules. These signatures were checked against 0.34's source; the two
  // validators take (type, props, hostContext) / (text, hostContext) and return null when there is
  // nothing to warn about.
  validateHydratableInstance: returnFalse,
  validateHydratableTextInstance: returnFalse,
  describeHydratableInstanceForDevWarnings: returnNull,
  // Called once per commit when hydration support is on (no arguments, return ignored).
  flushHydrationEvents: noop,
  // 0.34's singleton/Activity hydration: nothing of the sort exists here, and these are only read
  // on those paths.
  getFirstHydratableChildWithinSingleton: returnNull,
  getNextHydratableSiblingAfterSingleton: returnNull,
  // 0.34's deferred hydration: no Activity boundary is ever hydratable in this renderer.
  canHydrateActivityInstance: (instance, rootOrSingleton) => {
    return null;
  },
  hydrateActivityInstance: noop,
  commitHydratedActivityInstance: noop,
  commitHydratedInstance,
  finalizeHydratedChildren,
  getFirstHydratableChildWithinActivityInstance: returnNull,
  getNextHydratableInstanceAfterActivityInstance: returnNull,
  hideDehydratedBoundary: noop,
  unhideDehydratedBoundary: noop,
  // `<ViewTransition>` (LoomViewTransitions): names are collected here and the platform measures, snapshots and
  // animates in the commit's frame, so React never waits for a layout.
  applyViewTransitionName,
  restoreViewTransitionName: noop,
  cancelViewTransitionName,
  cancelRootViewTransitionName: noop,
  restoreRootViewTransitionName: noop,
  cloneRootViewTransitionContainer: returnNull,
  removeRootViewTransitionClone: noop,
  measureInstance: instance => instance,
  measureClonedInstance: instance => instance,
  wasInstanceInViewport: () => true,
  hasInstanceChanged: () => true,
  hasInstanceAffectedParent: returnFalse,
  createViewTransitionInstance: name => ({name}),
  startViewTransition,
  startGestureTransition: returnNull,
  stopViewTransition: noop,
  addViewTransitionFinishedListener: (transition, callback) => setTimeout(callback, 250),
  getFirstHydratableChildWithinSuspenseInstance,
  getNextHydratableInstanceAfterSuspenseInstance,
  canHydrateInstance,
  canHydrateTextInstance,
  canHydrateSuspenseInstance,
  canHydrateFormStateMarker: returnNull,
  isFormStateMarkerMatching: returnFalse,
  hydrateInstance,
  hydrateTextInstance,
  hydrateSuspenseInstance: noop,
  commitHydratedContainer,
  commitHydratedSuspenseInstance,
  clearSuspenseBoundary: (parent, boundary) => clearBoundary(boundary),
  clearSuspenseBoundaryFromContainer: (container, boundary) => clearBoundary(boundary),
  shouldDeleteUnhydratedTailInstances: returnFalse,
  diffHydratedPropsForDevWarnings: returnNull,
  diffHydratedTextForDevWarnings: returnNull,
  isSuspenseInstancePending: returnFalse,
  isSuspenseInstanceFallback: returnFalse,
  getSuspenseInstanceFallbackErrorDetails: returnNull,
  registerSuspenseInstanceRetry: noop,
  getCurrentUpdatePriority,
  setCurrentUpdatePriority,
  resolveUpdatePriority,
  getInstanceFromNode: returnNull,
  beforeActiveInstanceBlur: noop,
  afterActiveInstanceBlur: noop,
  preparePortalMount: noop,
  prepareScopeUpdate: noop,
  getInstanceFromScope: returnNull,
  bindToConsole: (method, args, name) => Function.prototype.bind.apply(console[method], [console].concat(args)),

  ...versionHooks,
};

module.exports = {
  hostConfig,
  getPublicInstance,
  getPublicTextInstance,
  getCurrentUpdatePriority,
  setCurrentUpdatePriority,
  createHydratable,
  onBoundariesClaimed,
};
