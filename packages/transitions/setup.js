/** Loaded by the renderer before the first root renders (`loomFeature.setup`): React's `<ViewTransition>` boundaries animate natively. */
'use strict';

const {renderer} = require('react-native-loom/internals');

if (renderer !== null) {
  const {begin, end, timingOfClass} = require('./js/LoomViewTransition');
  renderer.LoomBoundaryAnimator.install({begin, end, timingOfClass});
}
