import type {LoomNativeValue} from 'react-native-loom';

/** The device's motion, read by the UI thread with no JavaScript per sample. */
export interface LoomMotionSource {
  /** In g, pointing at the ground in the device's axes: upright in portrait is y = -1, face up is z = -1. */
  readonly gravity: {readonly x: LoomNativeValue; readonly y: LoomNativeValue; readonly z: LoomNativeValue};
  /** Rotation rate in rad/s. */
  readonly rotation: {readonly x: LoomNativeValue; readonly y: LoomNativeValue; readonly z: LoomNativeValue};
  /** 0 at rest, above 1 for a hard shake, falling back within a second. */
  readonly shake: LoomNativeValue;
}

/** The sensors run only while something reads them (a style, a watch or a `paint`), and stop when the last reader goes. */
export function useMotionSource(): LoomMotionSource;
