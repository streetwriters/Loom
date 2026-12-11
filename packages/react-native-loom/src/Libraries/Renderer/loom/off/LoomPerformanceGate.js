/** LoomPerformance: development builds always have it, release builds only with `enableReleaseTooling`. */
'use strict';

const {inert} = require('./LoomFeatureOff');

module.exports = __DEV__
  ? require('../LoomPerformance')
  : {
      LoomPerformance: {
        ...inert('enableReleaseTooling', 'LoomPerformance.', [
          'start', 'stop', 'takeLongFrames', 'launchTimings', 'memoryCounters', 'foldStats', 'mark', 'markReady', 'startProfiling', 'report', 'enableReporter',
        ]),
        isRunning: () => false,
        isProfiling: () => false,
        _subscribe: () => () => {},
        _sessionFrames: () => [],
        _launchWaterfall: () => null,
      },
    };
