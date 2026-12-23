const fs = require('fs');
const path = require('path');
const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');
const {getBundleModeMetroConfig} = require('react-native-worklets/bundleMode');
const {withLoom} = require('react-native-loom/integration/metro');

// The compat screens post their results to /compat-report on this dev server (the same origin as
// the bundle, so it is reachable from simulators, emulators and phones alike). Each result is
// appended as one JSON line to $COMPAT_RESULTS and printed.
const results = process.env.COMPAT_RESULTS;
const compatReport = {
  server: {
    enhanceMiddleware: middleware => (req, res, next) => {
      if (!req.url.startsWith('/compat-report')) {
        return middleware(req, res, next);
      }
      let body = '';
      req.on('data', c => (body += c));
      req.on('end', () => {
        if (body && results) {
          fs.appendFileSync(results, body.replace(/\n/g, ' ') + '\n');
        }
        res.end('ok');
      });
    },
  },
};

// COMPAT_UI selects the UI kit of this bundle (see babel.config.js). Each kit wraps the Metro config its own way.
const kit = process.env.COMPAT_UI || 'unistyles';

// LOOM_BENCH_STOCK=1 bundles stock react-native (the `stock` variant of scripts/build.sh).
let config = mergeConfig(getDefaultConfig(__dirname), compatReport);
// `react-native start` hands over a config function, `react-native bundle` an object: the kit's wrapping applies to either.
const withKit = resolved => {
  const loom = process.env.LOOM_BENCH_STOCK !== '1';
  if (kit === 'nativewind') {
    resolved = require('nativewind/metro').withNativewind(resolved, {input: './ui/nativewind.css', inlineRem: 16});
  } else if (kit === 'tamagui' && process.env.TAMAGUI_COMPILER === '1') {
    // Tamagui's compiler (Metro 0.84 to 0.87): flattens its components into React Native's `View` and `Text` at build time.
    resolved = require('@tamagui/metro-plugin').withTamagui(resolved, {
      components: ['tamagui'],
      config: './ui/tamagui.config.ts',
      disableExtraction: false,
    });
  } else if (kit === 'uniwind') {
    resolved = require('uniwind/metro').withUniwindConfig(resolved, {cssEntryFile: './ui/uniwind.css'});
  }
  // `compat-ui-screen` is the screen of the selected kit (none for the others), so a bundle never contains another kit.
  const previous = resolved.resolver.resolveRequest;
  resolved.resolver = {
    ...resolved.resolver,
    resolveRequest: (context, moduleName, platform) => {
      if (moduleName === 'compat-ui-screen') {
        const file = ['unistyles', 'nativewind', 'uniwind', 'tamagui'].includes(kit) ? `ui/${kit}.tsx` : 'ui/none.ts';
        return {type: 'sourceFile', filePath: path.resolve(__dirname, file)};
      }
      return (previous || context.resolveRequest)(context, moduleName, platform);
    },
  };
  resolved = getBundleModeMetroConfig(resolved);
  // Loom wraps last: it resolves React Native's own files itself, before the kit's resolver sees them.
  return loom ? withLoom(resolved, __dirname) : resolved;
};
module.exports = typeof config === 'function' ? async (...args) => withKit(await config(...args)) : withKit(config);
