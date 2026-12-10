/** First-screen snapshots without @react-native-loom/startup: the renderer's calls do nothing and the app's calls warn. `loom materialize` replaces this file with the package's. */
'use strict';

const {inert} = require('./off/LoomFeatureOff');

const no = () => false;
const none = () => {};

module.exports = {
  trace: none,
  tracing: no,
  arm: none,
  record: none,
  refresh: none,
  disable: none,
  isHydrating: no,
  boundaryClaimed: no,
  boundaryResolved: none,
  setRootFiberGetter: none,
  collectBoundaries: none,
  isReplayed: no,
  setReplayed: none,
  setHydrating: none,
  isCapturing: no,
  isSnapshotEnabled: no,
  ...inert('startup', 'LoomSnapshot.', ['capture', 'captureSplash', 'clearAll', 'setVariant', 'invalidate', 'status']),
};
