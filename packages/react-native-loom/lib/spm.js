'use strict';
// Swift Package Manager on iOS: React Native links prebuilt xcframeworks (`react-native spm`). Loom swaps its own
// core and headers into them and keeps React Native's Hermes and dependencies, so the app links Loom's React
// (`spmSync.js`, run by the scheme before every build).

const fs = require('fs');
const path = require('path');
const http = require('http');
const https = require('https');
const {pipeline} = require('stream');
const {spawnSync} = require('child_process');

const GROUP_PATH = 'io/github/ammarahm-ed/react-native-artifacts';
const RELEASES = 'https://github.com/streetwriters/Loom/releases/download';
const RUNTIME_MODULE = 'LoomRuntimeConfig';
// ios/Podfile.properties.json, written by the config plugin.
const SWIFT_PACKAGES = 'loom.swiftPackages';
// Everything the app's package graph references lives under ios/, which survives reinstalling node_modules.
const RUNTIME_DIR = `ios/${RUNTIME_MODULE}`;

/** Where Loom keeps what it generates for the app's package graph: core slots and the Reanimated mirror. */
function generatedDir(root) {
  return path.join(root, 'ios', 'build', 'loom');
}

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

/** Whether the iOS app is built with Swift packages. The config plugin says so before React Native has set the project up. */
function usesSwiftPackages(root) {
  return isSpmApp(root) || setting(root, SWIFT_PACKAGES) === 'true';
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
      (u.startsWith('http:') ? http : https)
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
          pipeline(res, fs.createWriteStream(tmp), error => {
            if (error) return reject(error); // a connection that breaks half way too
            fs.renameSync(tmp, dest);
            resolve();
          });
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
 * Loom's core tarball of a flavor: `LOOM_SPM_FROM` (a folder holding the maven-named tarballs or ios.sh's
 * ReactCore<Flavor>.xcframework.tar.gz), else LOOM_MAVEN_REPOSITORY or Loom's GitHub release, cached by version.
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
  const repo = process.env.LOOM_MAVEN_REPOSITORY;
  const url = repo
    ? `${repo.replace(/\/+$/, '')}/${GROUP_PATH}/${loomVersion}/${named}`
    : `${(process.env.LOOM_RELEASES_URL || RELEASES).replace(/\/+$/, '')}/v${loomVersion}/${named}`;
  fs.mkdirSync(cacheDir, {recursive: true});
  log(`Downloading ${url}`);
  try {
    await download(url, dest);
  } catch (e) {
    throw new Error(`Loom ${loomVersion} has no published iOS core for ${classifier} (${e.message}). Build one, or pass --from <folder>.`);
  }
  return dest;
}

/** Replaces the slot's React and header xcframeworks with Loom's and points artifacts.json at the slot. */
function swapCore(slot, core) {
  const work = fs.mkdtempSync(path.join(slot, '.loom-core-'));
  try {
    if (fs.statSync(core).isDirectory()) {
      for (const name of ['React.xcframework', 'ReactNativeHeaders.xcframework']) {
        if (!fs.existsSync(path.join(core, name))) throw new Error(`${core} has no ${name}`);
        const res = spawnSync('cp', ['-R', path.join(core, name), path.join(work, name)], {stdio: 'inherit'});
        if (res.status !== 0) throw new Error(`could not copy ${name}`);
      }
    } else extract(core, work);
    for (const name of ['React.xcframework', 'ReactNativeHeaders.xcframework']) {
      const from = path.join(work, name);
      if (!fs.existsSync(from)) throw new Error(`${path.basename(core)} has no ${name}`);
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
  const dir = path.join(root, RUNTIME_DIR);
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
  const entry = {name: RUNTIME_MODULE, path: RUNTIME_DIR};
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

module.exports = {coreTarball, rendererOff, findSpmProject, isSpmApp, usesSwiftPackages, SWIFT_PACKAGES, setting, writeRuntimeConfig, declareRuntimeModule, runtimeConfigSource, swapCore, flavorClassifier, generatedDir, RUNTIME_MODULE};
