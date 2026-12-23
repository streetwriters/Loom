/** The renderer's modules for libraries built on it (`react-native-loom/internals`), each loaded when it is first read. */
'use strict';

module.exports = {
  get LoomSignals() {
    return require('../Renderer/loom/LoomSignals');
  },
  get LoomBuffer() {
    return require('../Renderer/loom/LoomBuffer');
  },
  get LoomBind() {
    return require('../Renderer/loom/LoomBind');
  },
  get LoomHooks() {
    return require('../Renderer/loom/LoomHooks');
  },
  get LoomItemScope() {
    return require('../Renderer/loom/LoomItemScope');
  },
  get LoomListHost() {
    return require('../Renderer/loom/LoomListHost');
  },
  get LoomReplay() {
    return require('../Renderer/loom/LoomReplay');
  },
  get LoomBoundaryAnimator() {
    return require('../Renderer/loom/LoomBoundaryAnimator');
  },
  get LoomSources() {
    return require('../Renderer/loom/LoomSources');
  },
  get LoomStyleIds() {
    return require('../Renderer/loom/LoomStyleIds');
  },
  /** Development only: the event stream of the DevTools panel; null in production. */
  get LoomDevtools() {
    return __DEV__ ? require('../Renderer/loom/LoomDevtools') : null;
  },
  get NativeComponentRegistry() {
    return require('../NativeComponent/NativeComponentRegistry');
  },
};
