'use strict';

/**
 * Loom's Babel transformer for Metro: the app's own transformer, with lazy imports added (`withLoom`'s
 * `lazyImports`, on by default). A module's imports load on first use of an imported binding, as Babel's `lazy`
 * CommonJS transform does, instead of when the module itself loads. Metro's inline requires already do this for
 * named imports, but not for default and namespace imports (`_interopRequireDefault(require(...))`) nor for named
 * re-exports of a default, so those loaded with their importer even when only a function body used them.
 *
 * Side-effect imports and `export *` stay eager (Babel never makes them lazy). React and react-native stay eager:
 * they load first anyway, and their bindings are read per render. So do the renderer's own modules, which keep their
 * requires as written (integration/metro.js `withRendererRequiresKept`).
 *
 * The preset leaves imports alone (as for Metro's `experimentalImportSupport`), and the CommonJS transform runs as a
 * second pass over the finished AST, after every other plugin (codegen adds exports at the end of the first). It is
 * skipped when Metro converts imports itself.
 */
const path = require('path');
const fs = require('fs');
const crypto = require('crypto');

const upstreamPath = process.env.LOOM_UPSTREAM_BABEL_TRANSFORMER;
if (!upstreamPath) {
  throw new Error('Loom: LOOM_UPSTREAM_BABEL_TRANSFORMER is not set; use withLoom() in metro.config.js.');
}
const upstreamModule = require(upstreamPath);
const upstream = upstreamModule.__esModule === true && 'default' in upstreamModule ? upstreamModule.default : upstreamModule;
const lazyImports = process.env.LOOM_LAZY_IMPORTS !== '0';
const eagerDirs = (process.env.LOOM_EAGER_IMPORT_DIRS || '').split(path.delimiter).filter(Boolean);

// Direct imports (lib/directImports.js): the map's path, or empty when `withLoom`'s `directImports` is off.
const directMapFile = process.env.LOOM_DIRECT_IMPORTS || '';
const directMap = directMapFile ? JSON.parse(fs.readFileSync(directMapFile, 'utf8')) : null;
const directSources = directMap ? Object.keys(directMap) : [];

const EAGER_SOURCES = ['react', 'react-native', 'react/jsx-runtime', 'react/jsx-dev-runtime', 'react-compiler-runtime'];

let plugins = null;
function presetPlugins(projectRoot) {
  if (plugins === null) {
    // The preset's own copies, so the output matches what the preset would produce.
    const from = {paths: [path.dirname(require.resolve('@react-native/babel-preset', {paths: [projectRoot]}))]};
    plugins = {
      babel: require(require.resolve('@babel/core', from)),
      commonjs: require.resolve('@babel/plugin-transform-modules-commonjs', from),
      runtime: require.resolve('@babel/plugin-transform-runtime', from),
      exportDefaultFrom: require.resolve('@babel/plugin-proposal-export-default-from', from),
    };
  }
  return plugins;
}

async function transform(args) {
  const result = await lazyTransform(args);
  return directImports(args, result);
}

/** Rewrites reads of a barrel's exports to the modules behind them, on the module's finished CommonJS output. */
function directImports(args, result) {
  if (
    directMap === null ||
    args.options.platform === 'web' ||
    result == null ||
    result.ast == null ||
    // Codegen's view configs require `react-native` without the source naming it.
    (!directSources.some(source => args.src.includes(`'${source}'`) || args.src.includes(`"${source}"`)) &&
      !args.src.includes('codegenNativeComponent'))
  ) {
    return result;
  }
  const options = args.options;
  const own = presetPlugins(options.projectRoot || process.cwd());
  const out = own.babel.transformFromAstSync(result.ast, null, {
    ast: true,
    code: false,
    babelrc: false,
    configFile: false,
    cloneInputAst: true, // fresh scopes: the earlier passes' cached bindings predate the CommonJS output
    compact: false,
    comments: false,
    filename: args.filename,
    cwd: options.projectRoot,
    plugins: [[require('../lib/directImports').plugin, {map: directMap}]],
  });
  return {...result, ast: out.ast};
}

async function lazyTransform(args) {
  const {filename, options} = args;
  if (!lazyImports || options.experimentalImportSupport === true) {
    return upstream.transform(args);
  }
  const absolute = path.resolve(options.projectRoot || '', filename);
  if (eagerDirs.some(dir => absolute.startsWith(dir))) {
    return upstream.transform(args);
  }
  const own = presetPlugins(options.projectRoot || process.cwd());
  const result = await upstream.transform({
    ...args,
    options: {...options, experimentalImportSupport: true},
    plugins: [...(args.plugins || []), [own.exportDefaultFrom]],
  });
  if (result == null || result.ast == null || result.ast.program.sourceType !== 'module') {
    return result;
  }
  const eager = new Set(EAGER_SOURCES);
  for (const name of options.nonInlinedRequires || []) {
    eager.add(name);
  }
  // Babel's helpers (imports the first pass added) stay eager: they are called per use.
  const runtimePrefix = (options.babelRuntimeModuleName || '@babel/runtime') + '/';
  const lazy = source => !eager.has(source) && !source.startsWith(runtimePrefix) && !source.startsWith('@babel/runtime/');
  const second = [[own.commonjs, {strict: false, strictMode: false, allowTopLevelThis: true, lazy}]];
  if (options.enableBabelRuntime !== false) {
    second.push([
      own.runtime,
      {
        helpers: true,
        regenerator: false,
        ...(options.babelRuntimeModuleName != null && options.babelRuntimeVersion != null
          ? {moduleName: options.babelRuntimeModuleName, version: options.babelRuntimeVersion}
          : null),
      },
    ]);
  }
  const lowered = own.babel.transformFromAstSync(result.ast, null, {
    ast: true,
    code: false,
    babelrc: false,
    configFile: false,
    cloneInputAst: false,
    compact: false,
    comments: false,
    filename,
    cwd: options.projectRoot,
    plugins: second,
  });
  return {...result, ast: lowered.ast};
}

function getCacheKey() {
  const own = crypto
    .createHash('sha1')
    .update(fs.readFileSync(__filename))
    .update(String(lazyImports))
    .update(eagerDirs.join(path.delimiter))
    .update(directMapFile ? fs.readFileSync(directMapFile) : '')
    .update(fs.readFileSync(require.resolve('../lib/directImports')))
    .digest('hex');
  return [typeof upstream.getCacheKey === 'function' ? upstream.getCacheKey() : '', own].join('$');
}

module.exports = {...upstream, transform, getCacheKey};
