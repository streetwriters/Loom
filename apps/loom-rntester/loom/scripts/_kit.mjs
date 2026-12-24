import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
import {spawnSync} from 'node:child_process';

export const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
export const pkg = path.resolve(app, '../../packages/react-native-loom');
export const loomBin = path.join(pkg, 'bin/loom.js');
export const requireFromApp = createRequire(path.join(app, 'package.json'));
export const requireFromPkg = createRequire(path.join(pkg, 'package.json'));

const results = [];
export function check(name, fn) {
  try {
    fn();
    results.push([name, true]);
    console.log(`ok   ${name}`);
  } catch (e) {
    results.push([name, false, e]);
    console.log(`FAIL ${name}: ${String(e.message).split('\n')[0].slice(0, 200)}`);
  }
}
export function done(script) {
  const failed = results.filter(r => !r[1]).length;
  console.log(`${script}: ${results.length - failed}/${results.length} passed`);
  process.exit(failed ? 1 : 0);
}
export function assert(cond, message) {
  if (!cond) throw new Error(message ?? 'assertion failed');
}
export function match(text, re, message) {
  if (!re.test(text)) throw new Error(`${message ?? 'no match'}: ${re} in ${String(text).slice(0, 300)}`);
}
export function noMatch(text, re, message) {
  if (re.test(text)) throw new Error(`${message ?? 'unexpected match'}: ${re}`);
}
export function tmp(prefix = 'loom-script-') {
  const root = process.env.LOOM_SCRIPT_TMP || path.join(os.tmpdir());
  return fs.mkdtempSync(path.join(root, prefix));
}
export function write(dir, rel, content) {
  const file = path.join(dir, rel);
  fs.mkdirSync(path.dirname(file), {recursive: true});
  fs.writeFileSync(file, content);
  return file;
}
export function loom(args, options = {}) {
  const r = spawnSync(process.execPath, [loomBin, ...args], {encoding: 'utf8', cwd: options.cwd ?? app, env: {...process.env, ...options.env}, timeout: options.timeout ?? 120000});
  return {status: r.status, out: `${r.stdout ?? ''}${r.stderr ?? ''}`};
}

// A bare React Native app that is just enough for `loom setup` and `loom doctor` to read.
export function fixtureApp(rnVersion = '0.89.0') {
  const dir = tmp('loom-app-');
  write(dir, 'package.json', JSON.stringify({name: 'fixture', version: '1.0.0', dependencies: {react: '19.2.0', 'react-native': rnVersion}}, null, 2));
  write(dir, 'node_modules/react-native/package.json', JSON.stringify({name: 'react-native', version: rnVersion}));
  write(dir, 'babel.config.js', "module.exports = {presets: ['module:@react-native/babel-preset']};\n");
  write(dir, 'metro.config.js', "const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');\nmodule.exports = mergeConfig(getDefaultConfig(__dirname), {});\n");
  write(dir, 'tsconfig.json', '{\n  "extends": "@react-native/typescript-config"\n}\n');
  write(dir, 'android/settings.gradle', "pluginManagement { includeBuild('../node_modules/@react-native/gradle-plugin') }\nplugins { id('com.facebook.react.settings') }\nextensions.configure(com.facebook.react.ReactSettingsExtension){ ex -> ex.autolinkLibrariesFromCommand() }\nrootProject.name = 'fixture'\ninclude ':app'\n");
  write(dir, 'android/build.gradle', "buildscript { repositories { google(); mavenCentral() } }\nallprojects { repositories { google(); mavenCentral() } }\n");
  write(dir, 'android/app/build.gradle', "apply plugin: 'com.android.application'\napply plugin: 'com.facebook.react'\nreact { }\nandroid { namespace 'com.fixture' }\ndependencies { implementation(\"com.facebook.react:react-android\") }\n");
  write(dir, 'android/gradle.properties', 'org.gradle.jvmargs=-Xmx2048m\nnewArchEnabled=true\nhermesEnabled=true\n');
  write(dir, 'ios/Podfile', "require Pod::Executable.execute_command('node', ['-p', 'require.resolve(\"react-native/scripts/react_native_pods.rb\", {paths: [process.argv[1]]})', __dir__]).strip\nplatform :ios, min_ios_version_supported\ntarget 'Fixture' do\n  config = use_native_modules!\n  use_react_native!(:path => config[:reactNativePath])\nend\n");
  write(dir, 'react-native.config.js', 'module.exports = {};\n');
  return dir;
}
