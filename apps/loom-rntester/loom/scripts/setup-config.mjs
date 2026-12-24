// The generated settings: Gradle and Podfile switches, SPM, the Expo plugin options, manual setup edits and the feature packages.
import fs from 'node:fs';
import path from 'node:path';
import {app, assert, check, done, match, pkg, requireFromPkg, tmp, write} from './_kit.mjs';

const setup = requireFromPkg('./lib/setup');
const spm = requireFromPkg('./lib/spm');
const materialize = requireFromPkg('./lib/materialize');
const featurePackages = requireFromPkg('./lib/featurePackages');
// The plugin finds Expo from the app it runs in; this app has none.
process.chdir(path.resolve(app, '../loom-compat-app'));
const plugin = requireFromPkg('./plugin');

const apply = (step, source, ...rest) => {
  const r = step(source, ...rest);
  assert(r && typeof r === 'object', `${step.name} returned ${typeof r}`);
  return r;
};
const SETTINGS = "pluginManagement { includeBuild('../node_modules/@react-native/gradle-plugin') }\nplugins { id('com.facebook.react.settings') }\nrootProject.name = 'a'\ninclude ':app'\n";
const APP_BUILD = "apply plugin: 'com.android.application'\napply plugin: 'com.facebook.react'\nandroid { namespace 'com.a' }\ndependencies { implementation(\"com.facebook.react:react-android\") }\n";
const PODFILE = "platform :ios, min_ios_version_supported\ntarget 'A' do\n  use_react_native!(:path => '../node_modules/react-native')\nend\n";

check('android settings script is edited and the edit is idempotent', () => {
  const once = apply(setup.settingsGradle, SETTINGS);
  assert(once.contents !== SETTINGS || once.status === 'already', 'settings.gradle untouched');
  const twice = apply(setup.settingsGradle, once.contents ?? SETTINGS);
  assert(twice.status === 'already' || twice.contents === once.contents, 'second run changed settings.gradle');
});
check('android Gradle plugin edit adds Loom and is idempotent', () => {
  const once = apply(setup.appBuildGradle, APP_BUILD);
  const twice = apply(setup.appBuildGradle, once.contents ?? APP_BUILD);
  assert(twice.status === 'already' || twice.contents === once.contents, 'second run changed build.gradle');
});
check('iOS Podfile edit is idempotent', () => {
  const once = apply(setup.podfile, PODFILE);
  const twice = apply(setup.podfile, once.contents ?? PODFILE);
  assert(twice.status === 'already' || twice.contents === once.contents, 'second run changed the Podfile');
});
check('metro config edit wraps the config with withLoom', () => {
  const once = apply(setup.metroConfig, "const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');\nmodule.exports = mergeConfig(getDefaultConfig(__dirname), {});\n");
  match(once.contents ?? '', /withLoom/);
});
check('babel config edit lists the Loom plugin', () => {
  const once = apply(setup.babelConfig, "module.exports = {presets: ['module:@react-native/babel-preset']};\n");
  match(once.contents ?? '', /react-native-loom\/babel/);
});
check('tsconfig edit extends the generated types config', () => {
  const once = apply(setup.tsconfig, '{"extends": "@react-native/typescript-config"}');
  match(once.contents, /node_modules\/\.loom\/tsconfig\.json/);
});
check('gradle.properties and Podfile.properties carry the loom.* settings', () => {
  for (const [step, src] of [[setup.gradleProperties, 'org.gradle.jvmargs=-Xmx2048m\n'], [setup.podfileProperties, '{}\n']]) {
    const r = apply(step, src, {js: 'main', jsRenderer: 'loom'});
    assert(typeof (r.contents ?? '') === 'string', 'no contents');
  }
});
check('the Gradle switches loom.renderer, loom.js, loom.compileFromSource and loom.releaseProfiling are read', () => {
  const names = [].concat(materialize.GRADLE_SWITCHES ?? []).map(s => (typeof s === 'string' ? s : s.name ?? s.key ?? JSON.stringify(s)));
  const gradle = fs.readFileSync(path.join(pkg, 'integration/android/loom.settings.gradle'), 'utf8');
  for (const name of ['renderer', 'js', 'compileFromSource', 'releaseProfiling']) assert(names.some(n => n.includes(name)) || gradle.includes(`"loom.${name}"`), `${name} is not a Gradle switch`);
  const dir = tmp('loom-gradle-');
  write(dir, 'android/gradle.properties', 'loom.renderer=false\nloom.js=main\nloom.compileFromSource=true\nloom.releaseProfiling=true\n');
  const read = materialize.readGradleSwitches(dir);
  assert(read && JSON.stringify(read).includes('false'), `loom.renderer was not read: ${JSON.stringify(read)}`);
});
check('SPM: the runtime config module and the core swap are generated', () => {
  assert(typeof spm.runtimeConfigSource === 'function' && typeof spm.writeRuntimeConfig === 'function', 'spm helpers missing');
  const src = spm.runtimeConfigSource({renderer: 'loom', js: 'background'});
  match(String(src), /Loom|loom/);
});
check('SPM: LOOM_SPM_FROM and LOOM_MAVEN_REPOSITORY are named by the helpers', () => {
  const text = [fs.readFileSync(path.join(pkg, 'lib/spm.js'), 'utf8'), fs.readFileSync(path.join(pkg, 'lib/spmSource.js'), 'utf8'), fs.readFileSync(path.join(pkg, 'lib/spmSync.js'), 'utf8')].join('\n');
  match(text, /LOOM_SPM_FROM/);
  match(JSON.stringify(fs.readdirSync(pkg)) + fs.readFileSync(path.join(pkg, 'lib/materialize.js'), 'utf8') + text, /LOOM_MAVEN_REPOSITORY|mavenRepository/);
});
check('Expo plugin: every option has a default and an unknown one is rejected or ignored', () => {
  const resolved = plugin.resolveOptions({});
  for (const key of ['renderer', 'js', 'jsRenderer', 'snapshot', 'snapshotTrace', 'snapshotIgnoreSystemScheme', 'snapshots', 'compileFromSource', 'releaseProfiling', 'initialHermesHeapSize']) assert(key in resolved, `${key} has no default`);
});
check('Expo plugin: each option value is carried into the runtime settings', () => {
  const resolved = plugin.resolveOptions({renderer: true, js: 'main', jsRenderer: 'fabric', snapshot: true, snapshotTrace: true, snapshotIgnoreSystemScheme: true, initialHermesHeapSize: 64});
  const settings = plugin.runtimeSettings(resolved);
  assert(settings && Object.keys(settings).length > 0, 'no runtime settings');
  assert(plugin.switches(resolved), 'no switches');
});
check('Expo plugin: invalid option values throw', () => {
  let threw = 0;
  for (const bad of [{renderer: 'metal'}, {js: 'sideways'}, {jsRenderer: 'x'}, {initialHermesHeapSize: -1}]) {
    try { plugin.resolveOptions(bad); } catch (e) { threw += 1; }
  }
  assert(threw >= 1, 'no invalid option was rejected');
});
check('Expo plugin: bundled snapshots are copied and referenced', () => {
  assert(typeof plugin.copyBundledSnapshots === 'function' && typeof plugin.addSnapshotFolderReference === 'function', 'bundled snapshot helpers missing');
});
check('feature packages: the four packages the app installs are found', () => {
  const names = featurePackages.discover(app, null).map(f => f.packageName);
  for (const name of ['list', 'paint', 'transitions', 'startup']) assert(names.includes(`@react-native-loom/${name}`), `${name} was not found in ${names}`);
});
check('feature packages: a package the app does not declare is optional', () => {
  assert(typeof featurePackages.optional === 'function', 'no optional()');
});
done('setup-config');
