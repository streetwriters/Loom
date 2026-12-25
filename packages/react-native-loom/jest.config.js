// Jest for the JS renderer, signals and snapshot tests. The sources are CommonJS (Flow is stripped by
// the Metro transform in an app, not here), so they are not transformed and the React Native preset is
// not required. The `*-test.jsx` tests are written in JSX and compiled by `react-native-loom/babel`.
// `react`, `react-test-renderer` and the reconciler resolve from the workspace install.
module.exports = {
  rootDir: __dirname,
  roots: ['<rootDir>', '<rootDir>/../list/js', '<rootDir>/../paint/js', '<rootDir>/../transitions/js', '<rootDir>/../startup/js'],
  testMatch: [
    '<rootDir>/src/Libraries/Renderer/loom/__tests__/*-test.js',
    '<rootDir>/src/Libraries/Renderer/loom/__tests__/*-test.jsx',
    '<rootDir>/../list/js/__tests__/*-test.js',
    '<rootDir>/../paint/js/__tests__/*-test.js',
    '<rootDir>/../startup/js/__tests__/*-test.js',
    '<rootDir>/src/Libraries/Components/__tests__/*-test.js',
    '<rootDir>/src/Libraries/Animated/__tests__/*-test.js',
  ],
  // An override's neighbours that Loom does not override come from the installed react-native (tests/helpers).
  resolver: '<rootDir>/tests/helpers/overlayResolver.js',
  testEnvironment: 'node',
  setupFiles: ['<rootDir>/tests/helpers/jest-setup.js'],
  haste: {defaultPlatform: 'ios', platforms: ['android', 'ios']},
  globals: {__DEV__: true},
  // Only the React Native sources the event tests load for real are transformed (Flow and ES modules).
  // The compiled blocks of a `*-test.jsx` file load the block runtime of the test's current module registry.
  transform: {
    '/node_modules/react-native/(src|Libraries)/.*\\.js$': '<rootDir>/tests/helpers/rn-transform.js',
    '/src/Libraries/Text/.*\\.js$': '<rootDir>/tests/helpers/rn-transform.js',
    '/list/js/LoomList\\.js$': '<rootDir>/tests/helpers/rn-transform.js',
    '/src/Libraries/Components/.*\\.js$': '<rootDir>/tests/helpers/rn-transform.js',
    '/src/Libraries/ReactNative/.*\\.js$': '<rootDir>/tests/helpers/rn-transform.js',
    '/src/Libraries/Animated/.*\\.js$': '<rootDir>/tests/helpers/rn-transform.js',
    '/src/src/private/.*\\.js$': '<rootDir>/tests/helpers/rn-transform.js',
    '/__tests__/.*-test\\.jsx$': '<rootDir>/tests/helpers/fold-transform.js',
  },
  moduleNameMapper: {
    '^react-native-loom/runtime/blocks$': '<rootDir>/tests/helpers/blockRuntime.js',
    '^@react-native-loom/list/runtime$': '<rootDir>/../list/js/LoomListBind.js',
    '^react-native-loom/internals$': '<rootDir>/tests/helpers/internals.js',
  },
  transformIgnorePatterns: ['/node_modules/(?!react-native/(src|Libraries)/)'],
};
