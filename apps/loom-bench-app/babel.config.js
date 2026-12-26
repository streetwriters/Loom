// The stock (Fabric) variant bundles stock react-native, which has no Loom renderer sources: no Loom plugin there.
const stock = process.env.LOOM_BENCH_STOCK === '1';

module.exports = {
  presets: ['module:@react-native/babel-preset'],
  plugins: [...(stock ? [] : [['react-native-loom/babel', {fold: true, signals: true}]]), ...(process.env.LOOM_BENCH_MATCH === '1' ? [] : [['react-native-worklets/plugin', {bundleMode: true}]])],
};
