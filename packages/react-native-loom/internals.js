/**
 * `react-native-loom/internals`: the renderer's own modules, for the libraries built on it, tooling and benchmarks. Not an
 * API for apps: these change with the renderer, without notice.
 *
 * - `LoomSignals`: the signal core (`signal`, `computed`, the render tracker); the package's own copy on stock.
 * - `LoomBuffer`: the commit buffer writer; a tool may wrap its exports before the renderer's modules load. Null on stock.
 * - `renderer`: every module of the renderer a library may build on; null on stock React Native.
 */
'use strict';

module.exports = {
  get LoomSignals() {
    return require('./runtime/signals');
  },
  get LoomBuffer() {
    return require('./runtime/buffer');
  },
  get renderer() {
    return require('./runtime/internals');
  },
};
