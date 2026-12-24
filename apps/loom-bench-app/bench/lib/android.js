'use strict';
// Android device adapter: store-like install, cold launch, log collection and the native input
// driver. Every adb call has a deadline (wireless adb can stall forever).
const {execFileSync} = require('child_process');
const fs = require('fs');
const path = require('path');

const sleep = ms => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);

class AndroidDevice {
  constructor(serial) {
    this.serial = serial;
    this.pkg = v => `com.loombenchapp.${v}`;
    this.size = null;
    this.hierarchyCache = null;
  }

  adb(timeoutMs, ...cmd) {
    try {
      return execFileSync('adb', ['-s', this.serial, ...cmd], {encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 64 * 1024 * 1024, timeout: timeoutMs, killSignal: 'SIGKILL'});
    } catch (e) {
      if (e.code === 'ETIMEDOUT' || e.signal === 'SIGKILL') throw new Error(`adb timed out: ${cmd.join(' ').slice(0, 100)}`);
      throw e;
    }
  }
  sh(command, timeoutMs = 60_000) {
    return this.adb(timeoutMs, 'shell', command);
  }
  trySh(command) {
    try {
      return this.sh(command);
    } catch {
      return null;
    }
  }

  describe() {
    const prop = p => (this.trySh(`getprop ${p}`) || '').trim();
    return {serial: this.serial, model: prop('ro.product.model'), android: prop('ro.build.version.release'), abi: prop('ro.product.cpu.abi')};
  }

  prepare() {
    // Pin the panel and keep the screen on, best effort (some vendors refuse the shell).
    this.trySh('settings put system peak_refresh_rate 120');
    this.trySh('settings put system min_refresh_rate 120');
    this.trySh('svc power stayon true') ?? this.trySh('settings put global stay_on_while_plugged_in 7');
    this.trySh('input keyevent KEYCODE_WAKEUP');
    this.trySh('wm dismiss-keyguard');
  }

  // The install a store makes: clean install, baseline profile installed by androidx.profileinstaller,
  // then speed-profile ahead-of-time compilation (as apps/loom-test-app/bench/run.js does).
  installLikeStore(variant, apk) {
    this.trySh(`pm uninstall ${this.pkg(variant)}`);
    // An incremental install (adb's default beside an .idsig file) has no place for compiled code: the app stays uncompiled.
    this.adb(300_000, 'install', '--no-incremental', apk);
    this.trySh(`am broadcast -a androidx.profileinstaller.action.INSTALL_PROFILE -n ${this.pkg(variant)}/androidx.profileinstaller.ProfileInstallReceiver`);
    sleep(1500);
    this.sh(`am force-stop ${this.pkg(variant)}`);
    this.adb(300_000, 'shell', `cmd package compile -f -m ${process.env.COMPILE_MODE || 'speed-profile'} ${this.pkg(variant)}`);
  }

  compileMode() {
    return process.env.COMPILE_MODE || 'speed-profile';
  }

  /** The ART compilation status of a variant's install (`verify`, `speed-profile`, ...), or null. */
  compileStatus(variant) {
    const out = this.trySh('dumpsys package dexopt') || '';
    const m = out.match(new RegExp(`\\[${this.pkg(variant).replace(/\./g, '\\.')}\\]\\s+path:[^\\n]*\\n\\s+\\w+: \\[status=([\\w-]+)\\]`));
    return m ? m[1] : null;
  }

  /**
   * A measurement must run on the compiled build a store delivers. An install made by hand (adb install,
   * a gradle run) is only verified, so this compiles it with the baseline profile when it is not, and
   * throws when it still is not in the wanted mode.
   */
  ensureCompiled(variant) {
    const want = this.compileMode();
    if (this.compileStatus(variant) === want) return want;
    this.trySh(`am broadcast -a androidx.profileinstaller.action.INSTALL_PROFILE -n ${this.pkg(variant)}/androidx.profileinstaller.ProfileInstallReceiver`);
    sleep(1500);
    this.sh(`am force-stop ${this.pkg(variant)}`);
    this.adb(300_000, 'shell', `cmd package compile -f -m ${want} ${this.pkg(variant)}`);
    const got = this.compileStatus(variant);
    if (got !== want) throw new Error(`${this.pkg(variant)} is compiled as ${got}, not ${want}`);
    return got;
  }

  // adb reverse makes the Mac's server reachable as localhost on the device.
  reverse(port) {
    this.adb(30_000, 'reverse', `tcp:${port}`, `tcp:${port}`);
  }

  stopAll(variants) {
    for (const v of variants) this.trySh(`am force-stop ${this.pkg(v)}`);
  }

  /** Cold launch; returns a session to poll. `request` = {screen?, suite?}. */
  launch(variant, request, {port, network, host}) {
    this.stopAll(request.allVariants);
    // The JS renderer is read at app startup, so the property is set before the cold start.
    if (request.jsRenderer) this.sh(`setprop debug.loom.js_renderer ${request.jsRenderer}`);
    this.sh(`setprop debug.loom.js_fold ${request.fold ? 1 : 0}`);
    this.sh(`setprop debug.loom.bench_list_arm ${request.listArm || 'none'}`);
    this.sh(`setprop debug.loom.snapshot ${request.snapshot ? 1 : 0}`);
    // The feed paginates from the network; a persisted query cache from an earlier run would serve it without requests.
    if (request.suite === 'feed') this.trySh(`pm clear ${this.pkg(variant)}`);
    this.adb(30_000, 'logcat', '-b', 'all', '-c');
    // The screen rides in the URL too: a snapshot is keyed by the launch URL, so each screen needs its own.
    const url = request.suite
      ? `loombench://suite/${request.suite}${request.screen ? `?screen=${request.screen}` : ''}`
      : `loombench://screen/${request.screen}`;
    const args = ['shell', 'am', 'start', '-S', '-W', '-a', 'android.intent.action.VIEW', '-d', `'${url}'`, '-n', `${this.pkg(variant)}/com.loombenchapp.MainActivity`, '--es', 'server', `http://${host || 'localhost'}:${port}`, '--es', 'network', network];
    if (request.screen && request.suite) args.push('--es', 'screen', request.screen);
    if (request.noCache) args.push('--ez', 'nocache', 'true');
    const out = this.adb(90_000, ...args);
    const launchState = (out.match(/LaunchState: (\w+)/) || [])[1];
    const total = out.match(/TotalTime: (\d+)/);
    const pids = (this.trySh(`pidof ${this.pkg(variant)}`) || '').trim().split(/\s+/).map(Number).filter(Number.isFinite);
    const pid = pids.length ? Math.max(...pids) : null;
    return {launchState, totalTimeMs: total ? Number(total[1]) : NaN, pid, variant, lines: [], seen: 0};
  }

  // New log lines of the app process since the last call.
  poll(session) {
    const text = this.adb(30_000, 'logcat', '-d', '-v', 'raw', `--pid=${session.pid}`, '-s', 'LoomBench:I', 'ReactNativeJS:I');
    const lines = text.split('\n').filter(Boolean);
    const fresh = lines.slice(session.seen);
    session.seen = lines.length;
    session.lines.push(...fresh);
    return fresh;
  }

  alive(session) {
    const out = (this.trySh(`pidof ${this.pkg(session.variant)}`) || '').trim();
    return out.split(/\s+/).includes(String(session.pid));
  }

  crashLog(session) {
    return (this.trySh(`logcat -b crash -d -v raw -t 30`) || '').slice(0, 600);
  }

  /** A case that stopped making progress: what the app and the device show, kept so a repeat names its cause. */
  captureHang(session, dir) {
    fs.mkdirSync(dir, {recursive: true});
    const pid = session.pid;
    const keep = (name, text) => fs.writeFileSync(path.join(dir, name), text ?? '(unavailable)');
    keep('logcat.txt', this.trySh(`logcat -d -v threadtime --pid=${pid} -t 3000`));
    keep('activity-top.txt', this.trySh('dumpsys activity top'));
    keep('threads.txt', this.trySh(`ps -T -o TID,NAME,S,WCHAN:24 -p ${pid}`));
    keep('meminfo.txt', this.trySh(`dumpsys meminfo ${pid}`));
    keep('views.xml', this.trySh('uiautomator dump /dev/tty'));
    try {
      this.trySh('screencap -p /sdcard/hang.png');
      this.adb(60_000, 'pull', '/sdcard/hang.png', path.join(dir, 'screen.png'));
    } catch {}
  }

  stop(session) {
    this.trySh(`am force-stop ${this.pkg(session.variant)}`);
  }

  // ---- native input -----------------------------------------------------------------------------

  screenSize() {
    if (!this.size) {
      const m = (this.sh('wm size').match(/(\d+)x(\d+)/) || []);
      this.size = {w: Number(m[1]) || 1080, h: Number(m[2]) || 1920};
    }
    return this.size;
  }

  // resource-id of RN views is their testID; bounds come from a UIAutomator hierarchy dump.
  find(target, fresh = true) {
    if (fresh || !this.hierarchyCache) {
      this.sh('uiautomator dump /sdcard/bench-ui.xml', 90_000);
      this.hierarchyCache = this.sh('cat /sdcard/bench-ui.xml', 30_000);
    }
    const re = new RegExp(`resource-id="${target.replace(/[-/\\^$*+?.()|[\]{}]/g, '\\$&')}"[^>]*?bounds="\\[(\\d+),(\\d+)\\]\\[(\\d+),(\\d+)\\]"`);
    const m = this.hierarchyCache.match(re) || this.hierarchyCache.match(new RegExp(`bounds="\\[(\\d+),(\\d+)\\]\\[(\\d+),(\\d+)\\]"[^>]*?resource-id="${target}"`));
    if (!m) return null;
    const [l, t, r, b] = m.slice(1).map(Number);
    return {x: Math.round((l + r) / 2), y: Math.round((t + b) / 2), l, t, r, b};
  }

  perform(need) {
    const {w, h} = this.screenSize();
    const at = target => {
      // Poll for the target before the gesture is issued (the hierarchy dump already sits there), so waiting never lands in a measured window.
      let box = this.find(target);
      for (const end = Date.now() + 5000; !box && Date.now() < end;) box = this.find(target);
      if (!box) throw new Error(`target not found on screen: ${target}`);
      return box;
    };
    switch (need.action) {
      case 'tap': {
        const b = at(need.target);
        this.sh(`input tap ${b.x} ${b.y}`);
        break;
      }
      case 'longPress': {
        const b = at(need.target);
        this.sh(`input swipe ${b.x} ${b.y} ${b.x} ${b.y} ${need.ms ?? 600}`);
        break;
      }
      case 'fling':
        for (let i = 0; i < (need.count ?? 1); i++) {
          // `span` (share of the screen height) and `ms` make a faster fling: the default is half a screen in 110 ms.
          const span = need.span ?? 0.5;
          const [y0, y1] = need.dir === 'up' ? [0.5 + span / 2, 0.5 - span / 2] : [0.5 - span / 2, 0.5 + span / 2];
          this.sh(`input swipe ${w / 2} ${Math.round(h * y0)} ${w / 2} ${Math.round(h * y1)} ${need.ms ?? 110}`);
          if (i < (need.count ?? 1) - 1) sleep(need.gapMs ?? 600);
        }
        break;
      case 'swipe': {
        const box = need.target ? at(need.target) : {x: w / 2, y: h / 2, l: 0, t: 0, r: w, b: h};
        const dx = Math.round((box.r - box.l) * 0.35);
        const dy = Math.round((box.b - box.t) * 0.35);
        const d = {up: [0, -dy], down: [0, dy], left: [-dx, 0], right: [dx, 0]}[need.dir];
        this.sh(`input swipe ${box.x - d[0]} ${box.y - d[1]} ${box.x + d[0]} ${box.y + d[1]} ${need.ms ?? 250}`);
        break;
      }
      case 'type':
        if (need.target) {
          const b = this.find(need.target, false) || at(need.target);
          this.sh(`input tap ${b.x} ${b.y}`);
        }
        // `input text` starts a process per call (about a second on a slow phone), so the keys go out in a few chunks:
        // the step measures the app's handling of the keys, not adb.
        for (let i = 0; i < need.text.length; i += 12) {
          const chunk = need.text.slice(i, i + 12).replace(/ /g, '%s').replace(/[^A-Za-z0-9%._-]/g, c => `\\${c}`);
          this.sh(`input text ${chunk}`);
          if (need.delayMs) sleep(need.delayMs);
        }
        break;
      case 'key': {
        const code = {back: 4, delete: 67, enter: 66}[need.key];
        for (let i = 0; i < (need.count ?? 1); i++) {
          this.sh(`input keyevent ${code}`);
          if (i < (need.count ?? 1) - 1 && need.gapMs) sleep(need.gapMs);
        }
        break;
      }
      default:
        throw new Error(`unsupported action ${need.action}`);
    }
    // Targets move between steps (lists scroll, screens change): never reuse a dump across steps.
    this.hierarchyCache = null;
  }
}

module.exports = {AndroidDevice, sleep};
