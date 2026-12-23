/** The `paint` and `warp` props, which every host component takes. Whatever makes a drawing loads this first. */
'use strict';

const {defineProp} = require('react-native-loom');

// `takesOver`: a reload runs this module again.
defineProp('paint', {takesOver: true});
defineProp('warp', {takesOver: true});
