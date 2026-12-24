// The Babel plugin options, the Metro and Jest helpers and the Rspack wrapper, each on a fixture.
import path from 'node:path';
import {app, assert, check, done, match, noMatch, pkg, requireFromApp, requireFromPkg} from './_kit.mjs';

process.env.LOOM_PROJECT_ROOT = app;
const babel = requireFromPkg('@babel/core');
const plugin = path.join(pkg, 'babel');

function compile(source, options = {}, env = 'development') {
  return babel.transformSync(source, {
    filename: '/app/src/Screen.js',
    babelrc: false,
    configFile: false,
    envName: env,
    caller: {name: 'loom-scripts', platform: 'ios'},
    parserOpts: {plugins: ['jsx']},
    plugins: [[plugin, options]],
  }).code;
}
const HEAD = "import {View, Text, Pressable} from 'react-native';\nimport {useLoomSignal, useLoomComputed, paint, rect, signal} from 'react-native-loom';\n";
const OFF = {reactive: false, listBind: false, fold: false, paint: false, signals: false};

check('plugin with every option off leaves a file as written', () => {
  const source = HEAD + 'export const A = ({n}) => <View style={{flex: 1}}><Text>{n}</Text></View>;\n';
  const out = compile(source, OFF);
  noMatch(out, /_loom/);
});
const REACTIVE = HEAD + 'export function A() { const s = useLoomSignal(0); return <Text>{s.value}</Text>; }\n';
check('reactive: a signal read in a Text becomes a binding', () => {
  match(compile(REACTIVE, {...OFF, reactive: true}), /<Text>\{s\}<\/Text>/);
  match(compile(REACTIVE, OFF), /\{s\.value\}/);
});
const FOLD = HEAD + 'export const A = ({n}) => <View style={{flex: 1}}><View opacity={n} /><Text>hi</Text></View>;\n';
check('fold: a host tree becomes one hoisted descriptor and one block', () => {
  match(compile(FOLD, {...OFF, fold: true}), /_loom\.block\(/);
  noMatch(compile(FOLD, OFF), /_loom\.block\(/);
});
const LISTBIND = HEAD + 'export const Row = ({item}) => <Pressable><Text>{item.title}</Text></Pressable>;\n';
check('listBind: a row component gets its bindings recorded', () => {
  match(compile(LISTBIND, {...OFF, listBind: true}, 'production'), /Row = _loomList\.mark\(/);
  noMatch(compile(LISTBIND, OFF, 'production'), /_loomList/);
});
const PAINT = "import {paint, rect} from 'react-native-loom';\nexport const card = paint(({w, h}) => [rect({w, h, fill: '#fff'})]);\n";
check('paint: a drawing of fixed values is built by the compiler', () => {
  match(compile(PAINT, {...OFF, paint: true}), /paint(Const|Program)\(/);
  noMatch(compile(PAINT, OFF), /paint(Const|Program)\(/);
});
const SIGNALS = "import {useLoomSignal} from 'react-native-loom';\nexport function A() { const s = useLoomSignal(0); return null; }\n";
check('signals: development names and sources are added to signals', () => {
  match(compile(SIGNALS, {...OFF, signals: true}), /source:/);
  noMatch(compile(SIGNALS, OFF), /source:/);
});
check('the plugin is a no-op for a file that imports nothing from react-native or react-native-loom', () => {
  const source = 'export const a = () => 1;\n';
  assert(compile(source, {}).includes('a = () => 1'), 'changed a plain file');
});

const metro = requireFromApp('react-native-loom/integration/metro');
check('metro: withLoom maps react-native to the materialized tree', () => {
  const config = metro.withLoom({resolver: {}, watchFolders: []}, app);
  const resolved = typeof config.then === 'function' ? null : config;
  assert(resolved, 'withLoom returned a promise for a plain config');
  assert(typeof resolved.resolver.resolveRequest === 'function', 'no resolver.resolveRequest');
  assert(resolved.watchFolders.some(f => /\.loom|react-native-loom/.test(f)), 'no Loom watch folder');
});
check('metro: withLoom keeps the shape of a function config and of a promise config', async () => {
  const fn = metro.withLoom(() => ({resolver: {}, watchFolders: []}), app);
  assert(typeof fn === 'function', 'a function config did not stay a function');
  const p = metro.withLoom(Promise.resolve({resolver: {}, watchFolders: []}), app);
  assert(typeof p.then === 'function', 'a promise config did not stay a promise');
});
check('jest: loomJestModuleNameMapper points react-native at the materialized tree', () => {
  const map = metro.loomJestModuleNameMapper(app);
  assert(Object.keys(map).length > 0, 'empty mapper');
  assert(Object.values(map).every(v => typeof v === 'string'), 'a mapped value is not a string');
});
check('jest: loomJestConfig adds moduleNameMapper and transformIgnorePatterns', () => {
  const cfg = metro.loomJestConfig(app);
  assert(cfg.moduleNameMapper && cfg.transformIgnorePatterns, 'missing keys');
  assert(cfg.transformIgnorePatterns.some(p => /\.loom/.test(p)), 'node_modules/.loom is not transformed');
});

let rspack;
try {
  rspack = requireFromApp('react-native-loom/integration/rspack');
} catch (e) {
  rspack = null;
}
const RS = (options, config = {module: {rules: []}, resolve: {}, plugins: []}) => (rspack ? (rspack.default ?? rspack).withLoom?.(config, app, options) ?? (rspack.default ?? rspack)(config, app, options) : null);
check('rspack: withLoom adds the Loom Babel loader', () => {
  const out = RS({});
  assert(out, 'integration/rspack did not load');
  match(JSON.stringify(out), /react-native-loom/);
});
check('rspack: the babel option is the Babel plugin options', () => {
  match(JSON.stringify(RS({babel: {fold: false}})), /"fold":false/);
});
check('rspack: jsRenderer, lazyImports and directImports are accepted', () => {
  for (const options of [{jsRenderer: 'fabric'}, {jsRenderer: 'loom'}, {lazyImports: false}, {directImports: false}]) assert(RS(options), `no config for ${JSON.stringify(options)}`);
});
check('rspack: a web config is returned unchanged', () => {
  const web = {name: 'web', module: {rules: []}};
  const out = RS({}, web);
  assert(JSON.stringify(out) === JSON.stringify(web), 'web config changed');
});
check('rspack: an array of configs keeps its shape', () => {
  const out = RS({}, [{module: {rules: []}}]);
  assert(Array.isArray(out), 'array config became ' + typeof out);
});
done('build-tools');
