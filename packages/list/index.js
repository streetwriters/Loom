/** `@react-native-loom/list`: LoomList, a native, recycled list. On stock React Native `LoomList` is null. */
'use strict';

const {renderer} = require('react-native-loom/internals');

if (renderer === null) {
  module.exports = {LoomList: null, registerListAdapter() {}, registerListProcessor() {}};
} else {
  const {registerListAdapter, registerProcessor} = require('./js/LoomListBind');
  module.exports = {
    get LoomList() {
      return require('./js/LoomList');
    },
    registerListAdapter,
    registerListProcessor: registerProcessor,
  };
}
