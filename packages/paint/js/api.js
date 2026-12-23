'use strict';

require('./props');
const Paint = require('./LoomPaint');
const {svg} = require('./LoomPaintSvg');

module.exports = {
  paint: Paint.paint,
  warp: Paint.warp,
  bleed: Paint.bleed,
  above: Paint.above,
  group: Paint.group,
  each: Paint.each,
  rect: Paint.rect,
  roundRect: Paint.roundRect,
  circle: Paint.circle,
  oval: Paint.oval,
  line: Paint.line,
  arc: Paint.arc,
  path: Paint.path,
  text: Paint.text,
  svg,
  linear: Paint.linear,
  radial: Paint.radial,
  sweep: Paint.sweep,
  color: Paint.color,
  clock: Paint.clock,
  size: Paint.size,
  toImage: Paint.toImage,
  taps: Paint.taps,
  trail: Paint.trail,
};
