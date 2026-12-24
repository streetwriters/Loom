#!/usr/bin/env node
// Opens every RNTester example through its deep link on one flavor, dumps the native view tree of each and checks the
// app stays alive. Usage: node scripts/run-examples.mjs <android|ios> <stock|loom> <out dir> [serial|udid]
// Flags: --tab loom runs the Loom tab's examples (key <module>/<name>) with their pass rules from loom/rules.js, written to
// <out dir>/<flavor>-rules.json; --per module opens each module's screen once (all its examples on it) instead of one example per launch; --cold also restarts the app with clean data per example (startup cases).
// Record the Loom baselines with LOOM_ORACLE_BASELINES=/Volumes/Data/loom-oracle-baselines/loom.
// Then: node scripts/oracle-diff.mjs record|diff <android|ios> <out dir>/<flavor>-snapshots
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {launchSmoke} from './launch-smoke.mjs';

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const flags = process.argv.slice(2);
const flag = name => { const i = flags.indexOf(name); return i < 0 ? null : flags.splice(i, 2 - (name === '--cold' ? 1 : 0))[1] ?? true; };
const tab = flag('--tab') ?? 'components';
const cold = flag('--cold') === true;
const perModule = flag('--per') === 'module';
const [platform, flavor, outDir, device = platform === 'android' ? 'emulator-5554' : 'booted'] = flags;
if (flavor?.includes(',')) {
  // A flavor list runs once per flavor, in order.
  for (const each of flavor.split(',')) execFileSync(process.execPath, [process.argv[1], ...process.argv.slice(2).map(a => (a === flavor ? each : a))], {stdio: 'inherit'});
  process.exit(0);
}
const serial = device;
if (!['android', 'ios'].includes(platform) || !['stock', 'loom', 'native'].includes(flavor) || !outDir) {
  console.error('usage: run-examples.mjs <android|ios> <stock|loom> <out dir> [serial|udid]');
  process.exit(2);
}
const excluded = JSON.parse(fs.readFileSync(path.join(app, 'excluded-examples.json'), 'utf8'));
const list = fs.readFileSync(path.join(app, `upstream/js/utils/RNTesterList.${platform}.js`), 'utf8');
const examples = [];
const rules = {};
if (tab === 'loom') {
  const loomRules = (await import('node:module')).createRequire(import.meta.url)(path.join(app, 'loom/rules.js'));
  for (const m of JSON.parse(execFileSync('node', [path.join(app, 'scripts/loom-names.mjs')], {encoding: 'utf8'}))) {
    if (perModule) examples.push(m.moduleKey);
    for (const name of m.examples) {
      if (m.platforms[name] != null && m.platforms[name] !== platform) continue;
      if (!perModule) examples.push(`${m.moduleKey}/${name}`);
      if (!perModule) rules[`${m.moduleKey}/${name}`] = (loomRules[m.moduleKey] ?? []).find(([pattern]) => pattern.test(name))?.[1];
    }
  }
} else for (const match of list.matchAll(/key:\s*'([^']+)'[^}]*?require\('\.\.\/examples\/([^/']+)\//gs)) {
  if (!(match[2] in excluded)) examples.push(match[1]);
}
const pkg = `com.loom.rntester.${flavor}`;
const scheme = flavor === 'stock' ? 'rntester-legacy' : flavor === 'native' ? 'rntester-native' : 'rntester';
const adb = (...args) => execFileSync('adb', ['-s', serial, ...args], {encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe']});
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const xcrun = (...args) => execFileSync('xcrun', ['simctl', ...args], {encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe']});
const open = url => (platform === 'android' ? adb('shell', 'am', 'start', '-a', 'android.intent.action.VIEW', '-d', "'" + encodeURI(url) + "'", pkg) : xcrun('openurl', serial, url));
const iosRemote = () => path.join(xcrun('get_app_container', serial, pkg, 'data').trim(), 'Documents/oracle');
const isAlive = () => (platform === 'android' ? adb('shell', 'pidof', pkg).trim() !== '' : xcrun('spawn', serial, 'launchctl', 'list').includes(pkg));

await launchSmoke(platform, flavor, serial);
fs.mkdirSync(outDir, {recursive: true});
const logFile = path.join(outDir, `${flavor}.log`);
const snapshots = path.join(outDir, `${flavor}-snapshots`);
if (tab === 'loom') fs.writeFileSync(path.join(outDir, `${flavor}-rules.json`), JSON.stringify(rules, null, 1));
fs.rmSync(snapshots, {recursive: true, force: true});
const remote = `/sdcard/Android/data/${pkg}/files/oracle`;
fs.writeFileSync(logFile, '');
// Each example runs in a fresh process: no state, events or pending work of an earlier example can leak into its dump.
const only = process.env.ONLY?.split(',');
// Examples that load from the network: the extra time (ms) after which all their load events have fired.
const settle = JSON.parse(fs.readFileSync(path.join(app, 'settle-examples.json'), 'utf8'));
// A card of RNTester's home list: when the dump holds it, the deep link did not open the example.
const HOME_MARKER = 'A set test cases for the Fabric Interop Layer.';
const results = {};
for (const key of examples) {
  if (only != null && !only.includes(key)) continue;
  const startedAt = Date.now();
  let opened = true;
  let dumped = false;
  try {
    if (cold && platform === 'android') adb('shell', 'pm', 'clear', pkg);
    if (platform === 'android') {
      adb('shell', 'am', 'force-stop', pkg);
      adb('logcat', '-c');
      adb('shell', 'rm', '-rf', remote);
    } else {
      try { xcrun('terminate', serial, pkg); } catch {}
      fs.rmSync(iosRemote(), {recursive: true, force: true});
      if (cold) for (const dir of ['Library', 'Caches']) fs.rmSync(path.join(xcrun('get_app_container', serial, pkg, 'data').trim(), dir, 'loom-snapshots'), {recursive: true, force: true});
    }
    open(`${scheme}://example/${key}`);
    await sleep(7000 + (settle[key] ?? 0));
    open(`${scheme}://probe/dump/ex-${key}`);
    await sleep(1500);
    // The dump answers once every measure has: wait for it rather than for a fixed time (a slow device or a frame-bound measure takes longer).
    for (const start = Date.now(); Date.now() - start < 45000; await sleep(500)) {
      const probe = fs.mkdtempSync(path.join(os.tmpdir(), 'dump-wait-'));
      try {
        if (platform === 'android') adb('pull', remote + '/.', probe);
        else fs.cpSync(iosRemote(), probe, {recursive: true});
      } catch {}
      const done = fs.readdirSync(probe).some(name => {
        try {
          const raw = fs.readFileSync(path.join(probe, name), 'utf8');
          const json = JSON.parse(raw);
          if (decodeURIComponent(json.label ?? '') === `ex-${key}` && (json.trees != null || json.error != null)) {
            // The Loom tab puts a zero-size marker with the example's id in every example (loom/index.js).
            dumped = true;
            opened = !raw.includes(HOME_MARKER) && (tab !== 'loom' || raw.replaceAll('\\/', '/').includes(perModule ? `loom-example-${key}/` : `"loom-example-${key}"`));
            return true;
          }
          return false;
        } catch { return false; }
      });
      fs.rmSync(probe, {recursive: true, force: true});
      if (done) break;
    }
    const alive = isAlive();
    const into = path.join(snapshots, key.replace(/[^\w.-]/g, '_'));
    fs.mkdirSync(into, {recursive: true});
    if (platform === 'android') {
      adb('pull', remote + '/.', into);
      const log = execFileSync('adb', ['-s', serial, 'logcat', '-d'], {encoding: 'utf8', maxBuffer: 256e6});
      fs.appendFileSync(logFile, log);
      if (log.includes(`Unable to find requested module with key: '${key}'`)) throw new Error('the deep link finds no module');
    } else {
      fs.cpSync(iosRemote(), into, {recursive: true});
    }
    const reports = path.join(os.homedir(), 'Library/Logs/DiagnosticReports');
    const hasReport = () => fs.existsSync(reports) && fs.readdirSync(reports).some(name => /^RNTesterApp-.*\.ips$/.test(name) && fs.statSync(path.join(reports, name)).mtimeMs > startedAt);
    // The report of a crash is written a moment after the process dies: wait for it before the next example's window opens.
    for (let wait = 0; platform === 'ios' && !alive && !hasReport() && wait < 8; wait++) execFileSync('sleep', ['0.25']);
    const crashReport = platform === 'ios' && hasReport();
    const fatal = crashReport || platform === 'android' && fs.readFileSync(logFile, 'utf8').split(`example/${key}`).pop().includes('FATAL EXCEPTION');
    const warned = platform === 'android' && fs.readFileSync(logFile, 'utf8').split(`example/${key}`).pop().includes('that no commit created');
    results[key] = alive && !fatal && !dumped ? 'no-dump' : alive && !fatal && !opened ? 'not-opened' : alive && !fatal ? (warned ? 'a cell references a tag no commit created' : 'ok') : 'crashed';
  } catch (error) {
    results[key] = `error: ${String(error.message).split('\n')[0]}`;
  }
}
fs.writeFileSync(path.join(outDir, `${flavor}-results.json`), JSON.stringify(results, null, 1));
const bad = Object.entries(results).filter(([, status]) => status !== 'ok');
console.log(`${flavor}: ${Object.keys(results).length - bad.length}/${Object.keys(results).length} examples ran`);
for (const [key, status] of bad) console.log(`  ${key}: ${status}`);
