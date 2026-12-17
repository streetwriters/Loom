/**
 * Opt-in types for the props and style keys Loom adds to React Native components. Add
 * `"types": ["react-native-loom/props"]` to tsconfig (or `/// <reference types="react-native-loom/props" />`)
 * to see them; without it, React Native's own types stay unchanged.
 *
 * It also brings in the props and style keys other libraries add through `defineProp` and `defineStyle`: a library
 * declares its types in `LoomHostProps`, `LoomViewProps`, `LoomStyle` and the other registries of `react-native-loom`.
 */
import type {
  LoomHostProps,
  LoomImageProps,
  LoomImageStyle,
  LoomPaint,
  LoomScrollViewProps,
  LoomStateStyles,
  LoomStyle,
  LoomTextInputProps,
  LoomTextProps,
  LoomTextStyle,
  LoomTransition,
  LoomViewProps,
  LoomViewStyle,
  LoomWarp,
  LoomWhen,
} from './index';

declare module 'react-native' {
  interface ViewProps extends LoomHostProps, LoomViewProps {
    /** A draw list behind and in front of the children, from `paint()`; its numbers and colors may be native values. */
    paint?: LoomPaint;
    /** An effect that distorts the view and its children, from `warp.ripple()` and the others. Android 13+ and iOS; `warp.curl()` also works on every Android version. */
    warp?: LoomWarp;
  }
  interface TextProps extends LoomHostProps, LoomTextProps {
    /** A draw list behind and in front of the text, from `paint()`. */
    paint?: LoomPaint;
    /** An effect that distorts the text, from `warp.ripple()` and the others. Android 13+ and iOS; `warp.curl()` also works on every Android version. */
    warp?: LoomWarp;
  }
  interface ScrollViewProps extends LoomHostProps, LoomViewProps, LoomScrollViewProps {
    /** A draw list behind and in front of the content, pinned to the visible box, from `paint()`. */
    paint?: LoomPaint;
    /** An effect that distorts the scroll view and its content, from `warp.curl()` and the others. */
    warp?: LoomWarp;
  }
  interface TextInputProps extends LoomHostProps, LoomTextInputProps {
    /** A draw list behind and in front of the text, from `paint()`. */
    paint?: LoomPaint;
    /** An effect that distorts the input, from `warp.curl()` and the others. */
    warp?: LoomWarp;
    /** Typed and pasted text is changed to this case natively, before it shows. */
    textCase?: 'upper' | 'lower';
    /** Typed and pasted characters outside this set are dropped natively, before they show. */
    allowedCharacters?: 'digits' | 'letters' | 'alphanumeric';
  }
  interface ViewStyle extends LoomStateStyles, LoomStyle, LoomViewStyle {
    transition?: LoomTransition;
    /** Styles by the parent's laid-out size, applied in the same frame as the layout. */
    when?: ReadonlyArray<LoomWhen<ViewStyle>>;
  }
  interface TextStyle extends LoomStyle, LoomTextStyle {
    /** Extra space, in points, between lines (not after the last); scales with the font size like `lineHeight`. */
    lineSpacing?: number;
    /** Animates a change of this `Text`'s `color`. */
    transition?: LoomTransition;
    when?: ReadonlyArray<LoomWhen<TextStyle>>;
  }
  interface ImageStyle extends LoomStateStyles, LoomStyle, LoomImageStyle {
    when?: ReadonlyArray<LoomWhen<ImageStyle>>;
  }
  interface ImageProps extends LoomHostProps, LoomImageProps {}
}
