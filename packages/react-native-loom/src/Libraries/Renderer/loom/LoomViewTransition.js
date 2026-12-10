/** `<ViewTransition>` without @react-native-loom/transitions installed: boundaries are not animated. `loom materialize` replaces this file with the package's. */
'use strict';

const {inert} = require('./off/LoomFeatureOff');

module.exports = {
  available: false,
  begin() {},
  end() {},
  timingOfClass: () => null,
  ...inert('transitions', '', ['registerViewTransitionClass']),
};
