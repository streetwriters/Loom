#!/usr/bin/env node
'use strict';

const fs = require('fs');
const path = require('path');
const {loadManifest, saveManifest, sha256File, SRC_DIR} = require('../lib/manifest');
const {classify} = require('../lib/areas');
const {materialize} = require('../lib/materialize');
const {validate, unlistedFiles} = require('../lib/validate');
const {upgrade} = require('../lib/upgrade');
const {importFork} = require('../lib/importFork');
const {status, diff, divergence} = require('../lib/inspect');
const {overlay} = require('../lib/overlay');
const snapshotCli = require('../lib/snapshot');
const {findInstalledReactNative, fetchUpstream} = require('../lib/upstream');

const USAGE = `loom <command> [options]

App commands (run from the app root):
  setup [--js main|background] [--js-renderer loom|fabric] [--yes] [--dry-run] [--skip-pods]
                                        configure a bare React Native app for Loom; a step that
                                        cannot be applied prints the manual edit and its docs
                                        Swift Package Manager apps: also adds the pre-action that links
                                        Loom's core (LOOM_SPM_FROM: folder with locally built core tarballs)
  doctor                                check the app against its react-native and Loom versions (writes nothing)
  check-apk <file.apk>                  native names the app's libraries need and none of them has: each is a
                                        library that fails to load (exit code 1)
  materialize [--force] [--out <dir>]   build node_modules/.loom/react-native
  validate                              check overrides against installed react-native
  validate --listing                    only check every file in src/ is in overrides.json
                                        (no react-native needed)
  snapshot pull --platform android|ios --out <dir> [--device <id>] [--app-id <id>] [--sizes WxH,WxH]
                                        copy the snapshots a debug build captured (adb run-as, or
                                        the simulator's app container) and write manifest.json;
                                        --sizes (Android) captures at each window size first and
                                        warns about props that depend on the window
  snapshot diff <dirA> [<dirB>]         props that differ between two captures of one screen at
                                        different window sizes

Maintainer commands (run inside the react-native-loom repo):
  status [--files]                      overrides by area, lines carried
                                        (--files: per-file divergence from upstream)
  diff [path-substring...]              unified diff of patches vs upstream
  add <rn-relative-path> [--area a]     start overriding an upstream file
  add --platform <rn-relative-path>     register a new Loom-only file
  upgrade --to <version> [--dry-run]    3-way merge overrides onto a new RN
                                        (--dry-run: report only, write nothing)
  overlay --monorepo <dir> [--no-rn-tester] [--with-features]
                                        write overrides (+ Android tests, rn-tester
                                        benchmarks) into a facebook/react-native checkout
  import-fork --fork <dir> --base <sha> [--version v]
                                        capture a checkout's working tree back into
                                        overrides (inverse of overlay)

Common: --help prints this and runs nothing.
        --upstream <dir> uses that react-native package instead of fetching it.
`;

function parse(argv) {
  const args = {_: []};
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a.startsWith('--')) {
      const k = a.slice(2);
      const next = argv[i + 1];
      if (next === undefined || next.startsWith('--')) args[k] = true;
      else args[k] = argv[++i];
    } else args._.push(a);
  }
  return args;
}

function upstreamFor(args) {
  if (args.upstream) return path.resolve(args.upstream);
  const m = loadManifest();
  try {
    const installed = findInstalledReactNative(process.cwd());
    if (installed.version === m.upstream.version) return installed.dir;
  } catch {}
  return fetchUpstream(m.upstream.version, m.upstream.package);
}

function main() {
  const [cmd, ...rest] = process.argv.slice(2);
  const args = parse(rest);
  if (cmd === 'help' || cmd === '--help' || cmd === '-h' || args.help || rest.includes('-h')) {
    process.stdout.write(USAGE);
    return;
  }
  switch (cmd) {
    case 'setup':
      return require('../lib/setup').setup(args).then(code => process.exit(code));
    case 'doctor':
      process.exit(require('../lib/doctor').doctor(args));
      break;
    case 'check-apk':
      if (!args._[0]) throw new Error('check-apk: missing the path of the APK');
      process.exit(require('../lib/checkApk').checkApk(path.resolve(args._[0])));
      break;
    case 'materialize':
      materialize({projectRoot: process.cwd(), force: !!args.force, out: args.out});
      break;
    case 'validate': {
      if (args.listing) {
        const unlisted = unlistedFiles();
        if (unlisted.length) {
          console.error(`loom: ${unlisted.length} problem(s):\n  ` + unlisted.join('\n  '));
          process.exit(1);
        }
        console.log('loom: every file in src/ and android-tests/ is listed in overrides.json');
        break;
      }
      let upstreamDir, upstreamVersion;
      if (args.upstream) upstreamDir = path.resolve(args.upstream);
      else {
        const i = findInstalledReactNative(process.cwd());
        upstreamDir = i.dir;
        upstreamVersion = i.version;
      }
      const errors = validate({upstreamDir, upstreamVersion});
      if (errors.length) {
        console.error(`loom: ${errors.length} problem(s):\n  ` + errors.join('\n  '));
        process.exit(1);
      }
      console.log(`loom: ${loadManifest().overrides.length} overrides valid`);
      break;
    }
    case 'status':
      if (args.files) divergence({upstreamDir: upstreamFor(args)});
      else status({upstreamDir: upstreamFor(args)});
      break;
    case 'diff':
      diff({upstreamDir: upstreamFor(args), files: args._});
      break;
    case 'add': {
      const file = args.platform === true ? args._[0] : args.platform || args._[0];
      if (!file) throw new Error('add: missing path');
      const m = loadManifest();
      if (m.overrides.some(o => o.file === file)) throw new Error(`${file} is already an override`);
      const dest = path.join(SRC_DIR, file);
      fs.mkdirSync(path.dirname(dest), {recursive: true});
      const entry = {type: args.platform ? 'platform' : 'patch', file, area: args.area || classify(file)};
      if (entry.type === 'patch') {
        const up = path.join(upstreamFor(args), file);
        if (!fs.existsSync(up)) throw new Error(`${file} does not exist upstream; use --platform`);
        fs.copyFileSync(up, dest);
        entry.baseHash = sha256File(up);
      } else if (!fs.existsSync(dest)) {
        fs.writeFileSync(dest, '');
      }
      m.overrides.push(entry);
      saveManifest(m);
      console.log(`loom: added ${entry.type} override src/${file} [${entry.area}]`);
      break;
    }
    case 'upgrade':
      if (!args.to) throw new Error('upgrade: --to <version> required');
      if (upgrade({to: args.to, dryRun: !!args['dry-run']}).conflicts.length) process.exit(2);
      break;
    case 'overlay':
      if (!args.monorepo) throw new Error('overlay: --monorepo <dir> required');
      overlay({monorepo: path.resolve(args.monorepo), withRnTester: !args['no-rn-tester'], withFeatures: !!args['with-features']});
      break;
    case 'import-fork':
      if (!args.fork || !args.base) throw new Error('import-fork: --fork and --base required');
      importFork({
        fork: path.resolve(args.fork),
        base: args.base,
        version: args.version || loadManifest().upstream.version,
      });
      break;
    case 'snapshot': {
      const [sub, a, b] = args._;
      if (sub === 'pull') {
        snapshotCli.pull(args, process.cwd(), line => console.log(line));
      } else if (sub === 'diff' && a) {
        snapshotCli.formatDiff(snapshotCli.diffDirectories(path.resolve(a), b ? path.resolve(b) : undefined)).forEach(line => console.log(line));
      } else {
        process.stdout.write(USAGE);
        process.exit(1);
      }
      break;
    }
    default:
      process.stdout.write(USAGE);
      process.exit(cmd ? 1 : 0);
  }
}

function fail(e) {
  console.error(`loom: ${e.message}`);
  process.exit(1);
}

try {
  Promise.resolve(main()).catch(fail);
} catch (e) {
  fail(e);
}
