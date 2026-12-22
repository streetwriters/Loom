/**
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 *
 * @flow strict-local
 * @format
 */

import type {HostInstance} from '../../../src/private/types/HostInstance';
import type {ViewStyleProp} from '../../StyleSheet/StyleSheet';
import type {
  GestureResponderEvent,
  LayoutChangeEvent,
  MouseEvent,
} from '../../Types/CoreEventTypes';
import type {ViewProps} from '../View/ViewPropTypes';

import {PressabilityDebugView} from '../../Pressability/PressabilityDebug';
import Pressability from '../../Pressability/Pressability';
import usePressability from '../../Pressability/usePressability';
import {type RectOrSize} from '../../StyleSheet/Rect';
import useMergeRefs from '../../Utilities/useMergeRefs';
import View, {loomHostViewProps} from '../View/View';
import useAndroidRippleForView, {
  type PressableAndroidRippleConfig,
} from './useAndroidRippleForView';
import * as React from 'react';
import {memo, useMemo, useRef, useState} from 'react';
import flattenStyle from '../../StyleSheet/flattenStyle';

// Loom: with the Loom JS renderer, a pressed style is a binding, not a render (see `pressedStyle`).
const LoomSelect = require('../../Renderer/loom/LoomSelect');
const LoomSignals = require('../../Renderer/loom/LoomSignals');

function isPrimitive(value: unknown): boolean {
  return value == null || typeof value !== 'object';
}

/**
 * Loom: the style for both pressed states as one flat style whose keys that differ are computed values
 * of `pressed`, which the renderer binds to the view: a press then updates those keys with no render.
 * A key one state does not have is unset in it (`pressed && {opacity: 0.5}`), as React's own diff
 * resets a removed key. Null when a value that differs is an object (a transform, a shadow offset):
 * the press renders as it does upstream.
 */
function pressedStyle(
  style: ({pressed: boolean}) => ViewStyleProp,
  pressed: $FlowFixMe,
  last: $FlowFixMe,
): ?{...} {
  const idle: $FlowFixMe = flattenStyle(style({pressed: false})) ?? {};
  const active: $FlowFixMe = flattenStyle(style({pressed: true})) ?? {};
  // A render that changes neither style keeps the bound one, so the view's bindings stay as they are.
  const previous = last.current;
  if (previous !== null && sameFields(previous.idle, idle) && sameFields(previous.active, active)) {
    return previous.out;
  }
  const out: {[string]: unknown} = {};
  const bind = (key: string): boolean => {
    const a = idle[key];
    const b = active[key];
    if (Object.is(a, b)) {
      out[key] = a;
      return true;
    }
    if (!isPrimitive(a) || !isPrimitive(b)) {
      return false;
    }
    out[key] = LoomSignals.computed(() => (pressed.value === true ? b : a));
    return true;
  };
  for (const key in idle) {
    if (!bind(key)) {
      return null;
    }
  }
  for (const key in active) {
    if (!(key in idle) && !bind(key)) {
      return null;
    }
  }
  last.current = {idle, active, out};
  return out;
}

function sameFields(a: $FlowFixMe, b: $FlowFixMe): boolean {
  let count = 0;
  for (const key in a) {
    if (!(key in b) || !Object.is(a[key], b[key])) {
      return false;
    }
    count++;
  }
  for (const _ in b) {
    count--;
  }
  return count === 0;
}

export type PressableInstance = HostInstance;

export type {PressableAndroidRippleConfig};

type PressableStateCallbackTypeCore = Readonly<{
  pressed: boolean,
}>;

/** @build-types emit-as-interface react-native-web compatibility */
export type PressableStateCallbackType = PressableStateCallbackTypeCore;

type PressableBaseProps = Readonly<{
  /**
   * Whether a press gesture can be interrupted by a parent gesture such as a
   * scroll event. Defaults to true.
   */
  cancelable?: ?boolean,

  /**
   * Either children or a function that receives a boolean reflecting whether
   * the component is currently pressed.
   */
  children?: React.Node | ((state: PressableStateCallbackType) => React.Node),

  /**
   * Duration to wait after hover in before calling `onHoverIn`.
   *
   * @platform macos windows
   */
  delayHoverIn?: ?number,

  /**
   * Duration to wait after hover out before calling `onHoverOut`.
   *
   * @platform macos windows
   */
  delayHoverOut?: ?number,

  /**
   * Duration (in milliseconds) from `onPressIn` before `onLongPress` is called.
   *
   * @default `500`
   */
  delayLongPress?: ?number,

  /**
   * Whether the press behavior is disabled.
   *
   * @default `false`
   */
  disabled?: ?boolean,

  /**
   * Additional distance outside of this view in which a press is detected.
   */
  hitSlop?: ?RectOrSize,

  /**
   * Additional distance outside of this view in which a touch is considered a
   * press before `onPressOut` is triggered.
   *
   * @default `{bottom: 30, left: 20, right: 20, top: 20}`
   */
  pressRetentionOffset?: ?RectOrSize,

  /**
   * Called when this view's layout changes.
   */
  onLayout?: ?(event: LayoutChangeEvent) => unknown,

  /**
   * Called when the hover is activated.
   */
  onHoverIn?: ?(event: MouseEvent) => unknown,

  /**
   * Called when the hover is deactivated.
   */
  onHoverOut?: ?(event: MouseEvent) => unknown,

  /**
   * Called if the time after `onPressIn` lasts longer than `delayLongPress`.
   */
  onLongPress?: ?(event: GestureResponderEvent) => unknown,

  /**
   * Called after `onPressOut`.
   */
  onPress?: ?(event: GestureResponderEvent) => unknown,

  /**
   * Called immediately when a touch is engaged, before `onPressOut` and
   * `onPress`.
   */
  onPressIn?: ?(event: GestureResponderEvent) => unknown,

  /**
   * Called when the press location moves.
   */
  onPressMove?: ?(event: GestureResponderEvent) => unknown,

  /**
   * Called when a touch is released.
   */
  onPressOut?: ?(event: GestureResponderEvent) => unknown,

  /**
   * Whether to prevent any other native components from becoming responder
   * while this pressable is responder.
   */
  blockNativeResponder?: ?boolean,

  /**
   * Either view styles or a function that receives a boolean reflecting whether
   * the component is currently pressed and returns view styles.
   */
  style?:
    ViewStyleProp | ((state: PressableStateCallbackType) => ViewStyleProp),

  /**
   * Identifier used to find this view in tests.
   */
  testID?: ?string,

  /**
   * If true, doesn't play Android system sound on press.
   *
   * @platform android
   * @default `false`
   */
  android_disableSound?: ?boolean,

  /**
   * Enables the Android ripple effect and configures its properties.
   *
   * @platform android
   */
  android_ripple?: ?PressableAndroidRippleConfig,

  /**
   * Used only for documentation or testing (e.g. snapshot testing).
   */
  testOnly_pressed?: ?boolean,

  /**
   * Duration (in milliseconds) to wait after press down before calling
   * `onPressIn`.
   */
  unstable_pressDelay?: ?number,
}>;

/** @build-types emit-as-interface Uniwind compatibility */
export type PressableProps = Readonly<{
  // Pressability may override `onMouseEnter` and `onMouseLeave` to
  // implement `onHoverIn` and `onHoverOut` in a platform-agnostic way.
  // Hover events should be used instead of mouse events.
  ...Omit<ViewProps, 'onMouseEnter' | 'onMouseLeave'>,
  ...PressableBaseProps,
}>;

/**
 * A Core Component wrapper that can detect various stages of press
 * interactions on any of its defined children.
 *
 * @see https://reactnative.dev/docs/pressable
 */
function Pressable({
  ref: forwardedRef,
  ...props
}: {
  ref?: React.RefSetter<PressableInstance>,
  ...PressableProps,
}): React.Node {
  const {
    accessible,
    accessibilityState,
    'aria-live': ariaLive,
    android_disableSound,
    android_ripple,
    'aria-busy': ariaBusy,
    'aria-checked': ariaChecked,
    'aria-disabled': ariaDisabled,
    'aria-expanded': ariaExpanded,
    'aria-label': ariaLabel,
    'aria-selected': ariaSelected,
    blockNativeResponder,
    cancelable,
    children,
    delayHoverIn,
    delayHoverOut,
    delayLongPress,
    disabled,
    focusable,
    hitSlop,
    onBlur,
    onFocus,
    onHoverIn,
    onHoverOut,
    onLongPress,
    onPress,
    onPressIn,
    onPressMove,
    onPressOut,
    pressRetentionOffset,
    style,
    testOnly_pressed,
    unstable_pressDelay,
    ...restProps
  } = props;

  const viewRef = useRef<PressableInstance | null>(null);
  const mergedRef = useMergeRefs(forwardedRef, viewRef);

  const android_rippleConfig = useAndroidRippleForView(android_ripple, viewRef);

  const [pressed, setPressed] = usePressState(testOnly_pressed === true);

  // Loom: a function style (and plain children) under the Loom JS renderer follows a pressed signal.
  const pressedSignalRef = useRef<$FlowFixMe>(null);
  const boundStyleRef = useRef<$FlowFixMe>(null);
  let boundStyle: ?{...} = null;
  if (
    typeof style === 'function' &&
    typeof children !== 'function' &&
    testOnly_pressed !== true &&
    LoomSelect.isEnabled()
  ) {
    if (pressedSignalRef.current === null) {
      pressedSignalRef.current = LoomSignals.signal(false);
    }
    boundStyle = pressedStyle(style, pressedSignalRef.current, boundStyleRef);
  }
  const pressedSignal = boundStyle !== null ? pressedSignalRef.current : null;

  const shouldUpdatePressed =
    pressedSignal === null &&
    (typeof children === 'function' || typeof style === 'function');

  let _accessibilityState = {
    busy: ariaBusy ?? accessibilityState?.busy,
    checked: ariaChecked ?? accessibilityState?.checked,
    disabled: ariaDisabled ?? accessibilityState?.disabled,
    expanded: ariaExpanded ?? accessibilityState?.expanded,
    selected: ariaSelected ?? accessibilityState?.selected,
  };

  _accessibilityState =
    disabled != null ? {..._accessibilityState, disabled} : _accessibilityState;

  const accessibilityValue = {
    max: props['aria-valuemax'] ?? props.accessibilityValue?.max,
    min: props['aria-valuemin'] ?? props.accessibilityValue?.min,
    now: props['aria-valuenow'] ?? props.accessibilityValue?.now,
    text: props['aria-valuetext'] ?? props.accessibilityValue?.text,
  };

  const accessibilityLiveRegion =
    ariaLive === 'off' ? 'none' : (ariaLive ?? props.accessibilityLiveRegion);

  const accessibilityLabel = ariaLabel ?? props.accessibilityLabel;
  const restPropsWithDefaults: React.ElementConfig<typeof View> = {
    ...restProps,
    ...android_rippleConfig?.viewProps,
    accessible: accessible !== false,
    accessibilityViewIsModal:
      restProps['aria-modal'] ?? restProps.accessibilityViewIsModal,
    accessibilityLiveRegion,
    accessibilityLabel,
    accessibilityState: _accessibilityState,
    focusable: focusable !== false,
    accessibilityValue,
    hitSlop,
  };

  const config = useMemo(
    () => ({
      cancelable,
      disabled,
      hitSlop,
      pressRectOffset: pressRetentionOffset,
      android_disableSound,
      delayHoverIn,
      delayHoverOut,
      delayLongPress,
      delayPressIn: unstable_pressDelay,
      onBlur,
      onFocus,
      onHoverIn,
      onHoverOut,
      onLongPress,
      onPress,
      onPressIn(event: GestureResponderEvent): void {
        if (android_rippleConfig != null) {
          android_rippleConfig.onPressIn(event);
        }
        shouldUpdatePressed && setPressed(true);
        if (pressedSignal !== null) {
          pressedSignal.value = true;
        }
        if (onPressIn != null) {
          onPressIn(event);
        }
      },
      onPressMove(event: GestureResponderEvent): void {
        android_rippleConfig?.onPressMove(event);
        if (onPressMove != null) {
          onPressMove(event);
        }
      },
      onPressOut(event: GestureResponderEvent): void {
        if (android_rippleConfig != null) {
          android_rippleConfig.onPressOut(event);
        }
        shouldUpdatePressed && setPressed(false);
        if (pressedSignal !== null) {
          pressedSignal.value = false;
        }
        if (onPressOut != null) {
          onPressOut(event);
        }
      },
      blockNativeResponder,
    }),
    [
      android_disableSound,
      android_rippleConfig,
      blockNativeResponder,
      cancelable,
      delayHoverIn,
      delayHoverOut,
      delayLongPress,
      disabled,
      hitSlop,
      onBlur,
      onFocus,
      onHoverIn,
      onHoverOut,
      onLongPress,
      onPress,
      onPressIn,
      onPressMove,
      onPressOut,
      pressRetentionOffset,
      pressedSignal,
      setPressed,
      shouldUpdatePressed,
      unstable_pressDelay,
    ],
  );

  const eventHandlers = usePressability(config);

  return (
    <View
      {...restPropsWithDefaults}
      {...eventHandlers}
      ref={mergedRef}
      style={
        boundStyle !== null
          ? boundStyle
          : typeof style === 'function'
            ? style({pressed})
            : style
      }
      collapsable={false}>
      {typeof children === 'function' ? children({pressed}) : children}
      {__DEV__ ? <PressabilityDebugView color="red" hitSlop={hitSlop} /> : null}
    </View>
  );
}

function usePressState(forcePressed: boolean): [boolean, (boolean) => void] {
  const [pressed, setPressed] = useState(false);
  return [pressed || forcePressed, setPressed];
}

const MemoedPressable: component(
  ref?: React.RefSetter<PressableInstance>,
  ...props: PressableProps
) = memo(Pressable);
MemoedPressable.displayName = 'Pressable';

// Loom: the props Pressable reads itself; the rest go to its View (its `restProps`).
const PRESSABLE_PROPS: {[string]: true} = {
  accessible: true,
  accessibilityState: true,
  'aria-live': true,
  android_disableSound: true,
  android_ripple: true,
  'aria-busy': true,
  'aria-checked': true,
  'aria-disabled': true,
  'aria-expanded': true,
  'aria-label': true,
  'aria-selected': true,
  blockNativeResponder: true,
  cancelable: true,
  children: true,
  delayHoverIn: true,
  delayHoverOut: true,
  delayLongPress: true,
  disabled: true,
  focusable: true,
  hitSlop: true,
  onBlur: true,
  onFocus: true,
  onHoverIn: true,
  onHoverOut: true,
  onLongPress: true,
  onPress: true,
  onPressIn: true,
  onPressMove: true,
  onPressOut: true,
  pressRetentionOffset: true,
  style: true,
  testOnly_pressed: true,
  unstable_pressDelay: true,
  ref: true,
};

/** The previous object when it has the same fields: a write of the node's props then skips it. */
function sameFields(
  previous: ?{[string]: unknown},
  next: {[string]: unknown},
): {[string]: unknown} {
  if (previous == null) {
    return next;
  }
  for (const key in next) {
    if (!Object.is(previous[key], next[key])) {
      return next;
    }
  }
  return previous;
}

/**
 * Loom: a Pressable folded into a block (`react-native-loom/babel`, feature `fold`) is a View node, and the block runs
 * this for it with the node's props and `env.state`, which it keeps for the node: the Pressability and the pressed
 * state. Returns the View's native props as the component renders them; a pressed style is written again with no
 * render. The compiler leaves a Pressable with a ripple, a function child or `testOnly_pressed` unfolded.
 */
export function loomHost(
  props: {[string]: $FlowFixMe},
  env: {state: {[string]: $FlowFixMe}, invalidate: () => void, ...},
): {props: {[string]: unknown}, dispose: () => void} {
  const state = env.state;
  state.props = props;
  state.invalidate = env.invalidate;
  if (state.onPressIn === undefined) {
    state.pressed = false;
    state.onPressIn = (event: GestureResponderEvent) => {
      const current = state.props;
      if (typeof current.style === 'function') {
        state.pressed = true;
        state.invalidate();
      }
      current.onPressIn?.(event);
    };
    state.onPressMove = (event: GestureResponderEvent) => {
      state.props.onPressMove?.(event);
    };
    state.onPressOut = (event: GestureResponderEvent) => {
      const current = state.props;
      if (state.pressed) {
        state.pressed = false;
        state.invalidate();
      }
      current.onPressOut?.(event);
    };
  }
  const config = {
    cancelable: props.cancelable,
    disabled: props.disabled,
    hitSlop: props.hitSlop,
    pressRectOffset: props.pressRetentionOffset,
    android_disableSound: props.android_disableSound,
    delayHoverIn: props.delayHoverIn,
    delayHoverOut: props.delayHoverOut,
    delayLongPress: props.delayLongPress,
    delayPressIn: props.unstable_pressDelay,
    onBlur: props.onBlur,
    onFocus: props.onFocus,
    onHoverIn: props.onHoverIn,
    onHoverOut: props.onHoverOut,
    onLongPress: props.onLongPress,
    onPress: props.onPress,
    onPressIn: state.onPressIn,
    onPressMove: state.onPressMove,
    onPressOut: state.onPressOut,
    blockNativeResponder: props.blockNativeResponder,
  };
  let pressability = state.pressability;
  if (pressability === undefined) {
    pressability = state.pressability = new Pressability(config);
    state.dispose = () => pressability.reset();
  } else {
    pressability.configure(config);
  }

  const viewProps: {[string]: unknown} = {};
  for (const key in props) {
    if (PRESSABLE_PROPS[key] !== true) {
      viewProps[key] = props[key];
    }
  }
  const accessibilityState = props.accessibilityState;
  const ariaLive = props['aria-live'];
  viewProps.accessible = props.accessible !== false;
  viewProps.accessibilityViewIsModal =
    props['aria-modal'] ?? props.accessibilityViewIsModal;
  viewProps.accessibilityLiveRegion =
    ariaLive === 'off' ? 'none' : (ariaLive ?? props.accessibilityLiveRegion);
  viewProps.accessibilityLabel =
    props['aria-label'] ?? props.accessibilityLabel;
  const _accessibilityState: {[string]: unknown} = {
    busy: props['aria-busy'] ?? accessibilityState?.busy,
    checked: props['aria-checked'] ?? accessibilityState?.checked,
    disabled: props['aria-disabled'] ?? accessibilityState?.disabled,
    expanded: props['aria-expanded'] ?? accessibilityState?.expanded,
    selected: props['aria-selected'] ?? accessibilityState?.selected,
  };
  if (props.disabled != null) {
    _accessibilityState.disabled = props.disabled;
  }
  viewProps.accessibilityState = state.accessibilityState = sameFields(state.accessibilityState, _accessibilityState);
  viewProps.focusable = props.focusable !== false;
  viewProps.accessibilityValue = state.accessibilityValue = sameFields(state.accessibilityValue, {
    max: props['aria-valuemax'] ?? props.accessibilityValue?.max,
    min: props['aria-valuemin'] ?? props.accessibilityValue?.min,
    now: props['aria-valuenow'] ?? props.accessibilityValue?.now,
    text: props['aria-valuetext'] ?? props.accessibilityValue?.text,
  });
  viewProps.hitSlop = props.hitSlop;
  const handlers = pressability.getEventHandlers();
  for (const key in handlers) {
    viewProps[key] = handlers[key];
  }
  const style = props.style;
  viewProps.style =
    typeof style === 'function' ? style({pressed: state.pressed}) : style;
  viewProps.collapsable = false;
  return {props: loomHostViewProps(viewProps) ?? viewProps, dispose: state.dispose};
}

export default MemoedPressable;
