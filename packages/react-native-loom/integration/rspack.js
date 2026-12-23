'use strict';

/**
 * Loom for Rspack and Re.Pack. The same call as Metro's:
 *
 *   // rspack.config.mjs
 *   import withLoom from 'react-native-loom/integration/rspack';
 *   export default withLoom(Repack.defineRspackConfig(env => ({...})), import.meta.dirname);
 *
 * It materializes node_modules/.loom/react-native and points `react-native` at it (Re.Pack places its entries, polyfills
 * and asset registry from `resolve.alias['react-native']`), then adds what the Metro integration (integration/metro.js)
 * does for a bundle:
 *  - a `pre` loader that runs `react-native-loom/babel` on the app's and its libraries' source before the app's own
 *    loaders (so folding, signals and cell bindings work whatever compiles the rest: SWC, OXC, Babel);
 *  - direct imports, lazy imports (Re.Pack's `lazyImports` of its Babel/SWC loader), the JS renderer choice, the
 *    feature stand-ins and the one `react`, `scheduler` and `react-reconciler` of the renderer.
 * Options are Metro's: `lazyImports`, `directImports`, `jsRenderer`; and `babel`, the options of `react-native-loom/babel`.
 */
const fs = require('fs');
const path = require('path');
const {RUNTIME_FILES, babelPluginHash, prepareFlowIndex, prepareRowIndex, exportsSubpath, exportsAliases} = require('./shared');

const NAME = 'LoomRspackPlugin';
const SOURCE = /\.[cm]?[jt]sx?$/;
const DIRECT_MARKER = require('../lib/directImports').MARKER;

/** Everything `withLoom` computes once per project: the materialized tree and the files the resolver maps to. */
function prepare(projectRoot, options) {
  const lazyImports = options.lazyImports !== false;
  const directImports = options.directImports !== false;
  const jsRenderer = options.jsRenderer || process.env.LOOM_JS_RENDERER || require('../lib/jsRenderer').defaultJsRenderer(projectRoot);
  if (jsRenderer !== 'loom' && jsRenderer !== 'fabric') {
    throw new Error(`withLoom: "jsRenderer" must be "loom" or "fabric", got ${JSON.stringify(jsRenderer)}`);
  }
  process.env.LOOM_JS_RENDERER = jsRenderer;
  const root = path.resolve(projectRoot);
  const {materialize, materializedDir} = require('../lib/materialize');
  if (process.env.LOOM_SKIP_MATERIALIZE !== '1') {
    materialize({projectRoot: root, log: () => {}});
  }
  const rnDir = path.resolve(materializedDir(root));
  const rendererDir = path.join(rnDir, 'Libraries', 'Renderer', 'loom') + path.sep;
  const fabricShim = path.join(rnDir, 'Libraries', 'Renderer', 'shims', 'ReactFabric.js');
  const unused = path.join(rendererDir, 'LoomUnused.js');
  const jsRendererLib = require('../lib/jsRenderer');
  const reconcilerSource = fs.realpathSync(jsRendererLib.resolveReconcilerDir());
  const reconcilerRoot = fs.realpathSync(require('../lib/reconcilerPatch').patchedReconcilerDir(root, jsRendererLib.resolveReconcilerDir()));
  const loomRoot = fs.realpathSync(path.join(__dirname, '..')) + path.sep;
  const featurePackages = require('../lib/featurePackages');
  const installed = featurePackages.discover(root, null);
  const appReactDir = path.dirname(require.resolve('react/package.json', {paths: [root]}));
  jsRendererLib.assertAppReactVersion(JSON.parse(fs.readFileSync(path.join(appReactDir, 'package.json'), 'utf8')).version, appReactDir);
  // scheduler as the app has it; a strictly isolated install (pnpm, Bun) may give it only to react-reconciler.
  const schedulerContext = (() => {
    try {
      require.resolve('scheduler/package.json', {paths: [root]});
      return root;
    } catch {
      return path.dirname(path.join(reconcilerSource, 'index.js'));
    }
  })();
  const flowIndex = prepareFlowIndex(root);
  const rowIndex = prepareRowIndex(root);
  const stockRnDirs = (() => {
    const dir = path.dirname(require.resolve('react-native/package.json', {paths: [root]}));
    return [...new Set([dir + path.sep, fs.realpathSync(dir) + path.sep])];
  })();
  const jsAdapters = require('../lib/jsAdapters').supportedJsAdapters(root);
  const jsAdaptersFile = path.join(path.dirname(rnDir), 'js-adapters.js');
  fs.writeFileSync(
    jsAdaptersFile,
    "'use strict';\n" +
      jsAdapters
        .map(a => `try {\n  require(${JSON.stringify(a.file)});\n} catch (error) {\n  console.warn('Loom: the ${a.package} adapter did not load: ' + error.message);\n}\n`)
        .join(''),
  );
  const features = require('../lib/features').read(root);
  const standIns = new Map(
    Object.entries(require('../lib/features').standIns(features)).map(([from, to]) => [path.join(rnDir, from), path.join(rnDir, to)]),
  );
  const standInDir = path.join(rnDir, require('../lib/features').OFF);
  process.env.LOOM_PROJECT_ROOT = root;
  const direct = directImports ? require('../lib/directImports').writeMap(rnDir, path.dirname(rnDir)) : null;
  const env = {
    LOOM_PROJECT_ROOT: root,
    LOOM_FEATURES: process.env.LOOM_FEATURES || '',
    LOOM_FLOW_DIR: process.env.LOOM_FLOW_DIR || '',
    LOOM_ROWS_FILE: process.env.LOOM_ROWS_FILE || '',
    LOOM_JS_RENDERER: jsRenderer,
  };
  const settings = [
    'loom-babel-' + babelPluginHash(),
    'loom-js-' + jsRenderer,
    flowIndex !== null ? 'loom-flow-' + flowIndex.hash : '',
    rowIndex !== null ? 'loom-rows-' + rowIndex.hash : '',
    'loom-features-' + process.env.LOOM_FEATURES + (features.enableReleaseTooling ? '+tooling' : ''),
    direct !== null ? 'loom-direct-' + direct.hash : '',
    'loom-renderer-' + jsRenderer,
  ].join(':');
  return {
    root,
    lazyImports,
    jsRenderer,
    rnDir,
    rendererDir,
    fabricShim,
    unused,
    reconcilerRoot,
    reconcilerSource,
    schedulerContext,
    loomRoot,
    packageRoots: [loomRoot, ...installed.map(feature => feature.dir + path.sep)],
    setupFile: featurePackages.writeSetup(installed, path.dirname(rnDir)),
    adaptersDir: path.join(loomRoot, 'adapters') + path.sep,
    appReactDir,
    stockRnDirs,
    jsAdaptersFile,
    standIns,
    standInDir,
    direct,
    env,
    settings,
    babel: {listBind: features.has('lists'), paint: features.has('paint'), ...options.babel},
  };
}

/** Whether a rule condition (RegExp, string prefix, function, array, `{and|or|not}`) holds for a path; null if unknown. */
function matches(condition, file) {
  if (condition == null) {
    return null;
  }
  if (condition instanceof RegExp) {
    return condition.test(file);
  }
  if (typeof condition === 'string') {
    return file.startsWith(condition);
  }
  if (typeof condition === 'function') {
    try {
      return Boolean(condition(file));
    } catch {
      return null;
    }
  }
  if (Array.isArray(condition)) {
    let unknown = false;
    for (const entry of condition) {
      const result = matches(entry, file);
      if (result === true) {
        return true;
      }
      unknown = unknown || result === null;
    }
    return unknown ? null : false;
  }
  if (typeof condition === 'object') {
    if (condition.and) {
      const results = condition.and.map(entry => matches(entry, file));
      return results.includes(false) ? false : results.includes(null) ? null : true;
    }
    if (condition.or) {
      return matches(condition.or, file);
    }
    if (condition.not) {
      const result = matches(condition.not, file);
      return result === null ? null : !result;
    }
  }
  return null;
}

/**
 * The materialized tree stands where `node_modules/react-native` stood, so a rule that matched React Native's files by
 * path (a Flow transform for `node_modules/react-native/`, an `exclude` of the packages Babel compiles) has to match the
 * tree too. The tree's directory is added to each `include` or `exclude` that holds for React Native's own file and
 * not for the tree's.
 */
function retargetRules(rules, stockFile, materializedFile, rnDir) {
  for (const rule of rules) {
    if (rule == null || typeof rule !== 'object') {
      continue;
    }
    for (const key of ['include', 'exclude']) {
      if (rule[key] !== undefined && matches(rule[key], stockFile) === true && matches(rule[key], materializedFile) === false) {
        rule[key] = [...(Array.isArray(rule[key]) ? rule[key] : [rule[key]]), rnDir];
      }
    }
    if (Array.isArray(rule.oneOf)) {
      retargetRules(rule.oneOf, stockFile, materializedFile, rnDir);
    }
    if (Array.isArray(rule.rules)) {
      retargetRules(rule.rules, stockFile, materializedFile, rnDir);
    }
  }
}

/** Calls `visit(useEntry)` on every loader entry of the rules, as `{loader, options}` objects. */
function eachLoader(rules, visit) {
  for (const rule of rules) {
    if (rule == null || typeof rule !== 'object') {
      continue;
    }
    for (const key of ['use', 'loader']) {
      const entries = key === 'use' ? (Array.isArray(rule.use) ? rule.use : rule.use != null ? [rule.use] : []) : rule.loader != null ? [rule] : [];
      for (const entry of entries) {
        if (entry != null && typeof entry === 'object' && typeof entry.loader === 'string') {
          visit(entry);
        }
      }
    }
    for (const nested of [rule.oneOf, rule.rules]) {
      if (Array.isArray(nested)) {
        eachLoader(nested, visit);
      }
    }
  }
}

/** The exact `exports` subpaths of React Native (`react-native/setup-env`, ...) as alias entries into the tree. */
function exportsAliasEntries(rnDir) {
  const aliases = {};
  for (const [subpath, target] of exportsAliases(rnDir)) {
    aliases[`react-native/${subpath}$`] = rnDir + target;
  }
  return aliases;
}

class LoomRspackPlugin {
  constructor(loom) {
    this.loom = loom;
  }

  apply(compiler) {
    const loom = this.loom;
    const {rnDir} = loom;
    const platform = compiler.options.name;
    compiler.options.module.rules.unshift({
      test: SOURCE,
      enforce: 'pre',
      use: [
        {
          loader: require.resolve('./rspackLoader'),
          parallel: true,
          options: {
            projectRoot: loom.root,
            platform,
            babel: loom.babel,
            directImportsFile: loom.direct !== null ? loom.direct.file : null,
            env: loom.env,
            settings: loom.settings,
          },
        },
      ],
    });
    compiler.hooks.normalModuleFactory.tap(NAME, factory => {
      factory.hooks.beforeResolve.tap(NAME, data => {
        redirect(loom, data);
      });
      factory.hooks.afterResolve.tap(NAME, data => {
        settle(loom, data);
      });
    });
  }
}

/** Where a request goes under Loom: the same decisions as the Metro resolver (integration/metro.js). */
function redirect(loom, data) {
  const request = data.request;
  const issuer = (data.contextInfo && data.contextInfo.issuer) || '';
  const from = issuer !== '' ? issuer : path.join(data.context, 'x');
  const {rnDir, rendererDir, root} = loom;
  if (request.startsWith(DIRECT_MARKER)) {
    const subpath = request.slice(DIRECT_MARKER.length + 'react-native/'.length);
    data.request = rnDir + exportsSubpath(rnDir, '/' + subpath);
    return;
  }
  if (from === loom.fabricShim) {
    const fabric = request === '../implementations/ReactFabric-prod' || request === '../implementations/ReactFabric-dev';
    if (loom.jsRenderer === 'loom' ? fabric : request === '../loom/LoomRenderer') {
      data.request = loom.unused;
      return;
    }
  }
  if (loom.jsRenderer === 'fabric' && request.endsWith('/LoomJsRendererChoice') && from.startsWith(rnDir + path.sep)) {
    data.request = loom.unused;
    return;
  }
  const fromReconciler = from.startsWith(loom.reconcilerRoot + path.sep);
  if (from.startsWith(rendererDir) && (request === 'react-reconciler' || request.startsWith('react-reconciler/'))) {
    data.request = loom.reconcilerRoot + request.slice('react-reconciler'.length);
    return;
  }
  // Exactly one React: the reconciler gets the app's `react`, not whichever copy sits next to it.
  if ((request === 'react' || request.startsWith('react/')) && fromReconciler) {
    data.context = root;
    return;
  }
  if (request === 'scheduler' && (from.startsWith(rnDir + path.sep) || fromReconciler)) {
    data.context = loom.schedulerContext;
    return;
  }
  if (request === 'react-native-loom/packages-setup') {
    data.request = loom.setupFile;
    return;
  }
  if (request === 'react-native-loom/js-adapters') {
    data.request = loom.jsAdaptersFile;
    return;
  }
  const runtimeName = request.startsWith('react-native-loom/runtime/')
    ? request.slice('react-native-loom/runtime/'.length)
    : request.startsWith('./runtime/') && from.startsWith(loom.loomRoot)
      ? request.slice('./runtime/'.length)
      : null;
  if (runtimeName !== null && RUNTIME_FILES[runtimeName] !== undefined) {
    data.request = path.join(rnDir, RUNTIME_FILES[runtimeName]);
    return;
  }
  // Every element goes through the Loom JSX runtime, which forwards to React's.
  if ((request === 'react/jsx-runtime' || request === 'react/jsx-dev-runtime') && !from.startsWith(rendererDir) && !fromReconciler) {
    data.request = path.join(rendererDir, 'LoomJsxRuntime.js');
    return;
  }
  // Loom's files, its packages' and its adapters take their dependencies (react, ...) from the app, as an installed package
  // does: a linked one (a workspace, `file:`) has none next to it, or a second copy.
  const bare = !request.startsWith('.') && !path.isAbsolute(request);
  if (bare && (loom.packageRoots.some(dir => from.startsWith(dir)) || from.startsWith(loom.adaptersDir))) {
    data.context = root;
  }
}

/** What a request resolved to: the app's React and the native scheduler, files the app is built without, React Native's own. */
function settle(loom, data) {
  const created = data.createData;
  if (created == null || typeof created.resource !== 'string') {
    return;
  }
  const query = created.resource.search(/[?#]/);
  const file = query === -1 ? created.resource : created.resource.slice(0, query);
  const suffix = query === -1 ? '' : created.resource.slice(query);
  const issuer = (data.contextInfo && data.contextInfo.issuer) || '';
  const replace = target => {
    created.resource = target + suffix;
    created.request = target + suffix;
  };
  if ((data.request === 'react' || data.request.startsWith('react/')) && issuer.startsWith(loom.reconcilerRoot + path.sep) && !file.startsWith(loom.appReactDir + path.sep)) {
    throw new Error(`Loom's JS renderer must use the app's react (${loom.appReactDir}), but "${data.request}" resolved to ${file}.`);
  }
  if (data.request === 'scheduler' && !file.endsWith('index.native.js')) {
    const native = path.join(path.dirname(file), 'index.native.js');
    if (!fs.existsSync(native)) {
      throw new Error(`Loom's JS renderer needs scheduler's native runtime (index.native.js), but it resolved to ${file}.`);
    }
    replace(native);
    return;
  }
  if (loom.standIns.size > 0 && !issuer.startsWith(loom.standInDir)) {
    const standIn = loom.standIns.get(file);
    if (standIn !== undefined) {
      replace(standIn);
      return;
    }
  }
  // A file of React Native's own folder (an absolute path a tool resolved) is the tree's.
  for (const dir of loom.stockRnDirs) {
    if (file.startsWith(dir)) {
      const inTree = path.join(loom.rnDir, file.slice(dir.length));
      if (fs.existsSync(inTree)) {
        replace(inTree);
      }
      return;
    }
  }
}

/** The config `withLoom` returns for one resolved Rspack config. */
function apply(config, loom, options) {
  const alias = {...(config.resolve && config.resolve.alias)};
  delete alias['react-native'];
  const stockFile = path.join(loom.stockRnDirs[0], 'Libraries', 'Core', 'InitializeCore.js');
  const materializedFile = path.join(loom.rnDir, 'Libraries', 'Core', 'InitializeCore.js');
  const module = config.module || {};
  const rules = module.rules || [];
  retargetRules(rules, stockFile, materializedFile, loom.rnDir);
  if (loom.lazyImports) {
    // Metro's lazy imports, for the loader Re.Pack compiles React Native packages and app source with.
    eachLoader(rules, entry => {
      if (/babel-swc-loader/.test(entry.loader)) {
        entry.options = {lazyImports: true, ...entry.options};
      }
    });
  }
  const cache = config.cache != null && typeof config.cache === 'object' ? config.cache : null;
  return {
    ...config,
    resolve: {
      ...config.resolve,
      alias: {...exportsAliasEntries(loom.rnDir), ...alias, 'react-native': loom.rnDir},
    },
    module: {...module, rules},
    // The transform cache keys on the loader's options, not on the Babel plugin's sources or the project's flow.
    cache: cache !== null ? {...cache, version: [cache.version || '', loom.settings].join(':')} : config.cache,
    plugins: [...(config.plugins || []).filter(plugin => !(plugin instanceof LoomRspackPlugin)), new LoomRspackPlugin(loom)],
  };
}

/**
 * `config` is an Rspack config, a function of Re.Pack's `env` (sync or async), a promise of one or an array of them; a
 * wrapper (a monorepo's, a plugin's) may return either. Loom applies to the config it resolves to.
 */
function withLoom(config, projectRoot, options = {}) {
  if (typeof config === 'function') {
    return async (...args) => withLoom(await config(...args), projectRoot, options);
  }
  if (config != null && typeof config.then === 'function') {
    return config.then(resolved => withLoom(resolved, projectRoot, options));
  }
  if (Array.isArray(config)) {
    return config.map(entry => withLoom(entry, projectRoot, options));
  }
  // Re.Pack names a config after its platform.
  if (config != null && config.name === 'web') {
    return config;
  }
  const loom = prepare(projectRoot, options);
  return apply(config, loom, options);
}

module.exports = withLoom;
module.exports.withLoom = withLoom;
module.exports.default = withLoom;
module.exports.LoomRspackPlugin = LoomRspackPlugin;
