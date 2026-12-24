// JavaScript side of the native benchmark probe (LoomBenchProbe on both platforms).
//
// Native owns every number that matters: content-in-window / content-drawn / frame-committed marks
// for views whose nativeID is `bench-ready:<id>`, touch-down times, frame metrics, CPU and memory.
// JS only arms the probe for the next screen, opens and closes measurement windows, and reports
// progress. All of it is synchronous so a timestamp is taken on the calling thread.
import {NativeModules, Platform} from 'react-native';

type Native = {
  getConfig?: () => string;
  mark?: (name: string, id: string) => void;
  arm?: (id: string) => void;
  windowStart?: (label: string, onTouch: boolean) => void;
  windowStop?: (label: string) => void;
  mem?: (label: string) => void;
  faults?: (label: string) => void;
  log?: (line: string) => void;
  now?: () => number;
  getLog?: () => string;
  jsThread?: () => unknown;
};

const native: Native = NativeModules.LoomBenchProbe ?? {};

export type LaunchConfig = {
  screen?: string;
  suite?: string;
  server: string;
  network?: string;
  variant?: string;
  nocache?: boolean;
  /** Render images with React Native's Image (plain props), so snapshots can carry them. */
  plainImages?: boolean;
  /** Bench-only: busy-wait this many ms at entry so the replayed native frame can be screenshotted. */
  holdMs?: number;
  /** Bench-only: a LoomShell stays not ready this long, so its replayed placeholders can be screenshotted. */
  shellHoldMs?: number;
  /** Bench-only: render the chats list without LoomShell, to compare a plain snapshot with a shell one. */
  noShell?: boolean;
  freezePresence?: boolean;
  /** Bench-only (4b): which list the llbench screens render, `loom` or `legend` (system property debug.loom.bench_list_arm). */
  listArm?: string;
  /** iOS: the native probe scrolls the list and reports; no suite runs beside it. */
  listScroll?: boolean;
  /** Bench-only (snapshot-check.sh): 1 changes one label of the notes screen so its snapshot no longer hydrates; 2 clears all snapshots. */
  snapshotVariant?: number;
  round?: number;
  jsOnMain?: boolean;
  loom?: boolean;
  platform?: string;
};

const defaultServer = Platform.OS === 'android' ? 'http://localhost:8099' : 'http://localhost:8099';

function readConfig(): LaunchConfig {
  try {
    const raw = native.getConfig?.();
    if (raw) {
      const parsed = JSON.parse(raw) as LaunchConfig;
      return {...parsed, server: parsed.server || defaultServer};
    }
  } catch {}
  return {server: defaultServer};
}

export const launchConfig: LaunchConfig = readConfig();

export function nowMs(): number {
  return native.now ? native.now() : Date.now();
}

/** A named point in time, taken natively on the calling thread. */
export function mark(name: string, id = '') {
  native.mark?.(name, id);
}

/** Tells the native probe to watch for the `bench-ready:<id>` view and mark when it is drawn. */
export function arm(id: string) {
  native.arm?.(id);
}

/** Opens a frame/CPU measurement window; with `onTouch` it starts at the next touch-down instead. */
export function windowStart(label: string, onTouch = false) {
  native.windowStart?.(label, onTouch);
}

export function windowStop(label: string) {
  native.windowStop?.(label);
}

export function memory(label: string) {
  native.mem?.(label);
}

export function faults(label: string) {
  native.faults?.(label);
}

export function log(line: string) {
  if (native.log) {
    native.log(line);
  } else {
    console.log(line);
  }
}

/** The Loom JS renderer's writer numbers and the native per-commit numbers (profiling builds only). */
import {takePhases} from './phase';

export function loomProfile(label: string) {
  const g = globalThis as {__loomProfile?: () => {js: unknown; native: {totals?: Record<string, number[]>}}; nativeFabricUIManager?: {loomCommitStats?: () => {totals?: Record<string, number[]>}}};
  // The Loom renderer's profile includes its writer numbers; on the Fabric arm only the native totals (commit passes) exist.
  const profile = g.__loomProfile ? g.__loomProfile() : g.nativeFabricUIManager?.loomCommitStats ? {js: null, native: g.nativeFabricUIManager.loomCommitStats()} : null;
  if (profile) {
    // `totals` covers every commit since the last read: {field: [sum, max, count]}.
    log(`[bench] loom-profile ${label} ${JSON.stringify({js: profile.js, totals: profile.native.totals, phases: takePhases()})}`);
  }
}

export function result(payload: Record<string, unknown>) {
  log(`[bench] result ${JSON.stringify(payload)}`);
}

export function progress(payload: Record<string, unknown>) {
  log(`[bench] progress ${JSON.stringify(payload)}`);
}

/** A request for the native driver (the runner): a real touch on `target`, resolved by testID. */
export function need(payload: Record<string, unknown>) {
  log(`[bench] need ${JSON.stringify(payload)}`);
}

/** Every probe line so far (iOS keeps them in memory so a UI-test run can fetch them via the server). */
export function getLog(): string[] {
  const text = native.getLog?.();
  return text ? text.split('\n').filter(Boolean) : [];
}
