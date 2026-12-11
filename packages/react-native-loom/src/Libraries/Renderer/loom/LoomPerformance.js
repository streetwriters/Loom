/**
 * `LoomPerformance`: long main-thread frames and launch timings in any build, release included.
 *
 *   LoomPerformance.start({budgetMs: 32});
 *   const {frames, dropped} = LoomPerformance.takeLongFrames(); // [{at, duration, phases: {javascript, ...}}]
 *   LoomPerformance.launchTimings(); // {first_commit: 182.4, first_mount: 190.1, ...} ms since process start
 *   LoomPerformance.memoryCounters(); // {views, pooledViews, nodes, textAttributes, snapshotFiles, snapshotBytes}
 *
 * Off until `start`: then the platform's display link runs and Loom's UI-thread work is attributed to a phase.
 */
'use strict';

const DEFAULT_BUDGET_MS = 32;

function native(name) {
  const manager = global.nativeFabricUIManager;
  const fn = manager != null ? manager[name] : undefined;
  return typeof fn === 'function' ? fn : null;
}

function requireNative(name, method) {
  const fn = native(name);
  if (fn === null) {
    throw new TypeError(`LoomPerformance.${method}: it needs the Loom renderer, which this app is not running.`);
  }
  return fn;
}

let running = false;

/** Starts recording frames longer than `budgetMs` (default 32). Returns false where the platform has no monitor. */
function start(options) {
  const budgetMs = options != null && options.budgetMs !== undefined ? options.budgetMs : DEFAULT_BUDGET_MS;
  if (typeof budgetMs !== 'number' || !Number.isFinite(budgetMs) || budgetMs <= 0) {
    throw new TypeError(
      `LoomPerformance.start: budgetMs must be a positive number of milliseconds, got ${String(budgetMs)}.`,
    );
  }
  running = requireNative('loomFrameMonitor', 'start')(budgetMs) === true;
  if (!running && __DEV__) {
    console.warn('LoomPerformance.start: this platform has no frame monitor yet; takeLongFrames() stays empty.');
  }
  return running;
}

/** Stops recording and drops what was not taken. */
function stop() {
  running = false;
  requireNative('loomFrameMonitor', 'stop')(0);
}

function isRunning() {
  return running;
}

/** The long frames since the last call, oldest first, and how many were dropped because none were taken (max 64). */
function takeLongFrames() {
  return requireNative('loomTakeLongFrames', 'takeLongFrames')();
}

/** Milliseconds from process start to each launch point this process reached. */
function launchTimings() {
  return requireNative('loomLaunchTimings', 'launchTimings')();
}

/**
 * How much of the app's JSX Loom folds: compiled trees in use, renders folded into native nodes, and renders that stayed
 * unfolded with the reason (a component that is not React Native's, folding off, text that is not a string or number).
 */
function foldStats() {
  return require('./LoomBlockRuntime').foldStats();
}

/**
 * What Loom holds in memory now, read on demand (nothing is counted until asked): native views mounted, views waiting
 * in the platform's recycle pool, renderer nodes and shared text attributes (as of the last commit), and the stored
 * first-screen snapshot files.
 */
function memoryCounters() {
  return requireNative('loomMemoryCounters', 'memoryCounters')();
}

/** Records a launch point (ms since process start), e.g. when the first screen's data is shown. First call wins. */
function mark(name) {
  if (typeof name !== 'string' || name.length === 0) {
    throw new TypeError(`LoomPerformance.mark: name must be a non-empty string, got ${JSON.stringify(name)}.`);
  }
  requireNative('loomLaunchMark', 'mark')(name);
  notify();
}

/** The app is interactive: the reporter's TTI is this mark instead of the first mount. */
function markReady() {
  mark('ready');
}

// ---- Profiling session: JS samples, long frames, commits; read with `report()`.

const DEFAULT_SAMPLE_HZ = 1000;
const MAX_COMMITS = 4000;
let session = null;
const listeners = new Set();

function notify() {
  for (const listener of listeners) {
    listener();
  }
}

/** The reporter's live view: called when a session starts or stops, a mark lands, or long frames arrive. */
function subscribe(listener) {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

/**
 * Starts a profiling session: Hermes samples the JavaScript stack (`sampleHz`, default 1000), frames longer than
 * `budgetMs` are recorded by phase, and every commit's duration is kept. Release builds included. Ends with `report()`.
 */
function startProfiling(options) {
  const sampleHz = options != null && options.sampleHz !== undefined ? options.sampleHz : DEFAULT_SAMPLE_HZ;
  if (typeof sampleHz !== 'number' || !Number.isFinite(sampleHz) || sampleHz <= 0) {
    throw new TypeError(`LoomPerformance.startProfiling: sampleHz must be a positive number, got ${String(sampleHz)}.`);
  }
  if (session !== null) {
    stopSession();
  }
  const frameMonitor = native('loomFrameMonitor') !== null ? start(options) : false;
  const profiler = global.__loomProfiler;
  session = {
    startedAt: performance.now(),
    sampling: profiler != null && profiler.start(sampleHz) === true,
    frameMonitor,
    frames: [],
    dropped: 0,
    commits: [],
  };
  global.__loomCommitRecorder = (startMs, endMs) => {
    if (session !== null && session.commits.length < MAX_COMMITS) {
      session.commits.push({
        at: startMs - session.startedAt,
        duration: endMs - startMs,
      });
    }
  };
  notify();
  return session.sampling;
}

function isProfiling() {
  return session !== null;
}

/** Long frames so far in this session (taken from the monitor as they come). */
function sessionFrames(quiet) {
  if (session === null) {
    return [];
  }
  // Rendering only reads the frames taken so far: taking more notifies the listeners, which must not happen in render.
  if (session.frameMonitor && quiet !== true) {
    const taken = takeLongFrames();
    if (taken != null && taken.frames != null && taken.frames.length > 0) {
      session.frames.push(...taken.frames);
      session.dropped += taken.dropped || 0;
      notify();
    }
  }
  return session.frames;
}

function stopSession() {
  const ended = session;
  session = null;
  global.__loomCommitRecorder = undefined;
  let cpuProfile = null;
  if (ended !== null) {
    if (ended.sampling) {
      const profiler = global.__loomProfiler;
      cpuProfile = profiler != null ? profiler.stop() : null;
    }
    if (ended.frameMonitor) {
      running = true;
      stop();
    }
  }
  return {ended, cpuProfile};
}

function basename(url) {
  const clean = String(url).split(/[?&]/)[0].replace(/\/+$/, '');
  return clean.slice(clean.lastIndexOf('/') + 1);
}

/** Self and total time per function from a `.cpuprofile`, idle samples (no JavaScript on the stack) left out. */
function hotspots(profile) {
  const byId = new Map();
  const parent = new Map();
  for (const node of profile.nodes) {
    byId.set(node.id, node);
    for (const child of node.children || []) {
      parent.set(child, node.id);
    }
  }
  const samples = profile.samples || [];
  const spanMs = Math.max(0, (profile.endTime - profile.startTime) / 1000);
  const interval = samples.length > 1 ? spanMs / (samples.length - 1) : 0;
  const keyOf = node => {
    const frame = node.callFrame;
    const source = frame.url ? `${basename(frame.url)}:${frame.lineNumber + 1}:${frame.columnNumber + 1}` : '';
    return {
      key: `${frame.functionName}|${source}`,
      name: frame.functionName || '(anonymous)',
      source,
    };
  };
  const self = new Map();
  const total = new Map();
  let busy = 0;
  for (const id of samples) {
    const leaf = byId.get(id);
    if (leaf == null || parent.get(id) === undefined) {
      continue; // root: nothing running
    }
    busy++;
    const leafKey = keyOf(leaf);
    const entry = self.get(leafKey.key) || {...leafKey, samples: 0};
    entry.samples++;
    self.set(leafKey.key, entry);
    const seen = new Set();
    for (let at = id; at !== undefined && parent.get(at) !== undefined; at = parent.get(at)) {
      const k = keyOf(byId.get(at));
      if (!seen.has(k.key)) {
        seen.add(k.key);
        const t = total.get(k.key) || {...k, samples: 0};
        t.samples++;
        total.set(k.key, t);
      }
    }
  }
  const rank = map =>
    [...map.values()]
      .sort((a, b) => b.samples - a.samples)
      .slice(0, 25)
      .map(e => ({
        name: e.name,
        source: e.source,
        ms: e.samples * interval,
        share: busy > 0 ? e.samples / busy : 0,
      }));
  return {
    busyMs: busy * interval,
    sampledMs: spanMs,
    self: rank(self),
    total: rank(total),
  };
}

const PHASES = ['javascript', 'commit', 'mount', 'replay', 'other'];
const PHASE_ADVICE = {
  javascript:
    'JavaScript ran on the main thread: move work off the first frame or into effects, or run JavaScript on its own thread',
  commit: "Loom's commit: large trees changing at once; split the update or keep subtrees stable with memo",
  mount: 'creating and updating native views: fewer views (flatten wrappers) or reuse them in lists',
  replay: 'replaying a stored snapshot: prune what the first frame does not need',
  other: 'native work outside Loom: your native modules, images or the platform',
};

function adviceFor(name) {
  if (/^(metroRequire|loadModuleImplementation|guardedLoadModule|__d|require)$/.test(name)) {
    return 'module evaluation: defer imports the first screen does not need (inline requires, lazy screens)';
  }
  if (name === '(garbage collector)') {
    return 'garbage collection: allocate less in hot paths (objects, closures, arrays per render)';
  }
  if (/^[A-Z]/.test(name)) {
    return 'component render: memoize it, pass stable props, or render less of it at once';
  }
  return 'hot function: make it cheaper or call it less often';
}

function capitalize(text) {
  return text.charAt(0).toUpperCase() + text.slice(1);
}

function severity(ms) {
  return ms >= 100 ? 'high' : ms >= 32 ? 'medium' : 'low';
}

/** The launch waterfall: every mark this process reached, in order, with the gap from the previous one. */
function launchWaterfall() {
  const timings = native('loomLaunchTimings') !== null ? launchTimings() : {};
  const marks = Object.keys(timings)
    .map(name => ({name, at: timings[name]}))
    .sort((a, b) => a.at - b.at);
  let previous = 0;
  for (const m of marks) {
    m.gap = m.at - previous;
    previous = m.at;
  }
  const ready = timings.ready ?? timings.first_mount ?? timings.reporter_first_frame ?? timings.first_commit;
  return {marks, tti: typeof ready === 'number' ? ready : null};
}

/**
 * Ends the session and returns the full report: launch waterfall and TTI, long frames by phase, commits, JavaScript
 * hotspots (when sampling ran) and the optimization targets ranked by time. `cpuProfile` opens in Chrome DevTools.
 */
function report() {
  const frames = sessionFrames().slice();
  const {ended, cpuProfile} = stopSession();
  const durationMs = ended !== null ? performance.now() - ended.startedAt : 0;
  const launch = launchWaterfall();
  const byPhase = {};
  for (const phase of PHASES) {
    byPhase[phase] = 0;
  }
  let worstFrame = 0;
  for (const f of frames) {
    worstFrame = Math.max(worstFrame, f.duration);
    for (const phase of PHASES) {
      byPhase[phase] += (f.phases && f.phases[phase]) || 0;
    }
  }
  const commits = ended !== null ? ended.commits : [];
  const slowCommits = commits.filter(c => c.duration > 16).sort((a, b) => b.duration - a.duration);
  let js = null;
  if (cpuProfile != null) {
    try {
      js = hotspots(JSON.parse(cpuProfile));
    } catch (e) {
      js = null;
    }
  }

  const targets = [];
  if (launch.tti != null && launch.tti > 1000) {
    targets.push({
      ms: launch.tti - 1000,
      title: `Time to interactive is ${Math.round(launch.tti)} ms`,
      detail: 'The launch waterfall shows where it goes; the largest gap is the first place to look.',
    });
  }
  const biggestGap = launch.marks.reduce((best, m) => (best == null || m.gap > best.gap ? m : best), null);
  if (biggestGap != null && biggestGap.gap > 150) {
    const index = launch.marks.indexOf(biggestGap);
    const from = index > 0 ? launch.marks[index - 1].name : 'process start';
    targets.push({
      ms: biggestGap.gap,
      title: `${Math.round(biggestGap.gap)} ms between ${from} and ${biggestGap.name}`,
      detail: 'The longest step of the launch.',
    });
  }
  if (js !== null) {
    for (const h of js.self.slice(0, 8)) {
      if (h.share >= 0.05 && h.ms >= 8) {
        targets.push({
          ms: h.ms,
          title: `${h.name}${h.source ? ` (${h.source})` : ''}: ${Math.round(h.ms)} ms of JavaScript`,
          detail: `${Math.round(h.share * 100)}% of the time JavaScript ran. ${capitalize(adviceFor(h.name))}.`,
        });
      }
    }
  }
  if (frames.length > 0) {
    const dominant = PHASES.reduce((a, b) => (byPhase[b] > byPhase[a] ? b : a), PHASES[0]);
    const total = frames.reduce((sum, f) => sum + f.duration, 0);
    targets.push({
      ms: total,
      title: `${frames.length} long frame${frames.length === 1 ? '' : 's'}, worst ${Math.round(worstFrame)} ms`,
      detail: `Most of their main-thread time was ${dominant}: ${PHASE_ADVICE[dominant]}.`,
    });
  }
  if (slowCommits.length > 0) {
    targets.push({
      ms: slowCommits.reduce((sum, c) => sum + c.duration, 0),
      title: `${slowCommits.length} commit${slowCommits.length === 1 ? '' : 's'} over 16 ms, worst ${Math.round(slowCommits[0].duration)} ms`,
      detail:
        'A commit writes a render to native views; large ones mean large updates. Split them or keep subtrees stable.',
    });
  }
  targets.sort((a, b) => b.ms - a.ms);
  for (const t of targets) {
    t.severity = severity(t.ms);
  }

  return {
    durationMs,
    launch,
    frames: {
      count: frames.length,
      dropped: ended !== null ? ended.dropped : 0,
      worstMs: worstFrame,
      byPhase,
      list: frames,
    },
    commits: {
      count: commits.length,
      totalMs: commits.reduce((sum, c) => sum + c.duration, 0),
      worstMs: commits.reduce((max, c) => Math.max(max, c.duration), 0),
      slow: slowCommits.slice(0, 20),
    },
    js,
    fold: foldStats(),
    targets,
    cpuProfile,
  };
}

/**
 * Turns on the in-app reporter, like LogBox: once the app is ready a small bar shows the time to interactive and the
 * long frames so far; drag it anywhere, tap it for the full report. Call it once, before the app registers its root.
 * Starts a profiling session (`startProfiling` options). Opt-in: nothing is rendered or recorded without it.
 */
function enableReporter(options) {
  global.__loomReporterEnabled = true;
  if (session === null) {
    startProfiling(options);
  }
}

module.exports = {
  LoomPerformance: {
    start,
    stop,
    isRunning,
    takeLongFrames,
    launchTimings,
    memoryCounters,
    foldStats,
    mark,
    markReady,
    startProfiling,
    isProfiling,
    report,
    enableReporter,
    // internal, for the reporter
    _subscribe: subscribe,
    _sessionFrames: sessionFrames,
    _launchWaterfall: launchWaterfall,
  },
};
