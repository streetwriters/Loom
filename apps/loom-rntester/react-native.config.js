// The stock app has no Loom, so the native code of Loom's packages is not linked into it.
const stock = process.env.LOOM_RNTESTER_STOCK === '1';
const packages = ['list', 'motion', 'paint', 'startup', 'transitions'].map(name => `@react-native-loom/${name}`);

module.exports = {
  dependencies: stock ? Object.fromEntries(packages.map(name => [name, {platforms: {android: null, ios: null}}])) : {},
};
