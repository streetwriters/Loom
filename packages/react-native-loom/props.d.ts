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
  LoomScrollViewProps,
  LoomStateStyles,
  LoomStyle,
  LoomTextInputProps,
  LoomTextProps,
  LoomTextStyle,
  LoomViewProps,
  LoomViewStyle,
  LoomWhen,
} from './index';

declare module 'react-native' {
  interface ViewProps extends LoomHostProps, LoomViewProps {}
  interface TextProps extends LoomHostProps, LoomTextProps {}
  interface ScrollViewProps extends LoomHostProps, LoomViewProps, LoomScrollViewProps {}
  interface TextInputProps extends LoomHostProps, LoomTextInputProps {
    /** Typed and pasted text is changed to this case natively, before it shows. */
    textCase?: 'upper' | 'lower';
    /** Typed and pasted characters outside this set are dropped natively, before they show. */
    allowedCharacters?: 'digits' | 'letters' | 'alphanumeric';
  }
  interface ViewStyle extends LoomStateStyles, LoomStyle, LoomViewStyle {
    /** Styles by the parent's laid-out size, applied in the same frame as the layout. */
    when?: ReadonlyArray<LoomWhen<ViewStyle>>;
  }
  interface TextStyle extends LoomStyle, LoomTextStyle {
    /** Extra space, in points, between lines (not after the last); scales with the font size like `lineHeight`. */
    lineSpacing?: number;
    when?: ReadonlyArray<LoomWhen<TextStyle>>;
  }
  interface ImageStyle extends LoomStateStyles, LoomStyle, LoomImageStyle {
    when?: ReadonlyArray<LoomWhen<ImageStyle>>;
  }
  interface ImageProps extends LoomHostProps, LoomImageProps {}
}
