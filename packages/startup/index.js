/** `@react-native-loom/startup`: first-screen snapshots, the snapshot splash and screen snapshots. */
'use strict';

module.exports = require('react-native-loom/internals').renderer !== null ? require('./js/api') : require('./inert');
