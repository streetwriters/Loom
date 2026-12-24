import type * as React from 'react';
import type {ViewProps} from 'react-native';

export interface LoomSnapshotCaptureOptions {
  /** Skip the capture: the screen shows private data. */
  sensitive?: boolean;
  /** Replay the snapshot only while it is younger than this many milliseconds. Default (and 0) is 24 hours. A bundled snapshot has no age limit. */
  maxAgeMs?: number;
}

export interface LoomSnapshotStatus {
  launchRoute: string | null;
  lastLaunch: {launchKey: string; outcome: string; readMs: number; parseMs: number};
  /** The app's variant key in effect ("" when none). */
  variant: string;
  /** How many snapshot files the build ships. */
  bundled: number;
  routes: Array<{
    route: string;
    /** True when the app disabled the route (`LoomSnapshot.disable`). */
    disabled: boolean;
    /** One entry per environment (scheme, variant, size, locale, font scale, app build), at most four. */
    variants: Array<{
      file: string;
      mismatches: number;
      disabled: boolean;
      ageMs: number;
      bytes?: number;
      nodes?: number;
      appVersion?: string;
      buildNumber?: string;
      scheme?: string;
      variant?: string;
      locale?: string;
      width?: number;
      height?: number;
      fontScale?: number;
      /** `Platform.Version` at capture: the iOS version, the Android API level. */
      osVersion?: string;
    }>;
  }>;
}

export interface LoomSnapshotApi {
  /** Captures the current screen under `routeKey`. Does nothing when snapshots are off. */
  capture(routeKey: string, options?: LoomSnapshotCaptureOptions): void;
  /** Forgets the route's snapshot now. */
  disable(routeKey: string): void;
  /** Deletes every stored snapshot and the saved launch text (the next launch is a normal one and captures again). */
  clearAll(): void;
  /**
   * Names the app's variant (a theme, a plan). Snapshots are kept per variant: the key is saved and
   * applies to the next launch's replay, and a capture records the variant set when it runs.
   * Keep the number of distinct keys small.
   */
  setVariant(key: string): void;
  /** `clearAll` for a content change the app knows about; the reason shows in the snapshot trace. */
  invalidate(reason: string): void;
  /** What the store holds (routes, environment, last launch outcome); null when snapshots are unavailable. */
  status(): LoomSnapshotStatus | null;
  /** True while a replayed screen is being hydrated. */
  isHydrating(): boolean;
  /** True when this launch's first screen was replayed from a snapshot. Constant after the first render. */
  isReplayed(): boolean;
}

export interface LoomSnapshotProps extends LoomSnapshotCaptureOptions {
  /** The route the screen is stored and replayed under. */
  route: string;
  /** Milliseconds after mount before the capture, so the screen has settled. Default 500. */
  delay?: number;
  children?: React.ReactNode;
}

/**
 * Captures the screen under `route` once, `delay` ms after it mounts; the next launch of that route replays it, with
 * every `LoomShell` inside shown as placeholders. Renders only its children. Its methods are the imperative API.
 * Does nothing when snapshots are off.
 */
export const LoomSnapshot: React.FunctionComponent<LoomSnapshotProps> & LoomSnapshotApi;

/** One keyframe: opacity, scale, translation and rotation, flat or in Reanimated's `transform` form. */
export interface LoomSplashKeyframe {
  opacity?: number;
  scale?: number;
  translateX?: number;
  translateY?: number;
  rotate?: string | number;
  transform?: Array<{scale?: number} | {translateX?: number} | {translateY?: number} | {rotate?: string} | {rotateZ?: string}>;
  /** The easing of the segment that ends at this keyframe: any `(t: number) => number` (React Native or Reanimated `Easing`). */
  easing?: ((t: number) => number) | {factory: () => (t: number) => number};
}

/** Keyframes by percentage (`0`..`100`, or `from`/`to`). */
export type LoomSplashKeyframes = {[percent: string]: LoomSplashKeyframe};

/** A target's animation: keyframes, a `{keyframes, duration, delay}` object, or a Reanimated `Keyframe`. */
export type LoomSplashTarget =
  | LoomSplashKeyframes
  | {keyframes: LoomSplashKeyframes; duration?: number; delay?: number}
  | {definitions: {[percent: string]: object}; durationV?: number; delayV?: number}
  | {duration(durationMs: number): unknown; delay(delayMs: number): unknown};

/**
 * A screen that opens at once from a picture of its last visit (native views laid out again), while its children
 * render in a transition. `sensitive` never stores it. Needs the Loom JS renderer.
 */
export interface LoomScreenSnapshotProps extends ViewProps {
  /** Names the screen: one snapshot per id. */
  id: string;
  sensitive?: boolean;
}
export const LoomScreenSnapshot: React.ComponentType<LoomScreenSnapshotProps>;

/**
 * Renders screens the user has not opened yet, hidden and one at a time once the app is idle, so each
 * `<LoomScreenSnapshot id>` is stored before the first visit. Place it inside the providers the screens need.
 * Screens with a snapshot are skipped. Needs the Loom JS renderer.
 */
export interface LoomScreenPrerenderProps {
  /** The screens to prerender, in order. `render` returns the screen's content, without its `LoomScreenSnapshot`. */
  screens: ReadonlyArray<{id: string; render: () => React.ReactNode}>;
  /** Pause prerendering, for example while the user is scrolling or on a slow network. Default true. */
  enabled?: boolean;
}
export const LoomScreenPrerender: React.ComponentType<LoomScreenPrerenderProps>;

export interface LoomSnapshotSplashProps {
  /**
   * What a replayed launch plays, by target: `root` is the splash itself, any other key is the `nativeID` of a view
   * inside it. Each target is drawn without the targets inside it, so nested parts animate on their own.
   * `{duration, targets}` sets a default duration (500 ms) for targets that give none.
   */
  animation: {[target: string]: LoomSplashTarget} | {duration?: number; targets: {[target: string]: LoomSplashTarget}};
  /** Milliseconds after mount before native draws the splash (images loaded, layout settled). Default 300. */
  captureDelay?: number;
  /**
   * Plays `animation` on a normal launch too (native driver, the same samples a replay plays), moving the root and
   * each `LoomSnapshotSplash.Target`, then unmounts. Without it the app animates the children itself.
   */
  play?: boolean;
  /** With `play`: milliseconds a normal launch shows the splash before playing. A replay never holds. */
  hold?: number;
  /** Once the splash is gone: after `play` finishes, or at mount on a replayed launch. */
  onFinish?: () => void;
  onLayout?: ViewProps['onLayout'];
  style?: ViewProps['style'];
  children?: React.ReactNode;
}

export interface LoomSnapshotSplashTargetProps {
  /** The key of this part in `animation`; also its `nativeID`. */
  id: string;
  style?: ViewProps['style'];
  pointerEvents?: ViewProps['pointerEvents'];
  children?: React.ReactNode;
}

export interface LoomSplashPresetOptions {
  /** The `id` of the logo's `LoomSnapshotSplash.Target`. Default `logo`. */
  logo?: string;
  duration?: number;
}

export type LoomSplashPreset = (options?: LoomSplashPresetOptions) => {[target: string]: LoomSplashTarget};

/**
 * The app's splash. A normal launch renders the children over the app (they animate the app's own way) and native
 * draws the splash once. A replayed launch renders nothing: native shows the drawn splash over the replayed screen
 * on its first frame and plays `animation`, before any JavaScript runs (iOS and Android). Without the Loom renderer
 * it renders the children.
 */
export const LoomSnapshotSplash: React.FunctionComponent<LoomSnapshotSplashProps> & {
  /** A part of the splash that `animation` moves by `id`. */
  Target: React.FunctionComponent<LoomSnapshotSplashTargetProps>;
  /** Short ready-made animations: `fade` (250 ms), `zoom`, `reveal` (450 ms) and `slideUp` (500 ms). */
  presets: {fade: LoomSplashPreset; zoom: LoomSplashPreset; reveal: LoomSplashPreset; slideUp: LoomSplashPreset};
};
