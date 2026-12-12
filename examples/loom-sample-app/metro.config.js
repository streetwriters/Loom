const { getDefaultConfig, mergeConfig } = require('@react-native/metro-config');

/**
 * Metro configuration
 * https://reactnative.dev/docs/metro
 *
 * @type {import('@react-native/metro-config').MetroConfig}
 */
const config = {};

const {withLoom} = require('react-native-loom/integration/metro'); // react-native-loom
module.exports = withLoom(mergeConfig(getDefaultConfig(__dirname), config), __dirname);
