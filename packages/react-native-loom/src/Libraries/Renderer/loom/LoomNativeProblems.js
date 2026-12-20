/**
 * Development only: native problems about one view (a mount failure, a component that is not linked) are shown with
 * the React component path of that view, e.g. `in Screen > Header > Avatar > RCTImageView`.
 */
'use strict';

const instances = new Map();
let installed = false;

function nameOf(type) {
  if (type == null) {
    return null;
  }
  if (typeof type === 'string') {
    return type;
  }
  if (typeof type === 'function') {
    return type.displayName || type.name || null;
  }
  if (typeof type === 'object') {
    if (type.displayName) {
      return type.displayName;
    }
    if (type.render != null) {
      return nameOf(type.render); // forwardRef
    }
    if (type.type != null) {
      return nameOf(type.type); // memo
    }
  }
  return null;
}

/** `Screen > Header > Avatar > RCTImageView`: the components that rendered the view, innermost last. */
function componentPath(instance) {
  const names = [];
  let fiber = instance.internalInstanceHandle;
  const host = instance.hostType ?? (instance.type != null ? instance.type.name : null);
  if (host != null) {
    names.push(String(host));
  }
  fiber = fiber != null ? fiber.return : null;
  while (fiber != null && names.length < 8) {
    if (typeof fiber.type !== 'string') {
      const name = nameOf(fiber.type);
      if (name != null && name !== names[names.length - 1]) {
        names.push(name);
      }
    }
    fiber = fiber.return;
  }
  return names.reverse().join(' > ');
}

function report(tag, message, isError) {
  const instance = instances.get(tag);
  const where =
    instance != null ? `\n    in ${componentPath(instance)}` : `\n    (view ${tag} is no longer mounted, so its component is unknown)`;
  const text = `Loom: ${message}${where}`;
  if (isError) {
    console.error(text);
  } else {
    console.warn(text);
  }
}

function install() {
  if (installed) {
    return;
  }
  installed = true;
  global.__loomReportNativeProblem = report;
  const manager = global.nativeFabricUIManager;
  if (manager != null && typeof manager.loomEnableProblemReports === 'function') {
    manager.loomEnableProblemReports();
  }
}

function track(instance) {
  if (!installed) {
    install();
  }
  instances.set(instance.nativeTag, instance);
}

function untrack(instance) {
  instances.delete(instance.nativeTag);
  if (instance.block != null && instance.block.nodes != null) {
    for (let i = 1; i < instance.block.nodes.length; i++) {
      instances.delete(instance.nativeTag + 2 * i);
    }
  }
}

/** A folded block's nodes have no instance of their own: each resolves to the block's fiber and its own host type. */
function trackBlock(block) {
  if (!installed) {
    install();
  }
  const nodes = block.block.nodes;
  for (let i = 0; i < nodes.length; i++) {
    instances.set(block.nativeTag + 2 * i, {internalInstanceHandle: block.internalInstanceHandle, hostType: nodes[i].hostType});
  }
}

module.exports = {track, trackBlock, untrack, componentPath};
