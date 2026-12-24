// Refuses to go on with an app that does not reach its first screen: launches it and waits for the probe's `ready`
// snapshot (written when the app's root has mounted). A launch crash fails here with the JS error, not as missing snapshots.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {execFileSync} from 'node:child_process';

const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

export async function launchSmoke(platform, flavor, serial, timeoutMs = 30000) {
  const pkg = `com.loom.rntester.${flavor}`;
  const adb = (...a) => execFileSync('adb', ['-s', serial, ...a], {encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 256e6});
  const sim = (...a) => execFileSync('xcrun', ['simctl', ...a], {encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe']});
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-smoke-'));
  const ready = () => {
    try {
      if (platform === 'android') adb('pull', `/sdcard/Android/data/${pkg}/files/oracle/.`, dir);
      else fs.cpSync(path.join(sim('get_app_container', serial, pkg, 'data').trim(), 'Documents/oracle'), dir, {recursive: true});
    } catch {}
    return fs.readdirSync(dir).some(name => name.endsWith('.json') && JSON.parse(fs.readFileSync(path.join(dir, name), 'utf8')).label === 'ready');
  };
  if (platform === 'android') {
    adb('shell', 'am', 'force-stop', pkg);
    adb('shell', 'rm', '-rf', `/sdcard/Android/data/${pkg}/files/oracle`);
    adb('logcat', '-c');
    adb('shell', 'am', 'start', '-n', `${pkg}/com.loom.rntester.MainActivity`);
  } else {
    try { sim('terminate', serial, pkg); } catch {}
    try { fs.rmSync(path.join(sim('get_app_container', serial, pkg, 'data').trim(), 'Documents/oracle'), {recursive: true, force: true}); } catch {}
    sim('launch', serial, pkg);
  }
  for (const start = Date.now(); Date.now() - start < timeoutMs; await sleep(1000)) {
    if (ready()) {
      fs.rmSync(dir, {recursive: true, force: true});
      return;
    }
  }
  fs.rmSync(dir, {recursive: true, force: true});
  const errors = platform === 'android'
    ? adb('logcat', '-d').split('\n').filter(line => /ReactNativeJS|FATAL EXCEPTION|runtime not ready/.test(line)).slice(0, 8).join('\n')
    : '';
  throw new Error(`${pkg} did not reach its first screen within ${timeoutMs / 1000}s\n${errors}`);
}
