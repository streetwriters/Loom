/** The jank reporter: development builds always have it, release builds only with `enableReleaseTooling`. */
'use strict';

module.exports = __DEV__ ? require('../LoomReporter') : {default: () => null};
