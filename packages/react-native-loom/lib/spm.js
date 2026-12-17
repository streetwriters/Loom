'use strict';
// Swift Package Manager on iOS: React Native links prebuilt xcframeworks (`react-native spm`). Loom swaps its own
// core and headers into them and keeps React Native's Hermes and dependencies, so the app links Loom's React.

const fs = require('fs');
const os = require('os');
const path = require('path');
const https = require('https');
const {spawnSync} = require('child_process');
const {findInstalledReactNative} = require('./upstream');

const GROUP_PATH = 'io/github/ammarahm-ed/react-native-artifacts';
const MAVEN_CENTRAL = 'https://repo1.maven.org/maven2';
const RUNTIME_MODULE = 'LoomRuntimeConfig';

function read(file) {
  try {
    return fs.readFileSync(file, 'utf8');
  } catch {
    return null;
  }
}

function readJson(file) {
  try {
    return JSON.parse(read(file));
  } catch {
    return null;
  }
}

/** The app's Xcode project that `react-native spm add` injected, or null for a CocoaPods project. */
function findSpmProject(root) {
  const ios = path.join(root, 'ios');
  if (!fs.existsSync(ios)) return null;
  for (const dir of fs.readdirSync(ios)) {
    if (!dir.endsWith('.xcodeproj')) continue;
    const marker = path.join(ios, dir, '.spm-injected.json');
    if (fs.existsSync(marker)) return {xcodeproj: path.join(ios, dir), marker};
  }
  return null;
}

/** Whether the app is set up for SPM, or could be: no Pods directory and no injected project means CocoaPods. */
function isSpmApp(root) {
  return findSpmProject(root) !== null;
}

/** A Loom switch: environment first (`loom.js` -> LOOM_JS), then ios/Podfile.properties.json. */
function setting(root, key) {
  const env = process.env[key.replace(/^loom\./, 'LOOM_').replace(/([a-z])([A-Z])/g, '$1_$2').toUpperCase()];
  if (env) return env;
  const value = (readJson(path.join(root, 'ios', 'Podfile.properties.json')) || {})[key];
  return value === undefined || value === null ? null : String(value);
}

/** `loom.renderer=false`: plain React Native, so the app links React Native's own core. */
function rendererOff(root) {
  return setting(root, 'loom.renderer') === 'false';
}

function flavorClassifier(root, flavor) {
  if (rendererOff(root)) return 'stock';
  if (flavor === 'release' && setting(root, 'loom.releaseProfiling') === 'true') return 'release-profiling';
  return flavor;
}

function download(url, dest) {
  return new Promise((resolve, reject) => {
    const get = (u, hops) => {
      https
        .get(u, res => {
          if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location && hops < 5) {
            res.resume();
            return get(res.headers.location, hops + 1);
          }
          if (res.statusCode !== 200) {
            res.resume();
            return reject(new Error(`${res.statusCode} for ${u}`));
          }
          const tmp = `${dest}.part`;
          const out = fs.createWriteStream(tmp);
          res.pipe(out);
          out.on('finish', () => out.close(() => (fs.renameSync(tmp, dest), resolve())));
          out.on('error', reject);
        })
        .on('error', reject);
    };
    get(url, 0);
  });
}

function extract(tarball, dir) {
  fs.mkdirSync(dir, {recursive: true});
  const res = spawnSync('tar', ['-xzf', tarball, '-C', dir], {stdio: 'inherit'});
  if (res.status !== 0) throw new Error(`could not extract ${tarball}`);
}

/**
 * Loom's core tarball of a flavor: `--from <dir>` (a folder holding the maven-named tarballs or ios.sh's
 * ReactCore<Flavor>.xcframework.tar.gz), else LOOM_MAVEN_REPOSITORY or Maven Central, cached by version.
 */
async function coreTarball({loomVersion, classifier, from, cacheDir, log}) {
  const named = `react-native-artifacts-${loomVersion}-reactnative-core-${classifier}.tar.gz`;
  if (from) {
    const pascal = classifier.split('-').map(w => w[0].toUpperCase() + w.slice(1)).join('');
    for (const file of [named, `ReactCore${pascal}.xcframework.tar.gz`]) {
      const candidate = path.join(from, file);
      if (fs.existsSync(candidate)) return candidate;
    }
    throw new Error(`no Loom ${classifier} core in ${from} (looked for ${named})`);
  }
  const dest = path.join(cacheDir, named);
  if (fs.existsSync(dest)) return dest;
  const repo = (process.env.LOOM_MAVEN_REPOSITORY || MAVEN_CENTRAL).replace(/\/+$/, '');
  const url = `${repo}/${GROUP_PATH}/${loomVersion}/${named}`;
  fs.mkdirSync(cacheDir, {recursive: true});
  log(`Downloading ${url}`);
  try {
    await download(url, dest);
  } catch (e) {
    throw new Error(`Loom ${loomVersion} has no published iOS core for ${classifier} (${e.message}). Build one, or pass --from <folder>.`);
  }
  return dest;
}

/** React Native's own artifacts of one flavor (Hermes, dependencies, stock core) in a slot directory. */
function downloadStock(rnDir, rnVersion, flavor, slot, log) {
  log(`React Native ${rnVersion} ${flavor} artifacts -> ${slot}`);
  const res = spawnSync(process.execPath, [path.join(rnDir, 'scripts/spm/download-spm-artifacts.js'), '--version', rnVersion, '--flavor', flavor, '--output', slot], {stdio: 'inherit'});
  if (res.status === 0) return;
  // Offline: React Native's own cache slot of an earlier download serves the same files.
  const cached = path.join(os.homedir(), 'Library', 'Caches', 'ReactNative', 'spm-artifacts', rnVersion, flavor);
  if (!fs.existsSync(path.join(cached, 'artifacts.json'))) throw new Error(`React Native's artifact download failed for ${flavor}`);
  log(`Using the cached ${cached}`);
  fs.rmSync(slot, {recursive: true, force: true});
  fs.cpSync(cached, slot, {recursive: true});
}

/** Replaces the slot's React and header xcframeworks with Loom's and points artifacts.json at the slot. */
function swapCore(slot, tarball) {
  const work = fs.mkdtempSync(path.join(slot, '.loom-core-'));
  try {
    extract(tarball, work);
    for (const name of ['React.xcframework', 'ReactNativeHeaders.xcframework']) {
      const from = path.join(work, name);
      if (!fs.existsSync(from)) throw new Error(`${path.basename(tarball)} has no ${name}`);
      fs.rmSync(path.join(slot, name), {recursive: true, force: true});
      fs.renameSync(from, path.join(slot, name));
    }
  } finally {
    fs.rmSync(work, {recursive: true, force: true});
  }
  const file = path.join(slot, 'artifacts.json');
  const artifacts = readJson(file);
  if (!artifacts) throw new Error(`${file} missing`);
  for (const entry of Object.values(artifacts)) {
    if (entry && typeof entry.xcframeworkPath === 'string') entry.xcframeworkPath = path.join(slot, path.basename(entry.xcframeworkPath));
  }
  fs.writeFileSync(file, JSON.stringify(artifacts, null, 2) + '\n');
}

/** The `LoomRuntimeConfig` module: hands `loom.js` to the runtime before `main`, the SPM counterpart of the pod. */
function runtimeConfigSource(js) {
  return `// Generated by react-native-loom (\`loom spm\`) from \`loom.js\`.
#import <Foundation/Foundation.h>

extern void LoomSetJavaScriptOnUIThread(BOOL onUIThread);

@interface LoomRuntimeConfig : NSObject
@end

@implementation LoomRuntimeConfig
+ (void)load
{
  LoomSetJavaScriptOnUIThread(${js === 'main' ? 'YES' : 'NO'});
}
@end
`;
}

function writeRuntimeConfig(root) {
  const js = setting(root, 'loom.js') || 'background';
  if (js !== 'main' && js !== 'background') throw new Error(`loom.js must be main or background, got '${js}'`);
  const dir = path.join(root, 'node_modules', '.loom', RUNTIME_MODULE);
  fs.mkdirSync(dir, {recursive: true});
  const file = path.join(dir, `${RUNTIME_MODULE}.m`);
  const source = runtimeConfigSource(js);
  if (read(file) !== source) fs.writeFileSync(file, source);
  return js;
}

/** Declares the runtime-config module in package.json (`swiftpmConfig.modules`), where React Native's autolinking reads it. */
function declareRuntimeModule(root, declared = true) {
  const file = path.join(root, 'package.json');
  const text = read(file);
  const pkg = JSON.parse(text);
  if (!declared) {
    // Plain React Native has no Loom runtime to configure.
    const modules = (pkg.swiftpmConfig || {}).modules;
    if (!Array.isArray(modules) || !modules.some(m => m && m.name === RUNTIME_MODULE)) return false;
    pkg.swiftpmConfig.modules = modules.filter(m => !(m && m.name === RUNTIME_MODULE));
    if (pkg.swiftpmConfig.modules.length === 0) delete pkg.swiftpmConfig.modules;
    if (Object.keys(pkg.swiftpmConfig).length === 0) delete pkg.swiftpmConfig;
    const indent = (/^(\s+)"/m.exec(text) || [, '  '])[1];
    fs.writeFileSync(file, JSON.stringify(pkg, null, indent) + (text.endsWith('\n') ? '\n' : ''));
    return true;
  }
  const entry = {name: RUNTIME_MODULE, path: `node_modules/.loom/${RUNTIME_MODULE}`};
  const config = (pkg.swiftpmConfig = pkg.swiftpmConfig || {});
  const modules = (config.modules = config.modules || []);
  const at = modules.findIndex(m => m && m.name === RUNTIME_MODULE);
  if (at >= 0 && modules[at].path === entry.path) return false;
  if (at >= 0) modules[at] = entry;
  else modules.push(entry);
  const indent = (/^(\s+)"/m.exec(text) || [, '  '])[1];
  fs.writeFileSync(file, JSON.stringify(pkg, null, indent) + (text.endsWith('\n') ? '\n' : ''));
  return true;
}

/**
 * `loom spm`: assemble the Debug and Release artifact slots with Loom's core and run `react-native spm update`
 * against them. Rerun after changing the React Native or Loom version, or `loom.releaseProfiling` / `loom.js`.
 */
async function spm(args, log = console.log) {
  const root = process.cwd();
  const project = findSpmProject(root);
  if (!project) {
    log('loom: this app is not set up for Swift Package Manager. Run `npx react-native spm add --deintegrate` first (CocoaPods apps keep using `pod install`).');
    return 1;
  }
  let rn;
  try {
    rn = findInstalledReactNative(root);
  } catch (e) {
    log(`loom: ${e.message}`);
    return 1;
  }
  const loomVersion = require('../package.json').version;
  const fromDir = args.from || process.env.LOOM_SPM_FROM;
  const from = fromDir ? path.resolve(String(fromDir)) : null;
  const cache = path.join(os.homedir(), 'Library', 'Caches', 'ReactNative', 'loom-spm');
  const artifacts = path.resolve(root, args.artifacts ? String(args.artifacts) : path.join('node_modules', '.loom', 'spm-artifacts'));
  const flavors = ['debug', 'release'];
  try {
    for (const flavor of flavors) {
      const slot = path.join(artifacts, flavor);
      const classifier = flavorClassifier(root, flavor);
      const stamp = path.join(slot, '.loom-core');
      const wanted = `${loomVersion} ${rn.version} ${classifier} ${from || ''}`;
      if (!args.force && read(stamp) === wanted && fs.existsSync(path.join(slot, 'artifacts.json'))) {
        log(`Loom ${classifier} core already in place`);
        continue;
      }
      fs.rmSync(slot, {recursive: true, force: true});
      downloadStock(rn.dir, rn.version, flavor, slot, log);
      if (classifier === 'stock') {
        fs.writeFileSync(stamp, wanted);
        log(`loom.renderer is false: React Native's own ${flavor} core`);
        continue;
      }
      const tarball = await coreTarball({loomVersion, classifier, from, cacheDir: path.join(cache, loomVersion), log});
      swapCore(slot, tarball);
      fs.writeFileSync(stamp, wanted);
      log(`Loom ${classifier} core: ${path.basename(tarball)}`);
    }
    if (rendererOff(root)) {
      if (declareRuntimeModule(root, false)) log('package.json: removed the LoomRuntimeConfig module from swiftpmConfig.modules');
    } else {
      const js = writeRuntimeConfig(root);
      if (declareRuntimeModule(root)) log('package.json: added the LoomRuntimeConfig module to swiftpmConfig.modules');
      log(`loom.js: ${js}`);
    }
  } catch (e) {
    log(`loom: ${e.message}`);
    return 1;
  }
  // React Native's own script, as `react-native spm` runs it: Expo apps have no community CLI to provide that command.
  log('\nreact-native spm update');
  const res = spawnSync(process.execPath, [path.join(rn.dir, 'scripts', 'setup-apple-spm.js'), 'update', '--artifacts', artifacts, '--yes'], {cwd: root, stdio: 'inherit'});
  if (res.status !== 0) {
    log('loom: React Native\'s `spm update` failed');
    return 1;
  }
  log('\nDone. Build the app in Xcode, or with `npx react-native run-ios`.');
  return 0;
}

module.exports = {spm, rendererOff, findSpmProject, isSpmApp, setting, writeRuntimeConfig, declareRuntimeModule, runtimeConfigSource, swapCore, flavorClassifier, RUNTIME_MODULE};
