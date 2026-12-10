/** LoomList without @react-native-loom/list installed: renders nothing. `loom materialize` replaces this file with the package's. */
'use strict';

const {warnOff} = require('../Renderer/loom/off/LoomFeatureOff');

function LoomList() {
  warnOff('lists', 'LoomList');
  return null;
}

module.exports = LoomList;
