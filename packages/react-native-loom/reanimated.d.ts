import type {SharedValue} from 'react-native-reanimated';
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
