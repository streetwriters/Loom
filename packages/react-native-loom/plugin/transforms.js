'use strict';

// Pure text transforms behind the Expo config plugin, kept free of Expo imports so they can be
// tested against the files `expo prebuild` generates. Every transform is idempotent (a second run
// returns its input) and returns {contents, changed, warning}: `warning` is set when the file no
// longer looks like the template the transform was written for, in which case it is left alone.

const MARK = 'react-native-loom';

function unchanged(contents, warning) {
  return {contents, changed: false, warning};
}

function done(contents) {
  return {contents, changed: true};
}

function isApplied(contents) {
  return contents.includes(MARK);
}

// android/settings.gradle: apply Loom's settings script right after the `plugins {}` block (Gradle
// 9 allows nothing else before it) and before autolinking, which needs the materialized tree.
function settingsGradle(contents) {
  if (isApplied(contents)) {
    return unchanged(contents);
  }
  const plugins = /^plugins\s*\{[^}]*\}[ \t]*\r?\n/m.exec(contents);
  if (!plugins) {
    return unchanged(contents, 'android/settings.gradle has no top-level plugins {} block');
  }
  const block = [
    '',
    `// ${MARK}: materialize the renderer tree and substitute react-android with it`,
    'apply from: new File(',
    '  new File(',
    '    providers.exec {',
    '      workingDir(rootDir)',
    `      commandLine("node", "--print", "require.resolve('${MARK}/package.json')")`,
    '    }.standardOutput.asText.get().trim()',
    '  ).getParentFile(),',
    '  "integration/android/loom.settings.gradle"',
    ')',
    '',
  ].join('\n');
  const end = plugins.index + plugins[0].length;
  return done(contents.slice(0, end) + block + contents.slice(end));
}

// android/app/build.gradle: point the React Native Gradle plugin (codegen, bundling) at the
// materialized tree instead of node_modules/react-native.
function appBuildGradle(contents) {
  if (isApplied(contents)) {
    return unchanged(contents);
  }
  const line = /^([ \t]*)reactNativeDir\s*=.*$/m.exec(contents);
  if (!line) {
    return unchanged(contents, 'android/app/build.gradle has no reactNativeDir assignment');
  }
  const replacement = `${line[1]}reactNativeDir = new File(projectRoot, "node_modules/.loom/react-native") // ${MARK}`;
  return done(contents.replace(line[0], () => replacement));
}

// ios/Podfile: take React Native's pod scripts and path from the materialized tree.
function podfile(contents) {
  if (isApplied(contents)) {
    return unchanged(contents);
  }
  const scripts = /^require File\.join\(File\.dirname\(`node --print "require\.resolve\('react-native\/package\.json'\)"`\), "scripts\/react_native_pods"\)[ \t]*$/m.exec(
    contents,
  );
  if (!scripts) {
    return unchanged(contents, 'ios/Podfile does not require react-native/scripts/react_native_pods the way the Expo template does');
  }
  const header = [
    `# ${MARK}: Loom's React Native tree (materialized on pod install)`,
    `require File.join(File.dirname(\`node --print "require.resolve('${MARK}/package.json')"\`), 'integration/ios/loom_pods')`,
    `require File.join(Loom.react_native_path(__dir__), 'scripts/react_native_pods')`,
  ].join('\n');
  let out = contents.replace(scripts[0], () => header);
  const before = out;
  // Every use_react_native! call: a second target (an app extension) on the stock tree pulls React Native's pods from
  // two sources.
  out = out.replace(/:path => config\[:reactNativePath\]/g, () => ':path => Loom.react_native_path(__dir__)');
  out = out.replace(/^(\s*)config\[:reactNativePath\],$/gm, (_, indent) => `${indent}Loom.react_native_path(__dir__),`);
  if (out === before) {
    return unchanged(contents, 'ios/Podfile passes no config[:reactNativePath] to use_react_native!');
  }
  return done(out);
}

// metro.config.js: resolve react-native to the materialized tree, bundling the JS renderer the app chose.
function metroConfig(contents, jsRenderer = 'loom') {
  if (isApplied(contents)) {
    return unchanged(contents);
  }
  const exported = /^module\.exports\s*=\s*([A-Za-z_$][\w$]*)\s*;?[ \t]*$/m.exec(contents);
  if (!exported) {
    return unchanged(
      contents,
      `metro.config.js does not end in "module.exports = config;": wrap it with withLoom from ${MARK}/integration/metro yourself`,
    );
  }
  const name = exported[1];
  const replacement = [
    `// ${MARK}`,
    `const {withLoom} = require('${MARK}/integration/metro');`,
    '',
    `module.exports = withLoom(${name}, __dirname${jsRenderer === 'fabric' ? ", {jsRenderer: 'fabric'}" : ''});`,
  ].join('\n');
  return done(contents.replace(exported[0], () => replacement));
}


// expo-modules-core (Android) CoreModule.kt: `installOnUIRuntime` runs
// `runBlocking { withContext(Dispatchers.Main) { ... } }` on the calling (JS) thread. With
// `loom.js=main` that thread is the Android main thread, so it blocks the main looper and then
// waits for work posted to that same looper: a deadlock at the first import of `@expo/ui`
// (expo-router imports it at startup). `Dispatchers.Main.immediate` runs the block inline when
// already on the main thread and dispatches otherwise, so every other thread behaves as before.
// Expo's iOS implementation already checks `Thread.isMainThread`; this is the Android equivalent.
function expoCoreModuleKt(contents) {
  const call = /runBlocking\s*\{\s*withContext\(Dispatchers\.Main\)/;
  if (!call.test(contents)) {
    return contents.includes('Dispatchers.Main.immediate')
      ? unchanged(contents)
      : unchanged(contents, 'CoreModule.kt no longer has runBlocking { withContext(Dispatchers.Main) }');
  }
  return done(contents.replace(new RegExp(call.source, 'g'), m => m.replace('Dispatchers.Main', 'Dispatchers.Main.immediate')));
}

// expo-build-properties wraps its React Native source include in these markers.
function stripExpoSourceBuild(contents) {
  return contents.replace(/\n?\/\/ @generated begin expo-build-properties-react-native-source[\s\S]*?\/\/ @generated end expo-build-properties-react-native-source[ \t]*\r?\n?/, '\n');
}

module.exports = {stripExpoSourceBuild, settingsGradle, appBuildGradle, podfile, metroConfig, expoCoreModuleKt, MARK};
