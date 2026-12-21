/**
 * Blocks: a subtree of host views, texts and raw strings reconciled as ONE host
 * fiber of type 'LoomBlock'. React sees a single instance; this layer writes the inner nodes into
 * the commit buffer on mount and only the changed slots on update. Components inside the subtree
 * stay normal fibers as holes: they are the LoomBlock element's children, in hole order.
 *
 * A block is described statically with `defineBlock`:
 *   [typeName, props, children]   an element; props values may be `slot(n)` (dynamic)
 *   string | slot(n)              a raw text child (RCTRawText)
 *   hole(k)                       the k-th React child of the block element
 * and rendered as  createElement('LoomBlock', {desc, v: [slot values]}, ...holes).
 */
'use strict';

const {OP_TEXT, OP_ADOPT, sideIndex, writeProps, writeUpdate, writeOp, writeCreate, writeCreateText, sameProps, writeWord, writeStyle, writeDynamicEntries, defineTemplate, writeInstantiate, writePropEntries, INSTANTIATE_ROOT_EXTRAS, switchRoot} = require('./LoomBuffer');
const {registerHostBind, inBoundUpdates} = require('./LoomListHost');
const {allocateTags, getType, Instance} = require('./LoomTypes');
const Snapshot = require('./LoomSnapshot');
const Bind = require('./LoomBind');
const {isSignal, isSignalsUsed} = require('./LoomSignals');
const Sources = require('./LoomSources');

/** A bound node's props go through `resolveProps`: signals or native sources are in use. */
const Animated = require('./LoomAnimated');
function bindingUsed() {
  return isSignalsUsed() === true || Sources.isUsed() === true || Animated.isUsed();
}
const {STYLE_ID_KEY} = require('./LoomStyleIds');

function Slot(index) {
  this.index = index;
  this.signal = false;
  this.text = false; // a text child whose value the plugin could not type: LoomBlockRuntime `block` checks it
}

/** The host types of blocks: 'LoomBlock:<id>' (one per compiled tree). */
const isBlockType = type => typeof type === 'string' && type.startsWith('LoomBlock');
const isSlotValue = value => value instanceof Slot;
const slot = index => new Slot(index);
/** A text slot whose value is a signal: the raw text it makes is bound to it (a block-owned binding). */
const signalSlot = index => {
  const made = new Slot(index);
  made.signal = true;
  return made;
};
/** A text slot the compiler cannot type (a string, a number, nothing, or by mistake an element or a signal). */
const textSlot = index => {
  const made = new Slot(index);
  made.text = true;
  return made;
};
const hole = index => ({hole: index});

let mapTextProps = null;
let mapTextStyle = null;
/**
 * The native props of a Text node from its resolved props (Text.js `loomBlockTextProps`), and its native style from
 * its `style` alone (`loomBlockTextStyle`: nothing else depends on it); set by LoomBlockRuntime.
 */
function setTextMapper(mapper, styleMapper) {
  mapTextProps = mapper;
  mapTextStyle = styleMapper;
}

const OP_APPEND_TAG = 9; // OP_APPEND
const OP_INSERT_TAG = 10; // OP_INSERT
const OP_REMOVE_TAG = 11; // OP_REMOVE
const ELEMENT = 0;
const TEXT = 1;
const HOLE = 2;

/** A block description; the structure is built on first use, when the host types are registered. */
function defineBlock(spec) {
  return {spec, nodes: null, slots: null, holeNodes: null, virtual: null, viewHost: null, textHost: null, rootText: Array.isArray(spec) && spec[6] === 1};
}

/** The description to build for a root Text that sits inside another Text: the same tree, its root a virtual text. */
function variantFor(desc, inText) {
  if (!inText || desc.rootText !== true) {
    return desc;
  }
  if (desc.virtual === null) {
    desc.virtual = defineBlock(desc.spec);
    desc.virtual.isVirtual = true;
    desc.virtual.viewHost = desc.viewHost;
    desc.virtual.textHost = desc.textHost;
  }
  return desc.virtual;
}

const VIRTUAL_STRIPPED = {accessible: true, allowFontScaling: true, ellipsizeMode: true};

/** The native props of a Text node: mapped once when it has no dynamic prop (build), else on every resolve. */
function textNodeProps(node, props) {
  const mapped = mapTextProps(props);
  if (node.virtual) {
    for (const key in VIRTUAL_STRIPPED) {
      delete mapped[key];
    }
  }
  return mapped;
}

function build(desc) {
  const nodes = [];
  const slots = [];
  const holeNodes = [];
  const bindNodes = [];
  const target = (slotIndex, entry) => {
    (slots[slotIndex] || (slots[slotIndex] = [])).push(entry);
  };
  const add = (child, parent, position, inText) => {
    const index = nodes.length;
    if (typeof child === 'string' || child instanceof Slot) {
      const node = {kind: TEXT, index, text: typeof child === 'string' ? child : null, textSlot: child instanceof Slot ? child.index : -1, signal: child instanceof Slot && child.signal, children: null};
      nodes.push(node);
      if (node.textSlot >= 0) {
        target(node.textSlot, {node: index, text: true});
      }
      return node;
    }
    if (!Array.isArray(child)) {
      const node = {kind: HOLE, index, hole: child.hole, children: null, parent, position};
      nodes.push(node);
      holeNodes[child.hole] = node;
      return node;
    }
    const props = child[1];
    const isText = child[6] === 1;
    const virtual = isText && (inText || (parent === null && desc.isVirtual === true));
    const node = {kind: ELEMENT, index, type: getType(virtual ? 'RCTVirtualText' : child[0]), hostType: child[4], isText, virtual, staticProps: {}, dynamic: [], children: [], needsHandle: child[3] === true, bound: child[5] === true, parentIndex: parent === null ? -1 : parent.index, refSlot: -1, host: null, hostMaps: false, inline: false, textStatic: null, textStyleSlot: -1, bindSlot: -1, provenanceSlot: -1};
    nodes.push(node);
    for (const key in props) {
      const value = props[key];
      if (key === 'loomBind' && value instanceof Slot) {
        // A LoomList cell's bindings of this node (LoomListHost.js): registered with the cell, never a native prop.
        node.bindSlot = value.index;
        bindNodes.push(index);
        continue;
      }
      if (key === 'loomProps' && value instanceof Slot) {
        // A native component node that received item provenance: its bindings, the same way.
        node.provenanceSlot = value.index;
        bindNodes.push(index);
      }
      if (value instanceof Slot) {
        node.dynamic.push(key, value.index);
        target(value.index, {node: index, text: false, ref: key === 'ref'});
        if (key === 'ref') {
          node.refSlot = value.index;
        }
      } else {
        node.staticProps[key] = value;
      }
    }
    // A replaced View / Text with `loomHost`: a node runs it when it has a dynamic prop, or when the function maps props
    // (`loomHost.mapsProps`): a static `className` is then a prop to map too.
    const nodeHost = isText ? desc.textHost : desc.viewHost;
    if (nodeHost !== null && nodeHost !== undefined && child[8] === undefined && (node.dynamic.length > 0 || nodeHost.mapsProps === true)) {
      node.host = nodeHost;
      node.hostMaps = nodeHost.mapsProps === true;
    }
    if (child[6] === 4) {
      node.host = require('../../Components/Pressable/Pressable').loomHost;
      node.hostMaps = true;
    }
    if (isText && node.dynamic.length === 0 && !node.hostMaps) {
      node.staticProps = textNodeProps(node, node.staticProps); // fully static: mapped once
    } else if (isText && !node.hostMaps && typeof mapTextStyle === 'function') {
      const styleSlot = textStyleSlot(node);
      if (styleSlot !== -2) {
        // Only its style (or ref) changes: the rest is mapped once, the style per resolve (`mapTextStyle`).
        const mapped = textNodeProps(node, {...node.staticProps, style: styleSlot >= 0 ? undefined : node.staticProps.style});
        if (styleSlot >= 0) {
          delete mapped.style;
        }
        node.textStatic = mapped;
        node.textStyleSlot = styleSlot;
      }
    }
    if (__DEV__ && node.dynamic.length === 0 && !node.hostMaps) {
      Object.freeze(node.staticProps); // shared by every instance of the block (`resolveNodeProps`)
    }
    const children = child[2] || [];
    for (let i = 0; i < children.length; i++) {
      node.children.push(add(children[i], node, i, isText));
    }
    // A text node whose only child is its text carries it in its own CREATE (see `placeNode`).
    node.inline = node.children.length === 1 && node.children[0].kind === TEXT && node.type.name !== 'RCTView';
    return node;
  };
  add(desc.spec, null, 0, false);
  desc.nodes = nodes;
  desc.hasBound = nodes.some(node => node.bound === true); // a node binds signal props: deleting a block walks it
  desc.slots = slots;
  desc.holeNodes = holeNodes;
  desc.bindNodes = bindNodes;
}

/** The raw text node a text binding of element `node` writes: its inline text, or its text child. */
function textTagOf(block, node) {
  const tag = tagOf(block, node.index);
  if (node.inline) {
    return tag + 2;
  }
  const children = node.children;
  for (let i = 0; i < children.length; i++) {
    if (children[i].kind === TEXT) {
      return tagOf(block, children[i].index);
    }
  }
  return tag + 2;
}

/** The block is in the commit: the nodes of a LoomList cell register their bindings with it (LoomListHost.js). */
function registerBinds(block, values, previous) {
  const bindNodes = block.block.bindNodes;
  for (let i = 0; i < bindNodes.length; i++) {
    const node = block.block.nodes[bindNodes[i]];
    const slot = node.bindSlot >= 0 ? node.bindSlot : node.provenanceSlot;
    const value = values[slot];
    if (value == null || (previous !== null && previous[slot] === value)) {
      continue;
    }
    const props = node.bindSlot >= 0 ? {loomBind: value} : {loomProps: value};
    registerHostBind(tagOf(block, node.index), textTagOf(block, node), props, node.type);
  }
}

/**
 * An inner node of a block: its instance handle and its host instance in one object, shaped like a host-component
 * fiber for the code that reads handles (`tag`, `stateNode`, `return`). Everything derivable from the block is
 * read through the prototype, so a node costs one allocation with seven fields.
 */
function BlockNode(block, index, parent, tag) {
  this.block = block;
  this.index = index;
  this.nativeTag = tag;
  this.return = parent;
  this.propCount = 0;
}
BlockNode.prototype = Object.create(Instance.prototype);
// Rarely set, so not stored by the constructor (one is made per inner node of every placed block): an instance
// that sets one gets its own property.
BlockNode.prototype.publicInstance = null;
BlockNode.prototype._node = null;
BlockNode.prototype.bindings = null; // the signal bindings of this node (LoomBind.js), owned by the block
BlockNode.prototype.nativeSignalBound = false;
Object.defineProperties(BlockNode.prototype, {
  tag: {value: 5},
  placed: {value: true},
  hidden: {value: false},
  children: {value: null},
  stateNode: {get() { return this; }},
  internalInstanceHandle: {get() { return this; }},
  type: {get() { return this.block.block.nodes[this.index].type; }},
  container: {get() { return this.block.container; }},
  // The committed props: the block's slot values are updated in the commit.
  // A bound prop writes the props it resolved (LoomBind.js `writeBound`), which are the committed ones.
  currentProps: {
    get() { return this.block.props[this.index]; },
    set(value) { this.block.props[this.index] = value; },
  },
});

let publicInstanceOf = null;
/** The host config's `getPublicInstance`, set by it (this module cannot import it). */
function setPublicInstanceGetter(getter) {
  publicInstanceOf = getter;
}

/** Calls a ref (callback or object) with the instance's public instance; remembers how to detach it again. */
function attachRef(block, index, instance, ref) {
  if (ref == null) {
    return;
  }
  const value = publicInstanceOf(instance);
  let cleanup = null;
  if (typeof ref === 'function') {
    const result = ref(value);
    cleanup = typeof result === 'function' ? result : null;
  } else {
    ref.current = value;
  }
  (block.refs || (block.refs = {}))[index] = {ref, cleanup};
}

/** A node's props as its host function reads them: the static ones and the slot values, before a Text's mapping. */
function rawNodeProps(node, values) {
  const props = {...node.staticProps};
  const dynamic = node.dynamic;
  for (let i = 0; i < dynamic.length; i += 2) {
    props[dynamic[i]] = values[dynamic[i + 1]];
  }
  return props;
}

/** The value of a React context at a node, read from the nearest provider above it (the handles chain up to React's fibers). */
function readContext(handle, context) {
  for (let fiber = handle; fiber != null; fiber = fiber.return) {
    if (fiber.tag === 10 && (fiber.type === context || fiber.type._context === context)) {
      return fiber.memoizedProps.value;
    }
  }
  return context._currentValue;
}

/**
 * Runs a node's host function (`loomHost` of a replaced View / Text): `{props, ref, subscribe}` or null. The function
 * may return the ref callback alone. The result is kept for the node (`block.hosts`), where `attachNodeRef` finds it.
 */
function runHost(block, node, values) {
  const index = node.index;
  if (block.hostState === null) {
    block.hostState = [];
  }
  const env = {
    ref: node.refSlot >= 0 ? values[node.refSlot] : undefined,
    read: context => readContext(block.internalInstanceHandle, context),
    state: block.hostState[index] || (block.hostState[index] = {}),
    invalidate: () => queueRefresh(block, index),
  };
  const result = node.host(rawNodeProps(node, values), env);
  const hosted = result == null ? null : typeof result === 'function' ? {props: undefined, ref: result, subscribe: undefined} : result;
  if (block.hosts === null) {
    block.hosts = [];
  }
  block.hosts[index] = hosted;
  return hosted;
}

/**
 * Attaches the node's ref: its own ref prop, or, for a node of a replaced View / Text with a `loomHost`, the ref callback
 * that function returned (it forwards the node's own ref, which it got as `env.ref`), and subscribes to what the
 * function asked to follow.
 */
function attachNodeRef(block, index, node, instance, values) {
  let ref = node.refSlot >= 0 ? values[node.refSlot] : undefined;
  if (node.host !== null) {
    const hosted = node.hostMaps && block.hosts !== null && block.hosts[index] !== undefined ? block.hosts[index] : runHost(block, node, values);
    if (hosted !== null) {
      disposeHostSub(block, index);
      if (typeof hosted.subscribe === 'function') {
        const unsubscribe = hosted.subscribe(() => queueRefresh(block, index));
        if (typeof unsubscribe === 'function') {
          (block.hostSubs || (block.hostSubs = []))[index] = unsubscribe;
        }
      }
      if (hosted.ref != null) {
        // A library links the node to its native one, which exists once this commit's operations are sent.
        (pendingHostLinks || (pendingHostLinks = [])).push({block, index, instance, ref: hosted.ref});
        return;
      }
    }
  }
  attachRef(block, index, instance, ref);
}

function disposeHostSub(block, index) {
  const subs = block.hostSubs;
  if (subs !== null && subs !== undefined && subs[index] !== undefined) {
    const unsubscribe = subs[index];
    subs[index] = undefined;
    unsubscribe();
  }
}

let refreshQueue = null;

/**
 * A notification from what a host function follows: the node is refreshed after the notifier returns. Refreshing
 * subscribes again, and a library notifying its listeners from a set it iterates would call the new subscription too.
 */
function queueRefresh(block, index) {
  if (refreshQueue === null) {
    refreshQueue = [];
    Promise.resolve().then(() => {
      const queued = refreshQueue;
      refreshQueue = null;
      for (let i = 0; i < queued.length; i++) {
        refreshHosted(queued[i].block, queued[i].index);
      }
    });
  }
  for (let i = 0; i < refreshQueue.length; i++) {
    if (refreshQueue[i].block === block && refreshQueue[i].index === index) {
      return;
    }
  }
  refreshQueue.push({block, index});
}

/** What a node's host function follows changed: its props are resolved again and written, with no render. */
function refreshHosted(block, index) {
  if (block.deleted === true || block.block === undefined) {
    return;
  }
  const node = block.block.nodes[index];
  const owner = index === 0 ? block : block.instances[index];
  if (node === undefined || node.host === null || owner === undefined) {
    return;
  }
  const before = index === 0 ? block.currentProps : block.props[index];
  const after = node.hostMaps ? resolveNodeProps(node, block.values, block) : before;
  if (!node.hostMaps) {
    runHost(block, node, block.values);
  }
  block.props[index] = after;
  if (index === 0) {
    block.currentProps = after;
  }
  disposeHostSub(block, index);
  const hosted = block.hosts[index];
  if (hosted != null && typeof hosted.subscribe === 'function') {
    const unsubscribe = hosted.subscribe(() => queueRefresh(block, index));
    if (typeof unsubscribe === 'function') {
      (block.hostSubs || (block.hostSubs = []))[index] = unsubscribe;
    }
  }
  if (!sameProps(before, after, owner.propCount)) {
    switchRoot(typeof block.container === 'number' ? block.container : block.container.containerTag);
    writeUpdate(owner, before, after);
    Bind.scheduleBoundCommit(block.container);
  }
}

let pendingHostLinks = null;

/** After a commit: attaches the refs of nodes whose host function returned one (the nodes are created natively now). */
function flushHostLinks() {
  if (pendingHostLinks === null) {
    return;
  }
  const links = pendingHostLinks;
  pendingHostLinks = null;
  for (let i = 0; i < links.length; i++) {
    attachRef(links[i].block, links[i].index, links[i].instance, links[i].ref);
  }
}

/** The node's ref is detached, or the block deleted, before the commit ended: its pending link is dropped. */
function dropHostLinks(block, index) {
  if (pendingHostLinks !== null) {
    pendingHostLinks = pendingHostLinks.filter(link => link.block !== block || (index >= 0 && link.index !== index));
  }
}

function detachRef(block, index) {
  dropHostLinks(block, index);
  const entry = block.refs !== undefined && block.refs !== null ? block.refs[index] : undefined;
  if (entry === undefined) {
    return;
  }
  block.refs[index] = undefined;
  if (entry.cleanup !== null) {
    entry.cleanup();
  } else if (typeof entry.ref === 'function') {
    entry.ref(null);
  } else {
    entry.ref.current = null;
  }
}

/** The block is deleted: its inner refs are detached, as React detaches the refs of deleted host components. */
function detachBlock(block) {
  dropHostLinks(block, -1);
  const hosts = block.hosts;
  if (hosts !== null && hosts !== undefined) {
    for (let i = 0; i < hosts.length; i++) {
      const hosted = hosts[i];
      if (hosted != null && typeof hosted.dispose === 'function') {
        hosted.dispose();
      }
    }
  }
  if (block.hostSubs !== null && block.hostSubs !== undefined) {
    for (let i = 0; i < block.hostSubs.length; i++) {
      disposeHostSub(block, i);
    }
  }
  if (block.refs === null && block.texts === null && block.table === null && block.block.hasBound === false) {
    return; // nothing in the block holds a ref or a binding: no walk (most blocks)
  }
  if (block.refs) {
    for (const index in block.refs) {
      detachRef(block, Number(index));
    }
  }
  // The block owns the bindings of its inner nodes (the signal props and signal texts inside it).
  const instances = block.instances;
  if (instances !== undefined) {
    for (let i = 0; i < instances.length; i++) {
      const inner = instances[i];
      // Most inner nodes bind nothing: checked here, not by a call per node.
      if (inner !== undefined && (inner.bindings != null || inner.nativeSignalBound === true)) {
        Bind.disposeBindings(inner, true);
      }
    }
  }
  if (block.table !== null && block.table !== undefined) {
    Bind.tableDispose(block.table);
    block.table = null;
  }
  const texts = block.texts;
  if (texts !== null && texts !== undefined) {
    for (let i = 0; i < texts.length; i++) {
      if (texts[i] !== undefined) {
        Bind.disposeBindings(texts[i], true);
      }
    }
  }
}

function resolveNodeProps(node, values, block) {
  const props = resolveFoldedNodeProps(node, values, block);
  return block !== undefined && node.index === 0 ? withExtras(props, block.extras) : props;
}

/**
 * Props a library cloned onto the block element (a touchable's `accessible` and responder handlers) are the root
 * view's, as they are for the View element the block replaced. The one place they join the root's own.
 */
function withExtras(props, extras) {
  return extras === null || extras === undefined ? props : {...props, ...extras};
}

/**
 * An element made with a block element's type and other children than its holes (`cloneElement(view, props, ...children)`,
 * or a copy of its props with new children): the View it replaced would have taken them in place of all of its own,
 * which a block, keeping its static children in the descriptor, cannot. Such an element is the plain host view of the
 * block's root, in whichever direction it changes, so React replaces the fiber when an element turns into the other.
 * Returns `{type, props}` of that view, or null when the props are the block's own.
 */
function plainViewOf(props) {
  const desc = props.desc;
  const children = props.children === undefined ? null : props.children;
  if (desc === undefined || children === (props.h === undefined ? null : props.h)) {
    return null;
  }
  if (desc.nodes === null) {
    build(desc);
  }
  const root = desc.nodes[0];
  if (root.isText) {
    return null;
  }
  const merged = {...resolveFoldedNodeProps(root, props.v)};
  for (const key in props) {
    if (key !== 'desc' && key !== 'v' && key !== 'h') {
      merged[key] = props[key];
    }
  }
  return {type: root.hostType, props: merged};
}

/** The props a block element carries besides its own (`desc`, `v`, `h`, `children`), or null. */
function extrasOf(props) {
  let extras = null;
  for (const key in props) {
    if (key !== 'desc' && key !== 'v' && key !== 'h' && key !== 'children') {
      (extras || (extras = {}))[key] = props[key];
    }
  }
  return extras;
}

function sameExtras(a, b) {
  if (a === b) {
    return true;
  }
  if (a === null || b === null || a === undefined || b === undefined) {
    return false;
  }
  let count = 0;
  for (const key in a) {
    if (a[key] !== b[key]) {
      return false;
    }
    count++;
  }
  for (const key in b) {
    count--;
  }
  return count === 0;
}

function resolveFoldedNodeProps(node, values, block) {
  if (node.hostMaps && block !== undefined) {
    // The host function maps the props: its result also holds the node's ref and subscription (`attachNodeRef`).
    const hosted = runHost(block, node, values);
    const props = hosted !== null && hosted.props != null ? hosted.props : rawNodeProps(node, values);
    if (!node.isText) {
      return props;
    }
    const mapped = textNodeProps(node, props);
    if (mapped !== null) {
      return mapped;
    }
    // The library set a prop only an unfolded Text handles (a selection color, accessibility): the node keeps its own
    // props, which the compiler checked a folded Text can take.
    if (__DEV__) {
      console.warn('Loom: a folded Text got a prop from ' + (node.host.name || 'a library') + ' that only an unfolded Text handles; it is left out.');
    }
    return textNodeProps(node, rawNodeProps(node, values));
  }
  const dynamic = node.dynamic;
  if (dynamic.length === 0) {
    return node.staticProps; // nothing in it changes: every instance shares it (frozen in development)
  }
  const textStatic = node.textStatic;
  if (textStatic !== null) {
    if (node.textStyleSlot < 0) {
      return textStatic; // only its ref is dynamic, and a Text's native props leave the ref out
    }
    const mapped = {...textStatic};
    mapped.style = mapTextStyle(values[node.textStyleSlot]);
    return mapped;
  }
  const props = {...node.staticProps};
  for (let i = 0; i < dynamic.length; i += 2) {
    props[dynamic[i]] = values[dynamic[i + 1]];
  }
  return node.isText ? textNodeProps(node, props) : props;
}

/**
 * The host instance of a block element: an `Instance` for the root node plus the block state. `desc` is the
 * block's description and `values` its slot values (`props.v`).
 */
function createBlockInstance(desc, values, props, container, fiber) {
  if (desc.nodes === null) {
    build(desc);
  }
  const instance = new Instance(allocateTags(desc.nodes.length), desc.nodes[0].type, props, fiber, container);
  instance.block = desc;
  instance.values = values;
  instance.extras = extrasOf(props);
  instance.holes = [];
  instance.propCounts = [];
  instance.props = []; // the committed props of every element node, by index: what the next update compares against
  instance.pseudo = null;
  instance.instances = []; // inner nodes that have an instance handle (events, refs): the Instance of each
  instance.refs = null;
  instance.hosts = null; // the result of each node's host function, by node index (`runHost`)
  instance.hostSubs = null; // the subscriptions those results asked for, by node index
  instance.hostState = null; // the state each node's host function keeps between runs, by node index
  instance.texts = null; // the raw text instances that carry a signal binding, by node index
  instance.table = null; // the TextTable that binds the block's other signal texts (LoomBind.js)
  instance.tags = null; // a hydrated block: the replayed tag of each node (a mounted block's are contiguous)
  return instance;
}

/** The native tag of node `index`: contiguous from the root for a mounted block, the replayed ones for a hydrated block. */
function tagOf(block, index) {
  return block.tags === null ? block.nativeTag + 2 * index : block.tags[index];
}

/**
 * The text a TEXT node starts with. A text slot that holds a signal (marked by the compiler, or found here) makes its
 * raw text instance, which carries the binding, here.
 */
function startText(block, node) {
  if (node.textSlot < 0) {
    return node.text;
  }
  const value = block.values[node.textSlot];
  if (!node.signal && !isSignal(value)) {
    return value;
  }
  const instance = Bind.createBlockText(tagOf(block, node.index), value, block.container);
  (block.texts || (block.texts = []))[node.index] = instance;
  return instance.text;
}

/** The signal text instance of a TEXT node, if it shows a signal. */
function signalTextOf(block, index) {
  return block.texts !== null && block.texts !== undefined ? block.texts[index] : undefined;
}

/** The text node is in the commit: a native signal can now address it. */
function textPlaced(block, node) {
  const instance = signalTextOf(block, node.index);
  if (instance !== undefined) {
    instance.placed = true;
    Bind.placedSignalText(instance);
  }
}

function placeNode(block, index, placeHole, parentTag, capturing) {
  const node = block.block.nodes[index];
  const tag = tagOf(block, index);
  if (node.kind === TEXT) {
    const text = startText(block, node);
    writeCreateText(tag, sideIndex(text), parentTag);
    if (capturing) {
      Snapshot.record({nativeTag: tag, type: undefined, text});
    }
    textPlaced(block, node);
    return;
  }
  const children = node.children;
  // A text node whose only child is its text carries it in its own CREATE (the text node, the next one in
  // preorder, has the tag + 2 that native gives an inline raw text).
  const inline = node.inline;
  let props = resolveNodeProps(node, block.values, block);
  // Every element node gets an instance handle shaped like the parts of a fiber the event and public-instance
  // code reads: the Instance as `stateNode`, the parent node's handle (or the block's own fiber) as `return`.
  // Native reports an event only for a node that has a handle, and a touch lands on the innermost node, so a
  // handler on an ancestor is reached only if every node below it has one too.
  let handle = index === 0 ? block.internalInstanceHandle : null;
  let instance = index === 0 ? block : null;
  if (index > 0) {
    const parentInstance = node.parentIndex === 0 ? block : block.instances[node.parentIndex];
    instance = new BlockNode(block, index, parentInstance.internalInstanceHandle, tag);
    block.instances[index] = instance;
    handle = instance;
  }
  if (node.bound && bindingUsed()) {
    // The signal props of this node: the block owns their bindings, on this node's instance.
    props = Bind.resolveProps(instance, props);
  }
  block.props[index] = props;
  if (index === 0) {
    block.currentProps = props; // the root's handlers are read from here
  }
  const inlineText = inline ? startText(block, children[0]) : undefined;
  writeCreate(tag, node.type.id, sideIndex(handle), parentTag, inline ? sideIndex(inlineText) : -1);
  block.propCounts[index] = writeProps(node.type, props);
  if (capturing) {
    // Capture records what an unfolded render would have: the same host type, native type and props, and the
    // inline text as a node of its own, so a replay of this screen hydrates an unfolded render with the same hits.
    Snapshot.record({nativeTag: tag, type: node.type, hostType: node.hostType, currentProps: props});
    if (inline) {
      Snapshot.record({nativeTag: tag + 2, type: undefined, text: inlineText});
    }
  }
  if (inline) {
    textPlaced(block, children[0]);
  }
  if (instance !== null) {
    instance.propCount = block.propCounts[index];
    if (node.refSlot >= 0 || node.host !== null) {
      attachNodeRef(block, index, node, instance, block.values);
    }
  }
  for (let i = inline ? 1 : 0; i < children.length; i++) {
    const child = children[i];
    if (child.kind === HOLE) {
      // A hole is a LoomSlot instance: the host children of one component, which may be none, one or
      // several, and may change later. Its children link themselves to this node in their CREATEs.
      const slot = block.holes[child.hole];
      if (slot !== undefined) {
        slot.owner = block;
        slot.hole = child;
        slot.parentTag = tag;
        slot.placed = true;
        for (let k = 0; k < slot.children.length; k++) {
          const hosted = slot.children[k];
          if (hosted.placed) {
            writeOp(OP_APPEND_TAG, tag, hosted.nativeTag);
          } else {
            placeHole(hosted, tag);
          }
        }
      }
    } else {
      placeNode(block, child.index, placeHole, tag, capturing);
    }
  }
}

/** The host instance of a `LoomSlot`: no native node of its own, only the place in the block where its children go. */
function createSlotInstance(fiber) {
  return {isSlot: true, internalInstanceHandle: fiber === undefined ? null : fiber, holeIndex: undefined, children: [], owner: null, hole: null, parentTag: 0, placed: false};
}

/** The tag of the first native node after a slot in its parent (a later static node, or a later slot's first child); 0 for the end. */
function beforeTagOf(slot) {
  const node = slot.hole.parent;
  const kids = node.children;
  for (let i = slot.hole.position + 1; i < kids.length; i++) {
    const kid = kids[i];
    if (kid.kind === HOLE) {
      const later = slot.owner.holes[kid.hole];
      if (later !== undefined && later.children.length > 0) {
        return later.children[0].nativeTag;
      }
    } else {
      return tagOf(slot.owner, kid.index);
    }
  }
  return 0;
}

function unlistChild(slot, child) {
  const at = slot.children.indexOf(child);
  if (at >= 0) {
    slot.children.splice(at, 1);
  }
}

/** A host child appears in a placed slot: it goes before whatever follows the slot in the block. */
function slotAppend(slot, child, placeChild) {
  if (child.placed) {
    unlistChild(slot, child); // a move: the child is already listed
  }
  slot.children.push(child);
  if (!slot.placed) {
    return; // placed with the block
  }
  const before = beforeTagOf(slot);
  if (before === 0) {
    if (child.placed) {
      writeOp(OP_APPEND_TAG, slot.parentTag, child.nativeTag);
    } else {
      placeChild(child, slot.parentTag);
    }
  } else {
    if (!child.placed) {
      placeChild(child, 0);
    }
    writeOp(OP_INSERT_TAG, slot.parentTag, child.nativeTag, before);
  }
}

function slotInsert(slot, child, beforeChild, placeChild) {
  if (child.placed) {
    unlistChild(slot, child);
  }
  const index = slot.children.indexOf(beforeChild);
  slot.children.splice(index < 0 ? slot.children.length : index, 0, child);
  if (!slot.placed) {
    return;
  }
  if (!child.placed) {
    placeChild(child, 0);
  }
  writeOp(OP_INSERT_TAG, slot.parentTag, child.nativeTag, beforeChild.nativeTag);
}

function slotRemove(slot, child) {
  const index = slot.children.indexOf(child);
  if (index >= 0) {
    slot.children.splice(index, 1);
  }
  if (slot.placed) {
    writeOp(OP_REMOVE_TAG, slot.parentTag, child.nativeTag);
  }
}

/**
 * Puts a hole's slot into its place in a block that is already on screen: the slot learns its parent node, and the
 * host children it already holds are written there, before whatever follows the hole.
 */
function attachHole(block, slot, index, placeChild) {
  const hole = block.block.holeNodes[index];
  if (hole === undefined) {
    // More holes than the block describes: the shape is part of the element's key, so this cannot come from the
    // fold. Nothing is written and nothing throws; the slot's children stay off screen.
    if (__DEV__) {
      console.error('LoomBlock: a block has more holes (' + (index + 1) + ') than its description. The extra hole is not shown.');
    }
    slot.owner = null;
    slot.placed = false;
    return;
  }
  const held = slot.children;
  slot.children = [];
  slot.owner = block;
  slot.hole = hole;
  slot.parentTag = tagOf(block, hole.parent.index);
  slot.placed = true;
  for (let i = 0; i < held.length; i++) {
    slotAppend(slot, held[i], placeChild);
  }
}

/** Takes a hole's children off screen; the slot keeps them (they are re-placed when it attaches again). */
function detachHole(slot) {
  if (slot.placed) {
    for (let i = 0; i < slot.children.length; i++) {
      writeOp(OP_REMOVE_TAG, slot.parentTag, slot.children[i].nativeTag);
    }
  }
  slot.placed = false;
  slot.owner = null;
}

/**
 * The index of the hole a host child of the block belongs to: the `index` of the block's own React child above it.
 * The holes are the block's direct children, a fixed list, so an index never shifts.
 */
function holeIndexOf(block, child) {
  let fiber = child.internalInstanceHandle;
  while (fiber !== null && fiber !== undefined) {
    const parent = fiber.return;
    if (parent !== null && parent !== undefined && isBlockType(parent.type)) {
      return fiber.index;
    }
    fiber = parent;
  }
  return -1;
}

/** The slot of hole `index`, made when React first puts a host child in it; placed at once if the block is on screen. */
function holeSlotAt(block, index, placeChild) {
  let slot = block.holes[index];
  if (slot === undefined) {
    slot = createSlotInstance();
    slot.holeIndex = index;
    block.holes[index] = slot;
    if (block.placed) {
      attachHole(block, slot, index, placeChild);
    }
  }
  return slot;
}

/** React mounted a host child (or a `LoomTextSlot`, which is a hole of its own) directly in a block. */
function blockAppendHole(block, child, placeChild) {
  const index = holeIndexOf(block, child);
  if (index < 0) {
    return; // not a hole of this block: nothing to place
  }
  if (child.isSlot === true) {
    child.holeIndex = index;
    block.holes[index] = child;
    if (block.placed) {
      attachHole(block, child, index, placeChild);
    }
    return;
  }
  const slot = holeSlotAt(block, index, placeChild);
  child.holeSlot = slot;
  slotAppend(slot, child, placeChild);
}

/** A host child mounted before another one of the block. */
function blockInsertHole(block, child, before, placeChild) {
  if (child.isSlot === true) {
    blockAppendHole(block, child, placeChild);
    return;
  }
  const index = holeIndexOf(block, child);
  if (index < 0) {
    return;
  }
  const slot = holeSlotAt(block, index, placeChild);
  child.holeSlot = slot;
  if (before.holeSlot === slot) {
    slotInsert(slot, child, before, placeChild);
  } else {
    slotAppend(slot, child, placeChild); // `before` is in a later hole: this one goes at the end of its own
  }
}

/** A host child of the block unmounted: it leaves its hole (a `LoomTextSlot` leaves with all it holds). */
function blockRemoveHole(block, child) {
  if (child.isSlot === true) {
    if (child.holeIndex !== undefined && block.holes[child.holeIndex] === child) {
      detachHole(child);
      block.holes[child.holeIndex] = undefined;
    }
    return;
  }
  const slot = child.holeSlot;
  if (slot !== undefined) {
    slotRemove(slot, child);
    child.holeSlot = undefined;
  }
}

// ---- snapshot hydration: a replayed screen is adopted one block at a time ----------------------------------------

/** The host type a node's record carries: what an unfolded render passes for it (LoomSnapshot `record`). */
const recordedType = node => (node.isText ? 'LoomText' : node.hostType);

/**
 * Matches a block's description against the replayed node `root` (a hydration mirror, LoomHostConfig
 * `createHydratable`): every element and text of the description must be there, in order, and a hole takes the
 * number of replayed nodes its capture recorded (`holeCounts`, LoomSnapshot `annotateBlocks`). Returns
 * `{nodes, holes}` (the mirror node of each description node, and the mirror nodes of each hole) or null.
 */
function matchBlock(desc, root) {
  if (desc.nodes === null) {
    build(desc);
  }
  const nodes = new Array(desc.nodes.length);
  const holes = new Array(desc.holeNodes.length);
  const matchNode = (node, mirror) => {
    if (mirror == null || mirror.isText === true || mirror.tail === true || mirror.hostType !== recordedType(node)) {
      return false;
    }
    if (mirror.boundaryOpen > 0 || mirror.boundaryClose > 0 || mirror.shellPlaceholders != null) {
      return false; // a Suspense boundary or a shell inside a block's own nodes: not a shape the block makes
    }
    nodes[node.index] = mirror;
    const counts = mirror.holeCounts != null ? mirror.holeCounts : null;
    let cursor = mirror.firstHydratable;
    let holeAt = 0;
    const children = node.children;
    for (let i = 0; i < children.length; i++) {
      const child = children[i];
      if (child.kind === TEXT) {
        if (cursor == null || cursor.isText !== true) {
          return false;
        }
        nodes[child.index] = cursor;
        cursor = cursor.nextHydratable;
      } else if (child.kind === HOLE) {
        let take;
        if (counts !== null && holeAt < counts.length) {
          take = counts[holeAt];
        } else if (counts === null) {
          // No record of the holes (an unfolded capture): a parent's only hole takes what its static nodes leave.
          let after = 0;
          for (let j = i + 1; j < children.length; j++) {
            if (children[j].kind === HOLE) {
              return false;
            }
            after++;
          }
          let left = 0;
          for (let n = cursor; n != null; n = n.nextHydratable) {
            left++;
          }
          take = left - after;
          if (take < 0) {
            return false;
          }
        } else {
          return false;
        }
        holeAt++;
        const content = [];
        while (cursor != null && content.length < take) {
          content.push(cursor);
          cursor = cursor.nextHydratable;
        }
        if (content.length !== take) {
          return false;
        }
        holes[child.hole] = content;
      } else {
        if (!matchNode(child, cursor)) {
          return false;
        }
        cursor = cursor.nextHydratable;
      }
    }
    return cursor == null && (counts === null || holeAt === counts.length);
  };
  if (!matchNode(desc.nodes[0], root)) {
    return null;
  }
  // React hydrates the holes as the block's own children, one after the other: their replayed nodes become one
  // chain, the root's first hydratable child. A hole inside a Text is a `LoomTextSlot` fiber: a slot stands for it.
  let head = null;
  let last = null;
  const link = item => {
    item.inBlockHole = true;
    if (last === null) {
      head = item;
    } else {
      last.nextHydratable = item;
    }
    last = item;
  };
  for (let k = 0; k < holes.length; k++) {
    const content = holes[k] || (holes[k] = []);
    for (let i = 0; i < content.length; i++) {
      content[i].nextHydratable = null;
    }
    if (desc.holeNodes[k].parent.isText) {
      const slot = createSlotInstance();
      slot.hydrating = true;
      slot.holeIndex = k;
      slot.nextHydratable = null;
      slot.boundaryClose = 0;
      slot.firstHydratable = content.length > 0 ? content[0] : null;
      for (let i = 0; i < content.length; i++) {
        content[i].inBlockHole = true;
        content[i].nextHydratable = i + 1 < content.length ? content[i + 1] : null;
      }
      holes[k] = slot;
      link(slot);
    } else {
      for (let i = 0; i < content.length; i++) {
        link(content[i]);
      }
    }
  }
  if (last !== null) {
    last.nextHydratable = null;
  }
  // Where the next hole's replayed nodes start, from each node of a hole: a hole that renders fewer nodes than the
  // capture leaves React at a node of its own when it moves on to the next hole (`nextHoleOf`).
  let nextStart = null;
  for (let k = holes.length - 1; k >= 0; k--) {
    const held = holes[k];
    const content = held.isSlot === true ? [held] : held;
    for (let i = 0; i < content.length; i++) {
      content[i].holeNext = nextStart;
      content[i].holeOwner = root;
      content[i].holeAt = k;
    }
    if (content.length > 0) {
      nextStart = content[0];
    }
  }
  root.firstHydratable = head;
  return {nodes, holes};
}

/**
 * The first replayed node of the hole after `node`'s, when `node` is a replayed node of a block's hole and a later
 * hole has nodes (else null). React walks a block's holes as one list of children: once a hole rendered fewer nodes
 * than the capture, the next hole's first element is offered one of this hole's leftover nodes; the claim is retried
 * at the next hole's start, and the leftovers are removed with the block (`hydrateBlock`).
 */
function nextHoleOf(node) {
  if (node == null || node.inBlockHole !== true || node.holeNext == null) {
    return null;
  }
  const next = node.holeNext;
  // Only forward, within the same block: a node another block matched since carries that block's links.
  return next.holeOwner === node.holeOwner && next.holeAt > node.holeAt ? next : null;
}

/**
 * The replayed root `instance` becomes the block (its `canHydrateInstance` matched it, `matchBlock`): every inner node
 * is adopted under its replayed tag and gets this render's props, and each hole's hydrated nodes go into its slot.
 * Called after React hydrated the holes; false when a hole hydrated other nodes than the capture recorded.
 */
function hydrateBlock(instance, desc, props, handle, digestProps) {
  const match = instance.blockMatch;
  instance.blockMatch = undefined;
  if (desc.nodes === null) {
    build(desc);
  }
  const values = props.v;
  instance.type = desc.nodes[0].type;
  instance.internalInstanceHandle = handle;
  instance.block = desc;
  instance.values = values;
  instance.extras = extrasOf(props);
  instance.holes = [];
  instance.propCounts = [];
  instance.props = [];
  instance.pseudo = null;
  instance.instances = [];
  instance.refs = null;
  instance.hosts = null;
  instance.hostSubs = null;
  instance.hostState = null;
  instance.texts = null;
  instance.table = null;
  instance.hydrated = true;
  const tags = new Array(desc.nodes.length);
  for (let i = 0; i < tags.length; i++) {
    const mirror = match.nodes[i];
    if (mirror !== undefined) {
      tags[i] = mirror.nativeTag; // a hole has no node of its own: no tag
      mirror.hydrated = true;
    }
  }
  instance.tags = tags;
  for (let index = 0; index < desc.nodes.length; index++) {
    const node = desc.nodes[index];
    const mirror = match.nodes[index];
    const tag = tags[index];
    if (node.kind === HOLE) {
      continue;
    }
    if (node.kind === TEXT) {
      if (node.textSlot >= 0 && (node.signal || isSignal(values[node.textSlot]))) {
        const text = Bind.createBlockText(tag, values[node.textSlot], instance.container);
        (instance.texts || (instance.texts = []))[index] = text;
        text.placed = true;
        if (text.text !== mirror.text) {
          writeOp(OP_TEXT, tag, sideIndex(text.text));
        }
        Bind.placedSignalText(text);
      } else {
        const text = node.textSlot >= 0 ? values[node.textSlot] : node.text;
        if (text !== mirror.text) {
          writeOp(OP_TEXT, tag, sideIndex(text)); // the screen moved on since the capture: this launch's text
        }
      }
      continue;
    }
    let owner = instance;
    let nodeHandle = handle;
    if (index > 0) {
      const parentInstance = node.parentIndex === 0 ? instance : instance.instances[node.parentIndex];
      owner = new BlockNode(instance, index, parentInstance.internalInstanceHandle, tag);
      instance.instances[index] = owner;
      nodeHandle = owner;
    }
    let nodeProps = resolveNodeProps(node, values, instance);
    if (node.bound && bindingUsed()) {
      nodeProps = Bind.resolveProps(owner, nodeProps);
    }
    instance.props[index] = nodeProps;
    if (index === 0) {
      instance.currentProps = nodeProps;
    }
    // The replayed node gets this node's handle (and with it its event target), and this render's props when the
    // replayed ones differ.
    writeOp(OP_ADOPT, tag, sideIndex(nodeHandle));
    let count = 0;
    for (const key in nodeProps) {
      count++;
    }
    instance.propCounts[index] = count;
    if (mirror.propsHash !== digestProps(nodeProps, node.type.viewConfig != null ? node.type.viewConfig.validAttributes : null)) {
      writeUpdate({nativeTag: tag, type: node.type, propCount: 0}, EMPTY, nodeProps);
    }
    if (index > 0) {
      owner.propCount = count;
    } else {
      instance.propCount = count;
    }
  }
  for (let k = 0; k < match.holes.length; k++) {
    const holeNode = desc.holeNodes[k];
    const held = match.holes[k];
    let slot;
    if (held.isSlot === true) {
      slot = held;
      slot.hydrating = false;
      if (slot.internalInstanceHandle == null || slot.internalInstanceHandle.index !== k) {
        return false;
      }
      for (let n = slot.firstHydratable; n != null; n = n.nextHydratable) {
        if (n.hydrated !== true) {
          return false;
        }
        slot.children.push(n);
      }
      slot.firstHydratable = null;
    } else {
      slot = createSlotInstance();
      slot.holeIndex = k;
      for (let i = 0; i < held.length; i++) {
        const child = held[i];
        if (child.hydrated !== true) {
          // The hole rendered fewer nodes than the capture (a `{ready && <X />}` that is false now): the rest are
          // stale, removed as a plain parent's unclaimed replayed children are (LoomHostConfig `dropStaleMirror`).
          writeOp(OP_REMOVE_TAG, tags[holeNode.parent.index], child.nativeTag);
          continue;
        }
        if (holeIndexOf(instance, child) !== k) {
          return false; // the hole rendered other nodes than the capture recorded for it
        }
        child.holeSlot = slot;
        slot.children.push(child);
      }
    }
    slot.owner = instance;
    slot.hole = holeNode;
    slot.parentTag = tags[holeNode.parent.index];
    slot.placed = true;
    instance.holes[k] = slot;
  }
  instance.firstHydratable = null;
  return true;
}

/** The commit of a hydrated block: the refs of its inner nodes are attached now, as placing a block attaches them. */
function commitHydratedBlock(instance) {
  const nodes = instance.block.nodes;
  for (let index = 0; index < nodes.length; index++) {
    const node = nodes[index];
    if (node.kind === ELEMENT && (node.refSlot >= 0 || node.host !== null)) {
      attachNodeRef(instance, index, node, index === 0 ? instance : instance.instances[index], instance.values);
    }
  }
}

const EMPTY = {};

/** Writes the whole block (every inner node, and the holes' own subtrees), linked to `parentTag`. */
function placeBlock(block, placeHole, parentTag) {
  const capturing = Snapshot.isCapturing();
  if (capturing || !placeTemplate(block, placeHole, parentTag)) {
    placeNode(block, 0, placeHole, parentTag, capturing);
  }
  if (block.block.bindNodes.length !== 0) {
    registerBinds(block, block.values, null);
  }
}

// Template node flags (LoomCommitFormat.h `TemplateFlag`).
const T_INLINE = 1;
const T_FULL_PROPS = 2;
const T_STYLE_DYNAMIC = 4;
const T_DYNAMIC_PROPS = 8;
const T_OWN_HANDLE = 16;
const T_DYNAMIC_TEXT = 32;
// Template node kinds.
const T_ELEMENT = 0;
const T_RAW_TEXT = 1;
const T_SKIP = 2;

const HANDLER = /^on[A-Z]/;

/**
 * A Text node whose only dynamic props are its style and ref: the slot of its style (-1: static), else -2 (another
 * prop is dynamic, and the whole set is mapped per instance).
 */
function textStyleSlot(node) {
  const dynamic = node.dynamic;
  let slot = -1;
  for (let i = 0; i < dynamic.length; i += 2) {
    if (dynamic[i] === 'style') {
      slot = dynamic[i + 1];
    } else if (dynamic[i] !== 'ref') {
      return -2;
    }
  }
  return slot;
}

/** An element node with a handler or a ref: it gets an instance handle of its own (`BlockNode`). */
function ownsHandle(node) {
  if (node.refSlot >= 0 || node.host !== null) {
    return true;
  }
  for (const key in node.staticProps) {
    if (HANDLER.test(key)) {
      return true;
    }
  }
  const dynamic = node.dynamic;
  for (let i = 0; i < dynamic.length; i += 2) {
    if (HANDLER.test(dynamic[i])) {
      return true;
    }
  }
  return false;
}

/**
 * The block's template: its static part, defined natively once (LoomBuffer `defineTemplate`), so a mount sends only
 * the slot values and native creates the nodes (LoomCommitReader `instantiateOp`). 0 when the block takes the
 * per-node path: it binds signal props or texts, or a hole is not the last child of its node (a hole's children are
 * appended after the template's nodes).
 *
 * Nodes without a handler or ref get no `BlockNode`: native gives them the instance handle of their nearest such
 * ancestor (the block's own at the root), which is where an event they receive starts its walk up the tree.
 */
function templateOf(desc) {
  desc.templateId = 0;
  const nodes = desc.nodes;
  // A writer without templates (a test's stand-in), or turned off (`global.__LOOM_TEMPLATES = false`, for A/B runs).
  if (typeof defineTemplate !== 'function' || global.__LOOM_TEMPLATES === false) {
    return 0;
  }
  for (let i = 0; i < nodes.length; i++) {
    if (nodes[i].kind === ELEMENT && nodes[i].hostMaps) {
      return 0; // a node's props come from a library's function, per instance: the nodes are placed one by one
    }
  }
  const plans = [];
  const records = [];
  const textSlots = [];
  const boundSlots = []; // the values of nodes that may bind a signal (the compiler could not rule it out)
  for (let i = 0; i < nodes.length; i++) {
    plans.push({kind: T_SKIP, flags: 0, parentIndex: -1, handleSource: 0, styleSlot: -1, textStyle: false});
  }
  for (let i = 0; i < nodes.length; i++) {
    const node = nodes[i];
    if (node.kind !== ELEMENT) {
      continue;
    }
    const children = node.children;
    for (let c = 0; c < children.length; c++) {
      const child = children[c];
      plans[child.index].parentIndex = i;
      if (child.kind === HOLE && c !== children.length - 1) {
        return 0;
      }
    }
  }
  for (let i = 0; i < nodes.length; i++) {
    const node = nodes[i];
    const plan = plans[i];
    if (node.kind === TEXT) {
      if (node.textSlot >= 0) {
        textSlots.push(node.textSlot);
      }
      const inlined = plan.parentIndex >= 0 && nodes[plan.parentIndex].inline === true;
      if (!inlined) {
        plan.kind = T_RAW_TEXT;
        plan.flags = node.textSlot >= 0 ? T_DYNAMIC_TEXT : 0;
      }
      records.push({kind: plan.kind, parentIndex: plan.parentIndex, flags: plan.flags, text: node.textSlot >= 0 ? null : node.text});
      continue;
    }
    if (node.kind !== ELEMENT) {
      records.push({kind: T_SKIP});
      continue;
    }
    plan.kind = T_ELEMENT;
    if (node.bound) {
      for (let d = 0; d < node.dynamic.length; d += 2) {
        if (node.dynamic[d] !== 'ref') {
          boundSlots.push(node.dynamic[d + 1]);
        }
      }
    }
    const own = i > 0 && ownsHandle(node);
    plan.handleSource = i === 0 || own ? i : plans[plan.parentIndex].handleSource;
    let flags = own ? T_OWN_HANDLE : 0;
    let staticProps = node.staticProps;
    let staticStyle = staticProps.style;
    if (node.type.styled === false || node.type.expanding.length !== 0) {
      flags |= T_FULL_PROPS; // its style is composed from its props (LoomBuffer.js `styleOf`), per instance
      staticProps = EMPTY;
      staticStyle = undefined;
    } else if (node.isText && node.dynamic.length > 0) {
      if (node.textStatic === null) {
        flags |= T_FULL_PROPS; // its props are mapped in JS (Text.js) from the whole set, per instance
        staticProps = EMPTY;
        staticStyle = undefined;
      } else {
        // Its other props were mapped once (`build`); a dynamic style is mapped per instance.
        staticProps = node.textStatic;
        staticStyle = staticProps.style;
        if (node.textStyleSlot >= 0) {
          flags |= T_STYLE_DYNAMIC;
          plan.styleSlot = node.textStyleSlot;
          plan.textStyle = true;
        }
      }
    } else {
      for (let d = 0; d < node.dynamic.length; d += 2) {
        if (node.dynamic[d] === 'style') {
          flags |= T_STYLE_DYNAMIC;
          plan.styleSlot = node.dynamic[d + 1];
          staticStyle = undefined;
        } else {
          flags |= T_DYNAMIC_PROPS;
        }
      }
    }
    let text = null;
    if (node.inline) {
      flags |= T_INLINE;
      const child = node.children[0];
      if (child.textSlot >= 0) {
        flags |= T_DYNAMIC_TEXT;
      } else {
        text = child.text;
      }
    }
    plan.flags = flags;
    records.push({
      kind: T_ELEMENT,
      type: node.type,
      parentIndex: plan.parentIndex,
      handleSource: plan.handleSource,
      flags,
      props: staticProps,
      style: staticStyle,
      text,
    });
  }
  desc.templatePlans = plans;
  desc.textSlots = textSlots;
  desc.boundSlots = boundSlots;
  desc.templateId = defineTemplate(records);
  return desc.templateId;
}

/**
 * True when `value` is a signal or holds one where `resolveProps` would bind it (an array or plain object, a few levels
 * down). A StyleSheet style is not looked into: its values go to native as a registered style, never bound.
 */
function holdsSignal(value, depth) {
  if (value === null || (typeof value !== 'object' && typeof value !== 'function')) {
    return false;
  }
  if (isSignal(value) || Sources.isNativeValue(value) || Sources.isSource(value) || Animated.isAnimatedNode(value)) {
    return true;
  }
  if (depth >= 5 || typeof value !== 'object') {
    return false;
  }
  if (Array.isArray(value)) {
    for (let i = 0; i < value.length; i++) {
      if (holdsSignal(value[i], depth + 1)) {
        return true;
      }
    }
    return false;
  }
  if (value[STYLE_ID_KEY] !== undefined) {
    return false;
  }
  for (const key in value) {
    if (holdsSignal(value[key], depth + 1)) {
      return true;
    }
  }
  return false;
}

function countKeys(props) {
  let count = 0;
  for (const key in props) {
    count++;
  }
  return count;
}

/** The `BlockNode` of a template-placed node that had none (native gave it its nearest handled ancestor's handle). */
function innerInstanceOf(block, index) {
  const plans = block.block.templatePlans;
  const owner = plans[plans[index].parentIndex].handleSource;
  const parentInstance = owner === 0 ? block : block.instances[owner];
  const inner = new BlockNode(block, index, parentInstance.internalInstanceHandle, tagOf(block, index));
  inner.propCount = block.propCounts[index];
  block.instances[index] = inner;
  return inner;
}

/**
 * Places a block through its template: one `INSTANTIATE` with the instance's slot values. False when the block takes
 * the per-node path (no template, or a text slot holds a signal).
 */
function placeTemplate(block, placeHole, parentTag) {
  const desc = block.block;
  const id = desc.templateId !== undefined ? desc.templateId : templateOf(desc);
  if (id === 0) {
    return false;
  }
  const values = block.values;
  const textSlots = desc.textSlots;
  let signalTexts = null; // text slot -> the raw text instance that shows a signal there
  for (let i = 0; i < textSlots.length; i++) {
    if (isSignal(values[textSlots[i]])) {
      (signalTexts || (signalTexts = {}))[textSlots[i]] = null;
    }
  }
  if (bindingUsed()) {
    // A value that binds a signal or a native source needs its node's instance from the start: the per-node path.
    const boundSlots = desc.boundSlots;
    for (let i = 0; i < boundSlots.length; i++) {
      if (holdsSignal(values[boundSlots[i]], 0)) {
        return false;
      }
    }
  }
  const nodes = desc.nodes;
  const plans = desc.templatePlans;
  if (signalTexts !== null) {
    // Production binds a block's signal texts through one table; development keeps one binding each, for devtools.
    const textTables = global.__LOOM_TEXT_TABLE === true || (global.__LOOM_TEXT_TABLE !== false && !__DEV__);
    for (let i = 0; i < nodes.length; i++) {
      const textNode = nodes[i];
      if (textNode.kind === TEXT && textNode.textSlot >= 0 && signalTexts[textNode.textSlot] === null) {
        const value = values[textNode.textSlot];
        if (textTables && Bind.tableEligible(value)) {
          const table = block.table !== null ? block.table : (block.table = Bind.createTable(block.container));
          const shown = Bind.textOf(value); // before the table adopts an expression's links
          if (Bind.tableAdd(table, value, tagOf(block, i))) {
            signalTexts[textNode.textSlot] = shown;
            continue;
          }
        }
        const text = Bind.createBlockText(tagOf(block, i), value, block.container);
        (block.texts || (block.texts = []))[i] = text;
        signalTexts[textNode.textSlot] = text;
      }
    }
  }
  // Props a library cloned onto the root ride in its own create, after its dynamic entries (a full-props root has them in its block).
  const rootExtras = block.extras !== null && block.extras !== undefined && (plans[0].flags & T_FULL_PROPS) === 0;
  writeInstantiate(rootExtras ? id | INSTANTIATE_ROOT_EXTRAS : id, block.nativeTag, parentTag, sideIndex(block.internalInstanceHandle));
  for (let i = 0; i < nodes.length; i++) {
    const plan = plans[i];
    if (plan.kind === T_SKIP) {
      continue;
    }
    const node = nodes[i];
    const flags = plan.flags;
    if (plan.kind === T_RAW_TEXT) {
      if ((flags & T_DYNAMIC_TEXT) !== 0) {
        writeWord(sideIndex(slotText(signalTexts, values, node.textSlot)));
      }
      continue;
    }
    // The root and the nodes with a handle of their own keep their committed props: events and refs read them.
    // Every other node's are resolved when an update first needs them (`updateBlock`).
    let props = null;
    if (i === 0 || (flags & T_OWN_HANDLE) !== 0) {
      props = resolveNodeProps(node, values, block);
      const count = countKeys(props);
      block.props[i] = props;
      block.propCounts[i] = count;
      if (i === 0) {
        block.currentProps = props;
        block.propCount = count;
      } else {
        const owner = plans[plan.parentIndex].handleSource;
        const parentInstance = owner === 0 ? block : block.instances[owner];
        const inner = new BlockNode(block, i, parentInstance.internalInstanceHandle, tagOf(block, i));
        inner.propCount = count;
        block.instances[i] = inner;
        writeWord(sideIndex(inner));
      }
    }
    if ((flags & T_FULL_PROPS) !== 0) {
      if (props === null) {
        props = resolveNodeProps(node, values, block);
        block.props[i] = props;
      }
      block.propCounts[i] = writeProps(node.type, props);
    } else {
      if ((flags & T_DYNAMIC_PROPS) !== 0) {
        writeDynamicEntries(node.type, node.dynamic, values);
      }
      if (i === 0 && rootExtras) {
        writePropEntries(node.type, block.extras);
      }
      if ((flags & T_STYLE_DYNAMIC) !== 0) {
        const style = values[plan.styleSlot];
        writeStyle(plan.textStyle === false ? style : props !== null ? props.style : mapTextStyle(style));
      }
    }
    if ((flags & T_DYNAMIC_TEXT) !== 0) {
      writeWord(sideIndex(slotText(signalTexts, values, node.children[0].textSlot)));
    }
  }
  // A hole is its node's last child: its children are appended after the template's nodes, in order.
  const holeNodes = desc.holeNodes;
  for (let h = 0; h < holeNodes.length; h++) {
    const child = holeNodes[h];
    const slot = child !== undefined ? block.holes[child.hole] : undefined;
    if (slot === undefined) {
      continue;
    }
    const tag = tagOf(block, child.parent.index);
    slot.owner = block;
    slot.hole = child;
    slot.parentTag = tag;
    slot.placed = true;
    for (let k = 0; k < slot.children.length; k++) {
      const hosted = slot.children[k];
      if (hosted.placed) {
        writeOp(OP_APPEND_TAG, tag, hosted.nativeTag);
      } else {
        placeHole(hosted, tag);
      }
    }
  }
  for (let i = 0; i < nodes.length; i++) {
    const node = nodes[i];
    if (node.kind === ELEMENT && (node.refSlot >= 0 || node.host !== null)) {
      attachNodeRef(block, i, node, i === 0 ? block : block.instances[i], values);
    }
  }
  if (signalTexts !== null) {
    for (let i = 0; i < nodes.length; i++) {
      if (nodes[i].kind === TEXT) {
        textPlaced(block, nodes[i]);
      }
    }
  }
  return true;
}

/** The text a template writes for a text slot: a signal's current text, else the slot's value. */
function slotText(signalTexts, values, slot) {
  if (signalTexts !== null) {
    const text = signalTexts[slot];
    if (text != null) {
      return typeof text === 'string' ? text : text.text;
    }
  }
  return values[slot];
}

/** Writes only what the changed slots touch. */
function updateBlock(block, oldProps, newProps) {
  const oldValues = block.values;
  const newValues = newProps.v;
  block.values = newValues;
  const desc = block.block;
  if (desc.bindNodes.length !== 0) {
    registerBinds(block, newValues, oldValues);
  }
  let changedNodes = null;
  const extras = extrasOf(newProps);
  if (!sameExtras(block.extras, extras)) {
    block.extras = extras;
    changedNodes = [0];
  }
  for (let s = 0; s < newValues.length; s++) {
    if (oldValues[s] === newValues[s]) {
      continue;
    }
    const targets = desc.slots[s];
    if (targets === undefined) {
      continue;
    }
    for (let t = 0; t < targets.length; t++) {
      const target = targets[t];
      if (target.text) {
        if (block.table !== null && block.table !== undefined) {
          Bind.tableRelease(block.table, tagOf(block, target.node)); // the slot's value changed: it binds again below
        }
        const bound = signalTextOf(block, target.node);
        const value = newValues[s];
        if (bound !== undefined && isSignal(value)) {
          // A different signal for this text: the binding moves to it and the text is written once.
          Bind.repointSignalText(bound, value);
          continue;
        }
        let text = value;
        if (bound !== undefined) {
          Bind.disposeBindings(bound); // the text stopped showing a signal
          block.texts[target.node] = undefined;
        } else if (isSignal(value)) {
          const instance = Bind.createBlockText(tagOf(block, target.node), value, block.container);
          block.texts = block.texts || [];
          block.texts[target.node] = instance;
          instance.placed = true;
          text = instance.text;
          Bind.placedSignalText(instance);
        }
        if (!inBoundUpdates()) {
          writeOp(OP_TEXT, tagOf(block, target.node), sideIndex(text));
          if (Snapshot.isCapturing()) {
            Snapshot.refresh({nativeTag: tagOf(block, target.node), type: undefined, text});
          }
        }
      } else {
        if (target.ref && desc.nodes[target.node].host === null) {
          // A new ref: the old one is detached, the new one attached (as React does on an update).
          const owner = target.node === 0 ? block : block.instances[target.node];
          detachRef(block, target.node);
          attachRef(block, target.node, owner, newValues[s]);
        }
        // A plain array: a block update touches a few nodes, and a Set costs a native call per add and per step.
        if (changedNodes === null) {
          changedNodes = [target.node];
        } else if (changedNodes.indexOf(target.node) === -1) {
          changedNodes.push(target.node);
        }
      }
    }
  }
  if (changedNodes !== null) {
    if (block.pseudo === null) {
      block.pseudo = [];
    }
    for (let c = 0; c < changedNodes.length; c++) {
      const index = changedNodes[c];
      const node = desc.nodes[index];
      const owner = index === 0 ? block : block.instances[index];
      let before = index === 0 ? block.currentProps : block.props[index];
      if (before === undefined) {
        // Placed through a template: the props it was created with, resolved now from the slot values it had.
        before = resolveNodeProps(node, oldValues);
        block.propCounts[index] = countKeys(before);
      }
      let pseudo = owner !== undefined && owner !== null ? owner : block.pseudo[index];
      if (pseudo === undefined) {
        pseudo = block.pseudo[index] = {nativeTag: tagOf(block, index), type: node.type, propCount: block.propCounts[index]};
      }
      let after = resolveNodeProps(node, newValues, block);
      if (node.bound && bindingUsed()) {
        let bindOwner = owner;
        if (bindOwner === undefined && holdsSignal(after, 0)) {
          // Placed through a template with no instance of its own: it binds a signal from now on.
          bindOwner = innerInstanceOf(block, index);
          pseudo = bindOwner;
        }
        if (bindOwner !== undefined) {
          // Bindings whose signal is unchanged stay; a different signal is re-pointed; a dropped one is disposed.
          after = Bind.resolveProps(bindOwner, after);
        }
      }
      block.props[index] = after;
      if (index === 0) {
        block.currentProps = after; // the handlers listeners read are the committed ones
      }
      if (node.host !== null && owner !== undefined && owner !== null) {
        // The node's host function runs again with the new props, as the replaced component's ref callback would.
        detachRef(block, index);
        attachNodeRef(block, index, node, owner, newValues);
      }
      if (!sameProps(before, after, pseudo.propCount)) {
        writeUpdate(pseudo, before, after);
        if (Snapshot.isCapturing()) {
          Snapshot.refresh({nativeTag: tagOf(block, index), type: node.type, hostType: node.hostType, currentProps: after});
        }
      }
    }
  }
}

module.exports = {
  build, plainViewOf,
  nextHoleOf,
  matchBlock, hydrateBlock, commitHydratedBlock, isBlockType, isSlotValue, textSlot, setTextMapper, variantFor, setPublicInstanceGetter, detachBlock, defineBlock, slot, signalSlot, hole, createBlockInstance, placeBlock, updateBlock, flushHostLinks, createSlotInstance, slotAppend, slotInsert, slotRemove, blockAppendHole, blockInsertHole, blockRemoveHole};
