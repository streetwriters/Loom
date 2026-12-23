/**
 * `<ViewTransition>` classes: a class name React passes for a boundary (`enter="slow"`) maps to the timing native
 * animates it with. Unregistered classes keep the default (250 ms, 'ease').
 */
'use strict';

const {TurboModuleRegistry} = require('react-native');

/** The transitions' C++ TurboModule (LoomTransitionsLibrary.cpp), or null without it. */
let transitionsModule;
function nativeModule() {
  if (transitionsModule === undefined) {
    transitionsModule = TurboModuleRegistry.get('LoomTransitions');
  }
  return transitionsModule;
}

const EASINGS = {
  linear: [0, 0, 1, 1],
  ease: [0.25, 0.1, 0.25, 1],
  'ease-in': [0.42, 0, 1, 1],
  'ease-out': [0, 0, 0.58, 1],
  'ease-in-out': [0.42, 0, 0.58, 1],
};

/** name -> [durationMs, delayMs, x1, y1, x2, y2] */
const classes = new Map();

function fail(name, problem) {
  throw new TypeError(`registerViewTransitionClass('${name}'): ${problem}`);
}

function registerViewTransitionClass(name, timing) {
  if (typeof name !== 'string' || name === '' || name === 'none' || name === 'auto' || /\s/.test(name)) {
    fail(String(name), 'the name must be one word other than "none" and "auto"');
  }
  if (timing == null || typeof timing !== 'object') {
    fail(name, 'expected {duration, delay, easing}');
  }
  const duration = timing.duration ?? 250;
  const delay = timing.delay ?? 0;
  if (!(typeof duration === 'number' && Number.isFinite(duration) && duration >= 0)) {
    fail(name, 'duration must be 0 or more milliseconds');
  }
  if (!(typeof delay === 'number' && Number.isFinite(delay) && delay >= 0)) {
    fail(name, 'delay must be 0 or more milliseconds');
  }
  const easing = timing.easing ?? 'ease';
  const curve =
    typeof easing === 'string'
      ? EASINGS[easing]
      : Array.isArray(easing) && easing.length === 4 && easing.every(Number.isFinite)
        ? easing
        : null;
  if (curve == null) {
    fail(name, "easing must be 'linear', 'ease', 'ease-in', 'ease-out', 'ease-in-out' or [x1, y1, x2, y2]");
  }
  classes.set(name, [duration, delay, ...curve]);
}

/** The timing of a boundary's class (the first registered word of it), or null for the default. */
function timingOfClass(className) {
  if (className == null || classes.size === 0) {
    return null;
  }
  for (const word of className.split(/\s+/)) {
    const timing = classes.get(word);
    if (timing !== undefined) {
      return timing;
    }
  }
  return null;
}

/** Entries are [name, tag, className, timing]: what the platform snapshots (begin) and animates to (end). */
function begin(surface, entries) {
  nativeModule()?.beginViewTransition(surface, entries);
}

function end(surface, entries) {
  nativeModule()?.endViewTransition(surface, entries);
}

module.exports = {begin, end, registerViewTransitionClass, timingOfClass};
