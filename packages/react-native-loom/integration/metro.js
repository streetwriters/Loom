'use strict';

const path = require('path');
const {
  RUNTIME_FILES,
  babelPluginHash,
  prepareFlowIndex,
  prepareRowIndex,
  exportsSubpath,
  exportsAliases,
  retargetReactNativePath,
} = require('./shared');

/**
 * Development: folding needs the Babel plugin (`react-native-loom/babel`). Without it nothing folds, which is
 * correct but slower, so say so once. Reads the project's babel config as text; it cannot run it.
 */
function warnIfPluginMissing(projectRoot) {
  if (process.env.NODE_ENV === 'production' || process.env.LOOM_SKIP_PLUGIN_CHECK === '1') {
    return;
  }
  const fs = require('fs');
  for (const name of ['babel.config.js', 'babel.config.cjs', '.babelrc', '.babelrc.js', 'package.json']) {
    try {
      if (fs.readFileSync(path.join(projectRoot, name), 'utf8').includes('react-native-loom/babel')) {
        return;
      }
    } catch {
      // not there
    }
  }
  console.warn(
    "react-native-loom: the Babel plugin is not in this project's babel config, so views are not folded. " +
      "Add `plugins: ['react-native-loom/babel']` to babel.config.js.",
  );
}

/** Whether the app's Metro config has Worklets' Bundle Mode (its polyfill is in the serializer). */
function usesWorkletsBundleMode(config) {
  const names = config.serializer != null && Array.isArray(config.serializer.polyfillModuleNames) ? config.serializer.polyfillModuleNames : [];
  return names.some(name => typeof name === 'string' && name.includes('prepareBundleMode'));
}

/**
 * The folder Worklets' Bundle Mode writes a module per worklet into, or null: without Worklets, and from 0.15, whose
 * modules are inline (`metro:inline`) and which Metro resolves without a file.
 */
function workletFilesDir(projectRoot) {
  try {
    const manifest = require.resolve('react-native-worklets/package.json', {paths: [path.resolve(projectRoot)]});
    const [major, minor] = require(manifest).version.split('.').map(Number);
    return major === 0 && minor < 15 ? path.join(path.dirname(manifest), '.worklets') : null;
  } catch {
    return null;
  }
}

/**
 * Worklets' Bundle Mode writes `react-native-worklets/.worklets/<hash>.js` while Babel transforms a file, and Metro then
 * asks for the new file's SHA-1. A one-shot bundle (a release build) has no file watcher, so Metro never learns of it and
 * fails the first build after the folder was cleaned. The SHA-1 of a generated file is read from disk instead. The
 * Babel plugin does not create the folder, so it is created here. Returns 'empty' or 'files' for the folder, or '' when
 * Worklets writes no files: a cached transform of a file with worklets does not run the plugin, so it would point at
 * files an emptied folder no longer has, and `withLoom` gives the transforms a fresh cache key then.
 */
function allowGeneratedWorkletFiles(projectRoot) {
  const fs = require('fs');
  const workletsDir = workletFilesDir(projectRoot);
  if (workletsDir === null) {
    return '';
  }
  let generated = '';
  try {
    fs.mkdirSync(workletsDir, {recursive: true});
    generated = fs.readdirSync(workletsDir).length > 0 ? 'files' : 'empty';
  } catch {
    // A read-only install.
  }
  let DependencyGraph;
  try {
    const metroDir = path.dirname(require.resolve('metro/package.json', {paths: [path.resolve(projectRoot)]}));
    DependencyGraph = require(path.join(metroDir, 'src', 'node-haste', 'DependencyGraph.js')).default;
  } catch {
    return generated;
  }
  const proto = DependencyGraph != null ? DependencyGraph.prototype : null;
  if (proto == null || typeof proto.getOrComputeSha1 !== 'function' || proto.loomGeneratedWorkletFiles) {
    return generated;
  }
  const original = proto.getOrComputeSha1;
  const marker = `${path.sep}react-native-worklets${path.sep}.worklets${path.sep}`;
  proto.getOrComputeSha1 = async function (mixedPath) {
    try {
      return await original.call(this, mixedPath);
    } catch (error) {
      if (typeof mixedPath !== 'string' || !mixedPath.includes(marker)) {
        throw error;
      }
      let content;
      try {
        content = fs.readFileSync(mixedPath);
      } catch {
        throw error;
      }
      return {sha1: require('crypto').createHash('sha1').update(content).digest('hex'), content};
    }
  };
  proto.loomGeneratedWorkletFiles = true;
  return generated;
}

/**
 * Point every `react-native` / `react-native/...` import at the materialized
 * tree so JS overrides (e.g. LayoutAnimation.js) are what gets bundled.
 *
 *   // metro.config.js
 *   const {withLoom} = require('react-native-loom/integration/metro');
 *   module.exports = withLoom(mergeConfig(getDefaultConfig(__dirname), {...}), __dirname);
 */
/**
 * Options: `lazyImports` (default true) loads a module's imports on first use instead of with the module
 * (integration/babelTransformer.js); `withLoom(config, __dirname, {lazyImports: false})` turns it off.
 * `directImports` (default true) requires each React Native export an app or library reads from the module behind
 * it, so the bundle carries only the parts of React Native in use (lib/directImports.js); `{directImports: false}`
 * keeps React Native's index.
 */
function withLoom(config, projectRoot, options = {}) {
  // Metro also takes a config that is a function of its default config, sync or async, or a promise of one; a
  // wrapper (a dev tool's, a monorepo's) may return either. Loom applies to the config it resolves to.
  if (typeof config === 'function') {
    return async (...args) => withLoom(await config(...args), projectRoot, options);
  }
  if (config != null && typeof config.then === 'function') {
    return config.then(resolved => withLoom(resolved, projectRoot, options));
  }
  const lazyImports = options.lazyImports !== false;
  const directImports = options.directImports !== false;
  // The JS renderer is chosen when the app is bundled, Loom's by default: the other one resolves to an empty module, so
  // a bundle carries one renderer (see Libraries/Renderer/shims/ReactFabric.js).
  const jsRenderer = options.jsRenderer || process.env.LOOM_JS_RENDERER || require('../lib/jsRenderer').defaultJsRenderer(projectRoot);
  if (jsRenderer !== 'loom' && jsRenderer !== 'fabric') {
    throw new Error(`withLoom: "jsRenderer" must be "loom" or "fabric", got ${JSON.stringify(jsRenderer)}`);
  }
  // The transform workers read it: under React Native's own renderer the compiler leaves reads to the render.
  process.env.LOOM_JS_RENDERER = jsRenderer;
  warnIfPluginMissing(projectRoot);
  const workletsFiles = allowGeneratedWorkletFiles(projectRoot);
  const {materialize, materializedDir} = require('../lib/materialize');
  if (process.env.LOOM_SKIP_MATERIALIZE !== '1') {
    materialize({projectRoot, log: () => {}});
  }
  // Absolute: the rewritten module names go straight back into Metro, which
  // only treats them as paths (rather than package names) when they are rooted.
  const rnDir = path.resolve(materializedDir(projectRoot));
  const rendererDir = path.join(rnDir, 'Libraries', 'Renderer', 'loom') + path.sep;
  const fabricShim = path.join(rnDir, 'Libraries', 'Renderer', 'shims', 'ReactFabric.js');
  // The renderer's own react-reconciler (a package outside the app's root, so Metro must watch it).
  // Loom's patched copy (lib/reconcilerPatch.js), under the app's node_modules/.loom.
  const reconcilerRoot = require('fs').realpathSync(
    require('../lib/reconcilerPatch').patchedReconcilerDir(projectRoot, require('../lib/jsRenderer').resolveReconcilerDir()),
  );
  const reconcilerDir = () => reconcilerRoot;
  // scheduler as react-reconciler's own dependency: a strictly isolated install (Bun, pnpm) gives it only to its
  // dependents, so an app that does not depend on scheduler itself cannot resolve it from the materialized tree or
  // the patched reconciler, both outside those installs. Resolving from the installed reconciler finds its copy.
  const reconcilerSchedulerOrigin = path.join(require('fs').realpathSync(require('../lib/jsRenderer').resolveReconcilerDir()), 'index.js');
  const reconcilerSchedulerDir = (() => {
    try {
      return path.dirname(require('fs').realpathSync(require.resolve('scheduler/package.json', {paths: [path.dirname(reconcilerSchedulerOrigin)]})));
    } catch {
      return null;
    }
  })();
  // Loom's own package (real path, with a trailing separator).
  const loomRoot = require('fs').realpathSync(path.join(__dirname, '..')) + path.sep;
  const appReactDir = path.dirname(require.resolve('react/package.json', {paths: [projectRoot]}));
  // The JS renderer ships in every Loom build (`jsRenderer` only picks which one runs), so its React
  // requirement is checked whenever Loom is wired in.
  require('../lib/jsRenderer').assertAppReactVersion(
    JSON.parse(require('fs').readFileSync(path.join(appReactDir, 'package.json'), 'utf8')).version,
    appReactDir,
  );
  // Where Loom state flows across the app (babel/flowIndex.js): built here, once, before any file is transformed.
  // The transform workers inherit the variable and solve their own file against it.
  const flowIndex = prepareFlowIndex(projectRoot);
  const rowIndex = prepareRowIndex(projectRoot);
  // The app's own react-native package: where a plugin that does not redirect an import leaves it.
  const stockRnDirs = (() => {
    const dir = path.dirname(require.resolve('react-native/package.json', {paths: [projectRoot]}));
    return [dir + path.sep, require('fs').realpathSync(dir) + path.sep];
  })();
  // A file of React Native's own tree resolves as it does in stock React Native: a plugin wrapped inside `withLoom`
  // sees it at its path under `node_modules/react-native/`, by which plugins recognize React Native's files (a UI kit
  // that redirects the app's `react-native` imports leaves them alone, a styling library wraps the components it
  // imports). Only a redirect out of React Native is taken; anything else resolves in the materialized tree.
  // A file only Loom has is no file of React Native's: its imports are of Loom's own modules, whose Loom exports a
  // wrapper would not have.
  const loomOnly = new Map();
  const isLoomOnly = file => {
    let only = loomOnly.get(file);
    if (only === undefined) {
      only = !require('fs').existsSync(stockRnDirs[0] + file.slice(rnDir.length + 1));
      loomOnly.set(file, only);
    }
    return only;
  };
  const resolveInTree = (context, moduleName, platform) => {
    const own = context.resolveRequest(context, moduleName, platform);
    if (!upstream || !context.originModulePath.startsWith(rnDir + path.sep) || isLoomOnly(context.originModulePath)) {
      return own;
    }
    let seen;
    try {
      seen = upstream(
        {...context, originModulePath: stockRnDirs[0] + context.originModulePath.slice(rnDir.length + 1)},
        moduleName,
        platform,
      );
    } catch {
      return own;
    }
    return seen.type === 'sourceFile' &&
      !stockRnDirs.some(dir => seen.filePath.startsWith(dir)) &&
      !seen.filePath.startsWith(rnDir + path.sep)
      ? seen
      : own;
  };
  // JavaScript adapters (adapters/js.json) whose library is installed in a version they support: the block runtime loads them
  // (`react-native-loom/js-adapters`, written here) before its first folded render.
  const jsAdapters = require('../lib/jsAdapters').supportedJsAdapters(projectRoot);
  const jsAdaptersFile = path.join(path.dirname(rnDir), 'js-adapters.js');
  require('fs').writeFileSync(
    jsAdaptersFile,
    "'use strict';\n" +
      jsAdapters
        .map(a => `try {\n  require(${JSON.stringify(a.file)});\n} catch (error) {\n  console.warn('Loom: the ${a.package} adapter did not load: ' + error.message);\n}\n`)
        .join(''),
  );
  const adaptersDir = path.join(loomRoot, 'adapters') + path.sep;
  const upstream = config.resolver && config.resolver.resolveRequest;
  const serializer = config.serializer || {};
  const upstreamGetPolyfills = serializer.getPolyfills;
  const upstreamRunBeforeMainModule = serializer.getModulesRunBeforeMainModule;
  const launchModules = require.resolve('./launchModules');
  const featurePackages = require('../lib/featurePackages');
  const installed = featurePackages.discover(projectRoot, null);
  const setupFile = featurePackages.writeSetup(installed, path.dirname(rnDir));
  const packageRoots = [loomRoot, ...installed.map(feature => feature.dir + path.sep)];
  const serializerHooks = {
    // Loom's launch-module polyfill (launchModules.js) wraps Metro's `define`, so it comes after the others, once even
    // when withLoom wraps the same config twice.
    getPolyfills: options => [
      ...(upstreamGetPolyfills ? upstreamGetPolyfills.call(serializer, options) : []).filter(p => p !== launchModules),
      launchModules,
    ],
    getModulesRunBeforeMainModule: entryPoint =>
      (upstreamRunBeforeMainModule ? upstreamRunBeforeMainModule.call(serializer, entryPoint) : []).map(modulePath =>
        retargetReactNativePath(modulePath, rnDir),
      ),
  };
  // Expo's export serializer keeps the serializer object of the config it was set up on and reads the hooks from
  // it, not from the config Metro is given: on a copy alone, an exported bundle skips every module that runs before
  // main (their paths are still under node_modules/react-native), setup-env included. So the hooks go on that object,
  // and the returned config keeps it.
  Object.assign(serializer, serializerHooks);
  const transformer = config.transformer || {};
  // The transform workers inherit these, as they do LOOM_FLOW_DIR.
  process.env.LOOM_UPSTREAM_BABEL_TRANSFORMER =
    transformer.babelTransformerPath || require.resolve('@react-native/metro-babel-transformer', {paths: [projectRoot]});
  process.env.LOOM_LAZY_IMPORTS = lazyImports ? '1' : '0';
  process.env.LOOM_EAGER_IMPORT_DIRS = [rendererDir, reconcilerRoot + path.sep].join(path.delimiter);
  const direct = directImports ? prepareDirectImports(rnDir, upstream) : null;
  // Optional features (lib/features.js): the modules of each one the app is built without resolve to stand-ins.
  const features = require('../lib/features').read(projectRoot);
  process.env.LOOM_PROJECT_ROOT = path.resolve(projectRoot);
  const standIns = new Map(
    Object.entries(require('../lib/features').standIns(features)).map(([from, to]) => [path.join(rnDir, from), path.join(rnDir, to)]),
  );
  const standInDir = path.join(rnDir, require('../lib/features').OFF);
  const workletsDir = generatedWorkletsDir(projectRoot);
  process.env.LOOM_DIRECT_IMPORTS = direct !== null ? direct.file : '';

  function resolveLoom(context, moduleName, platform) {
    if (platform === 'web') {
      return (upstream || context.resolveRequest)(context, moduleName, platform);
    }
    const fromRenderer = context.originModulePath.startsWith(rendererDir);
    if (direct !== null && moduleName.startsWith(DIRECT_MARKER)) {
      const subpath = moduleName.slice(DIRECT_MARKER.length + 'react-native/'.length);
      // A plugin that redirects the app's `react-native` (a UI kit) still sees each read: it goes through a shim
      // that reads the export from what `react-native` resolves to for the app.
      if (upstream) {
        // From the app for Loom's packages: a linked one has no react-native next to it.
        const linked = packageRoots.some(root => context.originModulePath.startsWith(root));
        const seen = upstream(linked ? {...context, originModulePath: path.join(projectRoot, 'index.js')} : context, 'react-native', platform);
        if (seen.type === 'sourceFile' && !stockRnDirs.some(dir => seen.filePath.startsWith(dir)) && !seen.filePath.startsWith(rnDir + path.sep)) {
          return {type: 'sourceFile', filePath: direct.shim(subpath)};
        }
      }
      return context.resolveRequest(context, rnDir + exportsSubpath(rnDir, '/' + subpath), platform);
    }
    if (direct !== null && moduleName === 'react-native' && context.originModulePath.startsWith(direct.shimDir)) {
      return (upstream || context.resolveRequest)({...context, originModulePath: path.join(projectRoot, 'index.js')}, moduleName, platform);
    }
    if (context.originModulePath === fabricShim) {
      const fabric = moduleName === '../implementations/ReactFabric-prod' || moduleName === '../implementations/ReactFabric-dev';
      if (jsRenderer === 'loom' ? fabric : moduleName === '../loom/LoomRenderer') {
        return {type: 'sourceFile', filePath: path.join(rendererDir, 'LoomUnused.js')};
      }
    }
    if (jsRenderer === 'fabric' && moduleName.endsWith('/LoomJsRendererChoice') && context.originModulePath.startsWith(rnDir + path.sep)) {
      return {type: 'sourceFile', filePath: path.join(rendererDir, 'LoomUnused.js')};
    }
    const resolve = context.originModulePath.startsWith(rnDir + path.sep) ? resolveInTree : upstream || context.resolveRequest;
    if (fromRenderer && (moduleName === 'react-reconciler' || moduleName.startsWith('react-reconciler/'))) {
      return resolve(context, reconcilerDir() + moduleName.slice('react-reconciler'.length), platform);
    }
    // Exactly one React: the reconciler gets the app's `react`, not whichever copy sits next to it.
    if (
      (moduleName === 'react' || moduleName.startsWith('react/')) &&
      context.originModulePath.startsWith(reconcilerDir() + path.sep)
    ) {
      const resolved = resolve({...context, originModulePath: path.join(projectRoot, 'index.js')}, moduleName, platform);
      if (resolved.type === 'sourceFile' && !resolved.filePath.startsWith(appReactDir + path.sep)) {
        throw new Error(`Loom's JS renderer must use the app's react (${appReactDir}), but "${moduleName}" resolved to ${resolved.filePath}.`);
      }
      return resolved;
    }
    if (
      moduleName === 'scheduler' &&
      (context.originModulePath.startsWith(rnDir + path.sep) || context.originModulePath.startsWith(reconcilerDir() + path.sep))
    ) {
      // The app's own scheduler, as for react: Metro does not look next to the reconciler, nor next to React Native
      // for the materialized tree. The renderer itself orders its bound commits behind React's queued render with it
      // (LoomBind.js), so every copy of the tree and the reconciler must get the same module.
      let resolved;
      try {
        resolved = resolve({...context, originModulePath: path.join(projectRoot, 'index.js')}, moduleName, platform);
      } catch (error) {
        if (reconcilerSchedulerDir === null) {
          throw error;
        }
        resolved = resolve({...context, originModulePath: reconcilerSchedulerOrigin}, moduleName, platform);
      }
      if (resolved.type === 'sourceFile' && !resolved.filePath.endsWith('index.native.js')) {
        throw new Error(`Loom's JS renderer needs scheduler's native runtime (index.native.js), but it resolved to ${resolved.filePath}.`);
      }
      return resolved;
    }
    if (moduleName === 'react-native-loom/packages-setup') {
      return {type: 'sourceFile', filePath: setupFile};
    }
    if (moduleName === 'react-native-loom/js-adapters') {
      return {type: 'sourceFile', filePath: jsAdaptersFile};
    }
    // Loom's runtime/*.js stand for modules of the materialized tree: the compiler's output requires them by package
    // name, Loom's entry files by relative path. They resolve to the modules themselves, so app code and Loom's
    // entry never carry a deep `react-native/...` import, and the stock fallbacks in runtime/ are not bundled.
    const runtimeName = moduleName.startsWith('react-native-loom/runtime/')
      ? moduleName.slice('react-native-loom/runtime/'.length)
      : moduleName.startsWith('./runtime/') && context.originModulePath.startsWith(loomRoot)
        ? moduleName.slice('./runtime/'.length)
        : null;
    if (runtimeName !== null && RUNTIME_FILES[runtimeName] !== undefined) {
      return {type: 'sourceFile', filePath: path.join(rnDir, RUNTIME_FILES[runtimeName])};
    }
    // W1: every element goes through the Loom JSX runtime (which forwards to the real one).
    if (
      (moduleName === 'react/jsx-runtime' || moduleName === 'react/jsx-dev-runtime') &&
      !context.originModulePath.startsWith(rendererDir) &&
      !context.originModulePath.startsWith(reconcilerDir() + path.sep)
    ) {
      return {type: 'sourceFile', filePath: path.join(rendererDir, 'LoomJsxRuntime.js')};
    }
    if (moduleName === 'react-native' || moduleName.startsWith('react-native/')) {
      const rest = moduleName.slice('react-native'.length);
      if (rest === '/Libraries/Renderer/shims/ReactNative' && !require('fs').existsSync(path.join(rnDir, 'Libraries/Renderer/shims/ReactNative.js'))) {
        // Older Reanimated (3.x, often a dependency of a navigation library) still imports a shim React Native removed.
        const marker = path.sep + 'node_modules' + path.sep;
        const at = context.originModulePath.lastIndexOf(marker);
        const owner =
          at === -1 ? context.originModulePath : /^(@[^/\\]+[/\\][^/\\]+|[^/\\]+)/.exec(context.originModulePath.slice(at + marker.length))[1];
        throw new Error(
          `Loom: ${owner} imports react-native${rest}, which this React Native no longer has. That package does not support ` +
            `this React Native: use a version of it that does (for react-native-reanimated, 4.x), or find what depends on it with \`npm ls ${owner}\`.`,
        );
      }
      // A plugin wrapped inside `withLoom` (a UI kit that swaps the app's `react-native` import for its own components)
      // decides on the name the app wrote: it keeps what it redirects, and anything it leaves at React Native's own
      // files goes to the materialized tree.
      if (resolve !== context.resolveRequest) {
        const seen = resolve(context, moduleName, platform);
        if (seen.type === 'sourceFile' && !stockRnDirs.some(dir => seen.filePath.startsWith(dir))) {
          return seen;
        }
      }
      return resolve(context, rest ? rnDir + exportsSubpath(rnDir, rest) : rnDir, platform);
    }
    // An adapter imports files of the library it adapts, which the library's `exports` would hide.
    if (context.originModulePath.startsWith(adaptersDir) && !moduleName.startsWith('.') && !path.isAbsolute(moduleName)) {
      return resolve({...context, originModulePath: path.join(projectRoot, 'index.js'), unstable_enablePackageExports: false}, moduleName, platform);
    }
    // Loom's files and its packages' take their dependencies (react, ...) from the app, as an installed package does:
    // a linked one (a workspace, `file:`) has none next to it, or a second copy.
    if (packageRoots.some(root => context.originModulePath.startsWith(root)) && !moduleName.startsWith('.') && !path.isAbsolute(moduleName)) {
      return resolve({...context, originModulePath: path.join(projectRoot, 'index.js')}, moduleName, platform);
    }
    return resolve(context, moduleName, platform);
  }

  return withDevtoolsPanel({
    ...config,
    // Metro's transform cache keys on the Babel config, not on the plugins' sources: a new Loom compiler must not
    // reuse a module compiled by the old one (a row the old one could not mark stays a React row).
    // The flow hash covers what one file's output can take from others: a changed flow compiles everything again.
    cacheVersion: [config.cacheVersion || '', 'loom-babel-' + babelPluginHash(), flowIndex !== null ? 'loom-flow-' + flowIndex.hash : '', rowIndex !== null ? 'loom-rows-' + rowIndex.hash : '', 'loom-lazy-' + lazyImports, 'loom-js-' + jsRenderer, workletsFiles === 'empty' && usesWorkletsBundleMode(config) ? 'loom-worklets-' + Date.now() : '', 'loom-features-' + process.env.LOOM_FEATURES + (features.enableReleaseTooling ? '+tooling' : ''), direct !== null ? 'loom-direct-' + direct.hash : ''].join(':'),
    transformer: {
      ...transformer,
      babelTransformerPath: require.resolve('./babelTransformer'),
      getTransformOptions: withRendererRequiresKept(transformer.getTransformOptions, rendererDir),
    },
    resolver: {
      ...config.resolver,
      ...(workletsDir !== null ? {unstable_allowVirtualModules: true} : null),
      resolveRequest(context, moduleName, platform) {
        const resolved = resolveLoom(context, moduleName, platform);
        // react-native-worklets (bundle mode) writes a worklet's module while it transforms the file that uses it,
        // after Metro listed the project's files: Metro could not hash it (`Failed to get the SHA-1`) until a later
        // run found it on disk. Read as a virtual module, its contents come with the resolution.
        if (workletsDir !== null && resolved.type === 'sourceFile' && workletsDir.some(dir => resolved.filePath.startsWith(dir))) {
          return {type: 'virtualModule', virtualPath: resolved.filePath, source: require('fs').readFileSync(resolved.filePath)};
        }
        if (standIns.size > 0 && resolved.type === 'sourceFile' && !context.originModulePath.startsWith(standInDir)) {
          const standIn = standIns.get(resolved.filePath);
          if (standIn !== undefined) {
            return {type: 'sourceFile', filePath: standIn};
          }
        }
        return resolved;
      },
    },
    serializer,
    // Loom and its packages too: linked into an app (a workspace, `file:`), they live outside the app's folders.
    watchFolders: [...(config.watchFolders || []), rnDir, reconcilerRoot, ...packageRoots.map(root => root.slice(0, -1)), ...(reconcilerSchedulerDir ? [reconcilerSchedulerDir] : [])],
  }, projectRoot);
}

/**
 * Inline requires stay on for the app, but not inside the renderer's own modules. They all load with the first
 * render anyway, and the renderer calls across them per node: inlined, each use of an imported name is a
 * `require()` call (8-12% of the renderer's JS time on a low-end phone). Metro's per-file `blockList` keeps
 * their top-level requires as written; every other module is transformed as before.
 */
function withRendererRequiresKept(upstream, rendererDir) {
  return async (...args) => {
    const options = upstream ? await upstream(...args) : {};
    const transform = (options && options.transform) || {};
    if (!transform.inlineRequires) {
      return options;
    }
    const fs = require('fs');
    const blockList = {...(typeof transform.inlineRequires === 'object' ? transform.inlineRequires.blockList : null)};
    const dirs = new Set([rendererDir]);
    try {
      dirs.add(fs.realpathSync(rendererDir) + path.sep);
    } catch {
      // not materialized yet: the plain path is all there is
    }
    for (const dir of dirs) {
      let names = [];
      try {
        names = fs.readdirSync(dir);
      } catch {
        continue;
      }
      for (const name of names) {
        if (name.endsWith('.js')) {
          blockList[dir + name] = true;
        }
      }
    }
    return {...options, transform: {...transform, inlineRequires: {blockList}}};
  };
}

/**
 * The Loom panel in React Native DevTools (signals, renders, snapshots, renderer) is a Rozenite plugin this
 * package ships (`dist/rozenite.json`). When the app has `@rozenite/metro` installed, the dev server hosts
 * it with no other setup. Development servers only: a bundling command, a production NODE_ENV or
 * `LOOM_DEVTOOLS=0` leave the config as it is. Without the package this returns `config` unchanged.
 */
function withDevtoolsPanel(config, projectRoot) {
  const command = process.argv[2];
  if (
    process.env.LOOM_DEVTOOLS === '0' ||
    process.env.NODE_ENV === 'production' ||
    command !== 'start'
  ) {
    // Only `react-native start` serves the panel; a bundling command, a test or another tool gets the plain
    // (synchronous) config, because Rozenite's wrapper returns a promise.
    return config;
  }
  let rozenite;
  try {
    rozenite = require(require.resolve('@rozenite/metro', {paths: [projectRoot]}));
  } catch {
    return config;
  }
  // Metro takes a config that is an async function. Another plugin that wraps this result with an object
  // merge should call `withLoom` last, or set LOOM_DEVTOOLS=0.
  return rozenite.withRozenite(config, {enabled: true});
}

const DIRECT_MARKER = require('../lib/directImports').MARKER;

/** `workletFilesDir` (as found and real, with trailing separators), when the app has it and Metro can read it as virtual modules. */
function generatedWorkletsDir(projectRoot) {
  const dir = workletFilesDir(projectRoot);
  if (dir === null) {
    return null;
  }
  try {
    const metro = path.dirname(require.resolve('metro/package.json', {paths: [projectRoot]}));
    if (typeof require(path.join(metro, 'src', 'lib', 'modulePath')).deriveVirtualModulePath !== 'function') {
      return null;
    }
    // The Babel plugin writes there without creating it.
    require('fs').mkdirSync(dir, {recursive: true});
    return [dir, require('fs').realpathSync(dir)].map(name => name + path.sep);
  } catch {
    return null;
  }
}

/**
 * The map for direct imports (lib/directImports.js), under the app's node_modules/.loom. With a resolver of the app's
 * own (`upstream`), `shim(subpath)` writes a module that reads the subpath's exports from the app's `react-native`.
 */
function prepareDirectImports(rnDir, upstream) {
  const fs = require('fs');
  const outDir = path.dirname(rnDir);
  const {file, map, hash} = require('../lib/directImports').writeMap(rnDir, outDir);
  const shimDir = path.join(outDir, 'direct-shims') + path.sep;
  const shim = subpath => {
    const names = Object.entries(map['react-native']).filter(([, [sub]]) => sub === subpath);
    const whole = names.find(([, [, member]]) => member === null);
    const body = whole
      ? `module.exports = require('react-native').${whole[0]};\n`
      : `const app = require('react-native');\nmodule.exports = {${names.map(([name, [, member]]) => `get ${member}() { return app.${name}; }`).join(', ')}};\n`;
    const target = path.join(shimDir, subpath + '.js');
    if (!fs.existsSync(target) || fs.readFileSync(target, 'utf8') !== body) {
      fs.mkdirSync(path.dirname(target), {recursive: true});
      fs.writeFileSync(target, body);
    }
    return target;
  };
  return {file, hash: hash + (upstream ? '-shim' : ''), shimDir, shim};
}

function exportsSubpath(packageDir, rest) {
  let exportsMap;
  try {
    exportsMap = JSON.parse(
      require('fs').readFileSync(path.join(packageDir, 'package.json'), 'utf8'),
    ).exports;
  } catch {
    return rest;
  }
  const target = pickCondition(exportsMap && exportsMap['.' + rest]);
  return target && target.startsWith('./') ? target.slice(1) : rest;
}

/**
 * The literal `exports` subpaths of a package that point at another file, as `[subpath, target]` with the target's
 * leading slash: `['asset-registry', '/src/asset-registry.js']`, not `Libraries/*` or a type declaration.
 */
function exportsAliases(packageDir) {
  let exportsMap;
  try {
    exportsMap = JSON.parse(require('fs').readFileSync(path.join(packageDir, 'package.json'), 'utf8')).exports;
  } catch {
    return [];
  }
  if (!exportsMap || typeof exportsMap !== 'object') {
    return [];
  }
  const aliases = [];
  for (const [key, value] of Object.entries(exportsMap)) {
    const target = key.startsWith('./') && !key.includes('*') ? pickCondition(value) : null;
    if (target && target.startsWith('./') && !target.endsWith('.d.ts') && target !== key) {
      aliases.push([key.slice(2), target.slice(1)]);
    }
  }
  return aliases;
}

/** The first usable target of an `exports` entry (string / array / conditions). */
function pickCondition(value) {
  if (typeof value === 'string') {
    return value;
  }
  if (Array.isArray(value)) {
    for (const entry of value) {
      const picked = pickCondition(entry);
      if (picked) {
        return picked;
      }
    }
    return null;
  }
  return {file, hash: hash + (upstream ? '-shim' : ''), shimDir, shim};
}

/** The materialized tree, relative to a `node_modules` directory. */
const MATERIALIZED_RELATIVE = '.loom/react-native';

function loadJestPreset(projectRoot) {
  try {
    return require(require.resolve('@react-native/jest-preset', {paths: [projectRoot]}));
  } catch {
    return {};
  }
}

/**
 * Jest: `moduleNameMapper: loomJestModuleNameMapper(__dirname)`
 *
 * Jest *replaces* a preset's `moduleNameMapper` with the project's own, so this
 * returns the mappings `@react-native/jest-preset` would have contributed -
 * including aliases such as `react-native/setup-env`, which the generic subpath
 * mapping cannot resolve because it resolves subpaths as literal paths - with
 * every react-native path retargeted at the materialized tree.
 */
function loomJestModuleNameMapper(projectRoot) {
  const {materializedDir} = require('../lib/materialize');
  const rnDir = materializedDir(projectRoot);
  const mapper = {};
  // react-native's `exports` aliases (`react-native/asset-registry` -> `src/asset-registry.js`) come first: the
  // preset maps only some of them, and its catch-all below resolves the rest as literal paths, which do not exist.
  for (const [subpath, target] of exportsAliases(rnDir)) {
    mapper[`^react-native/${subpath.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}$`] = rnDir + target;
  }

  let upstreamRnDir;
  try {
    upstreamRnDir = path.dirname(require.resolve('react-native', {paths: [projectRoot]}));
  } catch {}

  const presetMapper = loadJestPreset(projectRoot).moduleNameMapper || {};
  for (const [pattern, target] of Object.entries(presetMapper)) {
    mapper[pattern] =
      upstreamRnDir && typeof target === 'string' && target.startsWith(upstreamRnDir)
        ? rnDir + target.slice(upstreamRnDir.length)
        : target;
  }
  // Fallbacks, in case the preset stops mapping the package itself.
  mapper['^react-native$'] = rnDir;
  mapper['^react-native/(.*)$'] = `${rnDir}/$1`;
  return mapper;
}

/**
 * Jest: spread this into the config next to the preset.
 *
 *   const {loomJestConfig} = require('react-native-loom/integration/metro');
 *   module.exports = {preset: '@react-native/jest-preset', ...loomJestConfig(__dirname)};
 *
 * Two preset options have to change for a materialized tree:
 *  - `moduleNameMapper`, see above;
 *  - `transformIgnorePatterns`, whose preset value exempts
 *    `node_modules/react-native` from the "ignore node_modules" rule but not
 *    `node_modules/.loom/react-native`, which would leave React Native's Flow
 *    sources untransformed.
 */
function loomJestConfig(projectRoot) {
  const preset = loadJestPreset(projectRoot);
  const exemption = MATERIALIZED_RELATIVE.replace(/\./g, '\\.');
  const patterns =
    preset.transformIgnorePatterns && preset.transformIgnorePatterns.length
      ? preset.transformIgnorePatterns
      : ['node_modules/(?!((jest-)?react-native|@react-native(-community)?)/)'];

  return {
    moduleNameMapper: loomJestModuleNameMapper(projectRoot),
    transformIgnorePatterns: patterns.map(pattern =>
      pattern.includes('node_modules/(?!')
        ? pattern.replace('node_modules/(?!', `node_modules/(?!${exemption}|`)
        : pattern,
    ),
  };
}

module.exports = {withLoom, loomJestConfig, loomJestModuleNameMapper};
