/** Loaded by the renderer before the first root renders (`loomFeature.setup`): the renderer records and replays the first screen. */
'use strict';

const {renderer} = require('react-native-loom/internals');

if (renderer !== null) {
  const {trace, tracing, arm, record, refresh, disable, isHydrating, isCapturing, setRootFiberGetter, setReplayed, setHydrating, boundaryClaimed, boundaryResolved, digestProps, digestOf} = require('./js/LoomSnapshot');
  renderer.LoomReplay.install({trace, tracing, arm, record, refresh, disable, isHydrating, isCapturing, setRootFiberGetter, setReplayed, setHydrating, boundaryClaimed, boundaryResolved, digestProps, digestOf});
}
