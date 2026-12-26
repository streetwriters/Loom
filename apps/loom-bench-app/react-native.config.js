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

// LOOM_BENCH_MATCH=1: the `match` variant (index.match.js) links only the libraries its screens use. bootsplash is there for its theme.
const matched = ['@react-native-community/slider', '@react-native-loom/list', 'react-native-bootsplash', 'react-native-screens'];
const {dependencies, devDependencies} = require('./package.json');
const withoutUnmatched = Object.fromEntries(
  Object.keys({...dependencies, ...devDependencies})
    .filter(name => !matched.includes(name))
    .map(name => [name, {platforms: {android: null, ios: null}}]),
);
const match = process.env.LOOM_BENCH_MATCH === '1';

module.exports = {
  ...(stock ? {} : {reactNativePath: './node_modules/.loom/react-native'}),
  dependencies: match ? withoutUnmatched : {...exampleLibrary, ...(stock ? withoutLoomPackages : {})},
};
