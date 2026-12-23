/**
 * `react-native-loom/internals`: the renderer's own modules, for tooling and benchmarks. Not an API for apps: they
 * change with the renderer, without notice. Each is null on stock React Native.
 */
export declare const LoomSignals: {[name: string]: any} | null;
export declare const LoomBuffer: {[name: string]: any} | null;
/** Every module of the renderer a library may build on. */
export declare const renderer: {[name: string]: any} | null;
