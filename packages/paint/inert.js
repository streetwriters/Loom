/** The paint API on stock React Native: the props are ignored and the functions build nothing. */
'use strict';

const {createSource} = require('react-native-loom');

const nothing = () => null;
const still = createSource('loom.paint', ['clock', 'width', 'height']); // values that stay 0
const entries = {max: () => entries, life: () => entries};

module.exports = {
  paint: nothing,
  bleed: nothing,
  above: nothing,
  group: nothing,
  each: nothing,
  rect: nothing,
  roundRect: nothing,
  circle: nothing,
  oval: nothing,
  line: nothing,
  arc: nothing,
  path: nothing,
  text: nothing,
  linear: nothing,
  radial: nothing,
  sweep: nothing,
  color: nothing,
  warp: new Proxy({}, {get: () => nothing}),
  svg: Object.assign(() => null, {info: () => ({width: 0, height: 0, ids: []})}),
  taps: entries,
  trail: entries,
  clock: still.clock,
  size: {w: still.width, h: still.height},
  toImage: () => Promise.reject(new Error('Loom paint: toImage() needs the Loom renderer.')),
};
