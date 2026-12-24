// Oracle Probe: renderer-agnostic snapshots of what an example mounted, compared stock vs Loom by
// scripts/oracle-diff.mjs. Output is one `[oracle] <json>` line per snapshot on the JS console.
import {Linking, NativeModules, Platform} from 'react-native';
import {fiberRoots} from './hook';

const KEY_PROPS = ['accessible', 'collapsable', 'focusable', 'nativeID', 'testID', 'accessibilityLabel', 'numberOfLines', 'multiline', 'value', 'placeholder', 'editable', 'pointerEvents', 'hidden'];
const HOST_TAG = 5;
const TEXT_TAG = 6;
const eventCounts = new Map();
const eventLog = [];
const textLines = [];
let order = 0;

function hostChildren(fiber, out) {
  for (let child = fiber.child; child != null; child = child.sibling) {
    if (child.tag === HOST_TAG || child.tag === TEXT_TAG) {
      out.push(child);
    } else {
      hostChildren(child, out);
    }
  }
  return out;
}

// A measure whose callback never comes would hang the whole dump: it resolves as 'hung' so the snapshot still gets written and the diff shows the node.
const HUNG = 'hung';
const withDeadline = promise => Promise.race([promise, new Promise(resolve => realSetTimeout(() => resolve(HUNG), 5000))]);

function frameOf(node) {
  return withDeadline(new Promise(resolve => {
    const state = node.stateNode;
    const target = state?.measureInWindow != null ? state : state?.canonical?.publicInstance;
    if (target?.measureInWindow == null) {
      resolve(null);
      return;
    }
    target.measureInWindow((x, y, width, height) => resolve([x, y, width, height].map(v => Math.round(v * 100) / 100)));
  }));
}

// What the app's JS reads of a node: measure, getBoundingClientRect (null where a value is not finite).
function measuresOf(node) {
  const state = node.stateNode;
  const target = state?.measure != null ? state : state?.canonical?.publicInstance;
  if (target?.measure == null) {
    return Promise.resolve(null);
  }
  const round = v => (typeof v === 'number' && Number.isFinite(v) ? Math.round(v * 100) / 100 : null);
  return withDeadline(new Promise(resolve => {
    target.measure((x, y, width, height, pageX, pageY) => {
      let rect = null;
      try {
        const r = target.getBoundingClientRect?.();
        rect = r == null ? null : [r.x, r.y, r.width, r.height].map(round);
      } catch {}
      resolve({measure: [x, y, width, height, pageX, pageY].map(round), rect});
    });
  }));
}

function wrapHandlers(fiber, target) {
  const props = fiber.memoizedProps;
  if (props == null || typeof props !== 'object') {
    return;
  }
  for (const name of Object.keys(props)) {
    const handler = props[name];
    if (/^on[A-Z]/.test(name) && typeof handler === 'function' && handler.__probe !== true) {
      const wrapped = (...args) => {
        const key = target + ':' + name;
        eventCounts.set(key, (eventCounts.get(key) ?? 0) + 1);
        eventLog.push({order: order++, type: name, target});
        if (name === 'onTextLayout' && args[0]?.nativeEvent?.lines != null) {
          textLines.push(...args[0].nativeEvent.lines.map(l => ({path: target, text: l.text, x: l.x, y: l.y, width: l.width, height: l.height, ascender: l.ascender, descender: l.descender, capHeight: l.capHeight, xHeight: l.xHeight})));
        }
        return handler(...args);
      };
      wrapped.__probe = true;
      try {
        props[name] = wrapped;
      } catch {}
    }
  }
}

// A prop, style or text may hold a signal: what counts is its value, and its insides lead to the whole app.
const plain = value => (typeof value?.peek === 'function' ? value.peek() : value);

// A style may hold animation nodes that refer to each other.
function cycleSafe() {
  const seen = new WeakSet();
  return (key, held) => {
    const value = plain(held);
    if (typeof value === 'object' && value !== null) {
      if (seen.has(value)) return '[circular]';
      seen.add(value);
    }
    return value;
  };
}

// A node under an Animated component moves by what the animation has reached when the snapshot is taken, not by its props.
function underAnimated(fiber) {
  for (let f = fiber; f != null; f = f.return) {
    const t = f.type;
    const name = typeof t === 'string' ? null : t?.displayName ?? t?.render?.displayName ?? t?.name ?? t?.render?.name;
    if (typeof name === 'string' && /^Animated/.test(name)) return true;
  }
  return false;
}

async function describe(fiber, path, parentTarget = '') {
  const props = fiber.memoizedProps ?? {};
  const node = {path, type: fiber.type ?? '#text'};
  if (fiber.tag === TEXT_TAG) {
    node.text = fiber.memoizedProps;
    return node;
  }
  if (underAnimated(fiber)) node.animated = true;
  node.frame = await frameOf(fiber);
  // Events are keyed by the target's native identity, which folding does not move (its JS path does): its testID or
  // nativeID, else its type and window frame; a node with no view of its own (a nested text span) by its nearest
  // measured ancestor's.
  const identity = props.testID ?? props.nativeID ?? (node.frame != null ? `${node.type}@${node.frame.join(',')}` : null);
  const target = identity ?? `${parentTarget}>${node.type}`;
  wrapHandlers(fiber, target);
  const measured = await measuresOf(fiber);
  if (measured === HUNG) {
    node.measure = HUNG;
  } else if (measured != null) {
    node.measure = measured.measure;
    node.rect = measured.rect;
  }
  node.props = {};
  for (const key of KEY_PROPS) {
    if (props[key] !== undefined) {
      node.props[key] = props[key];
    }
  }
  const style = props.style;
  if (style != null) {
    node.style = JSON.stringify(style, cycleSafe());
  }
  node.handlers = Object.keys(props).filter(name => /^on[A-Z]/.test(name)).sort();
  const children = hostChildren(fiber, []);
  node.children = [];
  for (let i = 0; i < children.length; i++) {
    node.children.push(await describe(children[i], path + '/' + i, target));
  }
  return node;
}

let sequence = 0;
// Distinguishes this app process's snapshots from those of an earlier process.
const session = Math.random().toString(36).slice(2, 6);
// A snapshot is written whole to a file in the app's storage (see OracleFiles.kt, SceneDelegate.swift) and pulled by the
// runner; the log carries no snapshot data.
export async function emit(snapshot) {
  const text = JSON.stringify(snapshot, (key, value) => plain(value));
  const name = `${Date.now()}-${session}${++sequence}`;
  if (Platform.OS === 'android') {
    NativeModules.RNTOracleFile.write(name, text);
  } else {
    // iOS forwards this one line to the host, which writes it to a file (SceneDelegate.swift).
    console.log(`[oracle-file ${name}] ${text}`);
  }
}

// Loom's worker queues (absent under Fabric): a commit that never applies shows as queued/ready work that does not drain.
const workerState = () => globalThis.nativeFabricUIManager?.loomWorkerState?.() ?? null;

// A dump of a tree Loom has not finished computing is a different state, not a different tree: wait for the worker to drain.
const settled = state => state == null || (!state.running && state.queued === 0 && state.ready === 0);
async function waitForWorker() {
  for (let i = 0; i < 100 && !settled(workerState()); i++) await new Promise(resolve => realSetTimeout(resolve, 200));
}

// What one `measureInWindow` costs the caller: the round trip from the call to its callback, over the tree's first host nodes.
async function measureCost(nodes) {
  const times = [];
  for (let i = 0; i < 20 && nodes.length > 0; i++) {
    const start = Date.now();
    await frameOf(nodes[i % nodes.length]);
    times.push(Date.now() - start);
  }
  times.sort((a, b) => a - b);
  return times.length === 0 ? null : {median: times[times.length >> 1], p95: times[Math.floor(times.length * 0.95)], max: times[times.length - 1], n: times.length};
}

export async function dumpSemanticTree(label) {
  await waitForWorker();
  const workerBefore = workerState();
  const trees = [];
  for (const root of fiberRoots) {
    const tops = hostChildren(root.current, []);
    for (let i = 0; i < tops.length; i++) {
      trees.push(await describe(tops[i], String(i)));
    }
  }
  const hosts = [];
  for (const root of fiberRoots) hosts.push(...hostChildren(root.current, []));
  const measureMs = await measureCost(hosts);
  const snapshot = {label, platform: Platform.OS, measureMs, trees, events: {log: eventLog.slice(), counts: Object.fromEntries(eventCounts)}, textLayout: textLines.slice(), loom: {before: workerBefore, after: workerState()}};
  await emit(snapshot);
  // Each snapshot covers what happened since the previous one.
  eventLog.length = 0;
  eventCounts.clear();
  textLines.length = 0;
  return snapshot;
}

// Every deep-linkable screen of the example list: a module page, plus a page per named example.
async function emitScreens() {
  const list = require('../upstream/js/utils/RNTesterList');
  const modules = Object.entries(list.Modules).map(([key, module]) => ({
    key,
    individual: module.showIndividualExamples === true,
    examples: module.examples.map(e => ({name: e.name ?? null, title: e.title, platform: e.platform ?? null, hidden: e.hidden === true})),
  }));
  await emit({label: 'screens', platform: Platform.OS, modules});
}

// An example whose state toggles on a long timer cannot be snapshot at a fixed state: while it is open its timers over a
// second never fire, so every flavor dumps the first state.
const frozenExamples = require('../frozen-timer-examples.json');
const realSetTimeout = globalThis.setTimeout;
let freezeTimers = false;
globalThis.setTimeout = function (callback, delay, ...args) {
  if (freezeTimers && delay >= 1000) return 0;
  if (delay >= 1000 && typeof callback === 'function') {
    // Armed before the example's URL arrived (a fast first render): it still never fires while the example is open.
    return realSetTimeout(() => {
      if (!freezeTimers) callback(...args);
    }, delay);
  }
  return realSetTimeout(callback, delay, ...args);
};
const freezeFor = url => {
  const match = /^rntester(?:-legacy|-native)?:\/\/example\/([^/?]+)/.exec(url ?? '');
  if (match != null) freezeTimers = match[1] in frozenExamples;
};

// <scheme>://probe/dump/<label> dumps the visible tree; rntester://example/<module>/<example> is RNTester's own.
export function installProbe() {
  const handle = url => {
    freezeFor(url);
    if (/^rntester(?:-legacy|-native)?:\/\/probe\/screens/.test(url ?? '')) {
      emitScreens();
      return;
    }
    if (/^rntester(?:-legacy|-native)?:\/\/probe\/flex-basis/.test(url ?? '')) {
      globalThis.__showFlexBasisRepro?.();
      return;
    }
    if (/^rntester(?:-legacy|-native)?:\/\/probe\/touchable/.test(url ?? '')) {
      globalThis.__showTouchableCases?.();
      return;
    }
    if (/^rntester(?:-legacy|-native)?:\/\/probe\/observers/.test(url ?? '')) {
      globalThis.__showObserverCases?.();
      return;
    }
    const pointer = /^rntester(?:-legacy|-native)?:\/\/probe\/pointer\/(.+)$/.exec(url ?? '');
    if (pointer != null) {
      globalThis.__showPointerExample?.(pointer[1]);
      return;
    }
    const match = /^rntester(?:-legacy|-native)?:\/\/probe\/dump\/?(.*)$/.exec(url ?? '');
    if (match != null) {
      setTimeout(() => {
        const label = match[1] || 'dump';
        // A dump that throws still leaves a snapshot, with the error, instead of nothing.
        dumpSemanticTree(label).catch(error => emit({label, platform: Platform.OS, error: String(error?.stack ?? error)}));
      }, 500);
    }
  };
  Linking.addEventListener('url', event => handle(event.url));
  Linking.getInitialURL().then(handle);
  globalThis.dumpSemanticTree = dumpSemanticTree;
}
