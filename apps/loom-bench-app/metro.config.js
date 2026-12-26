const path = require('path');
const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');
const {getBundleModeMetroConfig} = require('react-native-worklets/bundleMode');
const {withLoom} = require('react-native-loom/integration/metro');

// LOOM_BENCH_STOCK=1 bundles stock react-native: the `stock` (Fabric) variant of bench/build.sh. Stock has
// no Loom (and no `react-native-loom` in its module paths), so the bench's imports of Loom resolve to stubs there.
const stock = process.env.LOOM_BENCH_STOCK === '1';
// The example library (anim-loom-api) lives outside the app: let Metro watch and resolve it.
const exampleLibrary = path.resolve(__dirname, '../../examples/loom-example-library');
const linked = {
  watchFolders: [__dirname, path.resolve(__dirname, '../../packages/react-native-loom'), exampleLibrary],
  resolver: {
    extraNodeModules: {'react-native-loom-example-library': exampleLibrary},
    nodeModulesPaths: [path.join(__dirname, 'node_modules')],
  },
};
const merged = mergeConfig(getDefaultConfig(__dirname), linked, stock
  ? {
      resolver: {
        resolveRequest: (context, moduleName, platform) =>
          moduleName === 'react-native-loom/internals'
            ? {type: 'sourceFile', filePath: path.join(__dirname, 'src/bench/loomInternalsStub.js')}
            : moduleName === 'react-native-loom' || moduleName.startsWith('@react-native-loom/') || moduleName === 'react-native/Libraries/Loom' || moduleName.startsWith('react-native/Libraries/Renderer/loom/')
              ? {type: 'sourceFile', filePath: path.join(__dirname, 'src/bench/loomStub.js')}
              : context.resolveRequest(context, moduleName, platform),
      },
    }
  : {});
// Worklets Bundle Mode: worklet code ships as Hermes bytecode in the bundle instead of source text the UI runtime
// compiles on first use.
const withWorklets = getBundleModeMetroConfig(merged);
// The `match` variant has no Worklets.
module.exports = stock ? withWorklets : withLoom(process.env.LOOM_BENCH_MATCH === '1' ? merged : withWorklets, __dirname);
