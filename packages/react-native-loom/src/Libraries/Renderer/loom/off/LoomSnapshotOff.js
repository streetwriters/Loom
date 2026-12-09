/**
 * Launch snapshots without the "startup" feature: the renderer's calls do nothing, and the app's warn
 * (off/LoomFeatureOff.js).
 */
'use strict';

const {inert} = require('./LoomFeatureOff');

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
