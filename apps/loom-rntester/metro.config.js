const path = require('path');
const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');
const {withLoom} = require('react-native-loom/integration/metro');

// The upstream RNTester sources are synced into upstream/ (scripts/sync-rntester.mjs); Metro resolves them as part of the app.
const stock = process.env.LOOM_RNTESTER_STOCK === '1';
const linked = {
  watchFolders: [__dirname, path.resolve(__dirname, '../../packages')],
  resolver: {
    nodeModulesPaths: [path.join(__dirname, 'node_modules')],
    extraNodeModules: {
      'react-native-test-library-common': path.join(__dirname, 'upstream/test-library/common'),
      'react-native-test-library-apple': path.join(__dirname, 'upstream/test-library/apple'),
    },
  },
};
const merged = mergeConfig(getDefaultConfig(__dirname), linked);
module.exports = stock ? merged : withLoom(merged, __dirname);
