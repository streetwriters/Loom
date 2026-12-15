# Contributing to Loom

Thank you for contributing to Loom. Before making changes, read:

- [Codebase architecture](architecture.md) — where files live and what each area does
- [Architecture overview](website/architecture/overview.md) — how the JavaScript renderer, C++
  core, platform hosts, Babel plugin, and override system fit together

## Prerequisites

- **Node.js** `>= 20` and **Yarn 1** (classic)
- **Android**: Android SDK, NDK/CMake (matching React Native's pinned versions), and an emulator or
  device for Android verification
- **iOS**: macOS with Xcode, CocoaPods, and an iOS simulator for iOS verification
- **Headless C++ tests**: `cmake` and `ninja`

## Repository overview

- `packages/react-native-loom/`: The published package (`src/` overrides, `lib/` CLI internals,
  `babel/` compiler plugin, `integration/` build hooks, `hosts/headless/` C++ test harness, and
  `tests/`).
- `apps/loom-test-app/`: Primary app for smoke tests and manual feature development.
- `apps/loom-compat-app/`: Compatibility suite covering third-party React Native libraries.
- `apps/loom-bench-app/`: Benchmark suite for verifying rendering and startup performance.
- `website/`: VitePress documentation site (`cd website && npm run dev`).

## Working with overrides

Loom is maintained out of tree as hash-tracked overrides layered over unmodified `react-native`
from npm. See [Overrides model](website/architecture/overrides.md) and the
[CLI reference](website/reference/cli.md) for details.

### Registering files in `overrides.json`

Every file under `packages/react-native-loom/src/` and `packages/react-native-loom/android-tests/`
**must** be listed in `packages/react-native-loom/overrides.json`. Unlisted files are ignored by
`loom materialize` and prebuilds.

Use the `loom` CLI from the repository root (`node packages/react-native-loom/bin/loom.js ...`):

```sh
# Start patching an existing upstream React Native file
node packages/react-native-loom/bin/loom.js add Libraries/Text/Text.js --area text

# Register a new Loom-only file
node packages/react-native-loom/bin/loom.js add --platform Libraries/Loom/NewFile.js
```

Useful inspection commands from the repository root:

```sh
yarn status            # overrides by area and line counts
yarn diff View.js      # unified diff of matching patches against upstream react-native
yarn validate          # validate overrides against installed react-native
```

To verify that every file in `src/` and `android-tests/` is listed without needing `react-native`
installed:

```sh
node packages/react-native-loom/bin/loom.js validate --listing
```

### Trying changes in an app

Apps run against a materialized tree at `<app>/node_modules/.loom/react-native` (never mutating
`node_modules/react-native`).

1. After editing JS or native files in `packages/react-native-loom/src/`, re-materialize inside the
   target app:

   ```sh
   cd apps/loom-test-app
   npx loom materialize --force
   ```

2. Restart Metro with `--reset-cache` when JS or Babel changes need a clean transform cache.
3. When editing C++, Kotlin/Java, or Objective-C++ files, rebuild the app from source
   (`loom.compileFromSource=true` on Android, or rebuild pods/Xcode on iOS).

### Working against a React Native checkout and upgrading

- Use `loom overlay --monorepo <path>` to project Loom's overrides, Android tests, and RNTester
  benchmarks into a clean `facebook/react-native` checkout, and `loom import-fork --fork <path>
  --base <ref>` to capture changes back into `src/` and `overrides.json`.
- Use `loom upgrade --to <rn-version> --dry-run` (then without `--dry-run`) to 3-way merge existing
  patches onto a newer React Native release.

### Keeping shared contracts in sync

- **Prop keys**: If you add or change fixed prop keys in
  `src/ReactCommon/react/renderer/loom/props/LoomPropKeyTable.h`, regenerate the matching tables with
  `node packages/react-native-loom/scripts/gen-prop-keys.js`.
- **Commit wire format**: If you change commit buffer opcodes, entry kinds, or definition layouts,
  bump both `PROTOCOL_VERSION` in JS (`LoomBuffer.js`) and `kProtocolVersion` in C++
  (`LoomCommitFormat.h`).
- **TypeScript additions**: Any additions to React Native's own component prop types belong only in
  `packages/react-native-loom/props.d.ts` (`react-native-loom/props`).

## Engineering guidelines

- **Preserve library compatibility**: Third-party React Native libraries must continue to work
  unchanged. Emulate Fabric's contracts and ensure any feature only pays a cost when used.
- **Keep new features opt-in**: Avoid changing stock React Native behavior by default.
- **Protect performance**: Loom must stay faster than Fabric. Avoid regressions in render latency,
  memory, or binary size for convenience or parity.
- **Keep code focused**: Write concise, technical comments only where needed; avoid temporary
  debugging code or dead branches.
- **Update documentation**: Update the relevant pages under `website/` whenever behavior, APIs, or
  setup steps change. Loom tracks upstream and supports React Native 0.87+; avoid pinning docs to a
  single release unless describing a specific version requirement.

## Running tests

Run JavaScript and Node tests from `packages/react-native-loom` (not the repository root):

```sh
cd packages/react-native-loom
yarn test           # runs both Jest (test:js) and Node (test:node) suites
yarn test:js        # Jest: JS renderer, signals, folding, lists, snapshots, Animated
yarn test:node      # Node test runner: CLI, Babel plugin, Expo plugin, materializer, types
```

Run the headless C++ core test suites (`loom-core-tests`, `loom-core-headless-tests`,
`loom-list-tests`) via CMake/Ninja/CTest:

```sh
cd packages/react-native-loom
yarn test:cpp
```

Run the folding benchmark when touching Babel folding or block runtime code:

```sh
cd packages/react-native-loom
yarn bench:fold
```

Before calling a change done, verify platform behavior on both the Android emulator and iOS
simulator when native or rendering paths are affected, and ensure `validate --listing` passes.

## Commits and pull requests

- Use **Conventional Commits** with a concise one-line subject (e.g. `feat: ...`, `fix: ...`,
  `refactor: ...`, `docs: ...`). Add a short body only when the subject alone is not enough.
- Keep each change focused on one logical unit of work.
- Never commit temporary test files, scratch files (`.local/`), build outputs, or raw benchmark
  results.
- Package versions follow `0.<react-native minor>.<patch>[-rc.N]`, where the minor matches the
  targeted React Native minor and patches are Loom's own.
