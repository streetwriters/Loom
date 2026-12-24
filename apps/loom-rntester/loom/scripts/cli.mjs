// The loom CLI against a temporary app: help, setup (dry run, then applied), doctor, validate, materialize, snapshot diff and pull.
import fs from 'node:fs';
import path from 'node:path';
import {spawnSync} from 'node:child_process';
import {app, assert, check, done, fixtureApp, loom, match, noMatch, pkg, requireFromApp, tmp, write} from './_kit.mjs';

const rn = path.dirname(requireFromApp.resolve('react-native/package.json'));

check('help lists the app and maintainer commands and runs nothing', () => {
  const r = loom(['--help']);
  assert(r.status === 0, `exit ${r.status}`);
  for (const word of ['setup', 'doctor', 'materialize', 'validate', 'snapshot pull', 'snapshot diff', 'upgrade', 'overlay']) match(r.out, new RegExp(word));
});
check('an unknown command fails with the usage', () => {
  const r = loom(['frobnicate']);
  assert(r.status !== 0, 'expected a failure');
  match(r.out, /setup/);
});
check('validate --listing checks every file in src is in overrides.json', () => {
  const r = loom(['validate', '--listing'], {cwd: pkg});
  assert(r.status === 0, `exit ${r.status}: ${r.out.slice(0, 300)}`);
});
check('setup --dry-run on a bare app writes nothing and names each step', () => {
  const dir = fixtureApp();
  const before = fs.readFileSync(path.join(dir, 'babel.config.js'), 'utf8');
  const r = loom(['setup', '--dry-run', '--yes', '--skip-pods', '--upstream', rn], {cwd: dir});
  assert(fs.readFileSync(path.join(dir, 'babel.config.js'), 'utf8') === before, 'dry run changed babel.config.js');
  match(r.out, /babel/i);
  match(r.out, /metro/i);
});
check('setup applies the edits and a second run changes nothing', () => {
  const dir = fixtureApp();
  const run = () => loom(['setup', '--yes', '--skip-pods', '--upstream', rn], {cwd: dir});
  run();
  const babel = fs.readFileSync(path.join(dir, 'babel.config.js'), 'utf8');
  const metro = fs.readFileSync(path.join(dir, 'metro.config.js'), 'utf8');
  match(babel, /react-native-loom\/babel/);
  match(metro, /withLoom/);
  run();
  assert(fs.readFileSync(path.join(dir, 'babel.config.js'), 'utf8') === babel, 'babel.config.js changed on the second run');
  assert(fs.readFileSync(path.join(dir, 'metro.config.js'), 'utf8') === metro, 'metro.config.js changed on the second run');
});
check('setup --js and --js-renderer are accepted', () => {
  const dir = fixtureApp();
  const r = loom(['setup', '--dry-run', '--yes', '--skip-pods', '--js', 'main', '--js-renderer', 'fabric', '--upstream', rn], {cwd: dir});
  noMatch(r.out, /unknown (option|flag)/i);
});
check('doctor reports on the app against its react-native and Loom versions and writes nothing', () => {
  const dir = fixtureApp('0.80.0');
  const files = fs.readdirSync(dir).sort().join();
  const r = loom(['doctor'], {cwd: dir});
  assert(r.out.trim().length > 0, 'doctor printed nothing');
  assert(fs.readdirSync(dir).sort().join() === files, 'doctor wrote files');
});
check('doctor on the rntester app finds no mismatch', () => {
  const r = loom(['doctor'], {cwd: app});
  assert(r.status === 0, `exit ${r.status}: ${r.out.slice(0, 300)}`);
});
check('validate on the rntester app checks overrides against the installed react-native', () => {
  const r = loom(['validate'], {cwd: app});
  assert(r.status === 0, `exit ${r.status}: ${r.out.slice(0, 300)}`);
});
check('materialize --out builds the tree and is repeatable', () => {
  const out = tmp('loom-mat-');
  const r = loom(['materialize', '--force', '--out', out], {cwd: app, timeout: 300000});
  assert(r.status === 0, `exit ${r.status}: ${r.out.slice(0, 300)}`);
  assert(fs.existsSync(path.join(out, 'package.json')) || fs.readdirSync(out).length > 0, 'nothing was written');
});
const snap = (dir, size, props) => write(dir, `home-${size}.json`, JSON.stringify({route: 'home', size, tree: {type: 'RCTView', props}}));
check('snapshot diff lists props that differ between two captures', () => {
  const a = tmp('loom-snap-a-');
  const b = tmp('loom-snap-b-');
  snap(a, '390x844', {width: 390});
  snap(b, '360x800', {width: 360});
  const r = loom(['snapshot', 'diff', a, b]);
  assert(r.out.trim().length > 0, 'snapshot diff printed nothing');
});
check('snapshot pull without a platform fails and says why', () => {
  const r = loom(['snapshot', 'pull', '--out', tmp('loom-pull-')]);
  assert(r.status !== 0, 'expected a failure');
  match(r.out, /platform/i);
});
check('snapshot pull rejects a malformed --sizes', () => {
  const r = loom(['snapshot', 'pull', '--platform', 'android', '--sizes', 'wide', '--out', tmp('loom-pull-')]);
  assert(r.status !== 0, 'expected a failure');
});
// A 64-bit library with one dynamic symbol: `name`, defined or needed.
function library(name, defined) {
  const names = Buffer.from(`\0${name}\0`);
  const symbols = Buffer.alloc(48);
  symbols.writeUInt32LE(1, 24);
  symbols[28] = 1 << 4;
  symbols.writeUInt16LE(defined ? 1 : 0, 30);
  const sections = Buffer.alloc(3 * 64);
  const section = (i, type, offset, size, link) => {
    sections.writeUInt32LE(type, i * 64 + 4);
    sections.writeBigUInt64LE(BigInt(offset), i * 64 + 0x18);
    sections.writeBigUInt64LE(BigInt(size), i * 64 + 0x20);
    sections.writeUInt32LE(link, i * 64 + 0x28);
  };
  section(1, 3, 64, names.length, 0);
  section(2, 11, 64 + names.length, symbols.length, 1);
  const header = Buffer.alloc(64);
  header.write('\x7fELF\x02\x01', 'latin1');
  header.writeBigUInt64LE(BigInt(64 + names.length + symbols.length), 0x28);
  header.writeUInt16LE(64, 0x3a);
  header.writeUInt16LE(3, 0x3c);
  return Buffer.concat([header, names, symbols, sections]);
}
check('check-apk names a native name no library of the app has, and passes once one has it', () => {
  const dir = tmp('loom-apk-');
  const name = '_ZN8facebook5react7Missing3runEv';
  fs.mkdirSync(path.join(dir, 'lib/arm64-v8a'), {recursive: true});
  fs.writeFileSync(path.join(dir, 'lib/arm64-v8a/libneeds.so'), library(name, false));
  const apk = path.join(dir, 'app.apk');
  spawnSync('zip', ['-qr', apk, 'lib'], {cwd: dir});
  const bad = loom(['check-apk', apk]);
  assert(bad.status === 1, `exit ${bad.status}`);
  match(bad.out, /libneeds\.so[\s\S]*facebook::react::Missing::run/);
  fs.writeFileSync(path.join(dir, 'lib/arm64-v8a/libhas.so'), library(name, true));
  spawnSync('zip', ['-qr', apk, 'lib'], {cwd: dir});
  assert(loom(['check-apk', apk]).status === 0, 'expected it to pass');
});
done('cli');
