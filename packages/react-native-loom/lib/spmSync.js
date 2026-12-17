'use strict';
// The Swift Package Manager counterpart of `pod install`: React Native downloads its own React, Hermes and dependencies
// into its artifact slots; before every build this puts Loom's React and headers in their place, per app, and has
// React Native regenerate its xcframeworks package from them. The scheme runs it (see `installPreAction`).

const fs = require('fs');
const os = require('os');
const path = require('path');
const {spawnSync} = require('child_process');
const {findInstalledReactNative} = require('./upstream');
const spm = require('./spm');
const spmSource = require('./spmSource');

const ACTION_TITLE = 'Loom Core';
const KEEP = new Set(['.downloads', '.loom-core', '.rn-slot']);
const REPLACED = new Set(['React.xcframework', 'ReactNativeHeaders.xcframework', 'artifacts.json']);

function read(file) {
  try {
    return fs.readFileSync(file, 'utf8');
  } catch {
    return null;
  }
}

function realpath(file) {
  try {
    return fs.realpathSync(file);
  } catch {
    return null;
  }
}

/** The slot directory React Native filled for a flavor: where its Hermes link points, or the one a Loom slot was built from. */
function stockSlot(xcframeworks, flavor, loomSlot) {
  const recorded = read(path.join(loomSlot, '.rn-slot'));
  if (recorded && fs.existsSync(path.join(recorded.trim(), 'artifacts.json'))) return recorded.trim();
  const hermes = realpath(path.join(xcframeworks, flavor, 'hermes-engine.xcframework'));
  if (!hermes) return null;
  const slot = path.dirname(hermes);
  return slot === loomSlot ? null : slot;
}

/** Loom's core of a flavor: built from source when `loom.compileFromSource` is true or no published core exists, else downloaded. */
async function coreFor({root, rnVersion, classifier, loomVersion, from, log}) {
  if (spm.setting(root, 'loom.compileFromSource') !== 'true') {
    try {
      return await spm.coreTarball({
        loomVersion,
        classifier,
        from,
        cacheDir: path.join(os.homedir(), 'Library', 'Caches', 'ReactNative', 'loom-spm', loomVersion),
        log,
      });
    } catch (e) {
      if (from) throw e;
      log(`${e.message}; building the core from source`);
    }
  }
  return spmSource.buildCore({root, rnVersion, loomVersion, classifier, log});
}

/** Loom's slot of a flavor: React Native's artifacts, linked, except Loom's React and headers. */
async function buildSlot({root, flavor, slot, stock, classifier, loomVersion, rnVersion, from, log}) {
  const core = await coreFor({root, rnVersion, classifier, loomVersion, from, log});
  fs.rmSync(slot, {recursive: true, force: true});
  fs.mkdirSync(slot, {recursive: true});
  for (const entry of fs.readdirSync(stock)) {
    if (KEEP.has(entry) || REPLACED.has(entry)) continue;
    fs.symlinkSync(path.join(stock, entry), path.join(slot, entry));
  }
  fs.copyFileSync(path.join(stock, 'artifacts.json'), path.join(slot, 'artifacts.json'));
  spm.swapCore(slot, core);
  fs.writeFileSync(path.join(slot, '.rn-slot'), stock);
  log(`Loom ${classifier} core for ${flavor}: ${path.basename(core)}`);
}

/**
 * Brings the app's xcframeworks package up to date with Loom's core. A no-op for apps that are not SwiftPM-built,
 * that run plain React Native, or whose React Native package has not been generated yet.
 */
async function sync(root, log = console.log) {
  const project = spm.findSpmProject(root);
  if (!project || spm.rendererOff(root)) return false;
  const xcframeworks = path.join(path.dirname(project.xcodeproj), 'build', 'xcframeworks');
  if (!fs.existsSync(xcframeworks)) return false;

  const rn = findInstalledReactNative(root);
  const loomVersion = require('../package.json').version;
  const from = process.env.LOOM_SPM_FROM ? path.resolve(process.env.LOOM_SPM_FROM) : null;
  const slots = path.join(root, 'node_modules', '.loom', 'spm-artifacts');
  const dirs = {};
  let stale = false;
  for (const flavor of ['debug', 'release']) {
    const slot = path.join(slots, flavor);
    dirs[flavor] = slot;
    const classifier = spm.flavorClassifier(root, flavor);
    const wanted = `${loomVersion} ${rn.version} ${classifier} ${from || ''} ${spm.setting(root, 'loom.compileFromSource') === 'true' ? 'source' : ''}`;
    const linked = realpath(path.join(xcframeworks, flavor, 'React.xcframework'));
    if (read(path.join(slot, '.loom-core')) === wanted && linked && linked.startsWith(realpath(slot) + path.sep)) continue;
    stale = true;
    if (read(path.join(slot, '.loom-core')) !== wanted) {
      const stock = stockSlot(xcframeworks, flavor, slot);
      if (!stock) throw new Error(`React Native's ${flavor} artifacts are not in place: run \`npx react-native spm update\`.`);
      await buildSlot({root, flavor, slot, stock, classifier, loomVersion, rnVersion: rn.version, from, log});
      fs.writeFileSync(path.join(slot, '.loom-core'), wanted);
    }
  }
  spm.writeRuntimeConfig(root);
  if (!stale) return false;

  log('Regenerating the xcframeworks package with Loom\'s core');
  const res = spawnSync(
    process.execPath,
    [
      path.join(rn.dir, 'scripts', 'spm', 'generate-spm-package.js'),
      '--app-root',
      path.dirname(project.xcodeproj),
      '--react-native-root',
      rn.dir,
      '--version',
      rn.version,
      '--debug-artifacts-dir',
      dirs.debug,
      '--release-artifacts-dir',
      dirs.release,
    ],
    {cwd: root, stdio: 'inherit'},
  );
  if (res.status !== 0) throw new Error('React Native could not generate its xcframeworks package from Loom\'s core');
  return true;
}

function xml(text) {
  return text.replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/'/g, '&apos;').replace(/\n/g, '&#10;');
}

const SCRIPT = `# Loom: React Native's SwiftPM artifacts, with Loom's React in place of the stock one.
set -eu
NODE_BINARY="\${NODE_BINARY:-}"
if [ -z "$NODE_BINARY" ]; then
  set +eu
  [ -f "$SRCROOT/.xcode.env" ] && . "$SRCROOT/.xcode.env"
  [ -f "$SRCROOT/.xcode.env.local" ] && . "$SRCROOT/.xcode.env.local"
  set -eu
  NODE_BINARY="\${NODE_BINARY:-$(command -v node 2>/dev/null || true)}"
fi
[ -n "$NODE_BINARY" ] || { echo "warning: node not found, Loom's core was not synced"; exit 0; }
cd "$SRCROOT"
SYNC="$("$NODE_BINARY" -p "require.resolve('react-native-loom/lib/spmSync.js')" 2>/dev/null || true)"
[ -n "$SYNC" ] || { echo "warning: react-native-loom is not installed, its core was not synced"; exit 0; }
"$NODE_BINARY" "$SYNC" "$SRCROOT"
`;

function actionXml(environment) {
  return `         <ExecutionAction
            ActionType = "Xcode.IDEStandardExecutionActionsCore.ExecutionActionType.ShellScriptAction">
            <ActionContent
               title = "${ACTION_TITLE}"
               scriptText = "${xml(SCRIPT)}"
               shellToInvoke = "/bin/bash">
               ${environment}
            </ActionContent>
         </ExecutionAction>
`;
}

/** The scheme text with the Loom action added after any pre-actions already there, or null when it has it or no target. */
function withPreAction(text) {
  if (text.includes(`title = "${ACTION_TITLE}"`)) return null;
  let environment = /<EnvironmentBuildable>[\s\S]*?<\/EnvironmentBuildable>/.exec(text);
  if (!environment) {
    const reference = /<BuildableReference[\s\S]*?<\/BuildableReference>/.exec(text);
    if (!reference) return null;
    environment = [`<EnvironmentBuildable>\n                  ${reference[0]}\n               </EnvironmentBuildable>`];
  }
  const end = text.indexOf('</PreActions>');
  if (end >= 0) {
    const lineStart = text.lastIndexOf('\n', end) + 1;
    return text.slice(0, lineStart) + actionXml(environment[0]) + text.slice(lineStart);
  }
  const open = /<BuildAction[^>]*>\n/.exec(text);
  if (!open) return null;
  const at = open.index + open[0].length;
  return `${text.slice(0, at)}      <PreActions>\n${actionXml(environment[0])}      </PreActions>\n${text.slice(at)}`;
}

/** Adds the Loom action to the shared schemes of an Xcode project directory. Returns the schemes changed. */
function installSchemePreAction(xcodeproj) {
  const dir = path.join(xcodeproj, 'xcshareddata', 'xcschemes');
  if (!fs.existsSync(dir)) return [];
  const changed = [];
  for (const name of fs.readdirSync(dir)) {
    if (!name.endsWith('.xcscheme')) continue;
    const file = path.join(dir, name);
    const next = withPreAction(read(file));
    if (next === null) continue;
    fs.writeFileSync(file, next);
    changed.push(file);
  }
  return changed;
}

function installPreAction(root) {
  const project = spm.findSpmProject(root);
  return project ? installSchemePreAction(project.xcodeproj) : [];
}

/**
 * What `loom setup` (and the Expo plugin's prebuild) does for a SwiftPM app: declares Loom's runtime module, adds the
 * pre-action, has React Native regenerate its SwiftPM setup, and syncs Loom's core once so the first build needs nothing.
 */
async function prepare(root, log = console.log) {
  if (!spm.findSpmProject(root)) return false;
  if (spm.rendererOff(root)) {
    if (spm.declareRuntimeModule(root, false)) log('package.json: removed the LoomRuntimeConfig module from swiftpmConfig.modules');
  } else {
    spm.writeRuntimeConfig(root);
    if (spm.declareRuntimeModule(root)) log('package.json: added the LoomRuntimeConfig module to swiftpmConfig.modules');
  }
  if (installPreAction(root).length > 0) log('Xcode scheme: added the Loom pre-action');
  const rn = findInstalledReactNative(root);
  const res = spawnSync(process.execPath, [path.join(rn.dir, 'scripts', 'setup-apple-spm.js'), 'update', '--yes'], {cwd: root, stdio: 'inherit'});
  if (res.status !== 0) throw new Error("React Native's `spm update` failed");
  await sync(root, log);
  return true;
}

module.exports = {sync, installPreAction, installSchemePreAction, prepare};

if (require.main === module) {
  const start = process.argv[2] ? path.resolve(process.argv[2]) : process.cwd();
  let root = start;
  while (root !== path.dirname(root) && !fs.existsSync(path.join(root, 'package.json'))) root = path.dirname(root);
  sync(root).catch(e => {
    console.error(`error: ${e.message}`);
    process.exit(1);
  });
}
