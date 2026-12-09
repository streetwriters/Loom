/** LoomScreenSnapshot and LoomScreenPrerender without the "startup" feature: a plain View around the screen. */
'use strict';

const React = require('react');
const View = require('../../../Components/View/View').default;
const {warnOff} = require('./LoomFeatureOff');

function LoomScreen(props) {
  warnOff('startup', 'LoomScreenSnapshot');
  const {id, sensitive, children, ...rest} = props;
  return React.createElement(View, rest, children);
}

module.exports = LoomScreen;
