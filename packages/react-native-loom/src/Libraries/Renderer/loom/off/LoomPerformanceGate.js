/** LoomPerformance: development builds always have it, release builds only with `enableReleaseTooling`. */
'use strict';

const {inert} = require('./LoomFeatureOff');

const phases = () => ({javascript: 0, commit: 0, mount: 0, replay: 0, other: 0});

/** What the calls that return data give back: the documented shape with nothing recorded, so reading it is safe. */
const EMPTY = {
  start: () => false,
  startProfiling: () => false,
  takeLongFrames: () => ({frames: [], dropped: 0}),
  launchTimings: () => ({}),
  memoryCounters: () => ({views: 0, pooledViews: 0, nodes: 0, textAttributes: 0, snapshotFiles: 0, snapshotBytes: 0}),
  foldStats: () => ({trees: 0, folded: 0, unfolded: 0, unfoldedByReason: {component: 0, folding: 0, text: 0}}),
  report: () => ({
    durationMs: 0,
    launch: {marks: [], tti: null},
    frames: {count: 0, dropped: 0, worstMs: 0, byPhase: phases(), list: []},
    commits: {count: 0, totalMs: 0, worstMs: 0, slow: []},
    js: null,
    fold: EMPTY.foldStats(),
    targets: [],
    cpuProfile: null,
  }),
};

module.exports = __DEV__
  ? require('../LoomPerformance')
  : {
      LoomPerformance: {
        ...inert('enableReleaseTooling', 'LoomPerformance.', [
          'start', 'stop', 'takeLongFrames', 'launchTimings', 'memoryCounters', 'foldStats', 'mark', 'markReady', 'startProfiling', 'report', 'enableReporter',
        ], EMPTY),
        isRunning: () => false,
        isProfiling: () => false,
        _subscribe: () => () => {},
        _sessionFrames: () => [],
        _launchWaterfall: () => null,
      },
    };
