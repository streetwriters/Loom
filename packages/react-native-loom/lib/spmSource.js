'use strict';
// Builds Loom's React core for Swift Package Manager apps from source: the app's materialized React Native tree carries
// Loom's Package.swift and React Native's iOS prebuild scripts, which produce the same xcframeworks Loom publishes.

const fs = require('fs');
const os = require('os');
const path = require('path');
const {spawnSync} = require('child_process');
const {materialize, materializedDir} = require('./materialize');

const SLICES = ['ios', 'ios-simulator'];
const NAMES = ['React.xcframework', 'ReactNativeHeaders.xcframework'];

function run(tree, env, args, log) {
  const res = spawnSync(process.execPath, [path.join(tree, 'scripts', 'ios-prebuild.js'), ...args], {
    cwd: tree,
    env,
    stdio: ['ignore', 2, 2],
  });
  if (res.status !== 0) throw new Error(`the core build failed at \`ios-prebuild ${args.join(' ')}\``);
  log(`ios-prebuild ${args.join(' ')}: done`);
}

/**
 * The folder holding React.xcframework and ReactNativeHeaders.xcframework built from source for a flavor, cached by
 * Loom and React Native version. classifier: debug, release or release-profiling.
 */
async function buildCore({root, rnVersion, loomVersion, classifier, log}) {
  const cache = path.join(os.homedir(), 'Library', 'Caches', 'ReactNative', 'loom-spm', loomVersion, `source-${rnVersion}-${classifier}`);
  const done = path.join(cache, '.complete');
  if (fs.existsSync(done)) return cache;

  log('Building Loom\'s core from source (the first build takes a while; the result is cached)');
  materialize({projectRoot: root, log: () => {}});
  const tree = materializedDir(root);
  const configuration = classifier === 'debug' ? 'Debug' : 'Release';
  const version = /^HERMES_VERSION_NAME=(.+)$/m.exec(fs.readFileSync(path.join(tree, 'sdks', 'hermes-engine', 'version.properties'), 'utf8'));
  const env = {
    ...process.env,
    NODE_PATH: [path.join(__dirname, '..', 'node_modules'), path.join(__dirname, '..', '..')].join(path.delimiter),
    HERMES_VERSION: version ? version[1] : '',
    RCT_LOOM_RENDERER_IOS: '1',
  };
  if (classifier === 'release-profiling') env.RCT_LOOM_PROFILING_IOS = '1';

  fs.rmSync(path.join(tree, '.build', 'output', 'spm', configuration), {recursive: true, force: true});
  fs.rmSync(path.join(tree, '.build', 'output', 'xcframeworks', configuration), {recursive: true, force: true});
  run(tree, env, ['-s', '-f', configuration], log);
  for (const slice of SLICES) run(tree, env, ['-b', '-f', configuration, '-p', slice], log);
  run(tree, env, ['-c', '-f', configuration, '--require-hermes'], log);

  const out = path.join(tree, '.build', 'output', 'xcframeworks', configuration);
  fs.rmSync(cache, {recursive: true, force: true});
  fs.mkdirSync(cache, {recursive: true});
  for (const name of NAMES) {
    if (!fs.existsSync(path.join(out, name))) throw new Error(`the core build produced no ${name}`);
    const res = spawnSync('cp', ['-R', path.join(out, name), path.join(cache, name)], {stdio: 'inherit'});
    if (res.status !== 0) throw new Error(`could not copy ${name}`);
  }
  fs.writeFileSync(done, '');
  return cache;
}

module.exports = {buildCore};
