/** `LayoutAnimation` without @react-native-loom/transitions installed: the next layout change is not animated. `loom materialize` replaces this file with the package's. */
'use strict';

const {warnOff} = require('./off/LoomFeatureOff');

module.exports = {
  /** Returns whether the animation was handed to native. */
  configureNext() {
    warnOff('transitions', 'LayoutAnimation.configureNext');
    return false;
  },
};
