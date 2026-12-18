/**
 * Loom's JS renderer: every React Native module it uses, in one place.
 *
 * A path or signature change on another React Native version is an edit to
 * this file only. Nothing else in the renderer requires React Native modules.
 */
'use strict';

// Backport: 0.87 / 0.88 expose the same members through
// `react-native/Libraries/ReactPrivate/ReactNativePrivateInterface`.
const PrivateInterface = require('react-native/react-private-interface');

module.exports = {
  /** Lazy getters: each access re-requires, so callers resolve once. */
  get ViewConfigRegistry() {
    return PrivateInterface.ReactNativeViewConfigRegistry;
  },
  get RawEventEmitter() {
    return PrivateInterface.RawEventEmitter;
  },
  get dispatchNativeEvent() {
    return PrivateInterface.dispatchNativeEvent;
  },
  get FeatureFlags() {
    return require('../../../src/private/featureflags/ReactNativeFeatureFlags');
  },
  get ErrorDialog() {
    return PrivateInterface.ReactFiberErrorDialog;
  },
  get createPublicInstance() {
    return PrivateInterface.createPublicInstance;
  },
  get createPublicTextInstance() {
    return PrivateInterface.createPublicTextInstance;
  },
  get createPublicRootInstance() {
    return PrivateInterface.createPublicRootInstance;
  },
  get UIManager() {
    return global.nativeFabricUIManager;
  },
  get getNodeFromPublicInstance() {
    return PrivateInterface.getNodeFromPublicInstance;
  },
  get getNativeTagFromPublicInstance() {
    return PrivateInterface.getNativeTagFromPublicInstance;
  },
  get getInternalInstanceHandleFromPublicInstance() {
    return PrivateInterface.getInternalInstanceHandleFromPublicInstance;
  },
  get deepFreezeAndThrowOnMutationInDev() {
    return PrivateInterface.deepFreezeAndThrowOnMutationInDev;
  },
  get deepDiffer() {
    return require('../../Utilities/differ/deepDiffer').default;
  },
  get processColor() {
    return require('../../StyleSheet/processColor').default;
  },
  get insetsDiffer() {
    return require('../../Utilities/differ/insetsDiffer').default;
  },
  get pointsDiffer() {
    return require('../../Utilities/differ/pointsDiffer').default;
  },
  get sizesDiffer() {
    return require('../../Utilities/differ/sizesDiffer').default;
  },
  get ReactNativeStyleAttributes() {
    return require('../../Components/View/ReactNativeStyleAttributes').default;
  },
  get matricesDiffer() {
    return require('../../Utilities/differ/matricesDiffer').default;
  },
};
