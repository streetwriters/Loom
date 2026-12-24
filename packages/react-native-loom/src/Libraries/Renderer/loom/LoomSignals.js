/**
 * Loom signals: the reactive core behind `useLoomSignal`, the host bindings (LoomBind.js) and
 * `loomComponent`. No React import: hooks live in LoomHooks.js, and this module only knows
 * plain nodes.
 *
 * Push-dirty, pull-value. A write marks every observer DIRTY (computed values propagate the
 * mark to their own observers) and queues effects; the queue is drained once, at the outermost
 * `batch` exit, in insertion order. Dependencies are links in two intrusive lists (a source's
 * subscribers, an observer's dependencies), as in SolidJS 2.0 and alien-signals: linking, unlinking
 * and walking cost no Set or Map operation and no allocation beyond the link itself. A computed value recomputes itself the first time it is read
 * while dirty, so an effect that reads a diamond of computeds sees every branch's new value and
 * runs once.
 *
 *   const a = signal(1);
 *   const b = computed(() => a.value * 2);
 *   effect(() => console.log(b.value)); // 2, then re-runs on every write to `a`
 *   a.value = 3;                        // logs 6
 */
'use strict';

const IS_SIGNAL = Symbol.for('react-native-loom.signal');

// Development only: the event stream (LoomDevtools.js). Production bundles drop the require.
const Devtools = __DEV__ ? require('./LoomDevtools') : null;

const CLEAN = 0;
const DIRTY = 1;

// A write inside an effect queues the effect again. A well-formed graph settles in a few passes;
// more passes than this is a cycle, and looping forever would freeze the app. This counts passes,
// not effects: one pass may run any number of independent effects (200 bound views are not a loop).
const MAX_EFFECT_PASSES = 100;

let activeObserver = null;
let batchDepth = 0;
let flushing = false;
let pendingEffects = []; // queued effects, in order; a disposed one is skipped when its turn comes
// Each observer run gets a fresh epoch: a source read again in the same run is linked once (`link`).
let runEpoch = 0;
let signalsUsed = false;
// Names of the signals written while effects were flushing: what an effect loop reports.
const writtenWhileFlushing = new Set();
let nextSignalId = 0;
// Development only: the signal being written while its observers are marked, so a re-render can name its cause.
let writing = null;

// A signal is not a number or a string: using one where a primitive is expected (`count > 3`,
// `${count}`) would silently read an untracked value. Development throws; production returns a
// constant, so the check costs nothing there.
const toPrimitive = __DEV__
  ? function signalToPrimitive() {
      throw new Error(
        'Loom: a signal was used as a primitive value. Read `.value` (in JSX or in a component compiled by react-native-loom/babel, the read is tracked).',
      );
    }
  : function signalToPrimitive(hint) {
      return hint === 'number' ? NaN : '';
    };

/** `JSON.stringify` of a signal, or of an object that holds one, writes its value; the read is tracked like `.value`. */
function signalToJSON() {
  return this.value;
}

// Development only: React sets its hooks dispatcher while it renders, and LoomHooks installs the probe
// that reads it. A `.value` read during render that nothing tracks is a stale read waiting to happen.
let renderProbe = null;
let ownerProbe = null; // the name of the component rendering now (LoomHooks)
const warnedReadSites = new Set();
// Development only: what the compiler did with each component it saw (`__loom.report`): 'track' or 'untracked'.
const compiledComponents = new Map();

function noteCompiled(entries) {
  for (const entry of entries) {
    if ((entry.kind === 'track' || entry.kind === 'untracked') && typeof entry.component === 'string') {
      compiledComponents.set(entry.component, entry.kind);
    }
  }
}
// Development only: the component a signal was last passed to as a prop, named in the render-read warning.
const passedTo = new WeakMap();

function notePassedTo(sig, componentName) {
  passedTo.set(sig, componentName);
}

function setRenderProbe(probe, owner) {
  renderProbe = probe;
  ownerProbe = owner || null;
}

/**
 * Development only: Loom state read while a component renders, with nothing tracking the read: that component will
 * not render again when the value changes. The compiler follows Loom state across the app, so this is the rare read
 * it cannot see; it is a LogBox error (once per call site) naming the component, what it read and why.
 */
function checkRenderRead(node, passed) {
  if (renderProbe === null || renderProbe() !== true) {
    return;
  }
  const site = callSite();
  if (warnedReadSites.has(site)) {
    return;
  }
  warnedReadSites.add(site);
  const owner = ownerProbe !== null ? ownerProbe() : null;
  const who = owner !== null ? '<' + owner + '>' : 'A component';
  const what = node.kind === 'store' ? '`' + node.name + '`' : '`' + (node.name || 'a signal') + '.value`';
  const component = passed !== undefined ? passed : node.source !== undefined ? passedTo.get(node.source) : undefined;
  const seen = owner !== null ? compiledComponents.get(owner) : undefined;
  let reason;
  if (component !== undefined && component !== owner) {
    reason = 'It was passed to <' + component + '>, which the compiler does not compile (a library, or code outside the app), so nothing tracks it there.';
  } else if (seen === 'untracked') {
    reason = 'The compiler compiled ' + who + ' but did not see Loom state reach it: it came through code the compiler does not follow (a library, or code outside the app).';
  } else {
    reason = 'The compiler did not see Loom state reach ' + who + '. If you just changed which component this value is passed to, restart Metro so the components it now reaches are compiled again.';
  }
  console.error(
    'Loom: ' + who + ' read ' + what + ' while rendering (' + site + '), but nothing tracks it, so it will not render again when the value changes. ' +
      reason + ' To fix it, read the value in a component that receives it as a prop, or hand code outside the app a snapshot(value).',
  );
}

// Frames of these functions belong to the signal modules. A bundled app has no file names to tell them
// apart by (Metro serves one bundle URL), so they are skipped by function name as well as by file.
const OWN_FRAMES = new Set([
  'callSite', 'signal', 'computed', 'checkRenderRead', 'checkUntrackedRead', 'get value', 'Object.get value',
  'useLoomSignal', 'useLoomComputed', 'useLoomStore', 'derive', 'read', 'get', 'Object.get',
]);

/** Development only: the first stack frame outside the Loom signal modules (`fn (location)`). */
function callSite() {
  const stack = new Error().stack;
  if (typeof stack !== 'string') {
    return 'unknown';
  }
  const lines = stack.split('\n');
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i].trim().replace(/^at\s+/, '');
    const name = line.split(/ \(|@/)[0];
    if (line === '' || line.indexOf('Error') === 0 || OWN_FRAMES.has(name) || line.indexOf('LoomSignals.js') !== -1 || line.indexOf('LoomHooks.js') !== -1 || line.indexOf('LoomStore.js') !== -1) {
      continue;
    }
    // A bundle URL tells nothing (and is long): name it by the function and the bundle line.
    const url = line.match(/^(.*?) \(https?:\/\/.*?:(\d+):\d+\)$/);
    return url !== null ? url[1] + ':' + url[2] : line;
  }
  return 'unknown';
}

/** True while a computed value, an effect, a binding or a compiled render is recording what it reads. */
function isTracking() {
  return activeObserver !== null;
}

/** Development only: a store field read while a component renders that nothing tracks (see `checkRenderRead`). */
function checkUntrackedRead(name, passed) {
  checkRenderRead({name, kind: 'store', source: undefined}, passed);
}

/** True once any `signal()` was created; the renderer's binding hooks are inert before that. */
function isSignalsUsed() {
  return signalsUsed;
}

/** The signal's node, so helper modules can attach a read hook without a second registry. */
function nodeOf(source) {
  if (source instanceof SignalSource || source instanceof ComputedSource) {
    return source.node;
  }
  return source instanceof ExprSource ? materialize(source).node : undefined;
}

function link(observer, source) {
  if (source.linkEpoch === observer.epoch) {
    return; // the same signal read again in one run: already linked
  }
  source.linkEpoch = observer.epoch;
  const tail = observer.depsTail;
  // A re-run reads what it read before, in the same order: the next link it had is reused, not made again.
  const next = tail === null ? observer.deps : tail.nextDep;
  if (next !== null && next.dep === source) {
    next.version = source.version;
    observer.depsTail = next;
    return;
  }
  const l = {dep: source, sub: observer, prevSub: source.subsTail, nextSub: null, nextDep: next, version: source.version, at: 0, expr: null};
  if (source.subsTail !== null) {
    source.subsTail.nextSub = l;
  } else {
    source.subs = l;
  }
  source.subsTail = l;
  source.subCount++;
  if (tail === null) {
    observer.deps = l;
  } else {
    tail.nextDep = l;
  }
  observer.depsTail = l;
}

/** The run is over: links after the last one it used are what it no longer reads. */
function sweepLinks(observer) {
  const tail = observer.depsTail;
  let l = tail === null ? observer.deps : tail.nextDep;
  if (l === null) {
    return;
  }
  if (tail === null) {
    observer.deps = null;
  } else {
    tail.nextDep = null;
  }
  while (l !== null) {
    const next = l.nextDep;
    removeSub(l);
    l = next;
  }
}

/** A new link from `source` to `observer`, at the end of both lists. */
function addLink(observer, source) {
  // `version`: the source's version when linked, so a render tracker can tell a real change from an eager mark.
  const l = {dep: source, sub: observer, prevSub: source.subsTail, nextSub: null, nextDep: null, version: source.version, at: 0, expr: null};
  if (source.subsTail !== null) {
    source.subsTail.nextSub = l;
  } else {
    source.subs = l;
  }
  source.subsTail = l;
  source.subCount++;
  if (observer.depsTail !== null) {
    observer.depsTail.nextDep = l;
  } else {
    observer.deps = l;
  }
  observer.depsTail = l;
  return l;
}

/** Takes `l` out of its source's subscriber list. */
function removeSub(l) {
  const source = l.dep;
  if (l.prevSub !== null) {
    l.prevSub.nextSub = l.nextSub;
  } else {
    source.subs = l.nextSub;
  }
  if (l.nextSub !== null) {
    l.nextSub.prevSub = l.prevSub;
  } else {
    source.subsTail = l.prevSub;
  }
  source.subCount--;
  if (source.subCount === 0 && source.fn !== undefined && source.computing === false) {
    release(source);
  }
}

/**
 * Nothing observes the computed value any more: off its sources, so it can be collected. It keeps what it read as a
 * seed, and the next read takes its value back unless one of its sources moved.
 */
function release(node) {
  const chain = node.deps;
  for (let l = chain; l !== null; l = l.nextDep) {
    removeSub(l);
  }
  node.deps = null;
  node.depsTail = null;
  if (node.state === CLEAN && node.error === null && node.derived === false && chain !== null) {
    node.seed = chain;
    node.seedValue = node.value;
  }
  node.state = DIRTY;
}

function unlink(observer) {
  for (let l = observer.deps; l !== null; l = l.nextDep) {
    removeSub(l);
  }
  observer.deps = null;
  observer.depsTail = null;
}

/**
 * Marks `node` dirty and, for a computed value, its observers too (the notification is eager and
 * value-agnostic: an effect whose computed input did not actually change may run again, which is
 * the safe direction). A node already dirty needs no second visit: whatever marked it first
 * propagated the same information.
 */
function markDirty(node) {
  if (node.state === DIRTY) {
    return;
  }
  node.state = DIRTY;
  if (node.isEffect === true) {
    if (__DEV__ && node.isTracker === true) {
      node.cause = writing;
    }
    pendingEffects.push(node);
    return;
  }
  for (let l = node.subs; l !== null; l = l.nextSub) {
    markDirty(l.sub);
  }
}

/** Runs the queued effects. Writes made by an effect join the next pass of this same loop. */
function flush() {
  if (flushing || pendingEffects.length === 0) {
    return; // an effect wrote: the outer loop takes it; or nothing observes the write
  }
  flushing = true;
  if (writtenWhileFlushing.size !== 0) {
    writtenWhileFlushing.clear();
  }
  // One effect throwing must not strand the others of its pass: a node left DIRTY outside the queue
  // would never run again (`markDirty` skips a node that is already DIRTY). Run them all, then
  // rethrow the first error.
  let failed = false;
  let firstError;
  try {
    let passes = 0;
    while (pendingEffects.length !== 0) {
      if (++passes > MAX_EFFECT_PASSES) {
        for (let i = 0; i < pendingEffects.length; i++) {
          pendingEffects[i].state = CLEAN; // out of the queue: a later write must queue it again
        }
        pendingEffects = [];
        const names = Array.from(writtenWhileFlushing).slice(0, 8).join(', ');
        throw new Error(
          'Loom signals: effect loop (more than ' + MAX_EFFECT_PASSES + ' passes); a signal write keeps triggering effects' +
            (names !== '' ? ' (written by effects: ' + names + ')' : ''),
        );
      }
      const ready = pendingEffects;
      pendingEffects = [];
      for (let i = 0; i < ready.length; i++) {
        const node = ready[i];
        if (node.disposed === true) {
          continue;
        }
        try {
          runEffect(node);
        } catch (error) {
          if (!failed) {
            failed = true;
            firstError = error;
          }
        }
      }
    }
  } finally {
    flushing = false;
  }
  if (failed) {
    throw firstError;
  }
}

function runEffect(node) {
  if (node.isTracker === true) {
    runTracker(node);
    return;
  }
  if (node.isMulti === true) {
    node.state = CLEAN;
    const previousObserver = activeObserver;
    activeObserver = null; // what the table reads must not link to the running observer
    try {
      node.fire();
    } finally {
      activeObserver = previousObserver;
    }
    return;
  }
  if (node.isListener === true) {
    runListener(node);
    return;
  }
  if (__DEV__) {
    Devtools.effectRan(node);
  }
  node.state = CLEAN;
  if (node.cleanup !== null) {
    const cleanup = node.cleanup;
    node.cleanup = null;
    cleanup();
  }
  node.depsTail = null; // its links stay: a read takes the next one back (`link`), `sweepLinks` drops the rest
  node.epoch = ++runEpoch;
  const previousObserver = activeObserver;
  activeObserver = node;
  let result;
  try {
    result = node.fn();
  } finally {
    activeObserver = previousObserver;
    sweepLinks(node);
  }
  node.cleanup = typeof result === 'function' ? result : null;
}

/** The public side of a writable signal: one object per signal, its methods shared on the prototype. */
function SignalSource(node) {
  this.node = node;
}

Object.defineProperty(SignalSource.prototype, 'value', {
  enumerable: true,
  configurable: true,
  get() {
    const node = this.node;
    if (activeObserver !== null) {
      link(activeObserver, node);
    } else if (__DEV__) {
      checkRenderRead(node);
    }
    return node.value;
  },
  set(next) {
    const node = this.node;
    const previous = node.value;
    // `Object.is` without the call: the same value, and NaN is NaN, and 0 is not -0.
    if (next === previous ? next !== 0 || 1 / next === 1 / previous : next !== next && previous !== previous) {
      return; // an equal write changes nothing: no version bump, no effect
    }
    if (__DEV__) {
      Devtools.signalWritten(this, node, node.value, next);
    }
    node.value = next;
    node.version++;
    if (flushing === true && node.name !== undefined) {
      writtenWhileFlushing.add(node.name);
    }
    if (__DEV__) {
      writing = node.name;
    }
    for (let l = node.subs; l !== null; l = l.nextSub) {
      markDirty(l.sub);
    }
    if (__DEV__) {
      writing = null;
    }
    if (batchDepth === 0) {
      flush();
    }
  },
});
SignalSource.prototype.peek = function peek() {
  return this.node.value;
};
SignalSource.prototype.subscribe = function subscribe(listener) {
  return subscribeTo(this.node, readSource, listener);
};
SignalSource.prototype[Symbol.toPrimitive] = toPrimitive;
SignalSource.prototype.toJSON = signalToJSON;
SignalSource.prototype[IS_SIGNAL] = true;

/** A writable source. `peek()` and the getters read it without tracking; nothing schedules a render. */
function signal(initial, options) {
  signalsUsed = true;
  const node = {
    value: initial,
    version: 0,
    subs: null,
    subsTail: null,
    subCount: 0,
    linkEpoch: 0,
    state: CLEAN,
    nativeGroup: null, // the one observer of every native-lane binding of this signal (LoomBind.js)
    jsGroup: null, // the same for its JS-lane bindings
    jsSolo: null, // the one JS-lane text binding that observes it directly, with no group (LoomBind.js)
  };
  const native = options != null && options.native === true;
  // One literal: Hermes sizes it once, where fields added later grow the object.
  const source = {
    __proto__: SignalSource.prototype,
    node,
    name: undefined,
    native,
    signalId: native ? ++nextSignalId : 0,
    auto: options == null || options.native === undefined, // may move its bindings to the native lane (`promote`)
  };
  if (__DEV__) {
    node.name = options != null && options.name != null ? options.name : callSite();
    node.place = options != null && options.source != null ? options.source : undefined; // the Babel plugin's file:line
    node.source = source;
    source.name = node.name;
  } else if (options != null && options.name != null) {
    node.name = options.name;
    source.name = options.name;
  }
  if (__DEV__) {
    Devtools.signalCreated(source, node, options != null && options.kind != null ? options.kind : 'signal');
  }
  return source;
}

/** Gives a signal on the JS lane its native id, so bindings made from now on can use the native lane. */
function promote(source) {
  if (source.signalId === 0) {
    source.signalId = ++nextSignalId;
  }
}

function readSource(node) {
  if (activeObserver !== null) {
    link(activeObserver, node);
  }
  return node.value;
}

function recompute(node) {
  if (node.computing === true) {
    throw new Error('Loom signals: a computed value reads itself');
  }
  if (node.seed !== null && adoptSeed(node)) {
    return;
  }
  node.depsTail = null; // its links stay: a read takes the next one back (`link`), `sweepLinks` drops the rest
  node.computing = true;
  node.error = null;
  node.state = CLEAN;
  node.epoch = ++runEpoch;
  const previousObserver = activeObserver;
  activeObserver = node;
  let next;
  try {
    next = node.fn();
  } catch (error) {
    node.computing = false;
    node.error = error;
    activeObserver = previousObserver;
    sweepLinks(node);
    return;
  }
  activeObserver = previousObserver;
  node.computing = false;
  sweepLinks(node);
  if (__DEV__ && node.source !== undefined) {
    Devtools.computedRan(node.source, node);
  }
  if (!Object.is(node.value, next)) {
    node.value = next;
    node.version++;
  }
}

function peekComputed(node) {
  if (node.state === DIRTY) {
    recompute(node);
  }
  if (node.error !== null) {
    // Rethrown on every read until a dependency changes and the recompute succeeds.
    throw node.error;
  }
  return node.value;
}

function readComputed(node) {
  // Linked before the read: a computed that throws must stay a dependency, or the effect reading it
  // would never run again once the computed recovers.
  const observer = activeObserver;
  if (observer !== null) {
    link(observer, node);
  }
  const value = peekComputed(node);
  if (observer !== null && observer.depsTail !== null && observer.depsTail.dep === node) {
    observer.depsTail.version = node.version; // the version this read saw (a first read computes it just now)
  }
  return value;
}

/** A read-only, cached, lazy value derived from other signals. */
function computed(fn, options) {
  return makeComputed(fn, options, false);
}

function makeComputed(fn, options, derived) {
  signalsUsed = true;
  const name = options != null && options.name != null ? options.name : __DEV__ && !derived ? callSite() : undefined;
  const node = {
    fn,
    value: undefined,
    error: null,
    version: 0,
    subs: null,
    subsTail: null,
    subCount: 0,
    linkEpoch: 0,
    deps: null,
    depsTail: null,
    epoch: 0,
    state: DIRTY,
    computing: false,
    derived,
    seed: null,
    seedValue: undefined,
    name,
    source: undefined,
  };
  const source = {__proto__: ComputedSource.prototype, node, name};
  if (__DEV__) {
    node.place = options != null && options.source != null ? options.source : undefined;
  }
  node.source = source;
  if (__DEV__ && !derived) {
    Devtools.signalCreated(source, node, 'computed');
  }
  return source;
}

/** The public side of a computed value: its methods shared on the prototype, like `SignalSource`. */
function ComputedSource(node) {
  this.node = node;
}

Object.defineProperty(ComputedSource.prototype, 'value', {
  enumerable: true,
  configurable: true,
  get() {
    const node = this.node;
    if (__DEV__ && activeObserver === null) {
      checkRenderRead(node);
    }
    return readComputed(node);
  },
});
ComputedSource.prototype.peek = function peek() {
  return peekComputed(this.node);
};
ComputedSource.prototype.subscribe = function subscribe(listener) {
  return subscribeTo(this.node, readComputed, listener);
};
ComputedSource.prototype[Symbol.toPrimitive] = toPrimitive;
ComputedSource.prototype.toJSON = signalToJSON;
ComputedSource.prototype[IS_SIGNAL] = true;

/**
 * A derived value's first evaluation is the one `derive` made to see what it reads: its sources (the links the probe
 * made, with the versions it read) and its value are kept, and the first `recompute` adopts them instead of running the
 * expression again, unless a source moved meanwhile.
 */
function adoptSeed(node) {
  const chain = node.seed;
  node.seed = null;
  const value = node.seedValue;
  node.seedValue = undefined;
  for (let l = chain; l !== null; l = l.nextDep) {
    const dep = l.dep;
    if (dep.version !== l.version || (dep.state === DIRTY && !(dep.fn !== undefined && dep.seed !== null && adoptSeed(dep)))) {
      return false;
    }
  }
  let tail = null;
  for (let l = chain; l !== null; l = l.nextDep) {
    const dep = l.dep;
    l.sub = node;
    l.prevSub = dep.subsTail;
    l.nextSub = null;
    if (dep.subsTail !== null) {
      dep.subsTail.nextSub = l;
    } else {
      dep.subs = l;
    }
    dep.subsTail = l;
    dep.subCount++;
    tail = l;
  }
  node.deps = chain;
  node.depsTail = tail;
  node.error = null;
  node.state = CLEAN;
  if (!Object.is(node.value, value)) {
    node.value = value;
    node.version++;
  }
  return true;
}

/**
 * The compiler's form of a JSX expression on a host element that reads a signal (react-native-loom/babel, `reactive`):
 * `<Text>{count.value * 2}</Text>` becomes `<Text>{derive(() => count.value * 2)}</Text>`. Evaluated once here: an
 * expression that read a signal is a computed value the host binds (it updates the view with no render), one that read
 * none (`option.value` of a plain object) is its plain value, exactly what the JSX would have passed. The computed is
 * linked to its sources only while something binds it, so a render that is thrown away leaves nothing behind.
 */
// What `derive` runs an expression under: it only notes whether a signal was read, so an expression that read none
// allocates nothing. Not re-entrant (the compiler never nests one derive in another; a nested call takes the slow path).
const probe = {deps: null, depsTail: null, epoch: 0, state: CLEAN, isEffect: false};

/**
 * A derived value nothing but a block's text table has asked for yet: its function, and the links its probe made. It
 * has no computed node: the table adopts the links, and only the first change to a source, or any other use (a read, a
 * subscription, a binding on a host prop), makes the real computed value (`materialize`).
 */
function ExprSource() {}

Object.defineProperty(ExprSource.prototype, 'value', {
  enumerable: true,
  configurable: true,
  get() {
    return materialize(this).value;
  },
});
Object.defineProperty(ExprSource.prototype, 'node', {
  configurable: true,
  get() {
    return materialize(this).node;
  },
});
ExprSource.prototype.peek = function peek() {
  if (this._src === null && this.seed !== null && exprSeedValid(this)) {
    return this.v; // nothing it read has moved since the probe
  }
  return materialize(this).peek();
};
ExprSource.prototype.subscribe = function subscribe(listener) {
  return materialize(this).subscribe(listener);
};
ExprSource.prototype[Symbol.toPrimitive] = toPrimitive;
ExprSource.prototype.toJSON = signalToJSON;
ExprSource.prototype[IS_SIGNAL] = true;

function exprSeedValid(expr) {
  for (let l = expr.seed; l !== null; l = l.nextDep) {
    if (l.dep.version !== l.version || l.dep.state === DIRTY) {
      return false;
    }
  }
  return true;
}

/** The computed value behind an expression: made once, from the probe's links when the expression still holds them. */
function materialize(expr) {
  let src = expr._src;
  if (src === null) {
    src = expr._src = makeComputed(expr.fn, expr.meta !== undefined ? expr.meta : null, true);
    if (expr.seed !== null && !expr.taken) {
      const node = src.node;
      node.seed = expr.seed;
      node.seedValue = expr.v;
      expr.seed = null;
    }
  }
  return src;
}

let deriveSeed = null;

/** Tests: sets whether a derived value adopts its probe's first evaluation (null: decide again from the build). */
function setDeriveSeed(value) {
  deriveSeed = value;
}

function derive(fn, meta) {
  if (activeObserver === probe) {
    return deriveComputed(fn, meta);
  }
  probe.deps = null;
  probe.depsTail = null;
  probe.epoch = ++runEpoch;
  const previousObserver = activeObserver;
  activeObserver = probe;
  let value;
  try {
    value = fn();
  } catch (error) {
    activeObserver = previousObserver;
    unlink(probe);
    throw error;
  }
  activeObserver = previousObserver;
  if (probe.deps === null) {
    return value; // read no signal: exactly what the JSX would have passed
  }
  if (deriveSeed === null) {
    deriveSeed = global.__LOOM_DERIVE_SEED === true || (global.__LOOM_DERIVE_SEED !== false && !__DEV__);
  }
  if (deriveSeed) {
    // Off its sources (a render that is thrown away leaves nothing behind), but keeping what it read for the binding.
    const chain = probe.deps;
    for (let l = chain; l !== null; l = l.nextDep) {
      removeSub(l);
    }
    probe.deps = null;
    probe.depsTail = null;
    return {__proto__: ExprSource.prototype, _src: null, fn, meta, seed: chain, taken: false, v: value};
  }
  unlink(probe);
  return deriveComputed(fn, meta);
}

/** A derived computed value, off its sources until a binding registers it (`register` computes it then). */
function deriveComputed(fn, meta) {
  const source = makeComputed(fn, meta !== undefined ? meta : null, true);
  if (__DEV__) {
    Devtools.signalCreated(source, nodeOf(source), 'derived');
  }
  return source;
}

/**
 * `sig.value` in a host prop when the compiler cannot see that `sig` is a signal: the signal itself (bound), or the
 * plain `.value` of anything else.
 */
function read(target) {
  return isSignal(target) ? target : target.value;
}

/**
 * A component's render subscription (the compiler's `useLoomTrack`): while `begin`..`end` brackets a render, every
 * signal read links to this record; a later write to any of them calls `notify` (React's store listener) once per
 * batch. Links a render does not read again go at its end, so the set always matches what the last render read.
 */
function renderTracker() {
  return {
    state: CLEAN,
    isEffect: true,
    isTracker: true,
    disposed: false,
    deps: null,
    depsTail: null,
    epoch: 0,
    version: 0,
    notify: null,
    previous: null,
    name: undefined,
    unlinked: false,
    subscribe: null,
    getVersion: null,
    end: trackerEnd,
  };
}

/** The tracker's `end()`, one function for all of them: the compiled render calls it as a method. */
function trackerEnd() {
  endTrack(this);
}

function beginTrack(tracker) {
  tracker.depsTail = null; // its links stay: a read takes the next one back (`link`), `endTrack` drops the rest
  tracker.state = CLEAN;
  tracker.epoch = ++runEpoch;
  tracker.previous = activeObserver;
  activeObserver = tracker;
}

function endTrack(tracker) {
  if (activeObserver === tracker) {
    activeObserver = tracker.previous;
  }
  tracker.previous = null;
  sweepLinks(tracker);
}

/** React unsubscribed (unmount): the tracker leaves its sources. */
function stopTrack(tracker) {
  tracker.notify = null;
  unlink(tracker);
}

function runTracker(tracker) {
  tracker.state = CLEAN;
  // Marks are eager: a computed value the render read may have recomputed to the same value. Render again only when
  // something read has a new version (a computed value that throws counts as a change: the render shows the error).
  let changed = false;
  for (let l = tracker.deps; l !== null; l = l.nextDep) {
    const dep = l.dep;
    if (dep.fn !== undefined) {
      try {
        peekComputed(dep);
      } catch (error) {
        changed = true;
        break;
      }
    }
    if (dep.version !== l.version) {
      changed = true;
      break;
    }
  }
  if (!changed) {
    return;
  }
  tracker.version++;
  if (tracker.notify !== null) {
    const notify = tracker.notify;
    const previousObserver = activeObserver;
    activeObserver = null;
    try {
      notify();
    } finally {
      activeObserver = previousObserver;
    }
  }
}

/** `fn` runs now and again whenever a signal it read changes; it may return a cleanup. */
function effect(fn) {
  const node = {
    fn,
    cleanup: null,
    deps: null,
    depsTail: null,
    epoch: 0,
    state: DIRTY,
    isEffect: true,
    disposed: false,
  };
  pendingEffects.push(node);
  if (batchDepth === 0) {
    flush();
  }
  return function dispose() {
    if (node.disposed === true) {
      return;
    }
    node.disposed = true; // a queued run is skipped (`flush`)
    unlink(node);
    if (node.cleanup !== null) {
      const cleanup = node.cleanup;
      node.cleanup = null;
      cleanup();
    }
  };
}

/**
 * An effect that reads `read(node)` and calls `listener(value)` on every change after the first
 * read (which only registers the subscription). It is what a signal's `subscribe` is made of.
 */
function subscribeTo(node, read, listener) {
  let primed = false;
  return effect(() => {
    const value = read(node);
    if (primed === true) {
      // The listener is not a dependency of the subscription: what it reads must not re-run it.
      untracked(() => listener(value));
    }
    primed = true;
  });
}

/**
 * The subscription a host binding makes. Like `subscribe`, but a computed value that throws does not
 * break the write that triggered it: the binding keeps its last value, the error is reported once
 * (to LogBox, through `console.error`) with the signal's name, and the next successful recompute
 * resumes updates.
 */
function subscribeBound(source, listener) {
  const node = nodeOf(source);
  if (node === undefined) {
    return source.subscribe(listener);
  }
  // A binding observes exactly one signal and never changes what it observes, so it needs none of an
  // effect's machinery (a function, a dependency list, a cleanup, two closures). It is one small
  // record and one link in the signal's subscribers; a write queues it like an effect and `runListener` calls `listener`.
  const observer = {state: CLEAN, isEffect: true, isListener: true, disposed: false, node, listener, fire: undefined, deps: null, depsTail: null};
  register(node, observer);
  return function dispose() {
    unobserve(observer);
  };
}

function register(node, observer) {
  addLink(observer, node);
  if (node.fn !== undefined) {
    // A computed value is computed (and linked to what it reads) on first use; an error is reported the
    // same way a later one is.
    try {
      peekComputed(node);
    } catch (error) {
      reportBoundError(node, error);
    }
  }
}

/**
 * Observes `source` with `record` itself (an object the caller made with `state` (CLEAN), `disposed` (false) and `node`, whose
 * prototype has `isEffect` and `isListener` true, `listener` undefined and a `fire(value)` method): no closure, no separate record. False when
 * `source` is not a Loom signal. Stop with `unobserve(record)`.
 */
function observeWith(source, record) {
  const node = nodeOf(source);
  if (node === undefined) {
    return false;
  }
  record.node = node;
  register(node, record);
  return true;
}

/**
 * A table observes several signals with one record (LoomBind.js `TextTable`): each signal gets a link of its own, tagged
 * with `at`, and a write queues the table once. False when `source` is not a Loom signal.
 */
function linkTable(table, source, at) {
  if (source instanceof ExprSource && source._src === null && source.seed !== null && !source.taken && exprSeedValid(source)) {
    // The table adopts the probe's links as its own: no computed value is made unless a source changes.
    const chain = source.seed;
    source.taken = true; // its links stay reachable, so `peek` can tell whether anything moved
    let tail = null;
    for (let l = chain; l !== null; l = l.nextDep) {
      const dep = l.dep;
      l.sub = table;
      l.at = at;
      l.expr = source;
      l.prevSub = dep.subsTail;
      l.nextSub = null;
      if (dep.subsTail !== null) {
        dep.subsTail.nextSub = l;
      } else {
        dep.subs = l;
      }
      dep.subsTail = l;
      dep.subCount++;
      tail = l;
    }
    if (table.depsTail !== null) {
      table.depsTail.nextDep = chain;
    } else {
      table.deps = chain;
    }
    table.depsTail = tail;
    return true;
  }
  const node = nodeOf(source);
  if (node === undefined) {
    return false;
  }
  if (node.fn !== undefined) {
    try {
      peekComputed(node); // settles its version, and links it to what it reads
    } catch (error) {
      reportBoundError(node, error);
    }
  }
  addLink(table, node).at = at;
  return true;
}

/** Drops the table's links tagged `at` (an expression has one per source). False when it has none. */
function releaseTableLink(table, at) {
  let found = false;
  let previous = null;
  for (let l = table.deps; l !== null; ) {
    const next = l.nextDep;
    if (l.at === at) {
      removeSub(l);
      if (previous === null) {
        table.deps = next;
      } else {
        previous.nextDep = next;
      }
      if (table.depsTail === l) {
        table.depsTail = previous;
      }
      found = true;
    } else {
      previous = l;
    }
    l = next;
  }
  return found;
}

/**
 * A source of an expression the table adopted changed: the expression becomes a real computed value, linked to the table
 * in place of its probe links. Returns its value (or BOUND_FAILED).
 */
function upgradeExpr(table, l) {
  const expr = l.expr;
  const at = l.at;
  releaseTableLink(table, at);
  expr.seed = null;
  expr.taken = false;
  const node = materialize(expr).node;
  const value = peekBound(node);
  if (value !== BOUND_FAILED) {
    addLink(table, node).at = at;
  }
  return value;
}

const BOUND_FAILED = {};

/** The node's current value as a binding sees it; a computed value that throws is reported and gives `BOUND_FAILED`. */
function peekBound(node) {
  try {
    return node.fn !== undefined ? peekComputed(node) : node.value;
  } catch (error) {
    reportBoundError(node, error);
    return BOUND_FAILED;
  }
}

function unobserve(observer) {
  if (observer.disposed === true) {
    return;
  }
  observer.disposed = true;
  unlink(observer); // its one link; a queued run is skipped (`flush`)
}

function reportBoundError(node, error) {
  if (node.reportedError !== true) {
    node.reportedError = true;
    console.error(
      'Loom: the computed value "' + (node.name || 'unnamed') + '" threw while updating a binding; the view keeps ' +
        'its last value. ' + (error != null && error.message != null ? error.message : String(error)),
    );
  }
}

// `{user.value ? <Text>{user.value.name}</Text> : null}`: the write that clears `user` reaches the inner expression
// before React has rendered the outer one away. Only a binding that is still there afterwards has an error to report.
const BOUND_ERROR_DELAY_MS = 100;
let failedListeners = [];

function reportFailedListeners() {
  const failed = failedListeners;
  failedListeners = [];
  for (let i = 0; i < failed.length; i++) {
    if (failed[i].disposed !== true) {
      peekBound(failed[i].node);
    }
  }
}

function runListener(observer) {
  observer.state = CLEAN;
  const node = observer.node;
  let value;
  try {
    value = node.fn !== undefined ? peekComputed(node) : node.value;
  } catch {
    failedListeners.push(observer);
    if (failedListeners.length === 1) {
      setTimeout(reportFailedListeners, BOUND_ERROR_DELAY_MS);
    }
    return;
  }
  node.reportedError = false;
  // The listener is not a dependency of anything: what it reads must not link to the running observer.
  const previousObserver = activeObserver;
  activeObserver = null;
  try {
    if (observer.listener !== undefined) {
      observer.listener(value);
    } else {
      observer.fire(value);
    }
  } finally {
    activeObserver = previousObserver;
  }
}

/** Writes inside `fn` notify once, at the outermost exit. */
function batch(fn) {
  batchDepth++;
  try {
    return fn();
  } finally {
    if (--batchDepth === 0) {
      flush();
    }
  }
}

/**
 * Tells whatever observes `source` that it changed although its value is the same object (a store object whose keys
 * changed, an array whose contents did). Bumps its version, so trackers see a change.
 */
function notify(source) {
  const node = nodeOf(source);
  if (node === undefined) {
    return;
  }
  node.version++;
  if (__DEV__) {
    writing = node.name;
  }
  for (let l = node.subs; l !== null; l = l.nextSub) {
    markDirty(l.sub);
  }
  if (__DEV__) {
    writing = null;
  }
  if (batchDepth === 0) {
    flush();
  }
}

/** `batch` without a closure, for hot internal callers (stores): every `startBatch` needs its `endBatch`. */
function startBatch() {
  batchDepth++;
}

function endBatch() {
  if (--batchDepth === 0) {
    flush();
  }
}

/** Runs `fn` without recording the signals it reads as dependencies of the active observer. */
function untracked(fn) {
  const previousObserver = activeObserver;
  activeObserver = null;
  try {
    return fn();
  } finally {
    activeObserver = previousObserver;
  }
}

/** Development only: what a consumer shows for a signal: its value, the signals it reads, and who observes it. */
function describeSignal(source) {
  const node = nodeOf(source);
  if (node === undefined) {
    return {value: Devtools.show(undefined), sources: [], observers: []};
  }
  let value;
  try {
    value = Devtools.show(node.fn !== undefined && node.state === DIRTY ? '(stale)' : node.value);
  } catch {
    value = '[error]';
  }
  const sources = [];
  for (let l = node.deps !== undefined ? node.deps : null; l !== null; l = l.nextDep) {
    sources.push(l.dep.name || 'unnamed');
  }
  const observers = [];
  for (let l = node.subs; l !== null; l = l.nextSub) {
    const observer = l.sub;
    if (observer.isGroup === true) {
      for (let i = 0; i < observer.count; i++) {
        observers.push('effect'); // each native-lane binding in the signal's group
      }
    } else {
      observers.push(observer.isEffect === true ? 'effect' : observer.name || 'computed');
    }
  }
  return {value, sources, observers};
}

/** The number of nodes (bindings, effects, computed values) observing `sig`; 0 for anything else. */
function observerCount(sig) {
  const node = nodeOf(sig);
  if (node === undefined) {
    return 0;
  }
  // The bindings of each lane share one subscriber (their group): count them, not it.
  let count = node.subCount;
  if (node.nativeGroup != null) {
    count += node.nativeGroup.count - 1;
  }
  if (node.jsGroup != null) {
    count += node.jsGroup.count - 1;
  }
  return count;
}

function isSignal(value) {
  // A primitive is never a signal: no property read on it (Hermes boxes a number to look a symbol up).
  const type = typeof value;
  return (type === 'object' || type === 'function') && value !== null && value[IS_SIGNAL] === true;
}

module.exports = {
  IS_SIGNAL,
  setDeriveSeed,
  signal,
  promote,
  computed,
  effect,
  batch,
  untracked,
  isSignal,
  derive,
  read,
  renderTracker,
  beginTrack,
  endTrack,
  stopTrack,
  isTracking,
  checkUntrackedRead,
  noteCompiled,
  startBatch,
  endBatch,
  notify,
  subscribeBound,
  observeWith,
  linkTable,
  releaseTableLink,
  upgradeExpr,
  peekBound,
  BOUND_FAILED,
  unobserve,
  isSignalsUsed,
  observerCount,
  describeSignal,
  notePassedTo,
  setRenderProbe,
  callSite,
};
