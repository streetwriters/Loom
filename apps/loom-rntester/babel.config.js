// LOOM_RNTESTER_STOCK=1 bundles stock react-native: no Loom plugin there.
const stock = process.env.LOOM_RNTESTER_STOCK === '1';

module.exports = {
  presets: ['module:@react-native/babel-preset'],
  plugins: stock ? [] : [['react-native-loom/babel', {fold: true, signals: true}]],
};
