#!/usr/bin/env node
// React Native CLI entry for release bundling (Gradle `cliFile`, Xcode `CLI_PATH`).
//
// The Worklets Babel plugin (Bundle Mode) writes `react-native-worklets/.worklets/<hash>.js` while Metro
// transforms the files that import them. Metro learns about those files from its file map, which on a clean
// build does not have them yet, so the first bundle fails with "Failed to get the SHA-1" for a worklet file.
// The files are content-addressed and kept, so running the bundle again converges: this entry repeats it
// while that is the only failure, and creates the directory the plugin writes to.
const fs = require('fs');
const path = require('path');
const {spawnSync} = require('child_process');

const app = path.resolve(__dirname, '..');
const loomCli = path.join(app, 'node_modules/.loom/react-native/cli.js');
const cli = process.env.LOOM_BENCH_STOCK === '1' || !fs.existsSync(loomCli)
  ? path.join(path.dirname(require.resolve('react-native/package.json', {paths: [app]})), 'cli.js')
  : loomCli;
const workletsDir = path.join(path.dirname(require.resolve('react-native-worklets/package.json', {paths: [app]})), '.worklets');
fs.mkdirSync(workletsDir, {recursive: true});

// Xcode's bundle script passes `--config-cmd`, which older community CLIs do not know: leave it out for them.
let args = process.argv.slice(2);
const help = spawnSync(process.execPath, [cli, 'bundle', '--help'], {encoding: 'utf8'});
if (!(help.stdout + help.stderr).includes('--config-cmd')) {
  const i = args.indexOf('--config-cmd');
  if (i >= 0) args = [...args.slice(0, i), ...args.slice(i + 2)];
}

const missingWorklet = /Failed to get the SHA-1 for: [^\n]*react-native-worklets\/\.worklets\//;
let status = 1;
for (let attempt = 1; attempt <= 8; attempt++) {
  const run = spawnSync(process.execPath, [cli, ...args], {
    stdio: ['inherit', 'pipe', 'pipe'],
    maxBuffer: 1 << 28,
    encoding: 'utf8',
  });
  process.stdout.write(run.stdout);
  status = run.status ?? 1;
  if (status === 0 || !missingWorklet.test(run.stderr + run.stdout)) {
    process.stderr.write(run.stderr);
    break;
  }
  process.stderr.write(`bundle-cli: worklet files were created during the bundle (attempt ${attempt}); bundling again\n`);
}
process.exit(status);
