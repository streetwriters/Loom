#!/usr/bin/env node
/**
 * Real-world benchmark runner, both platforms.
 *
 *   node bench/run.js --platform android --device <serial> --variants stock,js,on \
 *        --suites tti:home,feed --network wifi --rounds 6
 *   node bench/run.js --platform android --device <serial> --variants js,loom-js --suites tti:home --rounds 6
 *        (the same Loom build, JS renderer `fabric` vs `loom`)
 *   node bench/run.js --platform ios --device <devicectl id> --host <Mac LAN ip> --products <dir> ...
 *
 * Flow (see README.md): attach to or start the local data server, set the network profile, install
 * every variant store-like once, then for each round run every case for every variant back to back,
 * in an order rotated each round (A B A B ...). Every launch is cold; the server is reset before
 * every launch; a run that cannot produce a measurement is recorded as invalid (never dropped).
 * Results: .local/bench/real-world/<device>-<date>.jsonl, one line per (round, variant, suite,
 * screen, metric).
 */
'use strict';
const fs = require('fs');
const path = require('path');
const {execSync} = require('child_process');
const {AndroidDevice, sleep} = require('./lib/android');
const {IosDevice} = require('./lib/ios');
const {parseLines, buildMetrics} = require('./lib/parse');
const server = require('./lib/server');

const REPO = path.resolve(__dirname, '../../..');
const OUT_DIR = path.join(REPO, '.local/bench/real-world');

const SCREENS = ['home', 'home-legend', 'feed-detail', 'chats', 'chat-thread', 'shop', 'product', 'search', 'notes', 'editor', 'reader', 'dashboard', 'calendar', 'settings', 'profile', 'media', 'sheets', 'onboarding', 'map', 'stress-mount'];

// `--suites tti,feed,chat` or `--suites tti:home,chat-thread,feed`: inside a `tti:` list, screen ids
// continue the list (so `tti:home,notes` is two screens); use `;` to force a separator.
function splitSuites(text) {
  const out = [];
  for (const group of text.split(';')) {
    for (const token of group.split(',')) {
      const last = out[out.length - 1];
      if (last && /^tti(-net)?:/.test(last) && SCREENS.includes(token) && !group.includes(';')) out[out.length - 1] = `${last},${token}`;
      else out.push(token);
    }
  }
  return out;
}

function parseArgs(argv) {
  const a = {platform: 'android', variants: ['stock', 'js', 'on'], suites: ['tti:home'], network: 'fast', rounds: 1, port: 8099, timeout: 180, trace: false};
  for (let i = 0; i < argv.length; i++) {
    const k = argv[i];
    const next = () => argv[++i];
    if (k === '--platform') a.platform = next();
    else if (k === '--device') a.device = next();
    else if (k === '--variants') a.variants = next().split(',');
    else if (k === '--suites') a.suites = splitSuites(next());
    else if (k === '--network') a.network = next();
    else if (k === '--rounds') a.rounds = Number(next());
    else if (k === '--port') a.port = Number(next());
    else if (k === '--host') a.host = next();
    else if (k === '--team') a.team = next();
    else if (k === '--udid') a.udid = next();
    else if (k === '--simulator') a.simulator = true; // --device is then a simulator UDID; no signing, host defaults to localhost
    else if (k === '--products') a.products = next();
    else if (k === '--apk-dir') a.apkDir = next();
    else if (k === '--slot') a.slot = next(); // iOS: all variants share this bundle id, reinstalled over each other per round
    else if (k === '--no-warm') a.noWarm = true;
    else if (k === '--timeout') a.timeout = Number(next());
    else if (k === '--out') a.out = next();
    else if (k === '--no-install') a.noInstall = true;
    else if (k === '--trace') a.trace = true;
    else if (k === '--help') {
      console.log(fs.readFileSync(__filename, 'utf8').split('*/')[0]);
      process.exit(0);
    } else throw new Error(`unknown argument ${k}`);
  }
  if (!a.device) throw new Error('--device is required (adb serial or devicectl id)');
  if (!['android', 'ios'].includes(a.platform)) throw new Error('--platform android|ios');
  if (a.simulator && !a.host) a.host = 'localhost';
  if (a.platform === 'ios' && !a.host) throw new Error('--host <Mac LAN address> is required on iOS (the device reaches the data server there)');
  return a;
}

// `tti` = every screen, `tti:a,b` = a subset; other suites are one launch each.
function expandCases(suites) {
  const cases = [];
  for (const s of suites) {
    if (s === 'tti') for (const screen of SCREENS) cases.push({suite: 'tti', screen});
    else if (s.startsWith('tti:')) for (const screen of s.slice(4).split(',')) cases.push({suite: 'tti', screen});
    // tti-net: the same cold start with the persisted query cache cleared, so the first viewport waits on the network.
    else if (s === 'tti-net') for (const screen of SCREENS) cases.push({suite: 'tti-net', screen, noCache: true});
    else if (s.startsWith('tti-net:')) for (const screen of s.slice(8).split(',')) cases.push({suite: 'tti-net', screen, noCache: true});
    // iOS: a list screen under the scripted scroll of the native probe, without touches.
    else if (s.startsWith('scroll:')) for (const screen of s.slice(7).split(',')) cases.push({suite: 'scroll', screen, listScroll: true});
    else cases.push({suite: s, screen: s === 'glyphs' ? 'glyphs' : undefined}); // the text stress screen measures itself, without a suite
  }
  return cases;
}

// JS-renderer arms: one Loom build (`js`). The JS renderer is chosen when the app is bundled (Loom's; a build bundled
// with LOOM_JS_RENDERER=fabric runs React Native's), so these arms all run Loom's renderer on the Loom native renderer.
// The `-prof` arms use the profiling build (`jsprof`), only to collect the profile counters, never for timings.
const JS_RENDERER_ARMS = {
  'loom-js': {build: 'js', jsRenderer: 'loom'},
  // LoomList benchmark arms (llbench screens): one build, the list is chosen by a launch setting.
  'list-loom': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom'},
  'list-legend': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'legend'},
  'list-loom-keyed': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-keyed'},
  'list-loom-recycled': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-recycled'},
  'list-loom-generic': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-generic'},
  'list-loom-generic-react': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-generic-react'},
  'list-loom-mixed': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-mixed'},
  // LoomList v2: every type forced into values mode (cells render in JS while scrolling), and the stateful screens'
  // row that reads a store with a hook (that type in values mode, the others bound).
  'list-loom-values': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-values'},
  'list-loom-images': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-images'},
  'list-legend-images': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'legend-images'},
  'list-loom-fastimage': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-fastimage'},
  'list-legend-fastimage': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'legend-fastimage'},
  'list-loom-hookstore': {build: 'js', jsRenderer: 'loom', fold: true, listArm: 'loom-hookstore'},
  // The real alternative for an app that does not use Loom: Legend List on stock React Native (Fabric).
  'list-stock': {build: 'stock', listArm: 'legend'},
  'list-stock-images': {build: 'stock', listArm: 'legend-images'},
  'list-stock-fastimage': {build: 'stock', listArm: 'legend-fastimage'},
  'loom-fold': {build: 'js', jsRenderer: 'loom', fold: true},
  'loom-old': {build: 'jsold', jsRenderer: 'loom', fold: true},
  'loom-base': {build: 'jsbase', jsRenderer: 'loom', fold: true},
  // First-screen snapshots on (the store keeps the capture between launches; the first launch of a case captures).
  'loom-snap': {build: 'js', jsRenderer: 'loom', fold: true, snapshot: true},
  'loom-fold-prof': {build: 'jsprof', jsRenderer: 'loom', fold: true},
  'fabric-prof': {build: 'jsprof', jsRenderer: 'fabric'},
  'loom-prof': {build: 'jsprof', jsRenderer: 'loom'},
};
const buildOf = variant => JS_RENDERER_ARMS[variant]?.build ?? variant;

const LOOM_SETTINGS = {
  stock: {renderer: false, js: 'n/a', compileFromSource: false, computeAhead: 'n/a', presentFirst: 'n/a'},
  js: {renderer: true, js: 'background', compileFromSource: true, computeAhead: 'default', presentFirst: 'default'},
  on: {renderer: true, js: 'main', compileFromSource: true, computeAhead: 'default', presentFirst: 'default'},
};

function gitInfo() {
  try {
    const commit = execSync('git rev-parse --short HEAD', {cwd: REPO}).toString().trim();
    const dirty = execSync('git status --porcelain', {cwd: REPO}).toString().trim().length > 0;
    return {commit, dirty};
  } catch {
    return {commit: 'unknown', dirty: false};
  }
}

// Runs one case on one variant. Resolves {valid, reason, metrics, parsed}.
async function runCase(dev, args, variant, c, ctx) {
  await server.reset(args.port, args.network);
  const request = {...c, suite: c.suite.startsWith('tti') ? 'tti' : c.suite === 'glyphs' || c.suite === 'scroll' ? undefined : c.suite, allVariants: [...new Set(args.variants.map(buildOf))], jsRenderer: JS_RENDERER_ARMS[variant]?.jsRenderer, fold: JS_RENDERER_ARMS[variant]?.fold === true, listArm: JS_RENDERER_ARMS[variant]?.listArm, snapshot: JS_RENDERER_ARMS[variant]?.snapshot === true};
  const session = dev.launch(buildOf(variant), request, {port: args.port, network: args.network, host: args.host, timeoutSec: args.timeout});
  // The timeout is the time without progress: a case of many host-driven steps (one adb process per typed key) runs for minutes.
  let deadline = Date.now() + args.timeout * 1000;
  const handled = new Set();
  let parsed = parseLines([]);
  let invalid = null;
  if (session.launchState && session.launchState !== 'COLD') invalid = `launch was ${session.launchState}, not COLD`;
  try {
    if (session.selfDriven) {
      // iOS touch suites: an XCUITest case drives the app; the probe lines come back through the server.
      while (!session.exited && Date.now() < deadline) await new Promise(r => setTimeout(r, 500));
      const log = await dev.fetchLog(args.port);
      session.lines = log.lines;
      if (!log.done) invalid = `suite did not finish (xcodebuild exit ${session.exitCode}): ${String(session.output || '').slice(-500)}`;
    }
    while (!invalid && !session.selfDriven) {
      dev.poll(session);
      parsed = parseLines(session.lines);
      if (parsed.error) {
        invalid = `app error: ${parsed.error}`;
        break;
      }
      for (const need of parsed.needs) {
        if (handled.has(need.id)) continue;
        handled.add(need.id);
        deadline = Date.now() + args.timeout * 1000;
        try {
          dev.perform(need);
        } catch (e) {
          invalid = `driver: ${e.message}`;
          break;
        }
        await server.ack(args.port, need.id);
      }
      if (invalid) break;
      if (parsed.done) break;
      if (!dev.alive(session)) {
        invalid = `app exited before the case finished: ${dev.crashLog(session)}`;
        break;
      }
      if (Date.now() > deadline) {
        invalid = `timed out after ${args.timeout}s (screen never reached its ready condition?)`;
        if (dev.captureHang) {
          const dir = path.join(OUT_DIR, 'hangs', `${Date.now()}-${variant}-${c.suite}${c.screen ? '-' + c.screen : ''}`);
          dev.captureHang(session, dir);
          invalid += ` [captured in ${dir}]`;
        }
        break;
      }
      await new Promise(r => setTimeout(r, 250));
    }
    dev.poll(session);
    parsed = parseLines(session.lines);
    // The profiling build logs `loom-profile` lines; keep them beside the results.
    const prof = session.lines.filter(l => l.includes('[bench] loom-profile') || l.includes('[bench] commits ') || l.includes('[bench] fibers ') || l.includes('[bench] w1stats ') || l.includes('[bench] sigcost ') || l.includes('[hostdump] '));
    if (prof.length) fs.appendFileSync((args.out || 'profile') + '.profile.jsonl', JSON.stringify({variant, suite: c.suite, screen: c.screen ?? null, lines: prof}) + '\n');
  } finally {
    dev.stop(session);
  }
  const extra = {};
  if (Number.isFinite(session.totalTimeMs)) extra['launch.total_time_ms'] = session.totalTimeMs;
  return {valid: !invalid, reason: invalid, metrics: buildMetrics(parsed, extra), parsed, launchState: session.launchState};
}

// The device holds one build at a time (`--slot`): install the variant's build when another one is there, then launch it
// once uncounted, since the first launch after an install also builds the system's launch caches.
async function ensureInstalled(dev, args, variant) {
  if (!args.slot || dev.installed === buildOf(variant)) return;
  dev.installLikeStore(buildOf(variant));
  const r = await runCase(dev, args, variant, {suite: 'prime'}, {});
  if (!r.valid) console.log(`  prime ${variant} failed: ${r.reason}`);
}

async function main() {
  const args = parseArgs(process.argv.slice(2));
  fs.mkdirSync(OUT_DIR, {recursive: true});
  const dev = args.platform === 'android' ? new AndroidDevice(args.device) : new IosDevice(args.device, {products: args.products, slot: args.slot, team: args.team, udid: args.udid, simulator: args.simulator, ddRoot: path.join(OUT_DIR, 'ios-dd')});
  const srv = await server.ensureServer(args.port);
  console.log(srv.attached ? `attached to the data server on :${args.port}` : `started the data server on :${args.port}`);
  if (!(await server.healthy(args.port))) throw new Error('data server is not reachable');
  await server.setProfile(args.port, args.network);
  // `--host <Mac LAN ip>`: the device reaches the server over Wi-Fi instead of the adb reverse tunnel.
  if (args.platform === 'android' && !args.host) dev.reverse(args.port);
  dev.prepare();

  if (!args.noInstall && !args.slot) {
    for (const v of new Set(args.variants.map(buildOf))) {
      const artifact = args.platform === 'android' ? path.join(args.apkDir || OUT_DIR, `app-${v}.apk`) : v;
      console.log(`installing ${v}`);
      dev.installLikeStore(v, artifact);
    }
    // One uncounted launch per variant fills the SQLite store, MMKV and image caches the way a
    // returning user's device would have them.
    for (const v of args.variants) {
      console.log(`priming ${v}`);
      const r = await runCase(dev, args, v, {suite: 'prime'}, {});
      if (!r.valid) console.log(`  prime failed: ${r.reason}`);
    }
  }

  // Every measured build is the compiled one a store delivers, also with --no-install.
  const compile = {};
  if (args.platform === 'android') {
    for (const v of new Set(args.variants.map(buildOf))) {
      compile[v] = dev.ensureCompiled(v);
      console.log(`${v}: compiled as ${compile[v]}`);
    }
  }

  const cases = expandCases(args.suites);
  // Each screen's first launch fills the persisted query cache (the app is local-first); the measured
  // cold starts then draw their first viewport from it. `tti-net` cases clear it instead.
  if (!args.noWarm) {
    const warm = cases.filter(x => x.suite === 'tti');
    for (const [c, v] of args.slot ? args.variants.flatMap(v => warm.map(c => [c, v])) : warm.flatMap(c => args.variants.map(v => [c, v]))) {
      await ensureInstalled(dev, args, v);
      const r = await runCase(dev, args, v, c, {}).catch(e => ({valid: false, reason: String(e.message || e)}));
      if (!r.valid) console.log(`  warm-up ${v}/${c.screen} failed: ${r.reason}`);
    }
  }

  const out = args.out || path.join(OUT_DIR, `${args.device.replace(/[^\w.-]/g, '_')}-${new Date().toISOString().slice(0, 10)}.jsonl`);
  const meta = {...gitInfo(), device: dev.describe(), compile, platform: args.platform, network: args.network, server: await server.state(args.port)};
  const invalid = {};
  for (let round = 0; round < args.rounds; round++) {
    // Rotate the variant order every round: A B C, B C A, C A B ...
    const order = args.variants.map((_, i) => args.variants[(i + round) % args.variants.length]);
    // With one slot a round is every case on one build, then every case on the next.
    const pairs = args.slot ? order.flatMap(v => cases.map(c => [c, v])) : cases.flatMap(c => order.map(v => [c, v]));
    for (const [c, variant] of pairs) {
      await ensureInstalled(dev, args, variant);
      let r;
      // iOS can hand the app a prewarmed process (ActivePrewarm); that is not a cold start, so relaunch.
      for (let attempt = 0; attempt < 3; attempt++) {
        try {
          r = await runCase(dev, args, variant, c, {});
        } catch (e) {
          r = {valid: false, reason: String(e.message || e), metrics: [], parsed: {}};
        }
        if (!r.metrics.some(m => m.metric === 'startup.prewarm' && m.value === 1)) break;
        console.log(`  ${variant}/${c.suite}: prewarmed launch, retrying`);
        r = {...r, valid: false, reason: 'prewarmed launch'};
      }
      const key = `${variant}/${c.suite}${c.screen ? ':' + c.screen : ''}`;
      // An infrastructure failure (the app's SQLite busy, a screen that never became ready) gets one more try.
      if (!r.valid && /busy|timed out/.test(r.reason || '')) {
        console.log(`  ${key}: ${r.reason.slice(0, 80)}, retrying once`);
        try {
          r = await runCase(dev, args, variant, c, {});
        } catch (e) {
          r = {valid: false, reason: String(e.message || e), metrics: [], parsed: {}};
        }
      }
      if (!r.valid) invalid[key] = (invalid[key] || 0) + 1;
      const base = {ts: new Date().toISOString(), round, variant, loom: {...(LOOM_SETTINGS[buildOf(variant)] ?? {}), jsRenderer: JS_RENDERER_ARMS[variant]?.jsRenderer ?? null}, suite: c.suite, screen: c.screen ?? null, order: order.join('>'), valid: r.valid, reason: r.reason ?? undefined, ...meta};
      const lines = r.metrics.length ? r.metrics : [{metric: 'run', value: r.valid ? 1 : 0, samples: []}];
      for (const m of lines) fs.appendFileSync(out, JSON.stringify({...base, metric: m.metric, value: m.value, samples: m.samples}) + '\n');
      const headline = r.metrics.find(m => /^tti\..*\.committed$/.test(m.metric));
      console.log(`round ${round} ${key}: ${r.valid ? 'ok' : 'INVALID ' + r.reason}${headline ? ` ${headline.metric}=${headline.value.toFixed(0)}ms` : ''}`);
    }
  }
  console.log(`\nresults: ${out}`);
  if (Object.keys(invalid).length) console.log('invalid runs:', JSON.stringify(invalid));
  if (srv.child) srv.child.kill();
}

main().catch(e => {
  console.error(e);
  process.exit(1);
});
