/** What drawings compiled ahead of time call (`react-native-loom/babel`): not an API for apps. */
'use strict';

require('./js/props');
const {constant, program} = require('./js/LoomPaint');

module.exports = {paintConst: constant, paintProgram: program};
