'use strict';
// iOS device adapter (devicectl). Launches attach to the console and stream the probe's stderr.
// Touch driving needs an XCUITest target that is not part of this app yet: suites whose steps need
// touches are reported as unsupported on iOS; the `tti` and `prime` suites work.
const {execFileSync, spawn} = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');
const http = require('http');

/** The arm's launch arguments: the JS renderer, the fold compiler, the llbench list. */
function armArgs(request) {
  const args = [];
  if (request.jsRenderer) args.push('-LoomJsRenderer', request.jsRenderer);
  args.push('-LoomJsFold', request.fold ? 'YES' : 'NO');
  args.push('-LoomSnapshot', request.snapshot ? '1' : '0');
  // A snapshot is keyed by the launch key, so each screen needs its own (the URL Android launches with).
  const key = request.suite
    ? `loombench://suite/${request.suite}${request.screen ? `?screen=${request.screen}` : ''}`
    : request.screen ? `loombench://screen/${request.screen}` : null;
  if (key) args.push('-LoomSnapshotLaunchKey', key);
  if (request.listArm) args.push('-BenchListArm', request.listArm);
  if (request.listScroll) args.push('-BenchListScroll', '1');
  return args;
}

class IosDevice {
  constructor(device, {products, bundlePrefix = 'com.loombenchapp.bench', slot, team, udid, ddRoot, simulator = false} = {}) {
    this.simulator = simulator;
    this.device = device; // devicectl (CoreDevice) identifier
    this.udid = udid || device; // xcodebuild destination id
    this.team = team;
    this.ddRoot = ddRoot;
    this.testrun = null;
    this.products = products;
    // `slot`: every variant is built with this one bundle id and installed over the others (a free team allows three apps).
    this.slot = slot;
    this.installed = null;
    this.bundle = v => `${bundlePrefix}.${slot || v}`;
  }

  devicectl(timeoutMs, ...cmd) {
    return execFileSync('xcrun', ['devicectl', ...cmd], {encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 64 * 1024 * 1024, timeout: timeoutMs, killSignal: 'SIGKILL'});
  }

  describe() {
    return {udid: this.device, platform: 'ios'};
  }
  prepare() {}

  installLikeStore(variant) {
    const app = path.join(this.products, variant, 'LoomBenchApp.app');
    if (this.simulator) execFileSync('xcrun', ['simctl', 'install', this.device, app], {stdio: 'ignore'});
    else this.devicectl(300_000, 'device', 'install', 'app', '--device', this.device, app);
    this.installed = variant;
  }

  stopAll(variants) {
    if (this.simulator) {
      for (const v of ['stock', 'js', 'on']) {
        try { execFileSync('xcrun', ['simctl', 'terminate', this.device, this.bundle(v)], {stdio: 'ignore'}); } catch {}
      }
      return;
    }
    const tmp = path.join(os.tmpdir(), `loom-bench-procs-${process.pid}.json`);
    try {
      this.devicectl(60_000, 'device', 'info', 'processes', '--device', this.device, '--json-output', tmp);
      const running = JSON.parse(fs.readFileSync(tmp, 'utf8')).result?.runningProcesses ?? [];
      for (const proc of running) {
        if (/LoomBenchApp\.app\//.test(proc.executable ?? '')) {
          try {
            this.devicectl(30_000, 'device', 'process', 'terminate', '--device', this.device, '--pid', String(proc.processIdentifier));
          } catch {}
        }
      }
    } catch {}
  }

  // The UI-test runner is built once per session (signed with the team), then reused by every
  // touch case through test-without-building.
  buildUiTests() {
    if (this.testrun) return;
    const app = path.resolve(__dirname, '../../ios');
    const dd = path.join(this.ddRoot, this.simulator ? 'uitests-sim' : 'uitests');
    console.log('building the XCUITest driver');
    const signing = this.simulator ? ['CODE_SIGNING_ALLOWED=NO'] : [`DEVELOPMENT_TEAM=${this.team}`, 'CODE_SIGN_STYLE=Automatic', '-allowProvisioningUpdates'];
    execFileSync('xcodebuild', ['build-for-testing', '-workspace', 'LoomBenchApp.xcworkspace', '-scheme', 'LoomBenchUITests', '-destination', `id=${this.udid}`, '-derivedDataPath', dd, ...signing], {cwd: app, stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 256 * 1024 * 1024, timeout: 900_000});
    const products = path.join(dd, 'Build/Products');
    this.testrun = path.join(products, fs.readdirSync(products).find(f => f.endsWith('.xctestrun')));
  }

  fetchLog(port) {
    return new Promise(resolve => {
      http.get({host: '127.0.0.1', port, path: '/control/log/get', agent: false, timeout: 5000}, res => {
        let d = '';
        res.on('data', c => (d += c));
        res.on('end', () => {
          try { resolve(JSON.parse(d)); } catch { resolve({done: false, lines: []}); }
        });
      }).on('error', () => resolve({done: false, lines: []}));
    });
  }

  // Touch suites run inside an XCUITest case that launches the app cold and drives it.
  launchDriven(variant, request, {port, network, host, timeoutSec}) {
    this.buildUiTests();
    const env = {...process.env, TEST_RUNNER_BENCH_SERVER: `http://${host}:${port}`, TEST_RUNNER_BENCH_BUNDLE: this.bundle(variant),
      TEST_RUNNER_BENCH_SUITE: request.suite, TEST_RUNNER_BENCH_NETWORK: network, TEST_RUNNER_BENCH_TIMEOUT: String(timeoutSec),
      TEST_RUNNER_BENCH_ARGS: armArgs(request).join(' ')};
    const child = spawn('xcodebuild', ['test-without-building', '-xctestrun', this.testrun, '-destination', `id=${this.udid}`, '-only-testing:LoomBenchUITests/LoomBenchUITests/testRunSuite'], {env, stdio: ['ignore', 'pipe', 'pipe']});
    const session = {child, variant, lines: [], seen: 0, exited: false, selfDriven: true, port, launchState: 'COLD', totalTimeMs: NaN, output: ''};
    const onData = c => (session.output += c.toString());
    child.stdout.on('data', onData);
    child.stderr.on('data', onData);
    child.on('exit', code => { session.exited = true; session.exitCode = code; });
    return session;
  }

  // `--host usb`: the phone reaches the Mac over the CoreDevice USB tunnel instead of Wi-Fi. The tunnel's
  // addresses change whenever it is reopened, so the Mac's end is looked up at each launch (the phone is
  // `<prefix>::1`, the Mac `<prefix>::2`). The data server must also listen on IPv6 there (a proxy on `::`).
  usbHost() {
    const read = () => /tunnel ?IP ?Address:\s*(\S+)::1\b/i.exec(this.devicectl(30_000, 'device', 'info', 'details', '--device', this.device));
    let m = read();
    // An idle tunnel is closed; a command that needs it (the process list) opens it again.
    if (!m) { this.devicectl(30_000, 'device', 'info', 'processes', '--device', this.device); m = read(); }
    if (!m) throw new Error('no USB tunnel to the device');
    return `[${m[1]}::2]`;
  }

  launch(variant, request, {port, network, host, timeoutSec = 240}) {
    this.stopAll(request.allVariants);
    if (host === 'usb' && !this.simulator) host = this.usbHost();
    // BENCH_IOS_CONSOLE=1: a suite that only runs in-app controllers (no touches) needs no XCUITest driver; the app runs it
    // from `-BenchSuite` and prints its marks to the console, as for tti.
    if (request.suite && !request.suite.startsWith('tti') && process.env.BENCH_IOS_CONSOLE !== '1') {
      return this.launchDriven(variant, request, {port, network, host, timeoutSec});
    }
    const args = this.simulator
      ? ['simctl', 'launch', '--console', '--terminate-running-process', this.device, this.bundle(variant), '-BenchServer']
      : ['devicectl', 'device', 'process', 'launch', '--device', this.device, '--terminate-existing', '--console', this.bundle(variant), '--', '-BenchServer'];
    args.push(`http://${host}:${port}`, '-BenchNetwork', network);
    if (request.screen) args.push('-BenchScreen', request.screen);
    if (request.suite) args.push('-BenchSuite', request.suite);
    if (request.noCache) args.push('-BenchNoCache', '1');
    args.push(...armArgs(request));
    const child = spawn('xcrun', args, {stdio: ['ignore', 'pipe', 'pipe']});
    const session = {child, variant, lines: [], seen: 0, buffer: '', exited: false, launchState: 'COLD', totalTimeMs: NaN, pid: null};
    const onData = chunk => {
      session.buffer += chunk.toString();
      const parts = session.buffer.split('\n');
      session.buffer = parts.pop();
      for (const l of parts) if (/LoomBench /.test(l)) session.lines.push(l.slice(l.indexOf('LoomBench ')));
      // devicectl prints the pid at launch.
      const m = chunk.toString().match(/process identifier (\d+)|pid[: ]+(\d+)/i);
      if (m && !session.pid) session.pid = Number(m[1] || m[2]);
    };
    child.stdout.on('data', onData);
    child.stderr.on('data', onData);
    child.on('exit', () => (session.exited = true));
    return session;
  }

  poll(session) {
    const fresh = session.lines.slice(session.seen);
    session.seen = session.lines.length;
    return fresh;
  }
  alive(session) {
    return !session.exited;
  }
  crashLog() {
    return '';
  }
  stop(session) {
    try {
      if (!session.exited) session.child.kill('SIGINT');
    } catch {}
    this.stopAll([]);
  }
  perform(need) {
    throw new Error(`the iOS touch driver (XCUITest) is not implemented; cannot perform ${need.action}`);
  }
}

module.exports = {IosDevice};
