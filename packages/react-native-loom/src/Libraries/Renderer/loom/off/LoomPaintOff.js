/** Paint without the "paint" feature (off/LoomFeatureOff.js); stands for LoomPaint.js and LoomPaintSvg.js. */
'use strict';

const {inert} = require('./LoomFeatureOff');

module.exports = {
  ENCODING: {},
  size: {},
  ...inert('paint', '', [
    'constant', 'program', 'paint', 'warp', 'bleed', 'above', 'group', 'each', 'rect', 'roundRect', 'circle', 'oval',
    'line', 'arc', 'path', 'text', 'linear', 'radial', 'sweep', 'color', 'clock', 'noise', 'createTouchSource',
    'createMotionSource', 'toImage', 'parsePathData', 'processColor', 'svg', 'parseXml', 'transformOf',
  ]),
};
