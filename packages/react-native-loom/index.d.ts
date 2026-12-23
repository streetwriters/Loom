import type * as React from 'react';
import type {ScrollViewProps, ViewProps} from 'react-native';

/**
 * Loom's runtime settings. Read and write them while the app runs; a change
 * applies to work that starts afterwards (the next text draw, the next commit).
 *
 * Under stock React Native (Fabric) `Loom` still imports: `renderer` is
 * 'fabric', the other settings report their defaults, and writes do nothing
 * (with a development warning).
 */
export interface LoomSettings {
  /**
   * Create host views for a large commit while layout runs. Default true on
   * iOS and Android. Consulted per commit, but views already created stay as
   * they are: set it at the top of index.js to cover the first screen.
   */
  earlyCreate: boolean;
  /** Measure the paragraphs of a large commit in parallel. Compile-time option (LOOM_PARALLEL_TEXT): `false` and read-only unless the build includes it. */
  parallelText: boolean;
  /** Report slow main-thread tasks, long frames and slow view applies over `jankBudgetMs` (debug builds). Default true. */
  jankReporter: boolean;
  /** Milliseconds a main-thread task may take before it is reported (minimum 1). Default 50. */
  jankBudgetMs: number;
  /** Print worker and commit timing (builds with profiling compiled in). Default false. */
  profileWorker: boolean;
  /** Deliver `measure` callbacks after the pending commits apply instead of making JavaScript wait for them. Compile-time option (LOOM_ASYNC_MEASURE): `false` and read-only unless the build includes it. */
  asyncMeasure: boolean;
  /** Beyond Fabric: do not create views that are `display: none` or hidden offscreen when they first mount until they are shown, and keep them once created. Default false. */
  deferHiddenViews: boolean;
  /** The worker computes without waiting for the UI thread, and `measure` waits only for layout (JavaScript on its own thread). Default true. */
  computeAhead: boolean;
  /** Compute every commit on the submitting thread when the worker is idle (needs computeAhead). Compile-time option (LOOM_INLINE_COMMITS): `false` and read-only unless the build includes it. */
  inlineCommits: boolean;
  /** Commit the frame to the render server right after results are applied (iOS). Default true; only iOS acts on it. */
  presentFirst: boolean;
  /** Development builds: report style values native would drop or misread, with the JSX line. Default false. */
  propCheck: boolean;
  /** `transition` styles animate. `false`: every transition applies at once (tests, app-level reduce-animations). Default true. */
  transitions: boolean;
  /** Android 15+: content-sized text is as wide as its glyph bounds when they exceed its advances, so an overhanging glyph is not clipped. Default false (Fabric sizes text to its advances). */
  textGlyphBounds: boolean;
}

export interface LoomBuildInfo {
  /** 'loom' under the Loom renderer, 'fabric' under stock React Native. */
  readonly renderer: 'loom' | 'fabric';
  /** The JS renderer React runs on: Loom's own, or React Native's `ReactFabric`. A startup setting (Android `debug.loom.js_renderer` or manifest `loom.jsRenderer`, iOS `LoomJsRenderer` or the `Loom` dictionary). */
  readonly jsRenderer: 'loom' | 'fabric';
  /** With the Loom JS renderer, host-only `View` / `Text` subtrees are folded into one block fiber. A startup setting (Android `debug.loom.js_fold` or manifest `loom.jsFold`, iOS `LoomJsFold`), read-only. */
  readonly jsFold: boolean;
  /** First-screen snapshots: capture a screen's native tree once and replay it before JS on the next launch of the same route. Android `debug.loom.snapshot`, iOS `LoomSnapshot`. Off by default. */
  snapshot: boolean;
  /** Snapshot diagnostics: one trace line per capture/replay/hydration step on the platform log. */
  snapshotTrace: boolean;
  /** Snapshots ignore the system light/dark scheme, so one file serves both (startup setting). */
  snapshotIgnoreSystemScheme: boolean;
  /** JavaScript runs on the thread that owns native views (the app's `loom.js` startup setting is `main`). */
  readonly jsOnMainThread: boolean;
  /** Layout runs on a worker thread (LOOM_WORKER). */
  readonly worker: boolean;
  /** The react-native-loom package version. */
  readonly version: string;
}

export const Loom: LoomSettings & LoomBuildInfo;

// ---------------------------------------------------------------------------------------------
// Signals, hooks and components. Real implementations under the Loom renderer; plain-JS stand-ins
// under stock React Native (see inert.js), so one import works everywhere.
// ---------------------------------------------------------------------------------------------


/**
 * A signal: a value holder that is not React state. `value` reads and writes it; `peek()` reads without
 * tracking; `subscribe` calls `listener` on every later change and returns the unsubscribe function.
 *
 * With the react-native-loom/babel plugin, every read is tracked where it happens: `.value` in a `View` or
 * `Text` prop or text is a binding (the view updates, nothing renders), `.value` in a component's body
 * renders the component again when it changes, and `.value` inside a computed value or an effect is a
 * dependency. A signal is an object, never its value: `sig.toFixed()` does not compile, and using it as a
 * primitive throws in development.
 */
export interface ReadonlySignal<T> {
  readonly value: T;
  peek(): T;
  subscribe(listener: (value: T) => void): () => void;
  /** The name shown in devtools. */
  readonly name?: string;
}

/** A writable signal. */
export interface Signal<T> extends ReadonlySignal<T> {
  value: T;
}

/** A computed value: read-only, recomputed when a signal it read changes. */
export type Computed<T> = ReadonlySignal<T>;

export interface SignalOptions {
  /** The name devtools show. Without one, development builds use the call site. */
  name?: string;
  /**
   * Lets a binding skip the JS commit and write straight to the native view (paint, layout and text
   * props). Needs the Loom renderer; ignored elsewhere.
   */
  native?: boolean;
}

/**
 * A text child may also be a signal of a string or number. Write `<Text>{count.value}</Text>`: the plugin compiles it to
 * the signal itself, bound. This keeps code written the older way (`<Text>{count}</Text>`) type-checking.
 */
declare module 'react' {
  interface DO_NOT_USE_OR_YOU_WILL_BE_FIRED_EXPERIMENTAL_REACT_NODES {
    loomSignal: ReadonlySignal<string | number>;
  }
}

/** The marker every signal carries (`signal[IS_SIGNAL] === true`). */
export const IS_SIGNAL: unique symbol;

export function signal<T>(initial: T, options?: SignalOptions): Signal<T>;
export function computed<T>(fn: () => T, options?: {name?: string}): Computed<T>;
/** Runs `fn` now and whenever a signal it read changes. `fn` may return a cleanup. Returns the dispose function. */
export function effect(fn: () => void | (() => void)): () => void;
/** Writes inside `fn` notify once, when the outermost `batch` ends. Returns what `fn` returns. */
export function batch<T>(fn: () => T): T;
/** Runs `fn` without recording the signals it reads as dependencies. */
export function untracked<T>(fn: () => T): T;
export function isSignal(value: unknown): value is ReadonlySignal<unknown>;
/** True once any signal was created. */
export function isSignalsUsed(): boolean;

/**
 * A writable signal owned by this component, created on the first render and kept for its lifetime.
 * Writing it renders only what reads it: a `View` or `Text` that shows `count.value` updates by itself,
 * a component whose body reads `count.value` renders again.
 */
export function useLoomSignal<T>(
  initial: T | (() => T),
  options?: SignalOptions & {
    /**
     * In a LoomList row, whose state the signal is. `'item'` (the default): it belongs to the item and survives
     * scrolling. `'cell'`: it belongs to the cell and starts over when the cell shows another item.
     */
    scope?: 'item' | 'cell';
  },
): Signal<T>;
/**
 * A signal per key of `initial`, created once as one hook: `const state = useLoomState({name: 'Ada', count: 0})`, then
 * `state.count.value`. Not scoped to a LoomList item: inside a row use `useLoomSignal`.
 */
export function useLoomState<T extends Record<string, unknown>>(initial: T | (() => T)): {[K in keyof T]: Signal<T[K]>};
/** A computed value created once; `fn` always sees the latest closure. */
export function useLoomComputed<T>(fn: () => T, options?: {name?: string}): Computed<T>;
/** An effect with no dependency array: runs after commit and again when a signal it read changes. */
export function useLoomEffect(fn: () => void | (() => void)): void;
/** `useLoomEffect` before paint: after the commit's views are in place, before the frame is drawn. */
export function useLoomLayoutEffect(fn: () => void | (() => void)): void;
/** Runs once after the first commit; the cleanup `fn` returns runs on unmount. */
export function useLoomMount(fn: () => void | (() => void)): void;

// ---- stores --------------------------------------------------------------------------------------

/** A snapshot of a store part: the same shape, read-only at every depth. */
export type Snapshot<T> = T extends (...args: any[]) => any
  ? T
  : T extends ReadonlyArray<infer U>
    ? ReadonlyArray<Snapshot<U>>
    : T extends object
      ? {readonly [K in keyof T]: Snapshot<T[K]>}
      : T;

export interface StoreOptions {
  /** The name devtools show; fields are named by their path (`app.user.name`). The plugin adds it. */
  name?: string;
}

/**
 * A store: a proxy over `initial`, a plain object, with every field reactive. Read and write as on any object
 * (`app.user.name = 'Bo'`, `app.user.avatar = url`, `delete app.user.avatar`, `app.todos.push(todo)`); a read
 * subscribes to that one field, exactly where a `.value` read would (a binding, a render, a computed value, an
 * effect). Nested plain objects and arrays are reactive too. Create it anywhere: at module scope it is global state.
 */
export function createStore<T extends object>(initial: T, options?: StoreOptions): T;
/** @deprecated `store[key] = value` is tracked: write it as that. */
export function setKey<T extends object, K extends keyof T>(store: T, key: K, value: T[K]): void;
export function setKey(store: object, key: string | number, value: unknown): void;
/** @deprecated `delete store[key]` (an object) or `splice` (an array) is tracked: write it as that. */
export function deleteKey(store: object, key: string | number): void;
/** A store owned by this component, created on the first render and kept for its lifetime. */
export function useLoomStore<T extends object>(initial: T | (() => T), options?: StoreOptions): T;
/** True for a store or a nested object or array of one. */
export function isStore(value: unknown): boolean;
/**
 * A store part as an immutable copy, for code that compares by identity (a list's `data`, a memo'd row): its
 * identity changes when anything inside it changes, and unchanged parts keep theirs. Any other value is returned
 * as it is. The plugin passes a store part to a component imported from a package this way.
 */
export function snapshot<T>(value: T): Snapshot<T>;

/** A component's props as signals: one `ReadonlySignal` per prop. */
export type SignalProps<P> = {readonly [K in keyof P]-?: ReadonlySignal<P[K]>};

/**
 * A component whose body runs once. Its props arrive as signals, so an update is a signal write and
 * reaches the host through bindings, never a render.
 */
export function loomComponent<P extends object>(
  fn: (props: SignalProps<P>) => React.ReactElement | null,
): React.ComponentType<P>;

export interface LoomShellProps extends ViewProps {
  /** Names the region in a snapshot. Default `'shell'`. */
  id?: string;
  /** While false the children are not mounted (a snapshot's placeholders stay up). Default true. */
  ready?: boolean;
  /** Placeholder color; defaults to a neutral gray that follows the color scheme. */
  color?: string;
}

/** A region a snapshot stores as placeholders. A plain `View` where nothing is replayed. */
export const LoomShell: React.ComponentType<LoomShellProps>;

export interface LoomDevOverlayProps {
  /** Distance from the bottom edge, in points. Default 90 (clears a tab bar). */
  bottom?: number;
}

/**
 * The in-app Loom devtools, for apps without the React Native DevTools panel: a pill that opens the
 * Signals, Renders, Snapshots and Renderer tabs. Development builds only; in production it renders
 * nothing and costs nothing. Render it once, near the root of the app.
 */
export const LoomDevOverlay: React.ComponentType<LoomDevOverlayProps>;

/** One entry of the development event stream (`LoomDevtools.subscribe`). */
export interface LoomDevtoolsEvent {
  seq: number;
  t: number;
  type: string;
  [field: string]: unknown;
}

/**
 * The development event stream the DevTools panel and the overlay read: signal writes, bindings, hook
 * re-renders, fold eligibility, commits and snapshot outcomes. `null` in production builds and under
 * stock React Native.
 */
export interface LoomDevtoolsApi {
  subscribe(listener: (event: LoomDevtoolsEvent) => void): () => void;
  getEvents(): LoomDevtoolsEvent[];
  clear(): void;
  /** Keep the writer's stack with every signal write. */
  setVerbose(verbose: boolean): void;
  listSignals(): Array<{
    id: number;
    name: string;
    kind: 'signal' | 'computed';
    native: boolean;
    value: string;
    sources: string[];
    observers: string[];
    bindings: Array<{tag: number; path: string; mode: 'js' | 'native'; reason: string | null}>;
  }>;
  /** Highlights a bound native view in the React DevTools overlay. False when nothing could highlight it. */
  highlight(tag: number): boolean;
  nativeSnapshots(): unknown;
  deleteSnapshot(route: string): void;
  disableSnapshot(route: string): void;
}

export const LoomDevtools: LoomDevtoolsApi | null;

export interface MeasureTextOptions {
  /** The width the text wraps at, in density-independent pixels. Omit for a single unwrapped line. */
  width?: number;
  /** Limits the lines, as `Text`'s `numberOfLines`; 0 or omitted means no limit. */
  numberOfLines?: number;
}

export interface TextMeasurement {
  width: number;
  height: number;
  /** True when `numberOfLines` cut the text short. */
  truncated: boolean;
}

/**
 * The size a `<Text style={style}>` holding `text` gets, from the platform text layout a mounted `Text` uses.
 * Synchronous. Throws a `TypeError` naming the problem for invalid arguments, or without the Loom renderer.
 */
export function measureText(
  text: string,
  style?: import('react-native').StyleProp<import('react-native').TextStyle>,
  options?: MeasureTextOptions,
): TextMeasurement;

/** The host components a prop or style key can be defined on: every one, a group of them, or a host type name. */
export type LoomHostTarget = 'host' | 'View' | 'Text' | 'Image' | 'ScrollView' | 'TextInput' | (string & {});

/** What an expansion may read, each field when it is asked for. */
export interface LoomEnv {
  readonly colorScheme: 'light' | 'dark';
  readonly fontScale: number;
  readonly window: {readonly width: number; readonly height: number; readonly scale: number; readonly fontScale: number};
}

export interface LoomPropOptions<Value = any> {
  /** Where the prop exists (default `'host'`, every host component). */
  on?: LoomHostTarget | ReadonlyArray<LoomHostTarget>;
  /** React Native's attribute `process`: the value is converted before it is sent. */
  process?: (value: Value) => unknown;
  /** React Native's attribute `diff`: whether an object value changed. */
  diff?: (previous: Value, next: Value) => boolean;
  /**
   * The props and style keys the value stands for, written in its place (and reset when it stops emitting them).
   * Its style keys are a style layer under or over the element's `style` (`precedence`); its other props sit under
   * the props the element sets itself. The result is cached by the value, unless `cache` is false.
   */
  expand?: (value: Value, env: LoomEnv) => {readonly [name: string]: unknown} | null | undefined;
  /** Whether the style keys of `expand` sit under the element's `style` (`'below'`, the default) or over it. */
  precedence?: 'below' | 'above';
  /** False when `expand` reads `env` or anything but the value. Default true. */
  cache?: boolean;
  /** Takes the prop over from another library that defined it; the app that installed both owns the choice. */
  takesOver?: boolean;
}

export interface LoomStyleOptions<Value = any> extends Omit<LoomPropOptions<Value>, 'on' | 'diff'> {}

/**
 * Adds a prop to React Native's host components, so React passes it on; with `expand` it needs no native code.
 * Declare its type for TypeScript by augmenting `LoomHostProps`, `LoomViewProps` and the other registries.
 * Defining a name twice throws unless the second has `takesOver: true`. Needs the Loom renderer.
 */
export function defineProp<Value = any>(name: string, options?: LoomPropOptions<Value>): void;

/**
 * Adds a key to the style object of every host component. Declare its type by augmenting `LoomStyle`,
 * `LoomViewStyle`, `LoomTextStyle` or `LoomImageStyle`. Needs the Loom renderer.
 */
export function defineStyle<Value = any>(name: string, options?: LoomStyleOptions<Value>): void;

/**
 * A channel of ordered messages to a library's native side (`loom::Api::defineChannel`). Returns the function that sends
 * one: a node tag (or 0), numbers, and values Loom can pass natively. Messages travel with the next commit.
 */
export function defineChannel(
  name: string,
): (tag: number, numbers?: readonly number[], values?: readonly unknown[]) => void;

/**
 * The props libraries add to React Native's components: augment these with `declare module 'react-native-loom'`, and
 * `react-native-loom/props` brings them into `ViewProps`, `TextProps`, `ViewStyle` and the others.
 */
export interface LoomHostProps {}
export interface LoomViewProps {}
export interface LoomTextProps {}
export interface LoomImageProps {}
export interface LoomScrollViewProps {}
export interface LoomTextInputProps {}
/** The style keys libraries add to every style object, and to those of one component. */
export interface LoomStyle {}
export interface LoomViewStyle {}
export interface LoomTextStyle {}
export interface LoomImageStyle {}

export interface LoomLongFrame {
  /** Milliseconds since `LoomPerformance.start`, at the end of the frame. */
  at: number;
  /** How long the frame took, in milliseconds. */
  duration: number;
  /** UI-thread time in each phase during the frame, in milliseconds; `other` is the app's and the platform's. */
  phases: {javascript: number; commit: number; mount: number; replay: number; other: number};
}

export const LoomPerformance: {
  /** Starts recording frames longer than `budgetMs` (default 32). False where the platform has no monitor. */
  start(options?: {budgetMs?: number}): boolean;
  stop(): void;
  isRunning(): boolean;
  /** The long frames since the last call, oldest first; `dropped` counts those lost past 64 untaken frames. */
  takeLongFrames(): {frames: LoomLongFrame[]; dropped: number};
  /**
   * Milliseconds from process start to each launch point reached: `first_commit`, `first_mount`, and with
   * snapshots `snapshot_replay_begin`, `snapshot_replay_end`, `snapshot_first_frame`, `snapshot_hydrate_end`.
   */
  launchTimings(): Record<string, number>;
  /**
   * What Loom holds now, counted only when asked: native views mounted, views in the platform's recycle pool (iOS),
   * renderer nodes and shared text attributes (as of the last commit), stored snapshot files and their bytes.
   */
  memoryCounters(): LoomMemoryCounters;
  /** Records a launch point in ms since process start (first call per name wins). */
  mark(name: string): void;
  /** The app is interactive: the reporter's time to interactive is this mark instead of the first mount. */
  markReady(): void;
  /**
   * Starts a profiling session in any build: Hermes samples JavaScript (`sampleHz`, default 1000), frames longer than
   * `budgetMs` are recorded by phase, and commit durations are kept. `report()` ends it. True when sampling runs.
   */
  startProfiling(options?: {sampleHz?: number; budgetMs?: number}): boolean;
  isProfiling(): boolean;
  /** Ends the session: launch waterfall and TTI, long frames, commits, JavaScript hotspots, ranked targets. */
  report(): LoomPerformanceReport;
  /**
   * The in-app reporter, like LogBox: once the app is ready a bar shows TTI and long frames; drag it, shrink it to a
   * button, tap it for the report (Targets, Launch, Jank, Profiler). Call once before the root registers. Opt-in.
   */
  enableReporter(options?: {sampleHz?: number; budgetMs?: number}): void;
};

export interface LoomPerformanceHotspot {
  name: string;
  /** `file:line:column`, empty for native frames. */
  source: string;
  ms: number;
  /** Share of the time JavaScript was running (0..1). */
  share: number;
}

export interface LoomPerformanceReport {
  durationMs: number;
  launch: {marks: {name: string; at: number; gap: number}[]; tti: number | null};
  frames: {
    count: number;
    dropped: number;
    worstMs: number;
    byPhase: Record<'javascript' | 'commit' | 'mount' | 'replay' | 'other', number>;
    list: LoomLongFrame[];
  };
  commits: {count: number; totalMs: number; worstMs: number; slow: {at: number; duration: number}[]};
  js: {busyMs: number; sampledMs: number; self: LoomPerformanceHotspot[]; total: LoomPerformanceHotspot[]} | null;
  targets: {ms: number; severity: 'high' | 'medium' | 'low'; title: string; detail: string}[];
  /** The JavaScript samples as a Chrome DevTools `.cpuprofile` JSON string, when sampling ran. */
  cpuProfile: string | null;
}

/** An `interpolate` curve: a CSS name or cubic-bezier control points `[x1, y1, x2, y2]` (x1, x2 in 0..1). */
export type LoomNativeEasing = 'linear' | 'ease' | 'easeIn' | 'easeOut' | 'easeInOut' | [number, number, number, number];

/**
 * A value the UI thread computes from a native source each frame, without JavaScript. Paint (`opacity`, border radii,
 * shadows, `elevation`, a transform operation, or, interpolated to colors, a color) is written in the same frame; a
 * layout length (`height`, `padding`, `top`...) or any other prop a host view takes is applied with a native commit.
 */
/** A number, a native value, or (in a paint) a signal of a number, as an operand of native arithmetic. */
export type LoomOperand = number | LoomNativeValue | ReadonlySignal<number>;

export interface LoomNativeValue {
  /**
   * Maps through the ranges (inputs ascending). `extrapolate` 'clamp' (default) holds the end values. `easing` curves
   * each segment: a CSS name or a cubic bezier `[x1, y1, x2, y2]`.
   */
  interpolate(
    input: ReadonlyArray<number>,
    output: ReadonlyArray<number>,
    options?: {extrapolate?: 'clamp' | 'extend'; easing?: LoomNativeEasing},
  ): LoomNativeValue;
  /** Maps through the ranges to colors, mixed per channel: a native color for a color style key. */
  interpolate(
    input: ReadonlyArray<number>,
    output: ReadonlyArray<string>,
    options?: {extrapolate?: 'clamp' | 'extend'; easing?: LoomNativeEasing},
  ): LoomNativeValue;
  add(other: LoomOperand): LoomNativeValue;
  subtract(other: LoomOperand): LoomNativeValue;
  multiply(other: LoomOperand): LoomNativeValue;
  divide(other: LoomOperand): LoomNativeValue;
  /** `subtract`, `multiply` and `divide` under their short names. */
  sub(other: LoomOperand): LoomNativeValue;
  mul(other: LoomOperand): LoomNativeValue;
  div(other: LoomOperand): LoomNativeValue;
  /** For a fraction from 0 to 1: `from` at 0 up to `to` at 1. */
  lerp(from: LoomOperand, to: LoomOperand): LoomNativeValue;
  /** The remainder after dividing by `other`; never negative for a positive `other`. */
  mod(other: LoomOperand): LoomNativeValue;
  /** For a time in seconds: a fraction from 0 to 1 that starts over every `ms` milliseconds. */
  loop(ms: number): LoomNativeValue;
  /** For a time in seconds: 0 at 0 and 1 at `ms` milliseconds, then 1. */
  progress(ms: number): LoomNativeValue;
  /** For a fraction from 0 to 1: `from` (default 1) at 0 down to 0 at 1. */
  fade(from?: LoomOperand): LoomNativeValue;
  min(other: LoomOperand): LoomNativeValue;
  max(other: LoomOperand): LoomNativeValue;
  clamp(low: LoomOperand, high: LoomOperand): LoomNativeValue;
  /** A condition: 1 while the value is above `limit`, else 0 (`true`/`false` in `get()` and listeners). */
  isAbove(limit: LoomOperand): LoomNativeValue;
  isBelow(limit: LoomOperand): LoomNativeValue;
  /** Inclusive of both ends, in either order. */
  isBetween(low: LoomOperand, high: LoomOperand): LoomNativeValue;
  and(other: LoomOperand): LoomNativeValue;
  or(other: LoomOperand): LoomNativeValue;
  not(): LoomNativeValue;
  /** `whenTrue` while this condition holds (the value is not 0), else `whenFalse`: two numbers or two colors. */
  select(whenTrue: LoomOperand, whenFalse: LoomOperand): LoomNativeValue;
  select(whenTrue: string, whenFalse: string): LoomNativeValue;
  /** Moves to each new value over `duration` ms (default 250) along `easing` (default 'easeInOut'), on the UI thread. */
  timing(options?: {duration?: number; easing?: LoomNativeEasing}): LoomNativeValue;
  /** Springs to each new value from where it is, keeping its speed, on the UI thread. Defaults 170, 26, 1. */
  spring(options?: {stiffness?: number; damping?: number; mass?: number}): LoomNativeValue;
  /** The current value, read from native now: a number, `true`/`false` for a condition, a CSS color for a color. */
  get(): number | boolean | string;
  /** Called when the value changes, at most once per JavaScript task with the latest value; a condition on each flip. */
  addListener(listener: (value: number | boolean | string) => void): {remove(): void};
}

/**
 * A native source is also an event handler: put it in the event prop that drives it, and the renderer attaches it
 * natively when the view mounts. `.with()` combines it with other sources or your own handlers in the same prop.
 */
export interface LoomSourceHandler {
  (event: any): void;
  /** One handler for this source and other sources (`pan.with(gesture)`) or your own handlers (`scroll.with(e => ...)`). */
  with(...others: Array<LoomSourceHandler | ((event: any) => void)>): LoomSourceHandler;
}

/** A scroll view's content offset; give it to a ScrollView (or FlashList, LegendList, FlatList) as `onScroll`. */
export interface LoomScrollSource extends LoomSourceHandler {
  readonly x: LoomNativeValue;
  readonly y: LoomNativeValue;
}

/** A finger's translation on a view; give it to the View as `onTouchStart`. `active` is 1 while the finger is down. */
export interface LoomPanSource extends LoomSourceHandler {
  /** The translation of the fingers' centroid, so a two-finger drag is a pan too. */
  readonly x: LoomNativeValue;
  readonly y: LoomNativeValue;
  readonly active: LoomNativeValue;
  /** The velocity in points per second while the fingers are down; 0 at rest. */
  readonly vx: LoomNativeValue;
  readonly vy: LoomNativeValue;
  /** How many fingers are down; 0 at rest. */
  readonly fingers: LoomNativeValue;
}

export function useScrollSource(): LoomScrollSource;
/** How a pan source's `x`/`y` behave on release. */
export interface LoomPanSourceOptions {
  /**
   * `'snap'` (default) returns to 0 at once; `'stay'` keeps the translation, and the next drag continues from it;
   * `'spring'` or a spring config springs natively from the finger's velocity to 0, or to the snap point it was
   * heading for.
   */
  release?:
    | 'snap'
    | 'stay'
    | 'spring'
    | {stiffness?: number; damping?: number; mass?: number; snapX?: number[]; snapY?: number[]};
}
export function usePanSource(options?: LoomPanSourceOptions): LoomPanSource;

/**
 * Two-finger and press gestures on a view; give it to the View as `onTouchStart` (with a pan source:
 * `pan.with(gesture)`). They return to rest on release: `.spring()` eases them back, `pressed.timing()` gives a hold
 * progress.
 */
export interface LoomGestureSource extends LoomSourceHandler {
  /** The pinch scale, 1 at rest. */
  readonly scale: LoomNativeValue;
  /** The two-finger rotation in degrees, 0 at rest. */
  readonly rotation: LoomNativeValue;
  /** The point between the fingers, in the view's coordinates. */
  readonly focalX: LoomNativeValue;
  readonly focalY: LoomNativeValue;
  /** 1 while a finger is down on the view. */
  readonly pressed: LoomNativeValue;
  /** How many fingers are down; 0 at rest. */
  readonly fingers: LoomNativeValue;
}
export interface LoomGestureSourceOptions {
  /** `'snap'` (default) returns scale and rotation to rest; `'stay'` keeps them, and the next pinch continues from them. */
  release?: 'snap' | 'stay';
}
export function useGestureSource(options?: LoomGestureSourceOptions): LoomGestureSource;

/** A pointer (mouse, trackpad, stylus hover) over a view; give it to the View as `onPointerMove`. */
export interface LoomPointerSource extends LoomSourceHandler {
  /** The pointer in the view's coordinates; the last position stays after it leaves. */
  readonly x: LoomNativeValue;
  readonly y: LoomNativeValue;
  /** 1 while the pointer is over the view. */
  readonly inside: LoomNativeValue;
}
export function usePointerSource(): LoomPointerSource;
export function createScrollSource(): LoomScrollSource;
export function createPanSource(options?: LoomPanSourceOptions): LoomPanSource;
/** `useGestureSource` outside a component. */
export function createGestureSource(options?: LoomGestureSourceOptions): LoomGestureSource;
/** `usePointerSource` outside a component. */
export function createPointerSource(): LoomPointerSource;

/**
 * A source of numbers made by your code or by a native library: each channel is a native value, so any prop can
 * follow it with no JavaScript per frame (`<Thing speed={source.speed.mul(2)} />`).
 */
export type LoomCustomSource<C extends string = string> = {
  /** The name the source is found by, on both sides: `vendor.library.thing`. */
  readonly name: string;
  readonly id: number;
  readonly channels: readonly C[];
  /** Publishes a channel's value (a number from 0 up, or its name), or several at once. */
  set(channel: C | number, value: number): void;
  set(values: {[K in C]?: number}): void;
  /** A channel's current value (0 before anything published it). */
  read(channel: C | number): number;
  /** The channel moves by itself to a rest point, as a spring, until it settles. A new `set` stops it. */
  settle(channel: C | number, motion?: LoomSettle): void;
  /** Stops a settling channel where it is. */
  halt(channel: C | number): void;
} & {readonly [K in C]: LoomNativeValue};

/**
 * The source called `name`, made if it does not exist (a native library publishes the same one with
 * `loom::Source::create(runtime, name, channels)`). Pass the channel names, or how many channels there are.
 */
export function createSource<const C extends string>(name: string, channels: readonly C[]): LoomCustomSource<C>;
export function createSource(name: string, channels: number): LoomCustomSource;
/** `createSource` for this component's lifetime. */
export function useSource<const C extends string>(name: string, channels: readonly C[]): LoomCustomSource<C>;
export function useSource(name: string, channels: number): LoomCustomSource;
/** Whether `value` is a native value (`scroll.y`, `source.speed.mul(2)`). Always false without the Loom renderer. */
export function isNativeValue(value: unknown): value is LoomNativeValue;
/** A native value's expression as plain data, versioned: `{v: 1, e: expression}`. */
export interface LoomSpec {
  v: number;
  e: unknown;
}
/**
 * A native value's expression as plain data, to hand to a native library that reads, observes or binds it on its own
 * frame loop (`loom::Expression::compile(runtime, spec)` in C++). Throws when `value` is not a native value.
 */
export function toSpec(value: LoomNativeValue): LoomSpec;
/** How a channel moves by itself once something lets go: a spring from `velocity` to `to`, or to the nearest of `snap`. */
export interface LoomSettle {
  to?: number;
  velocity?: number;
  stiffness?: number;
  damping?: number;
  mass?: number;
  snap?: number[];
}
/**
 * A kind of per-view source for a native library (`loom::SourceKind` in C++): `channels` are its native values, and a
 * source of it goes in the view's `prop`. The library's native code gets the view and the source when the view
 * produces it, and publishes into it.
 */
export interface LoomSourceKind<C extends string = string> {
  readonly name: string;
  readonly id: number;
  readonly channels: readonly C[];
  readonly prop: string;
  /** A new source of this kind: pass it in `prop` of a view. */
  create(): LoomKindSource<C>;
  /** `create()` for this component's lifetime. */
  use(): LoomKindSource<C>;
}
/** A source of a custom kind: a function the view's prop takes, with each channel as a native value. */
export type LoomKindSource<C extends string = string> = ((...args: any[]) => void) & {readonly [K in C]: LoomNativeValue};
export function defineSourceKind<const C extends string>(
  name: string,
  options: {channels: readonly C[]; prop: string},
): LoomSourceKind<C>;
/**
 * A native value for a library prop typed as `number` (or `string` for a color): the same value, typed as the
 * library asks. `<LottieView progress={asProp(scroll.y.interpolate([0, 300], [0, 1]))} />`
 */
export function asProp<T = number>(value: LoomNativeValue): T;
/** The keyboard, followed every frame (interactive dismiss too): `height` in points, `progress` 0 hidden to 1 shown. */
export const keyboard: {readonly height: LoomNativeValue; readonly progress: LoomNativeValue};

/** An `env()` value as a read-only native value (opacity, transforms), starting at the current value. */
export function useEnv(
  name:
    | 'safe-area-inset-top'
    | 'safe-area-inset-right'
    | 'safe-area-inset-bottom'
    | 'safe-area-inset-left'
    | 'keyboard-inset-height',
): LoomNativeValue;

export type LoomMemoryCounters = {
  views: number;
  pooledViews: number;
  nodes: number;
  textAttributes: number;
  snapshotFiles: number;
  snapshotBytes: number;
};

/**
 * One `when` entry: `style` applies while the parent's content size is within every bound given (in points).
 * Later entries win over earlier ones.
 */
export type LoomWhen<S> = {
  minWidth?: number;
  maxWidth?: number;
  minHeight?: number;
  maxHeight?: number;
  /** The system appearance. */
  colorScheme?: 'light' | 'dark';
  /** The system's reduce motion setting. */
  reduceMotion?: boolean;
  style: import('react-native').StyleProp<S>;
};

/**
 * The style keys Loom applies while a view is in a state, swapped natively without a React render and animated by
 * `transition`. `:pressed` (touch down on the view or a child, released like Pressable), `:focused` (TextInput),
 * `:focusWithin` (a focused descendant), `:hovered` (pointer), `:disabled` / `:selected` / `:checked`
 * (`accessibilityState` or `aria-*`; `:disabled` also `editable={false}`), `:placeholderShown` (empty TextInput),
 * `:stuck` (a `position: 'sticky'` view while pinned).
 */
export type LoomStateStyles = {
  ':pressed'?: LoomStateStyle;
  ':focused'?: LoomStateStyle;
  ':focusWithin'?: LoomStateStyle;
  ':hovered'?: LoomStateStyle;
  ':disabled'?: LoomStateStyle;
  ':selected'?: LoomStateStyle;
  ':checked'?: LoomStateStyle;
  ':placeholderShown'?: LoomStateStyle;
  ':stuck'?: LoomStateStyle;
};

/** A state's style: any key the view takes (a Text's state may set `color`, an Image's `tintColor`). */
export type LoomStateStyle =
  | import('react-native').StyleProp<import('react-native').TextStyle>
  | import('react-native').StyleProp<import('react-native').ImageStyle>;

export type LoomLayout = {x: number; y: number; width: number; height: number};

/**
 * `[layout, onLayout]`: a signal of the view's layout and the handler to pass as its `onLayout`. Binding the signal
 * (or a computed of it) to a prop or text updates only that, without re-rendering.
 */
export function useLayout(): [Signal<LoomLayout>, (event: import('react-native').LayoutChangeEvent) => void];

/** Smooth noise from -1 to 1 of one number or two, computed on the UI thread: `noise(clock.multiply(0.8))`. */
export function noise(x: LoomOperand, y?: LoomOperand): LoomNativeValue;
