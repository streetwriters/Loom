#!/usr/bin/env node
// Prints [{file, moduleKey, examples: [names]}] of the Loom tab's modules as JSON (modules evaluated with stubbed native imports).
import fs from 'node:fs';
import path from 'node:path';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const require = createRequire(import.meta.url);
const babel = require(path.join(app, 'node_modules/@babel/core'));
const stub = () => new Proxy(function () {}, {
  get: (_, key) => (key === Symbol.toPrimitive ? () => 0 : key === '__esModule' ? false : stub()),
  apply: () => stub(),
  construct: () => stub(),
});
const cache = new Map();
function load(file) {
  if (cache.has(file)) return cache.get(file).exports;
  const {code} = babel.transformFileSync(file, {babelrc: false, configFile: false, presets: [[path.join(app, 'node_modules/@react-native/babel-preset'), {disableImportExportTransform: false}]]});
  const module = {exports: {}};
  cache.set(file, module);
  const localRequire = id => {
    if (id.startsWith('.')) {
      const resolved = path.resolve(path.dirname(file), id);
      return load(fs.existsSync(resolved + '.js') ? resolved + '.js' : resolved);
    }
    return id === 'react' ? require(path.join(app, 'node_modules/react')) : stub();
  };
  new Function('module', 'exports', 'require', code)(module, module.exports, localRequire);
  return module.exports;
}
const dir = path.join(app, 'loom/modules');
const out = fs.readdirSync(dir).filter(f => f.endsWith('.js') && !f.includes('.shared.')).map(file => {
  const m = load(path.join(dir, file)).default;
  return {file, moduleKey: m.moduleKey, examples: m.examples.map(e => e.name), sources: Object.fromEntries(m.examples.map(e => [e.name, String(e.render)])), controls: Object.fromEntries(m.examples.filter(e => e.controls).map(e => [e.name, e.controls])), outs: Object.fromEntries(m.examples.filter(e => e.outs).map(e => [e.name, e.outs])), platforms: Object.fromEntries(m.examples.filter(e => e.platform).map(e => [e.name, e.platform]))};
});
console.log(JSON.stringify(out));
