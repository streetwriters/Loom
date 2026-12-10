/**
 * LoomList's cell binding without @react-native-loom/list installed: no cell exists, so hooks are never inside one. A library adapter
 * registers itself whatever the app uses, so registering stays silent.
 */
'use strict';

const React = require('react');

module.exports = {
  ItemScope: React.createContext(null),
  listsActive: () => false,
  registerListAdapter() {},
  registerProcessor() {},
};
