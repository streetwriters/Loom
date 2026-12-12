'use strict';

// babel-preset-expo compiles JSX to `react/jsx-dev-runtime` in development. Metro has to route that
// module to Loom's JSX runtime just like `react/jsx-runtime`, or wrapper elision, signal children and
// folding would silently be off in dev.

const assert = require('node:assert/strict');
const path = require('node:path');
const {test} = require('node:test');

const SOURCE = "import {View, Text} from 'react-native';\nexport const A = () => <View><Text>a</Text><Text>b</Text></View>;\n";

function compile(isDev) {
  const babel = require('@babel/core');
  return babel.transformSync(SOURCE, {
    filename: path.join(__dirname, 'fixture.jsx'),
    babelrc: false,
    configFile: false,
    presets: [require.resolve('babel-preset-expo')],
    caller: {name: 'metro', bundler: 'metro', platform: 'ios', isDev, supportsStaticESM: false},
    sourceType: 'module',
  }).code;
}

test('the Expo preset in development compiles JSX to a runtime module Metro routes to Loom', () => {
  // babel-preset-expo 58 emits `react/jsx-runtime`; presets and settings that turn on React's
  // development transform (see the next test) emit `react/jsx-dev-runtime`. Both are routed.
  const code = compile(true);
  assert.match(code, /react\/jsx-(dev-)?runtime/);
});

test('the development JSX transform imports react/jsx-dev-runtime, which Loom\'s runtime provides as jsxDEV', () => {
  const babel = require('@babel/core');
  const code = babel.transformSync(SOURCE, {
    filename: path.join(__dirname, 'fixture.jsx'),
    babelrc: false,
    configFile: false,
    plugins: [[require.resolve('@babel/plugin-transform-react-jsx-development'), {runtime: 'automatic'}]],
    sourceType: 'module',
  }).code;
  assert.match(code, /react\/jsx-dev-runtime/);
  assert.match(code, /jsxDEV/);
  const runtime = require('node:fs').readFileSync(
    path.join(__dirname, '..', 'src', 'Libraries', 'Renderer', 'loom', 'LoomJsxRuntime.js'),
    'utf8',
  );
  assert.match(runtime, /module\.exports = \{[^}]*jsxDEV/);
});

test('Metro routes both JSX runtimes to Loom\'s runtime, but not from the renderer itself', () => {
  process.env.LOOM_SKIP_MATERIALIZE = '1';
  const {withLoom} = require('../integration/metro');
  const config = withLoom({resolver: {}, transformer: {babelTransformerPath: 'upstream-transformer'}}, path.resolve(__dirname, '..'), {directImports: false});
  const resolveRequest = config.resolver.resolveRequest;
  const context = {
    originModulePath: '/app/src/App.js',
    resolveRequest: (_context, moduleName) => ({type: 'sourceFile', filePath: `/real/${moduleName}`}),
  };
  for (const moduleName of ['react/jsx-runtime', 'react/jsx-dev-runtime']) {
    const resolved = resolveRequest(context, moduleName, 'ios');
    assert.match(resolved.filePath, /Libraries[\\/]Renderer[\\/]loom[\\/]LoomJsxRuntime\.js$/, moduleName);
  }
  const fromRenderer = {...context, originModulePath: resolveRequest(context, 'react/jsx-runtime', 'ios').filePath};
  assert.equal(resolveRequest(fromRenderer, 'react/jsx-dev-runtime', 'ios').filePath, '/real/react/jsx-dev-runtime');
});

test('the Metro integration fails the bundle when the app\'s react is not the pinned series', () => {
  const {assertAppReactVersion, REACT_SERIES} = require('../lib/jsRenderer');
  assert.equal(REACT_SERIES, '19.3');
  assert.doesNotThrow(() => assertAppReactVersion('19.3.0', '/app/node_modules/react'));
  assert.doesNotThrow(() => assertAppReactVersion('19.3.4', '/app/node_modules/react'));
  assert.throws(
    () => assertAppReactVersion('19.2.0', '/app/node_modules/react'),
    /needs React 19\.3\.x .* the app's react is 19\.2\.0/,
  );
  assert.throws(() => assertAppReactVersion('18.3.1', '/app/node_modules/react'), /19\.3\.x/);
});
