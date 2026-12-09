/** LoomList without the "lists" feature (off/LoomFeatureOff.js): renders nothing. */
'use strict';

const {warnOff} = require('./LoomFeatureOff');

function LoomList() {
  warnOff('lists', 'LoomList');
  return null;
}

module.exports = LoomList;
