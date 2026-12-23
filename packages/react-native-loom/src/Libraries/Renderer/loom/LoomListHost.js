/**
 * The renderer's side of recycled cells (`@react-native-loom/list`): a host view of a cell registers its bindings (the
 * `loomBind` prop the compiler gives it, or the provenance a native component received as `loomProps`) with its cell,
 * and a commit flushes the lists' pending ops (programs, fields, cells) into the same buffer. Nothing here runs for a
 * view outside a cell.
 *
 * @format
 */
'use strict';

let flusher = null;
let syncFlush = null;
let boundUpdates = false;

/** LoomListController installs the flush once a list exists. */
function setListFlusher(fn) {
  flusher = fn;
}

/** The renderer installs its `flushSync` (LoomRenderer.js): a list renders its stale cells in one synchronous update. */
function setSyncFlush(fn) {
  syncFlush = fn;
}

/** Runs `fn`'s updates as one synchronous render and commit. */
function flushSync(fn) {
  if (syncFlush !== null) {
    syncFlush(fn);
  } else {
    fn();
  }
}

/**
 * A catch-up (Lists/LoomListController.js `_catchUpAtRest`): the cells render with the items native already bound into
 * them, so every prop and text they change is a value native shows. Their updates keep React's bookkeeping and write
 * nothing. On for one commit: `resetAfterCommit` turns it off, so what the commit's effects update is written.
 */
function setBoundUpdates(on) {
  boundUpdates = on;
}

function inBoundUpdates() {
  return boundUpdates;
}

/** Before a commit of `container` is sent: the lists of that container write what they have pending. */
function flushLists(container) {
  if (flusher !== null) {
    flusher(container);
  }
}

function showEntry(show) {
  return ['?', show, ['l', 'flex'], ['l', 'none']];
}

/** The bindings of a host element, or null: its `loomBind`, or what a native component got as `loomProps`. */
function hostBindOf(props) {
  const bind = props.loomBind;
  if (bind != null) {
    return bind;
  }
  const provenance = props.loomProps;
  if (provenance == null) {
    return null;
  }
  if (provenance.adapter !== undefined) {
    // A library component's native view (an adapter, `registerListAdapter`): its bindings from its final props.
    let entries;
    try {
      entries = provenance.adapter.host(provenance, props);
    } catch (error) {
      if (error == null || error.name !== 'Unbindable') {
        throw error;
      }
      provenance.cell.fail(error.message);
      return null;
    }
    return entries.length === 0 ? null : {cell: provenance.cell, entries};
  }
  if (provenance.host !== true) {
    return null;
  }
  const entries = [];
  for (const name in provenance.args) {
    entries.push([name, provenance.args[name]]);
  }
  if (provenance.show !== undefined) {
    entries.push(['style.display', showEntry(provenance.show)]);
  }
  if (provenance.getterSite !== undefined) {
    // From a props getter: the cell binds the site's props as its items show them.
    entries.getterSite = provenance.getterSite;
  }
  return entries.length === 0 && provenance.getterSite === undefined ? null : {cell: provenance.cell, entries};
}

function hasText(bind) {
  const entries = bind.entries;
  for (let i = 0; i < entries.length; i++) {
    if (entries[i][0] === 'text') {
      return true;
    }
  }
  return false;
}

/**
 * Registers a host view's bindings with its cell. `textTag` is the raw text node a text binding writes (a text view's
 * reserved `tag + 2`, or a block's text node). Returns true when the view has a text binding.
 */
function registerHostBind(tag, textTag, props, type) {
  const bind = hostBindOf(props);
  if (bind === null) {
    return false;
  }
  bind.cell.bind(tag, textTag, bind.entries, type);
  return hasText(bind);
}

/** True when a host view's bindings include a text binding: the view owns its text node. Registers nothing. */
function hostOwnsText(props) {
  const bind = hostBindOf(props);
  return bind !== null && hasText(bind);
}

// The tags a commit created for a cell's views, so a cell flushed with a tag no commit created (or one already deleted) is
// reported. On in dev and when an app sets `global.__LOOM_CHECKS__`; otherwise `placedTags` is null and each call is one compare.
const placedTags = __DEV__ || global.__LOOM_CHECKS__ === true ? new Set() : null;
let unplaced = 0;
if (placedTags !== null) {
  global.__LOOM_UNPLACED__ = 0;
}
function notePlaced(tag) {
  if (placedTags !== null) {
    placedTags.add(tag);
  }
}
function forgetPlaced(tag) {
  if (placedTags !== null) {
    placedTags.delete(tag);
  }
}
function checkPlaced(cell) {
  if (placedTags === null) {
    return;
  }
  for (const tag of cell.nodes.keys()) {
    if (!placedTags.has(tag)) {
      unplaced += 1;
      global.__LOOM_UNPLACED__ = unplaced;
      console.warn('Loom: a LoomList cell references tag ' + tag + ' that no commit created.');
    }
  }
}

module.exports = {notePlaced, forgetPlaced, checkPlaced, hostOwnsText, setListFlusher, setSyncFlush, flushSync, setBoundUpdates, inBoundUpdates, flushLists, hostBindOf, registerHostBind};
