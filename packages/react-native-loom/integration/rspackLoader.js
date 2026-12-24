'use strict';

/**
 * Loom's Rspack loader (Re.Pack): the app's source goes through `react-native-loom/babel` (folding, signals, cell bindings)
 * before any other loader sees it, as Babel's plugins run before the JSX transform under Metro. `withLoom`
 * (integration/rspack.js) adds it as a `pre` loader.
 *
 * Only Loom's plugins run here (no Babel config of the app's): the output keeps the file's own syntax (JSX, Flow,
 * TypeScript), and the loaders of the app's pipeline compile that as before. Direct imports (lib/directImports.js)
 * rewrite `import {View} from 'react-native'` in the same pass.
 */
const path = require('path');

let babel = null;
let settled = null;
let direct = null;

function load(projectRoot) {
  if (babel === null) {
    babel = require(require.resolve('@babel/core', {paths: [projectRoot, __dirname]}));
  }
  return babel;
}

function hermesParser(projectRoot) {
  try {
    return require(require.resolve('hermes-parser', {paths: [projectRoot, __dirname]}));
  } catch {
    return null;
  }
}

/** The parser plugins a file's extension needs. Flow in plain JavaScript, as React Native's own sources use it. */
function parserPlugins(filename) {
  const extension = path.extname(filename);
  if (extension === '.ts' || extension === '.mts' || extension === '.cts') {
    return ['typescript', 'decorators-legacy'];
  }
  if (extension === '.tsx') {
    return ['typescript', 'jsx', 'decorators-legacy'];
  }
  return ['jsx', 'flow', 'decorators-legacy'];
}

/**
 * Whether Loom's compiler can have work in the file: any of the app's own (a component may read a signal or a store it
 * imports from another file), and a library's that names React Native.
 */
function concernsLoom(filename, source) {
  return !filename.includes(`${path.sep}node_modules${path.sep}`) || source.includes('react-native');
}

module.exports = function loomRspackLoader(source, inputSourceMap) {
  const callback = this.async();
  const options = this.getOptions();
  const filename = this.resourcePath;
  const text = typeof source === 'string' ? source : source.toString('utf8');
  if (!concernsLoom(filename, text) || filename.includes(`${path.sep}direct-shims${path.sep}`)) {
    callback(null, source, inputSourceMap);
    return;
  }
  // The compiler reads these from the environment, which a worker thread of a parallel loader inherits at its start.
  if (settled !== options.settings) {
    Object.assign(process.env, options.env);
    settled = options.settings;
  }
  let result;
  try {
    const core = load(options.projectRoot);
    const plugins = [[require('../babel'), options.babel]];
    if (options.directImportsFile) {
      if (direct === null || direct.file !== options.directImportsFile) {
        direct = {file: options.directImportsFile, map: JSON.parse(require('fs').readFileSync(options.directImportsFile, 'utf8'))};
      }
      plugins.push([require('../lib/directImports').esmPlugin, {map: direct.map}]);
      plugins.push([require('../lib/directImports').plugin, {map: direct.map}]);
    }
    const config = {
      filename,
      cwd: options.projectRoot,
      root: options.projectRoot,
      babelrc: false,
      configFile: false,
      sourceType: 'unambiguous',
      compact: false,
      comments: true,
      sourceMaps: this.sourceMap === true,
      inputSourceMap: this.sourceMap === true && inputSourceMap ? inputSourceMap : false,
      sourceFileName: filename,
      caller: {name: 'react-native-loom-rspack', platform: options.platform, supportsStaticESM: true},
      parserOpts: {plugins: parserPlugins(filename), errorRecovery: false},
      plugins,
    };
    try {
      result = core.transformSync(text, config);
    } catch (error) {
      // Flow syntax newer than Babel's parser (`as` casts, components) is read by Hermes' parser, as Metro does.
      const hermes = /\.jsx?$/.test(filename) ? hermesParser(options.projectRoot) : null;
      if (hermes === null) {
        throw error;
      }
      const ast = hermes.parse(text, {babel: true, flow: 'detect', sourceFilename: filename, sourceType: 'module'});
      result = core.transformFromAstSync(ast, text, config);
    }
  } catch (error) {
    // A library's source this parser cannot read (an unusual syntax) stays as it is: nothing in it can be folded. The
    // app's own files must compile, so a mistake in them is reported.
    if (filename.includes(`${path.sep}node_modules${path.sep}`)) {
      callback(null, source, inputSourceMap);
      return;
    }
    callback(error);
    return;
  }
  callback(null, result.code, result.map || undefined);
};
