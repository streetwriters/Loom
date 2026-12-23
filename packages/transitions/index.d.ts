/**
 * The `transition` style: changes to `opacity`, `backgroundColor`, `borderRadius`, `transform` and the view's layout
 * frame animate natively from the value on screen to the new one. A number is the duration in milliseconds.
 */
export type LoomTransitionTiming = {
  /** Milliseconds (default 250). */
  duration?: number;
  /** Milliseconds before it starts (default 0). */
  delay?: number;
  /** A CSS easing name or a cubic-bezier `[x1, y1, x2, y2]` (default `'ease'`). */
  easing?: 'linear' | 'ease' | 'ease-in' | 'ease-out' | 'ease-in-out' | [number, number, number, number];
  /** What animates (default all). `'layout'` is the frame (position and size) and a `Text`'s font size, line height and letter spacing. */
  properties?: Array<'all' | 'layout' | 'opacity' | 'backgroundColor' | 'borderRadius' | 'borderColor' | 'transform' | 'color'>;
};

/**
 * A duration in ms, one timing, or an array of timings (each property takes the first entry that names it). `0`
 * applies changes at once; inside a state style (`':pressed'`) it times entering that state.
 */
export type LoomTransition = number | LoomTransitionTiming | ReadonlyArray<LoomTransitionTiming>;

/**
 * Gives a `<ViewTransition>` class its timing: `<ViewTransition update="slow">` then animates with it. Unregistered
 * classes use 250 ms `'ease'`; `'none'` turns the animation off. Throws a `TypeError` for an invalid timing.
 */
export function registerViewTransitionClass(
  name: string,
  timing: {
    /** Milliseconds (default 250). */
    duration?: number;
    /** Milliseconds before it starts (default 0). */
    delay?: number;
    /** A CSS easing name or a cubic-bezier `[x1, y1, x2, y2]` (default `'ease'`). */
    easing?: 'linear' | 'ease' | 'ease-in' | 'ease-out' | 'ease-in-out' | [number, number, number, number];
  },
): void;

declare module 'react-native-loom' {
  interface LoomViewStyle {
    /** Animates changes of this style natively. */
    transition?: LoomTransition;
  }
  interface LoomTextStyle {
    /** Animates changes of this `Text`'s `color`, text sizes and frame. */
    transition?: LoomTransition;
  }
}
