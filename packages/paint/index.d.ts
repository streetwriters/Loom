import type {LoomNativeValue, ReadonlySignal} from 'react-native-loom';

/** A number for a paint: a number, a native value, or a signal holding a number. */
export type LoomPaintNumber = number | LoomNativeValue | ReadonlySignal<number>;
/** A color for a paint: a CSS color string, `color(...)`, or a native color from `interpolate` or `select`. */
export type LoomPaintColor = string | LoomColor | LoomNativeValue;
export interface LoomColor {
  /** The same color with an alpha from 0 to 1, a number or a native value. */
  alpha(amount: LoomPaintNumber): LoomColor;
  /** Mixes toward `other` by `amount` from 0 to 1. */
  mix(other: LoomPaintColor, amount: LoomPaintNumber): LoomColor;
}
/** A gradient: a fill or a stroke color. */
export interface LoomGradient {
  readonly __loomGradient: true;
}
export type LoomPaintStop = LoomPaintColor | readonly [LoomPaintNumber, LoomPaintColor];
export type LoomPaintFill = LoomPaintColor | LoomGradient;
export type LoomPaintPoint = readonly [LoomPaintNumber, LoomPaintNumber];
/** The view-local point of a press, in points. */
export interface LoomPaintPress {
  x: number;
  y: number;
}
/** Handlers for a shape or group. The topmost shape under the finger with handlers is pressed; its groups' handlers run after its own. */
export interface LoomPaintHandlers {
  /** A finger went down on the shape. */
  onPressIn?: (press: LoomPaintPress) => void;
  /** The finger lifted (or the touch was cancelled) after going down on the shape. */
  onPressOut?: (press: LoomPaintPress) => void;
  /** The finger lifted on the shape it went down on. */
  onPress?: (press: LoomPaintPress) => void;
}
export interface LoomShapeStyle extends LoomPaintHandlers {
  fill?: LoomPaintFill;
  stroke?: {color: LoomPaintFill; width?: LoomPaintNumber; cap?: 'butt' | 'round' | 'square'; join?: 'miter' | 'round' | 'bevel'};
  /** `blur` is a CSS blur radius in points, drawn under the shape. */
  shadow?: {color: LoomPaintColor; blur: LoomPaintNumber; dx?: LoomPaintNumber; dy?: LoomPaintNumber};
  opacity?: LoomPaintNumber;
  blend?: 'normal' | 'plus' | 'screen' | 'multiply';
}
/** One drawable: what the shape helpers, `group` and `each` return. */
export interface LoomPaintItem {
  readonly __loomPaintItem: true;
}
export interface LoomPaintBleed {
  readonly __loomPaintBleed: true;
}
export interface LoomPaintAbove {
  readonly __loomPaintAbove: true;
}
export type LoomPaintList = ReadonlyArray<LoomPaintItem | LoomPaintBleed | LoomPaintAbove | LoomPaintList | false | null | undefined>;
/** What `paint()` returns: the value of a View's `paint` prop. */
export interface LoomPaint {
  readonly v: 1;
}
/** What `warp.*()` returns: the value of a View's `warp` prop. */
export interface LoomWarp {
  readonly v: 1;
  readonly kind: number;
}
type LoomWarpCenter = readonly [LoomPaintNumber, LoomPaintNumber];
/** Effects for a View's `warp` prop. Every number may be a native value; lengths are points. */
export const warp: {
  /** Rings travelling out from `center` (default: the middle); `phase` in radians moves them, `radius` fades them out (0: no fade). */
  ripple(options?: {center?: LoomWarpCenter; amplitude?: LoomPaintNumber; wavelength?: LoomPaintNumber; phase?: LoomPaintNumber; radius?: LoomPaintNumber; fps?: number}): LoomWarp;
  /** A sine wave across the view, displacing sideways to the direction it travels (`angle` in degrees). */
  wave(options?: {amplitude?: LoomPaintNumber; wavelength?: LoomPaintNumber; phase?: LoomPaintNumber; angle?: LoomPaintNumber; fps?: number}): LoomWarp;
  /** Magnifies (`strength` above 0, up to 1) or squeezes (below 0) around `center`, within `radius`. */
  pinch(options?: {center?: LoomWarpCenter; radius?: LoomPaintNumber; strength?: LoomPaintNumber; fps?: number}): LoomWarp;
  /** Twists around `center`: `angle` degrees at the center, fading to none at `radius`. */
  swirl(options?: {center?: LoomWarpCenter; radius?: LoomPaintNumber; angle?: LoomPaintNumber; fps?: number}): LoomWarp;
  /** Splits the red and blue channels apart by `dx`, `dy` points. */
  shift(options?: {dx?: LoomPaintNumber; dy?: LoomPaintNumber; fps?: number}): LoomWarp;
  /** Coarse square pixels, `size` points wide. */
  pixelate(options?: {size?: LoomPaintNumber; fps?: number}): LoomWarp;
  /**
   * Peels the view back over a cylinder, with its back, lighting and a shadow. `angle` (degrees, 0 by default) points
   * from the held edge to the free one, and `fold` is how far from the held edge the fold is, in points: the view is
   * flat at its full length and gone at 0. `radius` is the roll's radius; `light` and `shadow` (0 to 1) scale the shading.
   * What is beneath the view shows through where it has left.
   */
  curl(options?: {fold?: LoomPaintNumber; radius?: LoomPaintNumber; angle?: LoomPaintNumber; light?: LoomPaintNumber; shadow?: LoomPaintNumber; fps?: number}): LoomWarp;
};
/** `fps`: how many frames a second the view redraws while it animates (1 to 240); the display's rate when omitted. */
export function paint(build: (size: {w: LoomNativeValue; h: LoomNativeValue}) => LoomPaintList | LoomPaintItem, options?: {fps?: number}): LoomPaint;
/** How far, in points, the paint may draw outside the view: one number, or top, right, bottom, left. */
export function bleed(all: number): LoomPaintBleed;
export function bleed(top: number, right: number, bottom: number, left: number): LoomPaintBleed;
/** Drawn in front of the children instead of behind them. */
export function above(items: LoomPaintList): LoomPaintAbove;
export function rect(options: {x?: LoomPaintNumber; y?: LoomPaintNumber; w: LoomPaintNumber; h: LoomPaintNumber} & LoomShapeStyle): LoomPaintItem;
export function roundRect(
  options: {
    x?: LoomPaintNumber;
    y?: LoomPaintNumber;
    w: LoomPaintNumber;
    h: LoomPaintNumber;
    /** One radius, or top left, top right, bottom right, bottom left. */
    radius?: LoomPaintNumber | readonly [LoomPaintNumber, LoomPaintNumber, LoomPaintNumber, LoomPaintNumber];
  } & LoomShapeStyle,
): LoomPaintItem;
/** One line of text drawn from the font's outlines at `x`, with its baseline at `y`: it takes gradients, strokes and shadows like a shape. It does not wrap; use a `Text` view for that. Not pressable: put a shape behind it. */
export function text(
  options: {
    text: string;
    x?: LoomPaintNumber;
    y?: LoomPaintNumber;
    /** Points. Default 14. */
    size?: LoomPaintNumber;
    /** 100 to 900. Default 400. */
    weight?: LoomPaintNumber;
    /** Which side of `x` the text sits on. Default `'left'`. */
    align?: 'left' | 'center' | 'right';
    /** A font family name; the system font when omitted or not installed. */
    family?: string;
  } & Omit<LoomShapeStyle, 'onPress' | 'onPressIn' | 'onPressOut'>,
): LoomPaintItem;
export function oval(options: {x?: LoomPaintNumber; y?: LoomPaintNumber; w: LoomPaintNumber; h: LoomPaintNumber} & LoomShapeStyle): LoomPaintItem;
/** `x` and `y` are the center. */
export function circle(options: {x?: LoomPaintNumber; y?: LoomPaintNumber; radius: LoomPaintNumber} & LoomShapeStyle): LoomPaintItem;
/** Stroked only: `stroke` is required to see it. */
export function line(
  options: {x0: LoomPaintNumber; y0: LoomPaintNumber; x1: LoomPaintNumber; y1: LoomPaintNumber} & Pick<LoomShapeStyle, 'stroke' | 'shadow' | 'opacity' | 'blend' | 'onPressIn' | 'onPressOut' | 'onPress'>,
): LoomPaintItem;
/** Degrees, clockwise from 3 o'clock; `center` makes a pie slice. */
export function arc(
  options: {x?: LoomPaintNumber; y?: LoomPaintNumber; radius: LoomPaintNumber; start?: LoomPaintNumber; sweep?: LoomPaintNumber; center?: boolean} & LoomShapeStyle,
): LoomPaintItem;
export type LoomPathSegment =
  | readonly ['M' | 'L', LoomPaintNumber, LoomPaintNumber]
  | readonly ['Q', LoomPaintNumber, LoomPaintNumber, LoomPaintNumber, LoomPaintNumber]
  | readonly ['C', LoomPaintNumber, LoomPaintNumber, LoomPaintNumber, LoomPaintNumber, LoomPaintNumber, LoomPaintNumber]
  | readonly ['Z'];
/** `d` is an SVG path string (M L H V Q C S T A Z, absolute or relative) or segments. */
export function path(
  options: {
    d: string | ReadonlyArray<LoomPathSegment>;
    rule?: 'nonzero' | 'evenodd';
    /** The stroke is cut to `[start, end]`, fractions of the path's length: `[0, progress]` draws it on. */
    trim?: readonly [LoomPaintNumber, LoomPaintNumber];
    /** The stroke is dashed: `[on, off, ...]` lengths. A zero `on` with a round cap draws dots. */
    dash?: ReadonlyArray<LoomPaintNumber>;
    /** Where in the dash pattern the stroke starts; animate it to march the dashes. */
    dashOffset?: LoomPaintNumber;
  } & LoomShapeStyle,
): LoomPaintItem;
/** What a part of an SVG document can be moved by, named by the element's `id`. */
export interface LoomSvgPart {
  alpha?: LoomPaintNumber;
  translate?: LoomPaintPoint;
  scale?: LoomPaintNumber | LoomPaintPoint;
  rotate?: LoomPaintNumber;
  /** The point rotate and scale turn about, in the document's units; the element's center by default. */
  origin?: LoomPaintPoint;
  /** Stroke effects for the shapes inside the element, as on `path()`. */
  trim?: readonly [LoomPaintNumber, LoomPaintNumber];
  dash?: ReadonlyArray<LoomPaintNumber>;
  dashOffset?: LoomPaintNumber;
  /** Replaces the fill or stroke of the shapes inside the element. */
  fill?: LoomPaintFill;
  stroke?: LoomPaintFill;
}
/**
 * An SVG document as shapes, parsed once and drawn natively. The box is the whole view unless `x`, `y`, `w` and `h`
 * are given; `fit` is `'contain'` (default), `'cover'` or `'fill'`. `parts` moves the elements it names by id.
 * Text, images, masks, clip paths, filters and CSS classes are not drawn.
 */
export function svg(
  source: string,
  options?: {
    x?: LoomPaintNumber;
    y?: LoomPaintNumber;
    w?: LoomPaintNumber;
    h?: LoomPaintNumber;
    fit?: 'contain' | 'cover' | 'fill';
    /** What `currentColor` means in the document. */
    color?: LoomPaintColor;
    parts?: Record<string, LoomSvgPart>;
  },
): LoomPaintItem;
export namespace svg {
  /** The document's size and the ids that can be named in `parts`. */
  function info(source: string): {width: number; height: number; ids: string[]};
}
/** Draws `items` together under a transform and an alpha; `clip` is a rect, roundRect or circle. */
export function group(
  options: {
    alpha?: LoomPaintNumber;
    translate?: LoomPaintPoint;
    scale?: LoomPaintNumber | LoomPaintPoint;
    /** Degrees. */
    rotate?: LoomPaintNumber;
    /** Degrees: tilts the group about its horizontal axis as if seen from above (0 flat, 90 edge-on, 180 turned over). */
    rotateX?: LoomPaintNumber;
    /** Degrees: tilts the group about its vertical axis (0 flat, 90 edge-on, 180 turned over). */
    rotateY?: LoomPaintNumber;
    origin?: LoomPaintPoint;
    clip?: LoomPaintItem;
  } & LoomPaintHandlers,
  items: LoomPaintList,
): LoomPaintItem;
export interface LoomPaintEntry {
  readonly x: LoomNativeValue;
  readonly y: LoomNativeValue;
  /** Seconds since the entry was added; use `.progress(ms)`. */
  readonly age: LoomNativeValue;
  /** 0 for the newest entry. */
  readonly index: LoomNativeValue;
  /** How many entries are drawn. */
  readonly count: LoomNativeValue;
}
export interface LoomPaintEntries {
  /** The most entries drawn, newest first. */
  max(count: number): LoomPaintEntries;
  /** How long an entry stays, in ms (up to 10000). */
  life(ms: number): LoomPaintEntries;
}
/** Draws the body once for each entry of `taps` or `trail`; entries disappear after their life. */
export function each(entries: LoomPaintEntries, build: (entry: LoomPaintEntry) => LoomPaintList | LoomPaintItem): LoomPaintItem;
export function linear(from: LoomPaintPoint, to: LoomPaintPoint, stops: ReadonlyArray<LoomPaintStop>): LoomGradient;
export function radial(center: LoomPaintPoint, radius: LoomPaintNumber, stops: ReadonlyArray<LoomPaintStop>): LoomGradient;
/** `start` in degrees, clockwise from 3 o'clock. */
export function sweep(center: LoomPaintPoint, stops: ReadonlyArray<LoomPaintStop>, start?: LoomPaintNumber): LoomGradient;
export function color(value: LoomPaintColor): LoomColor;
/** Seconds since the view first drew; the view redraws each frame while a paint reads it. */
export const clock: LoomNativeValue;
export const size: {readonly w: LoomNativeValue; readonly h: LoomNativeValue};
/** One entry per touch-down on the View that holds the paint: the last 8, newest first, for a second. The touch is only observed: the View's children and handlers work as without it. */
export const taps: LoomPaintEntries;
/** The finger's recent positions on that View: the last 48, newest first, for a second. */
export const trail: LoomPaintEntries;
export interface LoomImage {
  uri: string;
  /** Pixels, including the bleed. */
  width: number;
  height: number;
}
/** Renders a paint to an image file, bleed included. Native values are sampled as they are now. */
export function toImage(
  paint: LoomPaint,
  options: {width: number; height: number; scale?: number; format?: 'png' | 'jpeg'; quality?: number},
): Promise<LoomImage>;

declare module 'react-native-loom' {
  interface LoomHostProps {
    /** A draw list behind and in front of the content, from `paint()`; its numbers and colors may be native values. */
    paint?: LoomPaint;
    /** An effect that distorts the view and its children, from `warp.ripple()` and the others. Android 13+ and iOS; `warp.curl()` also works on every Android version. */
    warp?: LoomWarp;
  }
}
