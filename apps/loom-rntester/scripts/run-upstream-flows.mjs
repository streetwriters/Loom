#!/usr/bin/env node
// Runs React Native's own Maestro flows (upstream/.maestro) and visual tests (upstream/visual-tests/flows) on one flavor.
//   node scripts/run-upstream-flows.mjs <android|ios> <stock|loom|native> <out dir> [serial|udid]
// The flows open examples through `rntester://`; the stock flavor answers `rntester-legacy://`, so each flow is copied
// with its scheme rewritten. Results: <out dir>/<flavor>-results.json; every screenshot a flow takes is stored as
// <out dir>/<flavor>-visual/<flow>_<shot>/0.png, the layout `pixels.mjs diff` compares.
import fs from 'node:fs';
import path from 'node:path';
import {spawnSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const [platform, flavor, outDir, serial = platform === 'android' ? 'emulator-5554' : process.env.IOS_UDID] = process.argv.slice(2);
if (!['android', 'ios'].includes(platform) || !['stock', 'loom', 'native'].includes(flavor) || !outDir || !serial) {
  console.error('usage: run-upstream-flows.mjs <android|ios> <stock|loom|native> <out dir> [serial|udid]');
  process.exit(2);
}
import {launchSmoke} from './launch-smoke.mjs';
await launchSmoke(platform, flavor, serial);
const appId = `com.loom.rntester.${flavor}`;
const scheme = flavor === 'stock' ? 'rntester-legacy' : flavor === 'native' ? 'rntester-native' : 'rntester';
const work = path.join(outDir, `${flavor}-flows`);
fs.rmSync(work, {recursive: true, force: true});
const visual = path.join(outDir, `${flavor}-visual`);
fs.rmSync(visual, {recursive: true, force: true});

function copyRewritten(from, to) {
  fs.mkdirSync(to, {recursive: true});
  for (const entry of fs.readdirSync(from, {withFileTypes: true})) {
    const source = path.join(from, entry.name);
    if (entry.isDirectory()) copyRewritten(source, path.join(to, entry.name));
    else if (entry.name.endsWith('.yml')) fs.writeFileSync(path.join(to, entry.name), fs.readFileSync(source, 'utf8').replaceAll('rntester://', `${scheme}://`));
    else fs.copyFileSync(source, path.join(to, entry.name));
  }
}
const suites = {maestro: path.join(app, 'upstream/.maestro'), visual: path.join(app, 'upstream/visual-tests')};
for (const [name, dir] of Object.entries(suites)) copyRewritten(dir, path.join(work, name));

const results = {};
for (const [suite, base] of [['maestro', path.join(work, 'maestro')], ['visual', path.join(work, 'visual/flows')]]) {
  for (const file of fs.readdirSync(base).filter(f => f.endsWith('.yml')).sort()) {
    const name = `${suite}/${file.replace(/\.yml$/, '')}`;
    const cwd = path.join(work, 'shots', name);
    fs.mkdirSync(cwd, {recursive: true});
    const run = spawnSync('maestro', ['--device', serial, 'test', '-e', `APP_ID=${appId}`, path.join(base, file)], {cwd, encoding: 'utf8', timeout: 600000});
    results[name] = run.status === 0 ? 'pass' : run.error?.code === 'ETIMEDOUT' ? 'timeout' : 'fail';
    fs.writeFileSync(path.join(work, `${name.replace('/', '_')}.log`), (run.stdout ?? '') + (run.stderr ?? ''));
    const pngs = [];
    const walk = dir => fs.readdirSync(dir, {withFileTypes: true}).forEach(e => (e.isDirectory() ? walk(path.join(dir, e.name)) : e.name.endsWith('.png') && pngs.push(path.join(dir, e.name))));
    walk(cwd);
    for (const png of pngs) {
      const id = `${name.replace('/', '_')}_${path.relative(cwd, png).replace(/\.png$/, '').replace(/[^\w.-]+/g, '_')}`;
      fs.mkdirSync(path.join(visual, id), {recursive: true});
      fs.copyFileSync(png, path.join(visual, id, '0.png'));
    }
    console.log(`${flavor} ${name}: ${results[name]}`);
  }
}
fs.writeFileSync(path.join(outDir, `${flavor}-results.json`), JSON.stringify(results, null, 1));
const count = status => Object.values(results).filter(s => s === status).length;
console.log(`${flavor}: ${count('pass')} pass, ${count('fail')} fail, ${count('timeout')} timeout of ${Object.keys(results).length}`);
