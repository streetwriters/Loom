/** A plain View around the screen, without @react-native-loom/startup. `loom materialize` replaces this file with the package's. */
'use strict';

const React = require('react');
const View = require('../Components/View/View').default;
const {warnOff} = require('../Renderer/loom/off/LoomFeatureOff');

function LoomScreen(props) {
  warnOff('startup', 'LoomScreenSnapshot');
  const {id, sensitive, children, ...rest} = props;
  return React.createElement(View, rest, children);
}

module.exports = LoomScreen;
