const path = require('path');

// The example library (examples/loom-example-library) is linked by path, for the anim-loom-api screen:
// autolinking reads it from here and Metro resolves it (metro.config.js).
const exampleLibrary = {
  'react-native-loom-example-library': {
    root: path.resolve(__dirname, '../../examples/loom-example-library'),
  },
};

const stock = process.env.LOOM_BENCH_STOCK === '1';
// The stock app has no Loom, so the native code of Loom's packages is not linked into it.
const withoutLoomPackages = Object.fromEntries(
  ['list', 'motion', 'paint', 'startup', 'transitions'].map(name => [`@react-native-loom/${name}`, {platforms: {android: null, ios: null}}]),
);

module.exports = {
  ...(stock ? {} : {reactNativePath: './node_modules/.loom/react-native'}),
  dependencies: {...exampleLibrary, ...(stock ? withoutLoomPackages : {})},
};
