#!/usr/bin/env node
// Pixel pass: screenshots of every RNTester screen (module page, named example, every scroll viewport), then a
// pixel diff of Loom against Stock with a mask of the pixels that differ between two Stock runs.
//   node scripts/pixels.mjs screens  <android|ios> <stock|loom|native> <light|dark> <out dir> [serial|udid]   capture
//   node scripts/pixels.mjs diff     <android|ios> <light|dark> <stock A dir> <stock B dir> <loom dir>   compare + report
// Captures are <out dir>/<screen>/<page>.png; the screen list comes from the app's probe://screens dump.
// The default pass is the reduced one: light mode shows each screen's first viewport only, dark mode only the screens of
// dark-screens.json (colour and appearance dependent ones). `--full` (or FULL=1) captures every viewport of every screen
// in either appearance, for the end-to-end sign-off. Loom flows' end states are compared by `diff` too: see run-flows-ios.sh.
import fs from 'node:fs';
import path from 'node:path';
import {execFileSync, spawn} from 'node:child_process';
import {launchSmoke} from './launch-smoke.mjs';

const full = process.argv.includes('--full') || process.env.FULL === '1';
const [mode, platform, ...rest] = process.argv.slice(2).filter(a => a !== '--full');
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const reports = process.env.LOOM_ORACLE_REPORTS ?? '/Volumes/Data/loom-oracle-reports';
const maxPages = full ? 14 : 1;
const safe = name => name.replace(/[^A-Za-z0-9._-]+/g, '_');

/** The snapshot named `label` among the files the probe wrote into `dir`. */
function snapshotIn(dir, label) {
  if (!fs.existsSync(dir)) return null;
  for (const name of fs.readdirSync(dir).filter(f => f.endsWith('.json')).sort()) {
    const value = JSON.parse(fs.readFileSync(path.join(dir, name), 'utf8'));
    if (value.label === label) return value;
  }
  return null;
}

function device(platform, flavor, serial) {
  const pkg = `com.loom.rntester.${flavor}`;
  const scheme = flavor === 'stock' ? 'rntester-legacy' : flavor === 'native' ? 'rntester-native' : 'rntester';
  if (platform === 'android') {
    const adb = (...a) => execFileSync('adb', ['-s', serial, ...a], {stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 64e6});
    return {
      scheme,
      open: url => adb('shell', 'am', 'start', '-a', 'android.intent.action.VIEW', '-d', `'${encodeURI(url)}'`, pkg),
      launch: () => { adb('shell', 'am', 'force-stop', pkg); adb('shell', 'am', 'start', '-n', `${pkg}/com.loom.rntester.MainActivity`); },
      shot: file => fs.writeFileSync(file, adb('exec-out', 'screencap', '-p')),
      appearance: dark => adb('shell', 'cmd', 'uimode', 'night', dark ? 'yes' : 'no'),
      prepare: () => { adb('shell', 'settings', 'put', 'system', 'font_scale', '1.0'); adb('shell', 'settings', 'put', 'global', 'animator_duration_scale', '0'); },
      clearSnapshots: () => adb('shell', 'rm', '-rf', `/sdcard/Android/data/${pkg}/files/oracle`),
      pullSnapshots: into => { fs.mkdirSync(into, {recursive: true}); adb('pull', `/sdcard/Android/data/${pkg}/files/oracle/.`, into); },
    };
  }
  const sim = (...a) => execFileSync('xcrun', ['simctl', ...a], {stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 64e6});
  return {
    scheme,
    open: url => sim('openurl', serial, encodeURI(url)),
    launch: () => { try { sim('terminate', serial, pkg); } catch {} sim('launch', serial, pkg); },
    shot: file => sim('io', serial, 'screenshot', '--type=png', file),
    appearance: dark => sim('ui', serial, 'appearance', dark ? 'dark' : 'light'),
    prepare: () => {},
    clearSnapshots: () => fs.rmSync(path.join(sim('get_app_container', serial, pkg, 'data').toString().trim(), 'Documents/oracle'), {recursive: true, force: true}),
    pullSnapshots: into => fs.cpSync(path.join(sim('get_app_container', serial, pkg, 'data').toString().trim(), 'Documents/oracle'), into, {recursive: true}),
  };
}

if (mode === 'screens') {
  const [flavor, appearance, outDir, serial = platform === 'android' ? 'emulator-5554' : process.env.IOS_UDID] = rest;
  const d = device(platform, flavor, serial);
  fs.mkdirSync(outDir, {recursive: true});
  d.prepare();
  d.appearance(appearance === 'dark');
  await launchSmoke(platform, flavor, serial);
  d.launch();
  d.clearSnapshots();
  await sleep(9000);
  d.open(`${d.scheme}://probe/screens`);
  await sleep(platform === 'ios' ? 12000 : 4000);
  d.pullSnapshots(path.join(outDir, 'probe'));
  const listing = snapshotIn(path.join(outDir, 'probe'), 'screens');
  if (listing == null) throw new Error('no screen list from the probe');
  const excluded = JSON.parse(fs.readFileSync(new URL('../excluded-examples.json', import.meta.url), 'utf8'));
  const screens = [];
  for (const mod of listing.modules) {
    if (mod.key in excluded) continue;
    screens.push({id: mod.key, url: `${d.scheme}://example/${mod.key}`});
    for (const ex of mod.examples) {
      if (ex.name == null || ex.hidden || (ex.platform != null && ex.platform !== platform)) continue;
      screens.push({id: `${mod.key}__${ex.name}`, url: `${d.scheme}://example/${mod.key}/${ex.name}`});
    }
  }
  fs.writeFileSync(path.join(outDir, 'screens.json'), JSON.stringify(screens, null, 1));
  const only = process.env.ONLY?.split(',');
  const darkOnly = appearance === 'dark' && !full ? JSON.parse(fs.readFileSync(new URL('../dark-screens.json', import.meta.url), 'utf8')) : null;
  for (const screen of screens) {
    if (only != null && !only.some(o => screen.id.startsWith(o))) continue;
    if (darkOnly != null && !darkOnly.some(o => screen.id === o || screen.id.startsWith(o + '__'))) continue;
    const dir = path.join(outDir, safe(screen.id));
    fs.mkdirSync(dir, {recursive: true});
    try {
      d.open(screen.url);
      await sleep(3000);
      let previous = null;
      for (let page = 0; page < maxPages; page++) {
        const file = path.join(dir, `${page}.png`);
        d.shot(file);
        const bytes = fs.readFileSync(file);
        if (previous != null && bytes.equals(previous)) { fs.rmSync(file); break; }
        previous = bytes;
        d.open(`${d.scheme}://probe/scroll`);
        await sleep(1200);
      }
    } catch (error) {
      fs.writeFileSync(path.join(dir, 'error.txt'), String(error.message));
    }
  }
  console.log(`${screens.length} screens captured to ${outDir}`);
} else if (mode === 'diff') {
  const [appearance, dirA, dirB, dirLoom] = rest;
  const {PNG} = await import('pngjs');
  const pixelmatch = (await import('pixelmatch')).default;
  const read = file => PNG.sync.read(fs.readFileSync(file));
  const out = path.join(reports, 'pixels', platform, appearance);
  fs.rmSync(out, {recursive: true, force: true});
  const rows = [];
  for (const id of fs.readdirSync(dirA).filter(n => fs.statSync(path.join(dirA, n)).isDirectory())) {
    for (const name of fs.readdirSync(path.join(dirA, id)).filter(n => n.endsWith('.png'))) {
      const a = path.join(dirA, id, name), b = path.join(dirB, id, name), l = path.join(dirLoom, id, name);
      const row = {id, page: name};
      if (!fs.existsSync(l)) { row.status = 'missing under Loom'; rows.push(row); continue; }
      const A = read(a), L = read(l);
      if (A.width !== L.width || A.height !== L.height) { row.status = 'size differs'; rows.push(row); continue; }
      const noise = new Uint8Array(A.width * A.height);
      if (fs.existsSync(b)) {
        const B = read(b);
        const delta = new PNG({width: A.width, height: A.height});
        pixelmatch(A.data, B.data, delta.data, A.width, A.height, {threshold: 0, includeAA: true, diffMask: true});
        for (let i = 0; i < noise.length; i++) if (delta.data[i * 4 + 3] !== 0 && (delta.data[i * 4] !== 0 || delta.data[i * 4 + 1] !== 0)) noise[i] = 1;
      }
      // Grow the mask by one pixel so anti-aliased edges of a moving element are covered.
      const wide = new Uint8Array(noise.length);
      for (let y = 0; y < A.height; y++) for (let x = 0; x < A.width; x++) if (noise[y * A.width + x]) {
        for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
          const xx = x + dx, yy = y + dy;
          if (xx >= 0 && yy >= 0 && xx < A.width && yy < A.height) wide[yy * A.width + xx] = 1;
        }
      }
      const diff = new PNG({width: A.width, height: A.height});
      const raw = pixelmatch(A.data, L.data, diff.data, A.width, A.height, {threshold: 0, includeAA: true});
      let real = 0, masked = 0;
      for (let i = 0; i < wide.length; i++) {
        const differs = A.data[i * 4] !== L.data[i * 4] || A.data[i * 4 + 1] !== L.data[i * 4 + 1] || A.data[i * 4 + 2] !== L.data[i * 4 + 2];
        if (differs) wide[i] ? masked++ : real++;
      }
      Object.assign(row, {raw, real, masked, status: real === 0 ? 'identical' : 'differs'});
      if (real > 0 || masked > 0) {
        const dest = path.join(out, safe(id));
        fs.mkdirSync(dest, {recursive: true});
        fs.writeFileSync(path.join(dest, `${name}.diff.png`), PNG.sync.write(diff));
        fs.copyFileSync(a, path.join(dest, `${name}.stock.png`));
        fs.copyFileSync(l, path.join(dest, `${name}.loom.png`));
      }
      rows.push(row);
    }
  }
  const count = s => rows.filter(r => r.status === s).length;
  const esc = s => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;');
  const summary = `viewports compared ${rows.length}: identical ${count('identical')}, differing ${count('differs')}, other ${rows.length - count('identical') - count('differs')}`;
  fs.mkdirSync(out, {recursive: true});
  fs.writeFileSync(path.join(out, 'index.html'), `<!doctype html><meta charset=utf-8><title>Loom pixel diff</title><body style="font:14px system-ui;margin:24px"><h1>${esc(platform)} ${esc(appearance)}</h1><p>${summary}</p><table>${rows
    .filter(r => r.status !== 'identical')
    .map(r => `<tr><td>${esc(r.id)}/${esc(r.page)}</td><td>${esc(r.status)}</td><td>${r.real ?? ''} real, ${r.masked ?? ''} masked</td><td>${r.real != null ? `<a href="${safe(r.id)}/${r.page}.diff.png">diff</a>` : ''}</td></tr>`)
    .join('')}</table>`);
  fs.writeFileSync(path.join(out, 'rows.json'), JSON.stringify(rows, null, 1));
  console.log(summary + `; report ${path.join(out, 'index.html')}`);
  process.exit(count('identical') === rows.length ? 0 : 1);
} else {
  console.error('usage: pixels.mjs screens|diff ...');
  process.exit(2);
}
