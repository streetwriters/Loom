// COMPAT_UI selects the one UI kit this bundle is built for (the kits conflict: each owns the JSX runtime, the style
// pipeline or Tailwind's major version): unistyles (default) | nativewind | uniwind | tamagui.
const kit = process.env.COMPAT_UI || 'unistyles';

module.exports = {
  presets: [
    'module:@react-native/babel-preset',
    ...(kit === 'nativewind' ? ['nativewind/babel'] : []),
  ],
  plugins: [
    ['react-native-loom/babel', {fold: process.env.COMPAT_FOLD !== '0', signals: true}],
    // Unistyles links styled components to their native nodes; only files under `screens/`.
    ...(kit === 'unistyles' ? [['react-native-unistyles/plugin', {root: 'screens'}]] : []),
    ['react-native-worklets/plugin', {bundleMode: true}],
  ],
};
