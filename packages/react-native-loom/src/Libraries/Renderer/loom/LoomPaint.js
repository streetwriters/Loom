/** Paint without @react-native-loom/paint installed: every function warns once and does nothing. `loom materialize` replaces this file with the package's. */
'use strict';

const {inert} = require('./off/LoomFeatureOff');

module.exports = {
  ENCODING: {},
  size: {},
  ...inert('paint', '', [
    'constant', 'program', 'paint', 'warp', 'bleed', 'above', 'group', 'each', 'rect', 'roundRect', 'circle', 'oval',
    'line', 'arc', 'path', 'text', 'linear', 'radial', 'sweep', 'color', 'clock', 'noise', 'createTouchSource',
    'createMotionSource', 'toImage', 'parsePathData', 'processColor',
  ]),
};
