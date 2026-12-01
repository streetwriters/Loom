import {TurboModuleRegistry} from 'react-native';

export type Frame = {x: number; y: number; width: number; height: number};

interface Native {
  renderer(): 'loom' | 'fabric' | null;
  measure(tag: number): Frame | null;
  setOpacity(tag: number, opacity: number): boolean;
  frames(): number;
  animate(tags: number[]): boolean;
  stopAnimating(): void;
  publishSine(name: string, periodMs: number): boolean;
  stopPublishing(): void;
  readExpression(spec: unknown): number | null;
  typedProbe(index: number): string | null;
  kindReport(): {attached: number; detached: number; wanted: number; heard: number; last: number};
  animateText(tag: number, stepMs: number): boolean;
}

// A C++ TurboModule registered from native code (cpp/LoomExample.cpp): the same on Android and iOS.
const native = TurboModuleRegistry.get<Native>('LoomExample' as never) as unknown as Native | null;

/** Which renderer answered: 'loom' or 'fabric' (null when the native module is not linked). */
export function renderer(): 'loom' | 'fabric' | null {
  return native ? native.renderer() : null;
}

/** The node's frame in its surface, from the renderer's layout. `tag` is `findNodeHandle(ref)`. */
export function measure(tag: number): Frame | null {
  return native ? native.measure(tag) : null;
}

/** Sets a node's opacity from native code, without a React render. True when the node was found. */
export function setOpacity(tag: number, opacity: number): boolean {
  return native ? native.setOpacity(tag, opacity) : false;
}

/** Frames (Loom, `onFrameApplied`) or mounts (Fabric, a mount hook) the renderer reported so far. */
export function frames(): number {
  return native ? native.frames() : 0;
}

/**
 * Animates the views from C++ (opacity and translateX, every frame, no JS): through Loom's API on Loom,
 * through React Native's animation backend on Fabric. False when the renderer offers no frame clock.
 */
export function animate(tags: number[]): boolean {
  return native ? native.animate(tags) : false;
}

/**
 * Publishes the Loom source `name` (one channel) from a C++ thread: 0.5 + 0.5 * sin over `periodMs`, with no
 * JavaScript. Bind any prop to `createSource(name, ['value']).value` and it follows natively. False when Loom's
 * native values (API 4) are not available.
 */
export function publishSine(name: string, periodMs = 2000): boolean {
  return native ? native.publishSine(name, periodMs) : false;
}

/** Stops `publishSine`. */
export function stopPublishing(): void {
  native?.stopPublishing();
}

/**
 * Reads a native value from C++: pass `toSpec(value)`. C++ compiles the expression (`loom::Expression`) and returns
 * its value now, or null when it is malformed or the renderer is not Loom.
 */
/** A native typed source and a `pick` over a number, evaluated in C++: the chosen string. */
export function typedProbe(index: number): string | null {
  return native ? native.typedProbe(index) : null;
}

export function readExpression(spec: unknown): number | null {
  return native ? native.readExpression(spec) : null;
}

/**
 * What the native `loomexample.pulse` source kind saw (`defineSourceKind('loomexample.pulse', {channels: ['value'], prop:
 * 'pulseSource'})`): views that produced it, readers now, and the changes it heard while it settled.
 */
export function kindReport(): {attached: number; detached: number; wanted: number; heard: number; last: number} | null {
  return native ? native.kindReport() : null;
}

/** Stops `animate`. */
 * Counts up in a Text from C++ (one step every `stepMs`, growing from 1 to 4 digits) through React Native's
 * animation backend (`AnimatedPropsBuilder::setText`), on both renderers. `tag` is the Text's
 * `findNodeHandle(ref)`. False when the renderer offers no animation backend or the Text is not found.
 */
export function animateText(tag: number, stepMs = 100): boolean {
  return native ? native.animateText(tag, stepMs) : false;
}

/** Stops `animate` and `animateText`. */
export function stopAnimating(): void {
  native?.stopAnimating();
}
