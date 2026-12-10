'use strict';

const fs = require('fs');
const {materialize, materializedDir, STAMP} = require('../lib/materialize');

/**
 * The materialized React Native for `react-native.config.js`: materializes it first when a package manager pruned it
 * (`pnpm install`, a branch switch), so React Native CLI commands never see a missing path.
 */
module.exports = function reactNativePath(projectRoot) {
  const dir = materializedDir(projectRoot);
  if (!fs.existsSync(`${dir}/${STAMP}`)) {
    materialize({projectRoot, log: () => {}});
  }
  return dir;
};
