/**
 * `loomHostViewProps` of Loom's own View, for the files React Native also has: a Metro plugin may replace the View they
 * import with a wrapper that has only the default export, but never the one a Loom file imports (integration/metro.js).
 */
'use strict';

module.exports = {
  loomHostViewProps: props => require('../../Components/View/View').loomHostViewProps(props),
};
