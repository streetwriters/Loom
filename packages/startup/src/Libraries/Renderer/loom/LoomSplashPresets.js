/**
 * Ready-made `<LoomSnapshotSplash>` animations: `animation={presets.zoom()}`. Short by default: a replayed launch
 * shows the app within a few hundred milliseconds, and the splash must not hold it back.
 *
 * Each takes `{logo, duration}`: `logo` is the `id` of the splash's `LoomSnapshotSplash.Target` (default `logo`).
 */
'use strict';

const outQuad = t => t * (2 - t);
const inQuad = t => t * t;
const inCubic = t => t * t * t;
const inOutQuad = t => (t < 0.5 ? 2 * t * t : -1 + (4 - 2 * t) * t);
const outBack = t => 1 + 2.70158 * Math.pow(t - 1, 3) + 1.70158 * Math.pow(t - 1, 2);

function build(options, defaultDuration, root, logo) {
  const duration = options != null && options.duration !== undefined ? options.duration : defaultDuration;
  const id = options != null && options.logo !== undefined ? options.logo : 'logo';
  const targets = {root: {keyframes: root, duration}};
  if (logo !== null) {
    targets[id] = {keyframes: logo, duration};
  }
  return targets;
}

/** The splash fades out. */
function fade(options) {
  return build(options, 250, {0: {opacity: 1}, 100: {opacity: 0, easing: outQuad}}, null);
}

/** The logo dips, then zooms past the screen as the background fades. */
function zoom(options) {
  return build(
    options,
    450,
    {0: {opacity: 1}, 45: {opacity: 1}, 100: {opacity: 0, easing: outQuad}},
    {
      0: {scale: 1, opacity: 1},
      25: {scale: 0.88, opacity: 1, easing: inOutQuad},
      100: {scale: 5, opacity: 0, easing: inCubic},
    },
  );
}

/** The logo fades and shrinks while the background grows past the screen and fades: the app shows through. */
function reveal(options) {
  return build(
    options,
    450,
    {0: {scale: 1, opacity: 1}, 30: {scale: 1, opacity: 1}, 100: {scale: 1.25, opacity: 0, easing: outQuad}},
    {0: {scale: 1, opacity: 1}, 45: {scale: 0.6, opacity: 0, easing: inQuad}, 100: {scale: 0.6, opacity: 0}},
  );
}

/** The logo pops up, then the whole splash slides up and away. */
function slideUp(options) {
  return build(
    options,
    500,
    {0: {translateY: 0}, 35: {translateY: 0}, 100: {translateY: -1000, easing: inCubic}},
    {0: {scale: 1}, 30: {scale: 1.12, easing: outBack}, 100: {scale: 1.12}},
  );
}

module.exports = {fade, zoom, reveal, slideUp};
