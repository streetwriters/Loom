/**
 * Type records (one per host type name, built from the view config), tag
 * allocation, root containers, and the instance classes.
 */
'use strict';

const {ViewConfigRegistry} = require('./LoomRNContract');
const {defineType, addStyleSource, forgetKey, forgetStyleKey} = require('./LoomBuffer');
const LoomApi = require('./LoomApi');

let nextTag = 2;

/** The first of `count` consecutive tags. Tags step by 2 and are never reused. */
function allocateTags(count) {
  const first = nextTag;
  nextTag += 2 * count;
  return first;
}

// Root containers by root tag. Inside a portal the host config receives the
// portal's container, which is a bare root tag; this maps it back.
const roots = new Map();

function registerRoot(tag, container) {
  roots.set(tag, container);
}

function unregisterRoot(tag) {
  roots.delete(tag);
}

function resolveContainer(container) {
  return typeof container === 'number' ? roots.get(container) : container;
}

const types = new Map();

/**
 * The record for a host type name: `{id, name, viewConfig, valid, attrs, process, diffs}`. The attribute tables fill
 * on first use of each prop name (LoomBuffer.js `resolveKey`); `valid` is the view config's `validAttributes`.
 */
function getType(name) {
  let type = types.get(name);
  if (type === undefined) {
    const viewConfig = ViewConfigRegistry.get(name);
    const valid = viewConfig.validAttributes;
    if (valid.style != null && typeof valid.style === 'object') {
      addStyleSource(valid.style, name + '.style');
    }
    // As Fabric: the native view is the config's `uiViewClassName`, and a config without `style` takes none.
    const host = viewConfig.uiViewClassName || name;
    LoomApi.extend(name, valid, host);
    type = {
      id: defineType(host),
      name,
      host,
      viewConfig,
      valid,
      styled: valid.style != null,
      expanding: expandingOf(valid),
      attrs: Object.create(null),
      process: Object.create(null),
      diffs: Object.create(null),
      nested: Object.create(null),
    };
    types.set(name, type);
  }
  return type;
}

/** The names of the props in `valid` whose `expand` may give style keys. */
function expandingOf(valid) {
  const names = [];
  for (const name in valid) {
    const config = valid[name];
    if (name !== 'style' && config != null && typeof config === 'object' && typeof config.expand === 'function') {
      names.push(name);
    }
  }
  return names;
}

LoomApi.onDefine((kind, entry) => {
  if (kind === 'style') {
    forgetStyleKey(entry.name);
    return;
  }
  types.forEach(type => {
    if (LoomApi.matches(entry.targets, type.name, type.host)) {
      type.valid[entry.name] = entry.config;
      type.expanding = expandingOf(type.valid);
      forgetKey(type, entry.name);
    }
  });
});

/**
 * Field names match Fabric's `canonical` object, so code that reads
 * `fiber.stateNode.node`, `stateNode.canonical.nativeTag`, `currentProps`,
 * `publicInstance` or `publicRootInstance` directly works unchanged.
 */
function Instance(tag, type, props, handle, container) {
  this.nativeTag = tag;
  this.type = type;
  this.currentProps = props;
  this.propCount = 0;
  this.internalInstanceHandle = handle;
  this.placed = false;
  this.hidden = false;
  this.children = null; // an array from the first appendInitialChild
  this.publicInstance = null;
  this.container = resolveContainer(container);
  this._node = null;
}

function TextInstance(tag, text, handle, container) {
  this.nativeTag = tag;
  this.text = text;
  this.internalInstanceHandle = handle;
  this.placed = false;
  this.hidden = false;
  this.publicInstance = null;
  this.container = resolveContainer(container);
  this._node = null;
}

const accessors = {
  node: {
    get() {
      if (this._node === null) {
        // Libraries turn the handle into a ShadowNode, which needs the component name and the fiber.
        const name = this.type !== undefined ? this.type.name : 'RCTRawText';
        this._node = global.nativeFabricUIManager.loomNode(
          this.nativeTag,
          name,
          this.internalInstanceHandle,
          this.container != null ? this.container.containerTag : undefined,
        );
      }
      return this._node;
    },
  },
  publicRootInstance: {
    get() {
      return this.container.publicInstance;
    },
  },
};
Object.defineProperties(TextInstance.prototype, accessors);
// Only host components have `canonical`: Fabric's text state is `{node}` alone.
Object.defineProperties(Instance.prototype, {
  ...accessors,
  canonical: {get() { return this; }},
  viewConfig: {get() { return this.type.viewConfig; }},
});

module.exports = {allocateTags, registerRoot, unregisterRoot, resolveContainer, getType, Instance, TextInstance};
