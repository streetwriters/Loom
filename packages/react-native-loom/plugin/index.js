'use strict';

const fs = require('node:fs');
const path = require('node:path');
const transforms = require('./transforms');

// A linked or workspace install resolves from Loom's own folder, outside the app: look from the app too.
function loadConfigPlugins() {
  for (const name of ['expo/config-plugins', '@expo/config-plugins']) {
    for (const paths of [undefined, [process.cwd()]]) {
      try {
        return require(paths ? require.resolve(name, {paths}) : name);
      } catch {}
    }
  }
  throw new Error('react-native-loom: the Expo config plugin needs the app to depend on expo');
}

const {withSettingsGradle, withAppBuildGradle, withGradleProperties, withPodfile, withPodfileProperties, withDangerousMod, withFinalizedMod, withAndroidManifest, withInfoPlist, withXcodeProject, AndroidConfig} =
  loadConfigPlugins();

const DEFAULTS = {renderer: true, js: 'background', jsRenderer: 'loom', jsFold: true, snapshot: false, snapshotTrace: false, snapshotIgnoreSystemScheme: false, snapshots: null, compileFromSource: null, releaseProfiling: false, initialHermesHeapSize: null, launchText: true};

function resolveOptions(props) {
  const options = {...DEFAULTS, ...(props || {})};
  for (const key of ['renderer', 'jsFold', 'snapshot', 'snapshotTrace', 'snapshotIgnoreSystemScheme', 'compileFromSource', 'releaseProfiling', 'launchText']) {
    if (typeof options[key] !== 'boolean' && !(key === 'compileFromSource' && options[key] == null)) {
      throw new Error(`react-native-loom: "${key}" must be true or false, got ${JSON.stringify(options[key])}`);
    }
  }
  if (options.snapshots != null) {
    const dir = options.snapshots.bundledDir;
    if (typeof options.snapshots !== 'object' || typeof dir !== 'string' || dir === '') {
      throw new Error(`react-native-loom: "snapshots" must be {bundledDir: "<directory>"}, got ${JSON.stringify(options.snapshots)}`);
    }
  }
  const heap = options.initialHermesHeapSize;
  if (heap != null && !(Number.isInteger(heap) && heap > 0)) {
    throw new Error(`react-native-loom: "initialHermesHeapSize" must be a positive whole number of megabytes, got ${JSON.stringify(heap)}`);
  }
  if (options.js !== 'main' && options.js !== 'background') {
    throw new Error(`react-native-loom: "js" must be "main" or "background", got ${JSON.stringify(options.js)}`);
  }
  if (options.jsRenderer !== 'fabric' && options.jsRenderer !== 'loom') {
    throw new Error(`react-native-loom: "jsRenderer" must be "fabric" or "loom", got ${JSON.stringify(options.jsRenderer)}`);
  }
  // `features` and `enableReleaseTooling`: Metro reads them from here when package.json has no "loom" entry.
  require('../lib/features').resolve(options, 'the react-native-loom config plugin');
  return options;
}

// Same names as android/gradle.properties and ios/Podfile.properties.json. `loom.compileFromSource` is written only when
// set: unset, the build takes Loom's published prebuilt when there is one for this version and builds from source otherwise.
const COMPILE_FROM_SOURCE = 'loom.compileFromSource';

function switches(options) {
  return {
    'loom.renderer': String(options.renderer),
    'loom.js': options.js,
    ...(options.compileFromSource == null ? {} : {[COMPILE_FROM_SOURCE]: String(options.compileFromSource)}),
    'loom.releaseProfiling': String(options.releaseProfiling),
  };
}

function apply(transform, contents, file) {
  const result = transform(contents);
  if (result.warning) {
    console.warn(`react-native-loom: ${file}: ${result.warning}. Left unchanged; see the getting-started guide.`);
  }
  return result.contents;
}

// Startup settings the runtime reads (LoomSettings): `<meta-data android:name="loom.<name>">` on Android,
// the `Loom` dictionary in Info.plist on iOS.
function runtimeSettings(options) {
  return {
    jsRenderer: options.jsRenderer === 'loom',
    jsFold: options.jsFold,
    snapshot: options.snapshot,
    snapshotTrace: options.snapshotTrace,
    snapshotIgnoreSystemScheme: options.snapshotIgnoreSystemScheme,
    launchText: options.launchText,
  };
}

// Read before the runtime is built, by the Hermes setup rather than LoomSettings; unset writes nothing.
const HEAP = 'initialHermesHeapSize';

function withLoomRuntimeSettings(config, options) {
  const values = runtimeSettings(options);
  const heap = options.initialHermesHeapSize;
  config = withAndroidManifest(config, c => {
    const app = AndroidConfig.Manifest.getMainApplicationOrThrow(c.modResults);
    const names = [...Object.keys(values), HEAP].map(name => `loom.${name}`);
    app['meta-data'] = (app['meta-data'] || []).filter(item => !names.includes(item.$['android:name']));
    for (const [name, value] of Object.entries(values)) {
      app['meta-data'].push({$: {'android:name': `loom.${name}`, 'android:value': value ? '1' : '0'}});
    }
    if (heap != null) {
      app['meta-data'].push({$: {'android:name': `loom.${HEAP}`, 'android:value': String(heap)}});
    }
    return c;
  });
  return withInfoPlist(config, c => {
    const loom = {...(c.modResults.Loom || {}), ...values};
    delete loom[HEAP];
    if (heap != null) {
      loom[HEAP] = heap;
    }
    c.modResults.Loom = loom;
    return c;
  });
}

// Snapshots a build ships (`loom snapshot pull` output): the same directory goes into the Android assets
// and into the iOS app bundle as a folder reference named loom-snapshots.
const BUNDLED_NAME = 'loom-snapshots';

function copyBundledSnapshots(source, destination) {
  if (!fs.existsSync(source)) {
    throw new Error(`react-native-loom: snapshots.bundledDir "${source}" does not exist`);
  }
  fs.rmSync(destination, {recursive: true, force: true});
  fs.mkdirSync(path.dirname(destination), {recursive: true});
  fs.cpSync(source, destination, {recursive: true});
}

function addSnapshotFolderReference(project, appName) {
  const file = `${appName}/${BUNDLED_NAME}`;
  if (!project.hasFile(file)) {
    const group = project.findPBXGroupKey({name: appName}) || project.findPBXGroupKey({path: appName});
    project.addResourceFile(file, {lastKnownFileType: 'folder', sourceTree: '"<group>"'}, group);
  }
  return project;
}

function withLoomBundledSnapshots(config, options) {
  if (options.snapshots == null) {
    return config;
  }
  config = withDangerousMod(config, [
    'android',
    async c => {
      copyBundledSnapshots(
        path.resolve(c.modRequest.projectRoot, options.snapshots.bundledDir),
        path.join(c.modRequest.platformProjectRoot, 'app/src/main/assets', BUNDLED_NAME),
      );
      return c;
    },
  ]);
  config = withDangerousMod(config, [
    'ios',
    async c => {
      copyBundledSnapshots(
        path.resolve(c.modRequest.projectRoot, options.snapshots.bundledDir),
        path.join(c.modRequest.platformProjectRoot, c.modRequest.projectName, BUNDLED_NAME),
      );
      return c;
    },
  ]);
  return withXcodeProject(config, c => {
    addSnapshotFolderReference(c.modResults, c.modRequest.projectName);
    return c;
  });
}

function withLoomAndroid(config, options) {
  config = withSettingsGradle(config, c => {
    c.modResults.contents = apply(transforms.settingsGradle, c.modResults.contents, 'android/settings.gradle');
    return c;
  });
  // expo-build-properties' buildReactNativeFromSource adds a second include of react-native, which Loom's own include of the
  // materialized tree cannot coexist with. It runs after this plugin, so the block is removed once every mod has written.
  config = withFinalizedMod(config, [
    'android',
    c => {
      const file = path.join(c.modRequest.platformProjectRoot, 'settings.gradle');
      if (fs.existsSync(file)) {
        const contents = fs.readFileSync(file, 'utf8');
        const stripped = transforms.stripExpoSourceBuild(contents);
        if (stripped !== contents) fs.writeFileSync(file, stripped);
      }
      return c;
    },
  ]);
  config = withAppBuildGradle(config, c => {
    c.modResults.contents = apply(transforms.appBuildGradle, c.modResults.contents, 'android/app/build.gradle');
    return c;
  });
  return withLoomAndroidSwitches(config, options);
}

function withLoomAndroidSwitches(config, options) {
  return withGradleProperties(config, c => {
    const values = switches(options);
    c.modResults = c.modResults.filter(item => !(item.type === 'property' && (item.key in values || item.key === COMPILE_FROM_SOURCE)));
    for (const [key, value] of Object.entries(values)) {
      c.modResults.push({type: 'property', key, value});
    }
    return c;
  });
}

function withLoomIos(config, options) {
  config = withPodfile(config, c => {
    c.modResults.contents = apply(transforms.podfile, c.modResults.contents, 'ios/Podfile');
    return c;
  });
  config = withLoomIosSwitches(config, options);
  return config.ios && config.ios.useCocoaPods === false ? withLoomSwiftPackageManager(config, options) : config;
}

// Libraries Loom builds differently (Reanimated, with its adapter) reach autolinking through the app's react-native.config.js.
function linkSwiftPackages(root) {
  const file = ['react-native.config.js', 'react-native.config.cjs', 'react-native.config.ts', 'react-native.config.mjs']
    .map(name => path.join(root, name))
    .find(name => fs.existsSync(name)) || path.join(root, 'react-native.config.js');
  const result = require('../lib/setup').expoRnConfig(fs.existsSync(file) ? fs.readFileSync(file, 'utf8') : null);
  if (result.contents != null) {
    fs.writeFileSync(file, result.contents);
  } else if (result.manual) {
    console.warn(`react-native-loom: ${path.basename(file)} was not changed: ${result.detail}. ${result.manual}`);
  }
}

// Swift Package Manager (`ios.useCocoaPods: false`): Loom's runtime module, and the scheme pre-action that links Loom's core
// at every build. React Native's own SwiftPM setup runs after the mods and keeps what is already in the scheme.
function withLoomSwiftPackageManager(config, options) {
  return withDangerousMod(config, [
    'ios',
    async c => {
      const spm = require('../lib/spm');
      const root = c.modRequest.projectRoot;
      const dir = path.join(root, 'ios', spm.RUNTIME_MODULE);
      fs.mkdirSync(dir, {recursive: true});
      fs.writeFileSync(path.join(dir, `${spm.RUNTIME_MODULE}.m`), spm.runtimeConfigSource(options.js));
      spm.declareRuntimeModule(root);
      linkSwiftPackages(root);
      const ios = c.modRequest.platformProjectRoot;
      for (const name of fs.readdirSync(ios)) {
        if (name.endsWith('.xcodeproj')) require('../lib/spmSync').installSchemePreAction(path.join(ios, name));
      }
      return c;
    },
  ]);
}

function withLoomIosSwitches(config, options) {
  return withPodfileProperties(config, c => {
    delete c.modResults[COMPILE_FROM_SOURCE];
    Object.assign(c.modResults, switches(options));
    const {SWIFT_PACKAGES} = require('../lib/spm');
    delete c.modResults[SWIFT_PACKAGES];
    if (config.ios && config.ios.useCocoaPods === false) c.modResults[SWIFT_PACKAGES] = 'true';
    // Loom replaces React Native's core, so Expo's prebuilt React Native and the modules precompiled against it cannot be used.
    if (options.renderer) {
      c.modResults['ios.buildReactNativeFromSource'] = 'true';
      c.modResults.EXPO_USE_PRECOMPILED_MODULES = 'false';
    }
    return c;
  });
}

// metro.config.js lives in the project, not in a platform folder; either platform's prebuild patches it.
let warnedMetroConfig = false;
const OTHER_METRO_CONFIGS = ['metro.config.cjs', 'metro.config.mjs', 'metro.config.ts', 'metro.config.json'];
const EXPO_METRO_CONFIG = `const {getDefaultConfig} = require('expo/metro-config');

const config = getDefaultConfig(__dirname);

module.exports = config;
`;
function withLoomMetro(config, options) {
  const patch = (cfg, platform) =>
    withDangerousMod(cfg, [
      platform,
      async c => {
        const file = path.join(c.modRequest.projectRoot, 'metro.config.js');
        const exists = fs.existsSync(file);
        if (!exists && OTHER_METRO_CONFIGS.some(name => fs.existsSync(path.join(c.modRequest.projectRoot, name)))) {
          if (warnedMetroConfig) return c;
          warnedMetroConfig = true;
          console.warn('react-native-loom: wrap the Metro config with withLoom from react-native-loom/integration/metro.');
          return c;
        }
        // A new Expo app has no Metro config: it gets Expo's default one, with Loom.
        const before = exists ? fs.readFileSync(file, 'utf8') : EXPO_METRO_CONFIG;
        const after = apply(contents => transforms.metroConfig(contents, options.jsRenderer), before, 'metro.config.js');
        if (!exists || after !== before) {
          fs.writeFileSync(file, after);
        }
        return c;
      },
    ]);
  return patch(patch(config, 'android'), 'ios');
}

/**
 * Options (all optional; same meaning as the `loom.*` switches in getting-started):
 *   renderer           boolean  Loom renderer on (default true); false builds stock React Native and
 *                               changes nothing else in the native projects
 *   js                 'main' | 'background'  where JavaScript runs (default 'background')
 *   jsRenderer         'fabric' | 'loom'  which JS renderer the Metro bundle contains (default 'loom')
 *   jsFold             boolean  fold single-host components in the Loom JS renderer (default true)
 *   snapshot           boolean  first-screen snapshots on (default false). Name the launch with
 *                               `LoomSnapshotEvents.setLaunchKey` (Android) or
 *                               `+[RCTSurfacePresenter loomSetSnapshotLaunchKey:]` (iOS) in app code
 *   snapshotTrace      boolean  snapshot diagnostics in the device log (default false)
 *   snapshotIgnoreSystemScheme boolean  one snapshot for light and dark (default false)
 *   snapshots          {bundledDir: string}  a directory of `loom snapshot pull` output, copied into the
 *                               Android assets and the iOS app bundle (loom-snapshots) at prebuild
 *   compileFromSource  boolean  build Loom from source instead of the prebuilt (default: the prebuilt when one is published)
 *   releaseProfiling   boolean  Release builds keep DevTools and tracing (default false)
 *   initialHermesHeapSize number  Hermes' initial heap in MB (default: Hermes' own, 32)
 *   launchText         boolean  save the first screen's text to lay it out ahead in the next launch (default true)
 *
 *   ["react-native-loom", {"js": "main"}]
 */
function withLoom(config, props) {
  const options = resolveOptions(props);
  if (!options.renderer) {
    // Stock React Native (Fabric): leave the Gradle, Podfile and Metro setup alone. The materialized
    // tree carries Loom's headers, which stock React Native's native libraries must not compile against.
    return withLoomIosSwitches(withLoomAndroidSwitches(config, options), options);
  }
  config = withLoomAndroid(config, options);
  config = withLoomIos(config, options);
  config = withLoomRuntimeSettings(config, options);
  config = withLoomBundledSnapshots(config, options);
  return withLoomMetro(config, options);
}

module.exports = withLoom;
module.exports.resolveOptions = resolveOptions;
module.exports.switches = switches;
module.exports.runtimeSettings = runtimeSettings;
module.exports.withLoomRuntimeSettings = withLoomRuntimeSettings;
module.exports.copyBundledSnapshots = copyBundledSnapshots;
module.exports.addSnapshotFolderReference = addSnapshotFolderReference;
