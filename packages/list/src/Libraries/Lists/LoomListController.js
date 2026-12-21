/**
 * The JS half of one LoomList: it keeps the data, diffs each new `data` into one splice, sends each item's
 * fields (the values of the paths its type's bindings read), registers the pool's cells with their bindings, and
 * forwards item-scoped signal writes. Scrolling never comes back here: native binds items into cells by itself. JS
 * hears about pool growth, values-mode assignments, missing fields and the list events.
 *
 * The host config calls `placed` (with the list's CREATE), `updated` (with each commitUpdate) and `disposed`, and
 * every commit of the list's container flushes what is pending (`flush`, through LoomListHost).
 *
 * @flow
 * @format
 */

'use strict';

const {hasOps, commit} = require('../Renderer/loom/LoomBuffer');
const {
  writeListConfig,
  writeListSplice,
  writeListFields,
  writeListTemplate,
  writeListCell,
  writeListSignal,
  writeListCommand,
} = require('./LoomListWire');
const {nativeValue} = require('../Renderer/loom/LoomBind');
const ListHost = require('../Renderer/loom/LoomListHost');
const {styleTable, resolveKey, resolveStyleKey} = require('../Renderer/loom/LoomBuffer');
const {Unbindable, processorOf, evaluateFor, programKey, getterOut, renderedOut, siteNames, siteProgram, flatten, styleValue} = require('./LoomListBind');
const {KeyInterner, diffData} = require('./LoomListDiff');

// Row flags, as in LoomListTypes.h.
/** The list's C++ TurboModule (LoomListLibrary.cpp), or null without the Loom renderer. */
let listModule;
function nativeListModule(): ?{cellKey: (tag: number, slot: number) => number} {
  if (listModule === undefined) {
    listModule = global.nativeFabricUIManager?.loomCommit != null ? require('../TurboModule/TurboModuleRegistry').get('LoomList') : null;
  }
  return listModule;
}

const FLAG_FULL = 1;
const FLAG_STICKY = 2;
const FLAG_NO_DRAG = 4;
const FLAG_NO_DROP = 8;

// Commands (LoomListController.cpp `command`).
const CMD_SCROLL_TO_INDEX = 1;
const CMD_SCROLL_TO_KEY = 2;
const CMD_SCROLL_TO_OFFSET = 3;
const CMD_SCROLL_TO_END = 4;
const CMD_SCROLL_TO_START = 5;
const CMD_SETTLE_REORDER = 6;

const ALIGN = {start: 0, center: 1, end: 2};

/**
 * Fields sent with the commit that changes the data: the items nearest the anchor (what the next frames place). The
 * rest follow in idle slices of at most FIELDS_SLICE_MS each, so the JS thread stays free for the app; a row native
 * places before its fields arrived asks for them (`need`).
 */
const FIELDS_NOW = 48;
const FIELDS_SLICE_MS = 6;
/**
 * With JavaScript on the main thread a slice is the UI thread's time: one per frame, at its start
 * (`requestAnimationFrame`), and smaller, so a frame keeps most of its budget while the window fills during a scroll.
 */
const FIELDS_SLICE_MS_ON_MAIN = 3;
let jsOnMain: ?boolean = null;
function onMainThread(): boolean {
  if (jsOnMain == null) {
    jsOnMain = global.nativeFabricUIManager?.loomJsOnMain === true;
  }
  return jsOnMain;
}
/**
 * Fields are sent for the items within this many rows of the anchor, and follow it as it moves: what a scroll reaches
 * in the next seconds. A row native reaches outside (a jump) asks for its fields (`need`). A getter's values cost JS per
 * item, so an item far from the viewport costs nothing until it comes near.
 */
const FIELDS_WINDOW = 250;
/** The window starts at a fling's worth of rows and doubles (to FIELDS_WINDOW) each time the slices catch up. */
const FIELDS_WINDOW_START = 40;
const FIELDS_GROW_MS = 150;

/** Spare cells (no row waits for them) render this long after native asks: not in the app's startup frames. */
const SPARE_DELAY_MS = 300;

/** The index path key: the item's index (or, in a section, its index in the section) is a field like any other. */
const INDEX_PATH = '$i';

export type ListState = {
  data: $ReadOnlyArray<mixed>,
  keys: $ReadOnlyArray<string>,
  keyIds: $ReadOnlyArray<number>,
  types: $ReadOnlyArray<number>,
  flags: $ReadOnlyArray<number>,
  config: $ReadOnlyArray<number>,
  extraData?: mixed,
  initialScrollIndex?: ?number,
  initialScrollKey?: ?string,
  initialScrollAlign?: ?string,
  initialScrollOffset?: ?number,
  /** Renders the row at `index` for `cell` (LoomList.js: chrome, sections, the provenance). */
  renderRow: (cell: any, index: number) => any,
  onEvent: (event: any) => void,
};

const lists: Set<LoomListController> = new Set();

function containerTagOf(container: any): mixed {
  return container != null && typeof container === 'object' ? container.containerTag : container;
}

function flushAll(container: any): void {
  const tag = containerTagOf(container);
  for (const list of lists) {
    if (containerTagOf(list.container) === tag) {
      list.flush();
    }
  }
}

/** A monotonic clock in ms (the field slices' budget). */
const now = () => (global.performance != null ? global.performance.now() : Date.now());

const scheduleMicrotask = typeof queueMicrotask === 'function' ? queueMicrotask : (fn: () => void) => Promise.resolve().then(fn);

/** A value native can take as a field or signal value: JSON-like data. */
function representable(value: mixed, depth: number): boolean {
  switch (typeof value) {
    case 'number':
    case 'string':
    case 'boolean':
      return true;
    case 'undefined':
      return true; // sent as null
    case 'object': {
      if (value === null) {
        return true;
      }
      if (depth > 4) {
        return false;
      }
      if (Array.isArray(value)) {
        return value.every(item => representable(item, depth + 1));
      }
      const proto = Object.getPrototypeOf(value);
      if (proto !== Object.prototype && proto !== null) {
        return false;
      }
      for (const key in value) {
        if (!representable((value: any)[key], depth + 1)) {
          return false;
        }
      }
      return true;
    }
    default:
      return false;
  }
}

/** The same bindings: the same keys in order (programs are the call sites', the same for every item). */
function sameEntries(a: Array<any>, b: Array<any>): boolean {
  if (a.length !== b.length || a.getterSite !== b.getterSite) {
    return false;
  }
  for (let i = 0; i < a.length; i++) {
    if (a[i][0] !== b[i][0]) {
      return false;
    }
  }
  return true;
}

function sameBindings(a: Array<any>, b: Array<any>): boolean {
  if (a.length !== b.length) {
    return false;
  }
  for (let i = 0; i < a.length; i++) {
    const x = a[i];
    const y = b[i];
    if (x[0] !== y[0] || x[1] !== y[1] || x[2] !== y[2] || x[3] !== y[3]) {
      return false;
    }
  }
  return true;
}

/** One cell of the pool: a React component instance, rendered with one item at a time. */
class CellRecord {
  list: LoomListController;
  slot: number;
  type: number;
  firstKey: number;
  renderedKey: number;
  rootTag: number = 0;
  /** tag -> {textTag, entries, hostType}: the bindings its views registered (LoomListHost.js). */
  nodes: Map<number, any> = new Map();
  occurrences: Map<string, number> = new Map();
  /** site -> {sig, key}: its `scope: 'cell'` signals (LoomListBind.js `cellSignal`). */
  cellSignals: Map<string, any> = new Map();
  force: ?() => void = null;
  sent: any = null;
  rootLp: any = null;
  lastElement: any = null;

  constructor(list: LoomListController, slot: number, type: number, firstKey: number) {
    this.list = list;
    this.slot = slot;
    this.type = type;
    this.firstKey = firstKey;
    this.renderedKey = firstKey;
  }

  get values(): boolean {
    return this.list.valuesTypes.has(this.type);
  }

  attachRoot(tag: number): void {
    if (this.rootTag !== tag) {
      this.rootTag = tag;
      this.list.pendingCells.add(this);
    }
  }

  bind(tag: number, textTag: number, entries: Array<any>, hostType: any): void {
    const previous = this.nodes.get(tag);
    this.nodes.set(tag, {textTag, entries, hostType});
    if (ListHost.inBoundUpdates() && previous !== undefined && previous.textTag === textTag && sameEntries(previous.entries, entries)) {
      return; // a catch-up: the same bindings native has, for the item it shows
    }
    this.list.pendingCells.add(this);
  }

  fail(reason: string): void {
    this.list.failType(this.type, reason);
  }

  /** The id of a signal call site in this cell, fixed when the hook mounts. */
  siteFor(loomId: string): string {
    const count = this.occurrences.get(loomId) ?? 0;
    this.occurrences.set(loomId, count + 1);
    return count === 0 ? loomId : loomId + '#' + String(count);
  }

  /** Native shows another item in this cell than React rendered (caught up when the list rests: `_catchUpAtRest`). */
  needsCatchUp(): boolean {
    const key = this.list.cellKey(this);
    return key !== 0 && key !== this.renderedKey;
  }

  render(): void {
    if (this.force != null) {
      this.force();
    }
  }
}

/** The keys of a style program's layers that follow the item (`obj` layers, nested arrays), in order of precedence. */
function styleLayers(program: any): Array<[string, any]> {
  const out = [];
  const visit = (node: any, later: Array<any>) => {
    if (node[0] === 'l') {
      return; // constant: React wrote it with the cell's first render
    }
    if (node[0] === 'obj') {
      for (let i = 1; i < node.length; i += 2) {
        const key = node[i];
        if (node[i + 1][0] !== 'l' && !later.some(style => style != null && style[key] !== undefined)) {
          out.push([key, node[i + 1]]);
        }
      }
      return;
    }
    if (node[0] === 'arr') {
      for (let i = 1; i < node.length; i++) {
        const after = [];
        for (let j = i + 1; j < node.length; j++) {
          if (node[j][0] === 'l') {
            after.push(flatten(node[j][1]));
          }
        }
        visit(node[i], after.concat(later));
      }
      return;
    }
    throw new Unbindable('a style layer chosen by the item (only style values can follow it)');
  };
  visit(program, []);
  return out;
}

/** Whether a cell's views (in order) have the host types, text views and entries a binding template was made from. */
function sameNodes(templateNodes: Array<any>, nodes: Map<number, any>): boolean {
  if (templateNodes.length !== nodes.size) {
    return false;
  }
  let i = 0;
  for (const node of nodes.values()) {
    const expected = templateNodes[i++];
    if (expected.hostType !== node.hostType || expected.hasText !== (node.textTag != null) || !sameValue(expected.entries, node.entries)) {
      return false;
    }
  }
  return true;
}

/** Structural equality of program data (arrays, plain objects, primitives; anything else by identity). */
function sameValue(a: any, b: any): boolean {
  if (a === b) {
    return true;
  }
  if (typeof a !== 'object' || typeof b !== 'object' || a === null || b === null) {
    return false;
  }
  if (Array.isArray(a)) {
    if (!Array.isArray(b) || a.length !== b.length) {
      return false;
    }
    for (let i = 0; i < a.length; i++) {
      if (!sameValue(a[i], b[i])) {
        return false;
      }
    }
    return true;
  }
  if (Array.isArray(b) || Object.getPrototypeOf(a) !== Object.prototype || Object.getPrototypeOf(b) !== Object.prototype) {
    return false;
  }
  const keys = Object.keys(a);
  if (keys.length !== Object.keys(b).length) {
    return false;
  }
  for (let i = 0; i < keys.length; i++) {
    if (!sameValue(a[keys[i]], b[keys[i]])) {
      return false;
    }
  }
  return true;
}

/** The members of a slot list (`typeSlots`, `sharedSlots`): every binding of every cell asks whether it has a slot. */
const slotSets: WeakMap<Array<number>, Set<number>> = new WeakMap();

/** Appends `slot` to `slots` unless it is there; true when it was added. */
function addSlot(slots: Array<number>, slot: number): boolean {
  let set = slotSets.get(slots);
  if (set === undefined) {
    set = new Set(slots);
    slotSets.set(slots, set);
  }
  if (set.has(slot)) {
    return false;
  }
  set.add(slot);
  slots.push(slot);
  return true;
}

class LoomListController {
  tag: number = 0;
  container: any = null;
  state: ?ListState = null;
  /** The state the latest render used (the cells read the data from it before the commit applies it). */
  renderState: ?ListState = null;
  interner: KeyInterner = new KeyInterner();
  typeIds: Map<mixed, number> = new Map();
  typeNames: Array<mixed> = [];
  data: ?$ReadOnlyArray<mixed> = null;
  keys: $ReadOnlyArray<string> = [];
  keyIds: $ReadOnlyArray<number> = [];
  configKey: string = '';
  anchorIndex: number = 0;
  disposedFlag: boolean = false;
  initialSent: boolean = false;
  /** keyId -> index in `renderState.data`, rebuilt per data version. */
  indexById: ?Map<number, number> = null;
  indexFor: mixed = null;

  // ---- Bindings
  programs: Array<any> = [];
  programIndex: Map<string, number> = new Map();
  /** type -> the bindings its last fully bound cell produced, by view position (`_cellBindings`). */
  bindingTemplates: Map<number, {nodes: Array<any>, rows: Array<any>}> = new Map();
  programsSent: number = 0;
  /** pathKey -> {key, slot, segments, target} (target: what a processed path is processed for). The slot is the
   * path's index in `pathList`, which is how native stores and reads it. */
  paths: Map<string, any> = new Map();
  pathList: Array<any> = [];
  usesIndex: boolean = false;
  /** type -> the slots its cells read (with `sharedSlots`); an item gets the fields of its type only. */
  typeSlots: Map<number, Array<number>> = new Map();
  sharedSlots: Array<number> = [];
  /** The type whose cell bindings `_finalize` is resolving. */
  finalizeType: number = 0;
  /** Props getters by key (LoomListBind.js `getter`): the latest render's instance of each. */
  getters: Map<string, any> = new Map();
  /** `key|site` -> the binding names its items have shown so far (a name new for an item rebinds the cells). */
  getterSiteNames: Map<string, Array<Set<string>>> = new Map();

  /** type -> the root choices of its row function (`choice`), each checked for every item of the type. */
  rootChoices: Map<number, Array<any>> = new Map();
  /** Types with a choice registered since the last flush: every item of them is checked. */
  choiceCheckTypes: Set<number> = new Set();
  /** keyId -> what was last sent for it: `{item, index, values}` (`values` by slot). */
  sent: Map<number, any> = new Map();
  /** keyIds whose fields are to be (re)computed and sent. */
  fieldQueue: Set<number> = new Set();
  fieldsAll: boolean = false;
  idleHandle: any = null;

  // ---- Cells
  cells: Array<CellRecord> = [];
  /** Key ids native reports in the viewport (`viewable` events): the cells caught up when the list rests. */
  viewable: Set<number> = new Set();
  pendingCells: Set<CellRecord> = new Set();
  /** Item types whose rows render as values-mode cells: type -> reason. */
  valuesTypes: Map<number, string> = new Map();
  /** LoomList's re-render of the pool (new cells). */
  onPool: ?() => void = null;
  itemSignals: Map<string, any> = new Map();
  valueSignals: Map<string, any> = new Map();
  signalIds: Map<number, Set<string>> = new Map();
  commitQueued: boolean = false;
  cellKeyRead: ?(tag: number, slot: number) => number = null;

  constructor() {
    const module = nativeListModule();
    if (module != null) {
      this.cellKeyRead = module.cellKey;
    }
  }

  // ---- Host config hooks

  placed(instance: any): void {
    this.tag = instance.nativeTag;
    this.container = instance.container;
    this.disposedFlag = false;
    for (let i = 0; i < this.cells.length; i++) {
      this.cells[i].sent = null;
    }
    lists.add(this);
    ListHost.setListFlusher(flushAll);
    const state = instance.currentProps.loomListState;
    if (state != null) {
      this._apply(state, true);
    }
  }

  updated(instance: any, newProps: any): void {
    const state = newProps.loomListState;
    if (state != null && state !== this.state) {
      this._apply(state, false);
    }
  }

  disposed(): void {
    this.disposedFlag = true;
    lists.delete(this);
    if (this.idleHandle != null) {
      if (onMainThread() && typeof cancelAnimationFrame === 'function') {
        cancelAnimationFrame(this.idleHandle);
      } else {
        clearTimeout(this.idleHandle);
      }
      this.idleHandle = null;
    }
    if (this.spareTimer !== null) {
      clearTimeout(this.spareTimer);
      this.spareTimer = null;
    }
    if (this.growHandle !== null) {
      clearTimeout(this.growHandle);
      this.growHandle = null;
    }
    this.itemSignals.clear();
    this.valueSignals.clear();
  }

  // ---- Types and keys

  typeIdOf(type: mixed): number {
    let id = this.typeIds.get(type);
    if (id === undefined) {
      id = this.typeIds.size + 1;
      this.typeIds.set(type, id);
      this.typeNames[id] = type;
    }
    return id;
  }

  /** The index of a key id in the data the cells render (the latest render's). */
  indexOfKeyId(keyId: number): number {
    const state = this.renderState ?? this.state;
    if (state == null) {
      return -1;
    }
    if (this.indexById == null || this.indexFor !== state.keyIds) {
      const map = new Map();
      const ids = state.keyIds;
      for (let i = 0; i < ids.length; i++) {
        map.set(ids[i], i);
      }
      this.indexById = map;
      this.indexFor = ids;
    }
    const index = this.indexById.get(keyId);
    return index === undefined ? -1 : index;
  }

  /** The item a cell shows now: native's table (LoomListController.cpp `cellKeys`), or what React rendered. */
  cellKey(cell: CellRecord): number {
    if (this.cellKeyRead !== null && this.tag !== 0) {
      const key = this.cellKeyRead(this.tag, cell.slot);
      if (key !== 0) {
        return key;
      }
    }
    return cell.renderedKey;
  }

  // ---- Data

  _apply(state: ListState, first: boolean): void {
    this.state = state;
    const configKey = state.config.join(',');
    if (configKey !== this.configKey) {
      this.configKey = configKey;
      writeListConfig(this.tag, state.config);
    }
    this._syncData(state);
    if (first && !this.initialSent) {
      this.initialSent = true;
      const align = ALIGN[state.initialScrollAlign || 'start'] || 0;
      const offset = state.initialScrollOffset || 0;
      if (align === ALIGN.end && offset === 0 && state.initialScrollKey == null && state.initialScrollIndex === state.data.length - 1) {
        // The last item at the end is the content's end, its trailing padding included.
        writeListCommand(this.tag, CMD_SCROLL_TO_END, 0, 0, 0);
      } else if (state.initialScrollKey != null) {
        writeListCommand(this.tag, CMD_SCROLL_TO_KEY, this.interner.intern(state.initialScrollKey), align, offset);
      } else if (state.initialScrollIndex != null) {
        writeListCommand(this.tag, CMD_SCROLL_TO_INDEX, state.initialScrollIndex, align, offset);
      }
    }
  }

  /** Diffs the new data against the previous one: one splice, and the fields of new and changed items. */
  _syncData(state: ListState): void {
    const next = state.data;
    const nextKeys = state.keys;
    const previous = this.data;
    const previousKeys = this.keys;
    const previousIds = this.keyIds;
    const splice = diffData(previous, previousKeys, next, (item, index) => nextKeys[index]);
    this.data = next;
    this.keys = nextKeys;
    this.keyIds = state.keyIds;
    if (previous == null) {
      this.anchorIndex = this._initialAnchor(state);
    }
    if (splice == null) {
      return;
    }
    this.dataChanged = previous != null;
    const count = splice.keys.length;
    if (count > 0 || splice.deleteCount > 0) {
      const ids = new Array(count);
      const types = new Array(count);
      const flags = new Array(count);
      for (let i = 0; i < count; i++) {
        const index = splice.start + i;
        ids[i] = state.keyIds[index];
        types[i] = state.types[index];
        flags[i] = state.flags[index];
        this._queueFields(ids[i]);
        this.sentTypes.set(ids[i], types[i]);
      }
      writeListSplice(this.tag, splice.start, splice.deleteCount, ids, types, flags);
      // A choice that reads a neighbour or the index can change for items the splice did not touch.
      for (const [type, choices] of this.rootChoices) {
        if (choices.some(choice => choice.around)) {
          this.choiceCheckTypes.add(type);
        }
      }
      // Deleted items take their fields and their item signals with them.
      const kept = new Set(ids);
      for (let i = splice.start; i < splice.start + splice.deleteCount; i++) {
        const id = previousIds[i];
        if (!kept.has(id)) {
          this._forgetItem(id);
        }
      }
      if (this.usesIndex) {
        // Every later item's index moved.
        for (let i = splice.start + count; i < next.length; i++) {
          this._queueFields(state.keyIds[i]);
        }
      }
    }
    // Items whose object changed under the same key: their changed fields (and their type, when it changed).
    for (let m = 0; m < splice.maybeChanged.length; m++) {
      const index = splice.maybeChanged[m];
      const id = state.keyIds[index];
      this._queueFields(id);
      if (this.sentTypes.get(id) !== state.types[index]) {
        writeListSplice(this.tag, index, 1, [id], [state.types[index]], [state.flags[index]]);
        this.sentTypes.set(id, state.types[index]);
      }
    }
  }

  /** The item types native has, by key id: an item whose type changes moves to a cell of its new type. */
  sentTypes: Map<number, number> = new Map();

  _forgetItem(id: number): void {
    this.sent.delete(id);
    this.fieldQueue.delete(id);
    this.sentTypes.delete(id);
    const signals = this.signalIds.get(id);
    if (signals != null) {
      for (const signalId of signals) {
        this.itemSignals.delete(signalId);
        this.valueSignals.delete(signalId);
      }
      this.signalIds.delete(id);
    }
  }

  _initialAnchor(state: ListState): number {
    if (state.initialScrollIndex != null) {
      return state.initialScrollIndex;
    }
    if (state.initialScrollKey != null) {
      const index = state.keys.indexOf(state.initialScrollKey);
      return index < 0 ? 0 : index;
    }
    return state.config[9] === 1 ? Math.max(0, state.keys.length - 1) : 0;
  }

  // ---- Fields

  /** The value of one path for the item at `index`. */
  _read(item: any, index: number, path: any): any {
    if (path.call !== undefined) {
      let value;
      try {
        value = evaluateFor(path.call, this._readerFor(index));
      } catch (error) {
        value = null;
      }
      if (path.target !== null && path.target.processed) {
        value = nativeValue(path.target, path.target.key, path.target.isStyle, value);
      }
      return value === undefined || (value !== null && typeof value === 'object' && !representable(value, 0)) ? null : value;
    }
    if (path.getter !== undefined) {
      // A props getter's value: computed in JS for the item, processed like the prop it sets (a color).
      let value = this._getterValue(path.getter, index);
      if (path.target !== null && path.target.processed) {
        value = nativeValue(path.target, path.target.key, path.target.isStyle, value);
      }
      return value === undefined || (value !== null && typeof value === 'object' && !representable(value, 0)) ? null : value;
    }
    const segments = path.segments;
    let value = item;
    if (segments.length === 1 && segments[0] === INDEX_PATH) {
      return index;
    }
    for (let i = 0; i < segments.length && value != null; i++) {
      const segment = segments[i];
      value = typeof value === 'string' ? (segment === 'length' ? value.length : undefined) : value[segment];
    }
    if (path.target !== null && path.target.fn !== undefined) {
      const processed = path.target.fn(value);
      return processed === undefined || !representable(processed, 0) ? null : processed;
    }
    if (path.target !== null) {
      // Processed in JS (a color): items repeat their values, so the results are cached per path.
      const cache = path.cache;
      const cacheable = typeof value === 'string' || typeof value === 'number';
      if (cacheable && cache.has(value)) {
        return cache.get(value);
      }
      const raw = value;
      value = nativeValue(path.target, path.target.key, path.target.isStyle, value);
      if (value === undefined) {
        value = null;
      }
      if (cacheable && cache.size < 256) {
        cache.set(raw, value);
      }
      return value;
    }
    if (value === undefined || (value !== null && typeof value === 'object' && !representable(value, 0))) {
      return null;
    }
    return value;
  }

  // ---- Props getters (LoomListBind.js `getter`)

  registerGetter(G: any): void {
    this.getters.set(G.key, G);
  }

  getterNames(key: string, k: number): Set<string> {
    let sites = this.getterSiteNames.get(key);
    if (sites === undefined) {
      sites = [];
      this.getterSiteNames.set(key, sites);
    }
    let names = sites[k];
    if (names === undefined) {
      names = new Set();
      sites[k] = names;
    }
    return names;
  }

  /** How `_readSegments` and a getter read the item at `index` (and its neighbours); one reader per item. */
  _readerFor(index: number): any {
    if (this.readerIndex === index && this.reader !== null) {
      return this.reader;
    }
    const read: any = (src: number, segments: Array<string>) => this._readSegments(src === 0 ? index : src === 1 ? index - 1 : index + 1, segments);
    read.gt = (node: any) => this._getterValue(node, index);
    this.reader = read;
    this.readerIndex = index;
    return read;
  }

  reader: any = null;
  readerIndex: number = -1;
  /** Getter sites already checked for new props (each getter run makes new sites). */
  discoveredSites: WeakSet<any> = new WeakSet();

  /** `['gt', key, site, name, styleKey?]` for the item at `index`: run the getter for the item (cached per item). */
  _getterValue(node: any, index: number): any {
    const G = this.getters.get(node[1]);
    const state: any = this.state;
    if (G === undefined || state == null || index < 0 || index >= state.data.length) {
      return null;
    }
    const item = state.data[index];
    const out = getterOut(G, index, item, this._readerFor(index));
    if (out != null && out.$r !== undefined) {
      const rendered = renderedOut(G);
      if (rendered != null && rendered.$r !== out.$r) {
        // The component returns another tree for this item than the cell rendered: the cell cannot show it.
        G.cell.fail('a component returns a different element tree for some items (a `return` chosen by item data)');
        return null;
      }
    }
    const k = node[2];
    const site = out != null ? out['s' + k] : null;
    if (site != null && !this.discoveredSites.has(site)) {
      this.discoveredSites.add(site);
      this._discover(G.key, k, site);
    }
    const name = node[3];
    if (name === '$shown') {
      return site != null;
    }
    if (site == null) {
      return null;
    }
    if (name === 'style' && node.length > 4) {
      return styleValue(site.style, node[4]); // one key of the style; the whole style (an argument) is read below
    }
    return site[name];
  }

  /** A site prop no item had shown before: the cells with that site bind it too (from the next flush). */
  _discover(key: string, k: number, site: any): void {
    const names = this.getterNames(key, k);
    const before = names.size;
    siteNames(site, names);
    if (names.size === before) {
      return;
    }
    for (let i = 0; i < this.cells.length; i++) {
      const cell = this.cells[i];
      for (const node of cell.nodes.values()) {
        const at = node.entries.getterSite;
        if (at !== undefined && at.key === key && at.k === k) {
          this.pendingCells.add(cell);
        }
      }
    }
    this._commitSoon();
  }

  // ---- Root choices (LoomListBind.js `choice`)

  rootChoice(cell: CellRecord, conds: Array<any>, label: string): void {
    let choices = this.rootChoices.get(cell.type);
    if (choices === undefined) {
      choices = [];
      this.rootChoices.set(cell.type, choices);
    }
    for (let i = 0; i < conds.length; i++) {
      const key = JSON.stringify(conds[i]);
      if (!choices.some(choice => choice.key === key)) {
        choices.push({key, program: conds[i], label, expected: undefined, around: /\["p",[12],|"\$i"/.test(key)});
        this.choiceCheckTypes.add(cell.type);
      }
    }
  }

  /** The path `segments` of the item at `index` (as `_read`, unprocessed). */
  _readSegments(index: number, segments: Array<string>): any {
    const state: any = this.state;
    if (index < 0 || index >= state.data.length) {
      return undefined;
    }
    if (segments.length === 1 && segments[0] === INDEX_PATH) {
      return index;
    }
    let value = state.data[index];
    for (let i = 0; i < segments.length && value != null; i++) {
      value = typeof value === 'string' ? (segments[i] === 'length' ? value.length : undefined) : value[segments[i]];
    }
    return value;
  }

  /**
   * Whether the item at `index` takes the same root as the other items of its type; one that does not makes the type
   * a values-mode type (its cells then render each item's own root).
   */
  _checkChoices(type: number, index: number): boolean {
    const choices = this.rootChoices.get(type);
    if (choices === undefined) {
      return true;
    }
    const read = this._readerFor(index);
    for (let c = 0; c < choices.length; c++) {
      const choice = choices[c];
      let value;
      try {
        value = !!evaluateFor(choice.program, read);
      } catch (error) {
        value = undefined;
      }
      if (choice.expected === undefined) {
        choice.expected = value;
      } else if (value !== choice.expected) {
        this.failType(
          type,
          'the row function chooses its root by ' +
            choice.label +
            ', and items of one type differ on it: return it from `getItemType` so each root is a type of its own',
        );
        return false;
      }
    }
    return true;
  }

  /** Every item of the types whose choices are new (or read neighbours and the data moved). */
  _checkChoiceTypes(): void {
    const state = this.state;
    if (state == null || this.choiceCheckTypes.size === 0) {
      return;
    }
    const types = this.choiceCheckTypes;
    this.choiceCheckTypes = new Set();
    for (let i = 0; i < state.types.length; i++) {
      const type = state.types[i];
      if (types.has(type) && !this.valuesTypes.has(type) && !this._checkChoices(type, i)) {
        types.delete(type);
      }
    }
  }

  /** The slots an item of `type` reads: its cells' paths and every path read through a neighbour. */
  _slotsOf(type: number): Array<number> {
    let slots = this.typeSlots.get(type);
    if (slots === undefined) {
      slots = this.sharedSlots.slice();
      this.typeSlots.set(type, slots);
    }
    return slots;
  }

  /** A path a program of `type` reads; through `previous` / `next` (src 1, 2), items of every type need it. */
  _usePath(slot: number, src: number, type: number): void {
    if (src !== 0) {
      if (addSlot(this.sharedSlots, slot)) {
        for (const slots of this.typeSlots.values()) {
          if (addSlot(slots, slot)) {
            this.fieldsAll = true;
            this.queueVersion++;
          }
        }
      }
    }
    if (addSlot(this._slotsOf(type), slot)) {
      this.fieldsAll = true;
      this.queueVersion++;
    }
  }

  /**
   * Writes the fields of the given items that native does not have, for the paths their type reads: every slot of an
   * item new to native or whose object, index or type changed (only the values that differ), and only the slots its
   * type gained since for an item native has.
   */
  _writeFields(ids: $ReadOnlyArray<number>): void {
    const state = this.state;
    if (state == null) {
      return;
    }
    const keys = [];
    const changes = [];
    for (let i = 0; i < ids.length; i++) {
      const id = ids[i];
      const index = this.indexOfStateKey(id);
      if (index < 0) {
        continue;
      }
      const item = (state.data: any)[index];
      const type = state.types[index];
      if (this.rootChoices.has(type) && !this.valuesTypes.has(type)) {
        this._checkChoices(type, index);
      }
      const slots = this._slotsOf(type);
      const record = this.sent.get(id);
      const change = [];
      if (record != null && record.item === item && record.index === index && record.type === type) {
        const values = record.values;
        for (let s = record.count; s < slots.length; s++) {
          const slot = slots[s];
          const value = this._read(item, index, this.pathList[slot]);
          if (!Object.is(values[slot], value)) {
            values[slot] = value;
            change.push(slot, value);
          }
        }
        record.count = slots.length;
      } else {
        // `values` by slot; a slot never sent is a hole (sent values are never undefined).
        const before = record != null ? record.values : null;
        const values = [];
        for (let s = 0; s < slots.length; s++) {
          const slot = slots[s];
          const value = this._read(item, index, this.pathList[slot]);
          values[slot] = value;
          if (before === null || !Object.is(before[slot], value)) {
            change.push(slot, value);
          }
        }
        if (before !== null) {
          // Slots of its old type keep the values native has.
          for (let slot = 0; slot < before.length; slot++) {
            if (values[slot] === undefined && before[slot] !== undefined) {
              values[slot] = before[slot];
            }
          }
        }
        this.sent.set(id, {item, index, type, values, count: slots.length});
        if (record == null) {
          // An item native has never seen gets its row of fields, even an empty one: native binds only items it has.
          keys.push(id);
          changes.push(change);
          continue;
        }
      }
      if (change.length > 0) {
        keys.push(id);
        changes.push(change);
      }
    }
    if (keys.length > 0) {
      writeListFields(this.tag, keys, changes);
    }
  }

  /** The items native lacks fields for (all of them, after a cell registered a new path). */
  _needsFields(id: number): boolean {
    if (this.fieldQueue.has(id)) {
      return true;
    }
    if (!this.fieldsAll) {
      return false;
    }
    const record = this.sent.get(id);
    if (record == null) {
      return true;
    }
    const slots = this.typeSlots.get(record.type);
    return slots !== undefined && record.count < slots.length;
  }

  stateIndex: ?Map<number, number> = null;
  stateIndexFor: mixed = null;

  /** The index of a key id in the data the commit applied (`state`, not the latest render's). */
  indexOfStateKey(id: number): number {
    const state = this.state;
    if (state == null) {
      return -1;
    }
    if (this.stateIndex == null || this.stateIndexFor !== state.keyIds) {
      const map = new Map();
      for (let i = 0; i < state.keyIds.length; i++) {
        map.set(state.keyIds[i], i);
      }
      this.stateIndex = map;
      this.stateIndexFor = state.keyIds;
    }
    const index = this.stateIndex.get(id);
    return index === undefined ? -1 : index;
  }

  /**
   * Up to `limit` items that need fields, nearest the anchor first (a walk out from the anchor: no sort). Every item
   * needs them after a new path (`fieldsAll`), until the walk has visited the whole list once.
   */
  _takeQueued(limit: number, deadline: number = Infinity): Array<number> {
    const state = this.state;
    const taken = [];
    if (state == null) {
      return taken;
    }
    const ids = state.keyIds;
    const count = ids.length;
    if (!this.fieldsAll && this.fieldQueue.size <= limit && deadline === Infinity) {
      for (const id of this.fieldQueue) {
        taken.push(id);
      }
      this.fieldQueue.clear();
      return taken;
    }
    const anchor = Math.max(0, Math.min(count - 1, this.anchorIndex));
    // Items nearer than the cursor were walked already and need nothing (anything queued since reset it).
    let d = this.walkAnchor === anchor && this.walkVersion === this.queueVersion ? this.walkD : 0;
    let visited = Math.min(count, anchor + d) - Math.max(0, anchor - d);
    for (; visited < count && taken.length < limit; d++) {
      if (d > this.fieldsWindow) {
        this.windowDone = true; // the rest waits until the anchor moves near it (or the window grows)
        break;
      }
      for (let side = 0; side < 2; side++) {
        const i = side === 0 ? anchor + d : anchor - d - 1;
        if (i < 0 || i >= count) {
          continue;
        }
        visited++;
        const id = ids[i];
        if (this._needsFields(id)) {
          this.fieldQueue.delete(id);
          taken.push(id);
          if (taken.length >= limit) {
            break;
          }
        }
      }
      if (taken.length >= limit || ((d & 63) === 63 && now() > deadline)) {
        break;
      }
    }
    this.walkAnchor = anchor;
    this.walkD = d;
    this.walkVersion = this.queueVersion;
    if (visited >= count) {
      // The whole list was walked: what is still queued is not in the data (deleted), and every item is covered.
      this.fieldsAll = false;
      this.fieldQueue.clear();
    }
    return taken;
  }

  walkAnchor: number = -1;
  walkD: number = 0;
  walkVersion: number = -1;
  /** Changes whenever an item is queued: the walk starts over at the anchor. */
  queueVersion: number = 0;

  _queueFields(id: number): void {
    this.fieldQueue.add(id);
    this.queueVersion++;
  }

  /** The walk reached the window's edge with nothing left in it: no slice until the anchor moves or more is queued. */
  windowDone: boolean = false;
  /** Rows each side of the anchor that get fields now (grows to FIELDS_WINDOW while idle). */
  fieldsWindow: number = FIELDS_WINDOW_START;
  growHandle: any = null;

  /** The window is filled: a little later, while nothing else asks for JS, it grows (an item far away costs later). */
  _growWindowSoon(): void {
    if (this.growHandle !== null || this.fieldsWindow >= FIELDS_WINDOW || this.disposedFlag) {
      return;
    }
    this.growHandle = setTimeout(() => {
      this.growHandle = null;
      if (this.disposedFlag) {
        return;
      }
      this.fieldsWindow = Math.min(FIELDS_WINDOW, this.fieldsWindow * 2);
      this.windowDone = false;
      this._scheduleFields();
    }, FIELDS_GROW_MS);
  }

  _scheduleFields(): void {
    if (this.walkVersion !== this.queueVersion) {
      this.windowDone = false;
    }
    if (this.windowDone && (this.fieldQueue.size > 0 || this.fieldsAll)) {
      this._growWindowSoon();
    }
    if (this.idleHandle != null || this.disposedFlag || this.windowDone || (this.fieldQueue.size === 0 && !this.fieldsAll)) {
      return;
    }
    const onMain = onMainThread();
    const slice = () => {
      this.idleHandle = null;
      if (this.disposedFlag) {
        return;
      }
      // One slice: as many items as fit in the budget, nearest the anchor first, then a commit of just the fields.
      const deadline = now() + (onMain ? FIELDS_SLICE_MS_ON_MAIN : FIELDS_SLICE_MS);
      while (now() < deadline && (this.fieldQueue.size > 0 || this.fieldsAll)) {
        const ids = this._takeQueued(64, deadline);
        if (ids.length === 0) {
          break;
        }
        this._writeFields(ids);
      }
      this._commitSoon();
      this._scheduleFields();
    };
    this.idleHandle = onMain && typeof requestAnimationFrame === 'function' ? requestAnimationFrame(slice) : setTimeout(slice, 0);
  }

  // ---- Programs and paths (the bindings a cell registered)

  /** The slot of a path (registered on first use): its index in `pathList`. */
  _pathSlot(segments: Array<string>, target: any): number {
    const base = segments.length === 1 && segments[0] === INDEX_PATH ? INDEX_PATH : segments.join('.');
    const key = target === null ? base : base + '|' + (target.fn !== undefined ? 'f:' : target.isStyle ? 's:' : 'p:') + target.key;
    let path = this.paths.get(key);
    if (path === undefined) {
      path = {key, slot: this.pathList.length, segments, target, cache: new Map()};
      this.paths.set(key, path);
      this.pathList.push(path);
      if (base === INDEX_PATH) {
        this.usesIndex = true;
      }
    }
    return path.slot;
  }

  /**
   * The program native evaluates for a target: paths become path keys (registered), and a target whose values are
   * processed in JS (a color, a transform) gets processed literals and processed paths. A computed value of such a
   * target cannot be processed natively.
   */
  _finalize(node: any, target: any): any {
    const op = node[0];
    switch (op) {
      case 'l': {
        let value = node[1];
        if (target !== null) {
          value = nativeValue(target, target.key, target.isStyle, value);
          if (value === undefined && node[1] !== undefined) {
            throw new Unbindable('`' + target.key + '` has a value native cannot take');
          }
        } else if (!representable(value, 0)) {
          throw new Unbindable('a binding uses a value that is not data (a function or an object instance)');
        }
        return ['l', value === undefined ? null : value];
      }
      case 'p': {
        const slot = this._pathSlot(node[2], target !== null && target.processed ? target : null);
        this._usePath(slot, node[1], this.finalizeType);
        return ['p', node[1], slot];
      }
      case 'fnr': {
        // A call JS makes per item (a helper the compiler could not inline): a field, processed for its prop.
        const processed = target !== null && target.processed ? target : null;
        const key = 'fnr|' + programKey(node) + (processed !== null ? '|' + (processed.isStyle ? 's:' : 'p:') + processed.key : '');
        let path = this.paths.get(key);
        if (path === undefined) {
          path = {key, slot: this.pathList.length, segments: null, target: processed, call: node, cache: new Map()};
          this.paths.set(key, path);
          this.pathList.push(path);
        } else {
          path.call = node; // the latest render's function
        }
        this._usePath(path.slot, 0, this.finalizeType);
        return ['p', 0, path.slot];
      }
      case 'gt': {
        // A props getter's value: a field JS computes per item (processed for its prop when JS processes it).
        const processed = target !== null && target.processed ? target : null;
        const key = 'gt|' + node[1] + '|' + node[2] + '|' + node[3] + (node.length > 4 ? '.' + node[4] : '') + (processed !== null ? '|' + (processed.isStyle ? 's:' : 'p:') + processed.key : '');
        let path = this.paths.get(key);
        if (path === undefined) {
          path = {key, slot: this.pathList.length, segments: null, target: processed, getter: node, cache: new Map()};
          this.paths.set(key, path);
          this.pathList.push(path);
        }
        this._usePath(path.slot, 0, this.finalizeType);
        return ['p', 0, path.slot];
      }
      case 'js': {
        // A value JS processes per item (an adapter's processor, LoomListBind.js): a processed field.
        const inner = node[2];
        const fn = processorOf(node[1]);
        const slot = this._pathSlot(inner[2], {key: node[1], isStyle: false, fn});
        this._usePath(slot, inner[1], this.finalizeType);
        return ['p', inner[1], slot];
      }
      case 's':
        if (target !== null && target.processed) {
          throw new Unbindable('an item signal sets `' + target.key + '`, which JS processes (a color or a transform): use a computed choice of literals');
        }
        return ['s', node[1], this._finalize(node[2], target)];
      case '?':
        return ['?', this._finalize(node[1], null), this._finalize(node[2], target), this._finalize(node[3], target)];
      case '&&':
      case '||':
      case '??':
        return [op, this._finalize(node[1], target), this._finalize(node[2], target)];
      default: {
        if (target !== null && target.processed) {
          throw new Unbindable('a computed value sets `' + target.key + '`, which JS processes (a color or a transform)');
        }
        const out = [op];
        for (let i = 1; i < node.length; i++) {
          const part = node[i];
          out.push(Array.isArray(part) ? this._finalize(part, null) : part);
        }
        return out;
      }
    }
  }

  _programIndex(program: any): number {
    const json = JSON.stringify(program);
    let index = this.programIndex.get(json);
    if (index === undefined) {
      index = this.programs.length;
      this.programs.push(program);
      this.programIndex.set(json, index);
    }
    return index;
  }

  _targetFor(key: string, isStyle: boolean, hostType: any): any {
    if (isStyle) {
      if (styleTable.attrs[key] === undefined) {
        resolveStyleKey(key);
      }
    } else if (hostType != null && hostType.attrs[key] === undefined) {
      resolveKey(hostType, key);
    }
    const process = isStyle ? styleTable.process[key] : hostType != null ? hostType.process[key] : undefined;
    return {type: hostType, key, isStyle, processed: process !== undefined};
  }

  /** The cell's bindings as native takes them: `[target, kind, key, program]`. */
  _cellBindings(cell: CellRecord): Array<any> {
    this.finalizeType = cell.type;
    for (const node of cell.nodes.values()) {
      const at = node.entries.getterSite;
      if (at !== undefined) {
        // A getter site: every prop its items have shown so far (`_discover` adds them as items show new ones).
        const present = new Set(node.entries.map(entry => entry[0]));
        for (const name of this.getterNames(at.key, at.k)) {
          if (!present.has(name)) {
            node.entries.push([name, siteProgram(at.key, at.k, name)]);
          }
        }
      }
    }
    // Cells of a type usually bind the same programs on the same views: the last bound cell's bindings, with this
    // cell's tags, when its views and their entries are the same (a program is finalized and indexed once per type).
    const template = this.bindingTemplates.get(cell.type);
    if (template !== undefined && sameNodes(template.nodes, cell.nodes)) {
      const tags = [];
      for (const [tag, node] of cell.nodes) {
        tags.push(tag, node.textTag);
      }
      const out = new Array(template.rows.length);
      for (let i = 0; i < template.rows.length; i++) {
        const row = template.rows[i];
        out[i] = [tags[row[0]], row[1], row[2], row[3]];
      }
      return out;
    }
    const out = [];
    const rows = [];
    const nodes = [];
    let at = 0;
    for (const [tag, node] of cell.nodes) {
      nodes.push({hostType: node.hostType, hasText: node.textTag != null, entries: node.entries.slice()});
      for (let e = 0; e < node.entries.length; e++) {
        const [key, program] = node.entries[e];
        if (key === 'text') {
          rows.push([at + 1, 1, null, this._programIndex(this._finalize(program, null))]);
        } else if (key === 'style' && (program[0] === 'obj' || program[0] === 'arr')) {
          // Style layers: each key that follows the item, unless a later constant layer sets it (that one wins).
          for (const [styleKey, value] of styleLayers(program)) {
            const target = this._targetFor(styleKey, true, node.hostType);
            rows.push([at, 0, styleKey, this._programIndex(this._finalize(value, target))]);
          }
        } else if (key.startsWith('style.')) {
          const styleKey = key.slice(6);
          rows.push([at, 0, styleKey, this._programIndex(this._finalize(program, this._targetFor(styleKey, true, node.hostType)))]);
        } else if (key !== 'children') {
          rows.push([at, 0, key, this._programIndex(this._finalize(program, this._targetFor(key, false, node.hostType)))]);
        }
      }
      for (let r = out.length; r < rows.length; r++) {
        const row = rows[r];
        out.push([row[0] === at ? tag : node.textTag, row[1], row[2], row[3]]);
      }
      at += 2;
    }
    this.bindingTemplates.set(cell.type, {nodes, rows});
    return out;
  }

  // ---- The flush: what a commit of this list's container sends

  flush(): void {
    if (this.tag === 0 || this.disposedFlag) {
      return;
    }
    // Cells first in JS (their bindings register paths and programs), then in the buffer after the programs and fields.
    const cells = [];
    for (const cell of this.pendingCells) {
      if (cell.rootTag === 0) {
        continue; // not mounted yet
      }
      if (__DEV__) {
        ListHost.checkPlaced(cell);
      }
      let bindings = [];
      if (!cell.values) {
        try {
          bindings = this._cellBindings(cell);
        } catch (error) {
          if (!(error instanceof Unbindable)) {
            throw error;
          }
          cell.fail(error.message);
          bindings = [];
        }
      }
      cells.push([cell, bindings]);
    }
    this.pendingCells.clear();
    this._checkChoiceTypes();
    if (this.programs.length > this.programsSent) {
      writeListTemplate(this.tag, this.programsSent, this.programs.slice(this.programsSent));
      this.programsSent = this.programs.length;
    }
    // The first commit: only the rows of the first window (the first frame waits for those); the rows native binds
    // ahead come with the slices right after it. Later commits: the items nearest the anchor that changed.
    // Any other commit: only when the data changed in it (its changed items nearest the anchor). The window around
    // the anchor is filled by the slices, never by an app's unrelated commit.
    if (this.firstWindow > 0 || this.dataChanged) {
      this._writeFields(this._takeQueued(this.firstWindow > 0 ? this.firstWindow : FIELDS_NOW));
    }
    this.firstWindow = 0;
    this.dataChanged = false;
    // The items the sent cells show now get every slot their bindings read, in this commit and ahead of the cells: a
    // binding added here (a getter site that showed a new prop) must never read a slot its item lacks, which native
    // would show as null until the slices reach that item. Only what native lacks is written.
    if (cells.length > 0) {
      const shown = [];
      for (let i = 0; i < cells.length; i++) {
        const id = this.cellKey(cells[i][0]);
        if (id !== 0) {
          shown.push(id);
        }
      }
      if (shown.length > 0) {
        this._writeFields(shown);
      }
    }
    this._scheduleFields();
    // Cells of a type that failed while its items' fields were written (a root choice): values mode, in this commit.
    // Cells queued then for another reason (a getter site showed a new prop) go with the next flush.
    for (const cell of [...this.pendingCells]) {
      if (cell.rootTag !== 0 && cell.values) {
        this.pendingCells.delete(cell);
        if (!cells.some(entry => entry[0] === cell)) {
          cells.push([cell, []]);
        }
      }
    }
    for (let i = 0; i < cells.length; i++) {
      const [cell, bindings] = cells[i];
      // A type that failed in this flush (a root choice) goes as values mode now: native must not bind it.
      const values = cell.values ? 1 : 0;
      const sent = values === 1 ? [] : bindings;
      const last = cell.sent;
      if (last !== null && last.rootTag === cell.rootTag && last.type === cell.type && last.values === values && last.key === cell.renderedKey && sameBindings(last.bindings, sent)) {
        continue;
      }
      cell.sent = {rootTag: cell.rootTag, type: cell.type, values, key: cell.renderedKey, bindings: sent};
      writeListCell(this.tag, cell.slot, cell.rootTag, cell.type, values, {k: cell.renderedKey, b: sent});
    }
  }

  /** A commit of just the list's ops, soon (after any React render queued in this tick). */
  _commitSoon(): void {
    if (this.commitQueued || this.container == null) {
      return;
    }
    this.commitQueued = true;
    scheduleMicrotask(() => {
      this.commitQueued = false;
      if (this.disposedFlag) {
        return;
      }
      this.flush();
      if (hasOps()) {
        commit(this.container.containerTag);
      }
    });
  }

  // ---- Cells

  /** A new cell of `type`, rendered first with the item `keyId`. */
  addCell(type: number, keyId: number): CellRecord {
    const cell = new CellRecord(this, this.cells.length, type, keyId);
    this.cells.push(cell);
    return cell;
  }

  /**
   * The first cells, before native asked for any: one per item of the first window, so the first frame binds without
   * a round trip. Spares come after the first frame (native's `grow`): they are for scrolling, not for this frame.
   */
  /** The data changed since the last flush: the commit carries the changed items' fields. */
  dataChanged: boolean = false;

  /** Rows of the first window: how many items the first commit sends fields for (0 after it). */
  firstWindow: number = 0;

  ensureInitialCells(state: ListState, count: number): void {
    if (this.cells.length > 0 || state.keyIds.length === 0) {
      return;
    }
    this.firstWindow = count;
    const anchor = this._initialAnchor(state);
    const atEnd = state.config[9] === 1 || state.initialScrollAlign === 'end';
    const from = Math.max(0, atEnd ? anchor - count + 1 : anchor);
    const to = Math.min(state.keyIds.length, from + count);
    for (let i = from; i < to; i++) {
      this.addCell(state.types[i], state.keyIds[i]);
    }
  }

  /** A type the compiler could not bind: its cells render again for every item native assigns (FlashList's model). */
  failType(type: number, reason: string): void {
    if (this.valuesTypes.has(type)) {
      return;
    }
    this.valuesTypes.set(type, reason);
    // Its mounted cells go to native as values-mode cells with the next flush, before native binds another item.
    for (let i = 0; i < this.cells.length; i++) {
      if (this.cells[i].type === type) {
        this.pendingCells.add(this.cells[i]);
      }
    }
    if (__DEV__) {
      require('../Renderer/loom/LoomDevtools').emit('list:values', {type: String(this.typeNames[type] ?? type), reason});
      console.info(
        `LoomList: rows of type "${String(this.typeNames[type] ?? type)}" are values-mode cells: they render in JS for each ` +
          `item they show while scrolling. Reason: ${reason}`,
      );
    }
    // The cells of that type render again in values mode (after the render that found the reason).
    scheduleMicrotask(() => {
      for (let i = 0; i < this.cells.length; i++) {
        if (this.cells[i].type === type) {
          this.cells[i].render();
        }
      }
    });
  }

  /** The row a cell shows now (LoomList.js `LoomCell`). */
  renderCell(cell: CellRecord): any {
    const state = this.renderState ?? this.state;
    if (state == null) {
      return null;
    }
    const key = this.cellKey(cell);
    const index = this.indexOfKeyId(key);
    if (index < 0) {
      return cell.lastElement; // its item is gone: native hides it until it takes another
    }
    cell.renderedKey = key;
    if (!ListHost.inBoundUpdates()) {
      this.pendingCells.add(cell); // a catch-up sends the cell only if its bindings changed (`bind`)
    }
    const element = state.renderRow(cell, index);
    cell.lastElement = element;
    return element;
  }

  _keyOfType(type: number, exclude: Set<number>): number {
    const state = this.state;
    if (state == null) {
      return 0;
    }
    const anchor = this.anchorIndex;
    for (let d = 0; d < state.types.length; d++) {
      for (const i of [anchor + d, anchor - d - 1]) {
        if (i >= 0 && i < state.types.length && state.types[i] === type && !exclude.has(state.keyIds[i])) {
          return state.keyIds[i];
        }
      }
    }
    return 0;
  }

  // ---- Item-scoped signals

  trackSignal(key: number, id: string): void {
    let set = this.signalIds.get(key);
    if (set == null) {
      set = new Set();
      this.signalIds.set(key, set);
    }
    set.add(id);
  }

  /** A cell-scoped signal written for the item `key` the cell shows: native drops it if the cell moved on. */
  cellSignalWritten(cell: CellRecord, key: number, site: string, value: mixed): void {
    if (this.tag === 0 || this.disposedFlag || !representable(value, 0)) {
      return;
    }
    writeListSignal(this.tag, key, [site, value === undefined ? null : value, false, cell.slot]);
    this._commitSoon();
  }

  signalWritten(key: number, site: string, value: mixed): void {
    if (this.tag === 0 || this.disposedFlag || !representable(value, 0)) {
      return;
    }
    writeListSignal(this.tag, key, [site, value === undefined ? null : value, false]);
    this._commitSoon();
  }

  // ---- Events from native

  handleEvent(event: any): void {
    const state = this.state;
    if (state == null || this.disposedFlag) {
      return;
    }
    switch (event.type) {
      case 'grow': {
        // Native is short of cells of a type: mount more, rendered with the items it is waiting for. Spares alone (no
        // row waits for them) are for the next scroll: they render a little later, off the app's own startup work.
        const keys: Array<number> = event.keys ?? [];
        if (keys.length === 0) {
          this.spareGrows.push(event);
          if (this.spareTimer === null) {
            this.spareTimer = setTimeout(() => {
              this.spareTimer = null;
              if (!this.disposedFlag) {
                this._growPool([]);
              }
            }, SPARE_DELAY_MS);
          }
          break;
        }
        this._growPool([event]);
        break;
      }
      case 'assign': {
        // Values-mode cells: native assigned them items; each renders with its new item.
        for (let i = 0; i < event.slots.length; i++) {
          const cell = this.cells[event.slots[i]];
          if (cell != null) {
            cell.render();
          }
        }
        break;
      }
      case 'need': {
        // Fields native needs now (a row placed before its fields were sent): all of them, whatever was sent before.
        for (let i = 0; i < event.keys.length; i++) {
          this.fieldQueue.delete(event.keys[i]);
          this.sent.delete(event.keys[i]);
        }
        this._writeFields(event.keys);
        this._commitSoon();
        break;
      }
      case 'anchor': {
        if (event.index !== this.anchorIndex) {
          this.anchorIndex = event.index;
          this.windowDone = false; // the window moved: the items now near it get their fields
          this._scheduleFields();
        }
        state.onEvent(event);
        break;
      }
      case 'viewable':
        for (const id of event.entered ?? []) {
          this.viewable.add(id);
        }
        for (const id of event.left ?? []) {
          this.viewable.delete(id);
        }
        this._forwardKeys(state, event);
        break;
      case 'shown':
        this._catchUpAtRest();
        this._forwardKeys(state, event);
        break;
      default:
        state.onEvent(event);
    }
  }

  _forwardKeys(state: ListState, event: any): void {
    const names = (ids: Array<number>) => (ids ?? []).map(id => this.interner.nameOf(id));
    state.onEvent({...event, entered: names(event.entered), left: names(event.left), keys: names(event.keys)});
  }

  /**
   * The list came to rest (`shown`, sent once a scroll settles): every visible cell React rendered with another item
   * than the one native shows renders now, all in one synchronous update. Its handlers, derived values,
   * hooks, effects and refs then belong to the item on screen, so a tap needs no render; JS runs once per stop, never
   * while scrolling.
   */
  _catchUpAtRest(): void {
    let stale = null;
    for (let i = 0; i < this.cells.length; i++) {
      const cell = this.cells[i];
      if (!cell.values && cell.force != null && this.viewable.has(this.cellKey(cell)) && cell.needsCatchUp()) {
        if (stale === null) {
          stale = [];
        }
        stale.push(cell);
      }
    }
    if (stale !== null) {
      const cells = stale;
      ListHost.setBoundUpdates(true);
      try {
        ListHost.flushSync(() => {
          for (let i = 0; i < cells.length; i++) {
            cells[i].render();
          }
        });
      } finally {
        ListHost.setBoundUpdates(false);
      }
    }
  }

  spareGrows: Array<any> = [];
  spareTimer: any = null;

  /** Mounts the cells of `events` and of the spares waiting (one render for all). */
  _growPool(events: Array<any>): void {
    const all = this.spareGrows.concat(events);
    this.spareGrows = [];
    if (this.spareTimer !== null && events.length > 0) {
      clearTimeout(this.spareTimer);
      this.spareTimer = null;
    }
    for (const event of all) {
      const keys: Array<number> = event.keys ?? [];
      const used: Set<number> = new Set(keys);
      for (let i = 0; i < event.count; i++) {
        let key = i < keys.length ? keys[i] : this._keyOfType(event.itemType, used);
        if (key === 0) {
          key = keys.length > 0 ? keys[0] : 0;
        }
        if (key === 0) {
          break;
        }
        used.add(key);
        this.addCell(event.itemType, key);
      }
    }
    if (all.length > 0 && this.onPool != null) {
      this.onPool();
    }
  }

  // ---- Commands (imperative handle)

  _command(command: number, a: number, b: number, c: number): void {
    if (this.tag === 0 || this.container == null) {
      return;
    }
    writeListCommand(this.tag, command, a, b, c);
    this._commitSoon();
  }

  scrollToIndex(index: number, align: string, offset: number, animated: boolean): void {
    this._command(CMD_SCROLL_TO_INDEX, index, (ALIGN[align] || 0) + (animated ? 8 : 0), offset);
  }

  scrollToKey(key: string, align: string, offset: number, animated: boolean): void {
    this._command(CMD_SCROLL_TO_KEY, this.interner.intern(key), (ALIGN[align] || 0) + (animated ? 8 : 0), offset);
  }

  scrollToOffset(offset: number, animated: boolean): void {
    this._command(CMD_SCROLL_TO_OFFSET, offset, animated ? 1 : 0, 0);
  }

  scrollToEnd(animated: boolean): void {
    this._command(CMD_SCROLL_TO_END, animated ? 1 : 0, 0, 0);
  }

  scrollToStart(animated: boolean): void {
    this._command(CMD_SCROLL_TO_START, animated ? 1 : 0, 0, 0);
  }

  /** The app's data confirmed (or rejected) a reorder: native settles its overlay. */
  settleReorder(accepted: boolean): void {
    this._command(CMD_SETTLE_REORDER, accepted ? 1 : 0, 0, 0);
  }
}

module.exports = {LoomListController, CellRecord, FLAG_FULL, FLAG_STICKY, FLAG_NO_DRAG, FLAG_NO_DROP, CMD_SETTLE_REORDER, INDEX_PATH};
