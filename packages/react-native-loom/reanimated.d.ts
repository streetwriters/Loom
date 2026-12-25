import type {DerivedValue, SharedValue} from 'react-native-reanimated';
import type {LoomNativeValue} from './index';

/**
 * A Reanimated shared value as a native value: styles, paints and props that use it follow the shared value on the UI
 * thread, with one listener however many views follow it. A boolean is 0 or 1. The same shared value gives the same
 * native value, so it can be called in every render.
 *
 *   const progress = useSharedValue(0);
 *   const p = fromShared(progress);
 *   <View style={{opacity: p, height: p.interpolate([0, 1], [60, 200])}} />
 */
export declare function fromShared(shared: SharedValue<number> | SharedValue<boolean>): LoomNativeValue;

/**
 * A native value as a read-only shared value, for `useAnimatedStyle`, `useDerivedValue`, `useAnimatedReaction` and gesture
 * callbacks. It changes in the same frame as the native value. Give the type for a condition (`boolean`) or a color
 * (`string`). The same native value gives the same shared value, so it can be called in every render.
 *
 *   const scroll = useScrollSource();
 *   const y = toShared(scroll.y);
 *   const style = useAnimatedStyle(() => ({opacity: y.value > 100 ? 1 : 0}));
 */
export declare function toShared<Value extends number | boolean | string = number>(value: LoomNativeValue): DerivedValue<Value>;
