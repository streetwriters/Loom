'use strict';

const assert = require('node:assert/strict');
const {test} = require('node:test');
const t = require('../plugin/transforms');

const CORE_MODULE = `
      runBlocking {
        withContext(Dispatchers.Main) {
          appContext.uiRuntime.install(runtimePointer)
        }
      }
`;

test('main-thread fix swaps Dispatchers.Main for .immediate and is idempotent', () => {
  const first = t.expoCoreModuleKt(CORE_MODULE);
  assert.equal(first.changed, true);
  assert.match(first.contents, /withContext\(Dispatchers\.Main\.immediate\)/);
  const second = t.expoCoreModuleKt(first.contents);
  assert.equal(second.changed, false);
  assert.equal(second.warning, undefined);
});

test('main-thread fix warns when the Expo source changed shape', () => {
  const result = t.expoCoreModuleKt('class CoreModule');
  assert.equal(result.changed, false);
  assert.match(result.warning, /no longer has/);
});

test('every transform is idempotent on its own output', () => {
  const settings = "plugins {\n  id('x')\n}\nrootProject.name = 'a'\n";
  const once = t.settingsGradle(settings).contents;
  assert.equal(t.settingsGradle(once).changed, false);
  const metro = 'const config = {};\nmodule.exports = config;\n';
  const m1 = t.metroConfig(metro).contents;
  assert.equal(t.metroConfig(m1).changed, false);
});

// plugin/index.js needs Expo's config plugins, which are not installed in this repo: a stub that runs each
// mod callback on a plain object stands in for them.
function loadPlugin() {
  const Module = require('node:module');
  const original = Module._load;
  const run = (config, key, fn) => {
    config[key] = fn({modResults: config[key]}).modResults;
    return config;
  };
  const stub = {
    withSettingsGradle: c => c,
    withAppBuildGradle: c => c,
    withGradleProperties: (c, fn) => run(c, 'gradleProperties', fn),
    withPodfile: c => c,
    withPodfileProperties: (c, fn) => run(c, 'podfileProperties', fn),
    withDangerousMod: c => c,
    withAndroidManifest: (c, fn) => run(c, 'manifest', fn),
    withInfoPlist: (c, fn) => run(c, 'infoPlist', fn),
    withXcodeProject: c => c,
    AndroidConfig: {Manifest: {getMainApplicationOrThrow: manifest => manifest.application}},
  };
  Module._load = function (request, ...rest) {
    return request === 'expo/config-plugins' ? stub : original.call(this, request, ...rest);
  };
  try {
    delete require.cache[require.resolve('../plugin/index.js')];
    return require('../plugin/index.js');
  } finally {
    Module._load = original;
  }
}

test('plugin options: snapshot, snapshotTrace and jsFold are booleans; snapshot and snapshotTrace default off, jsFold on', () => {
  const plugin = loadPlugin();
  const options = plugin.resolveOptions({});
  assert.equal(options.snapshot, false);
  assert.equal(options.snapshotTrace, false);
  assert.equal(options.jsFold, true);
  assert.equal(options.snapshotIgnoreSystemScheme, false);
  assert.equal(options.launchText, true);
  for (const key of ['snapshot', 'snapshotTrace', 'snapshotIgnoreSystemScheme', 'jsFold', 'launchText']) {
    assert.throws(() => plugin.resolveOptions({[key]: 'yes'}), new RegExp(`"${key}" must be true or false`));
  }
});

test('plugin writes the runtime settings to the manifest and Info.plist, replacing earlier values', () => {
  const plugin = loadPlugin();
  const base = () => ({
    manifest: {application: {'meta-data': [{$: {'android:name': 'loom.snapshot', 'android:value': '0'}}, {$: {'android:name': 'other', 'android:value': 'x'}}]}},
    infoPlist: {Loom: {earlyCreate: false}},
  });
  const config = plugin.withLoomRuntimeSettings(
    base(),
    plugin.resolveOptions({jsRenderer: 'loom', jsFold: true, snapshot: true, snapshotTrace: true, snapshotIgnoreSystemScheme: true, launchText: false}),
  );
  const meta = Object.fromEntries(
    config.manifest.application['meta-data'].map(item => [item.$['android:name'], item.$['android:value']]),
  );
  assert.deepEqual(meta, {
    other: 'x',
    'loom.jsRenderer': '1',
    'loom.jsFold': '1',
    'loom.snapshot': '1',
    'loom.snapshotTrace': '1',
    'loom.snapshotIgnoreSystemScheme': '1',
    'loom.launchText': '0',
  });
  assert.deepEqual(config.infoPlist.Loom, {
    earlyCreate: false,
    jsRenderer: true,
    jsFold: true,
    snapshot: true,
    snapshotTrace: true,
    snapshotIgnoreSystemScheme: true,
    launchText: false,
  });
  // Defaults write explicit off values, so a later prebuild can turn a setting back off.
  const off = plugin.withLoomRuntimeSettings(base(), plugin.resolveOptions({}));
  assert.equal(off.infoPlist.Loom.snapshot, false);
  assert.equal(
    off.manifest.application['meta-data'].filter(item => item.$['android:name'] === 'loom.snapshot').length,
    1,
  );
});

test('plugin option snapshots: bundledDir is validated, copied, and referenced as an iOS folder', () => {
  const fs = require('node:fs');
  const os = require('node:os');
  const path = require('node:path');
  const plugin = loadPlugin();
  assert.equal(plugin.resolveOptions({}).snapshots, null);
  assert.throws(() => plugin.resolveOptions({snapshots: {}}), /snapshots/);
  assert.throws(() => plugin.resolveOptions({snapshots: {bundledDir: 3}}), /snapshots/);
  assert.equal(plugin.resolveOptions({snapshots: {bundledDir: './loom-snapshots'}}).snapshots.bundledDir, './loom-snapshots');

  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'loom-plugin-snap-'));
  try {
    fs.mkdirSync(path.join(root, 'in'));
    fs.writeFileSync(path.join(root, 'in', 'manifest.json'), '{"version":1,"files":[]}');
    fs.mkdirSync(path.join(root, 'out'));
    fs.writeFileSync(path.join(root, 'out', 'stale.json'), '{}');
    plugin.copyBundledSnapshots(path.join(root, 'in'), path.join(root, 'out'));
    assert.deepEqual(fs.readdirSync(path.join(root, 'out')), ['manifest.json']); // a stale file never stays
    assert.throws(() => plugin.copyBundledSnapshots(path.join(root, 'missing'), path.join(root, 'out')), /does not exist/);
  } finally {
    fs.rmSync(root, {recursive: true, force: true});
  }

  const calls = [];
  const project = {
    hasFile: () => false,
    findPBXGroupKey: query => (query.name === 'App' ? 'GROUP' : undefined),
    addResourceFile: (...args) => calls.push(args),
  };
  plugin.addSnapshotFolderReference(project, 'App');
  assert.equal(calls.length, 1);
  assert.equal(calls[0][0], 'App/loom-snapshots');
  assert.equal(calls[0][1].lastKnownFileType, 'folder');
  assert.equal(calls[0][2], 'GROUP');
  project.hasFile = () => true;
  plugin.addSnapshotFolderReference(project, 'App');
  assert.equal(calls.length, 1); // idempotent
});
