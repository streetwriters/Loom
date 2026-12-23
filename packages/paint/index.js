/** `@react-native-loom/paint`: drawings and effects for a View's `paint` and `warp` props. */
'use strict';

module.exports = require('react-native-loom/internals').renderer !== null ? require('./js/api') : require('./inert');
