# Codebase architecture

A map of the Loom repository for contributors: where each piece lives and what it is for.

For *how* Loom works (commit path, threads, hosts, signals, snapshots), see
[`website/architecture/`](website/architecture/overview.md). For day-to-day workflow (materialize,
overrides, tests), see [`CONTRIBUTING.md`](CONTRIBUTING.md).

## Big picture

```text
react-native-loom/
├── packages/react-native-loom/   ← published core package
├── packages/{list,motion,paint,transitions,startup}/  ← optional feature packages (@react-native-loom/*)
├── apps/                         ← test / compat / bench apps that consume Loom
├── examples/                     ← library + RNTester samples
├── website/                      ← VitePress docs
├── tools/                        ← prebuild helpers
└── brand/                        ← logos and assets
```

Loom is **not a React Native fork**. The published package keeps a mirror of React Native paths
under `src/`, listed in `overrides.json`. `loom materialize` copies stock `react-native` from npm
into `node_modules/.loom/react-native` and applies those overrides. Apps never mutate
`node_modules/react-native`.

```text
App JS / React
    │
    ├─ Babel (babel/) ── fold, signals, listBind, paint
    │
    ├─ JS renderer (src/Libraries/Renderer/loom/) ── commit buffer / host config
    │
    └─ C++ core (src/ReactCommon/react/renderer/loom/) ── reconcile, Yoga, mount batch
              │
              ▼
         LoomHost (iOS / Android / headless)
              │
              ▼
         Native views (React / ReactAndroid overrides)
```

---

## Repository top level

| Path | Role |
|------|------|
| `packages/react-native-loom/` | The core npm package: overrides, CLI, Babel, integration, adapters |
| `packages/list/`, `motion/`, `paint/`, `transitions/`, `startup/` | Optional feature packages (`@react-native-loom/*`): each ships its own `src/` tree laid out like React Native's, overlaid by `loom materialize`, and registers through the extension API |
| `apps/loom-test-app/` | Primary smoke / feature development app |
| `apps/loom-compat-app/` | Third-party library compatibility suite (+ Maestro) |
| `apps/loom-bench-app/` | Performance benchmarks |
| `apps/loom-rntester/` | RNTester on stock React Native and on Loom, with an example for every Loom feature and every fixed bug |
| `examples/` | Example library and RNTester integration |
| `website/` | Documentation site (`guide/`, `architecture/`, `reference/`) |
| `tools/prebuild/` | Scripts that produce published native prebuilds |
| `brand/` | Icon and marketing assets |
| `AGENTS.md` | Rules for automated agents working in this repo |
| `CONTRIBUTING.md` | Human contributor workflow |

---

## Package root (`packages/react-native-loom/`)

Public entry points and tooling live next to `src/`:

| Path | Role |
|------|------|
| `index.js` / `index.d.ts` | `Loom` settings API (`Loom.asyncText`, `Loom.snapshot`, …) |
| `props.d.ts` | Extra TypeScript props for React Native components (`react-native-loom/props`) |
| `signals.js` / `host.js` / `internals.js` / `inert.js` | Subpath exports for signals, host helpers, internals |
| `js-adapters.js` | Loads optional JS adapters listed in `adapters/js.json` |
| `overrides.json` | Manifest of every file under `src/` (and android-tests): patch / platform / delete / test |
| `bin/loom.js` | CLI: `setup`, `materialize`, `validate`, `upgrade`, `add`, `snapshot`, … |
| `lib/` | CLI implementation (materialize, validate, upgrade, overlay, setup, …) |
| `babel/` | Compile-time plugin (`react-native-loom/babel`) |
| `plugin/` | Expo config plugin (`app.plugin.js` → `plugin/`) |
| `integration/` | Metro, Babel transformer, Android Gradle, iOS CocoaPods hooks |
| `runtime/` | Thin re-exports into materialized `Libraries/Renderer/loom/*` for external packages |
| `adapters/` | Optional patches for Reanimated, Unistyles, Uniwind |
| `hosts/headless/` | Platform-free host + CMake tests for the C++ core |
| `src/` | Override tree mirroring React Native package paths |
| `scripts/` | `gen-prop-keys.js`, C++ test runner, smoke scripts |
| `tests/` | Node test runner suites (CLI, Babel, materializer, …) |
| `bench/` | Micro-benchmarks (e.g. fold) |
| `android-tests/` | Android unit tests shipped as overrides (`type: test`) |
| `react-native.config.js` | Disables autolinking (native code is RN overrides, not a separate module) |
| `dist/` | Packaged artifacts used by installs |

### `lib/` — CLI internals

| File | Role |
|------|------|
| `materialize.js` | Build `node_modules/.loom/react-native` from upstream + `src/` |
| `validate.js` | Check hashes, listing, and upstream version |
| `upgrade.js` | 3-way merge patches onto a newer React Native |
| `overlay.js` / `importFork.js` | Project overrides into / import from a RN checkout |
| `setup.js` | `loom setup` for bare RN apps (Gradle, Pods, Metro, …) |
| `manifest.js` / `areas.js` / `upstream.js` | Override listing, area/layer tags, finding npm RN |
| `inspect.js` | `status`, `diff`, divergence reports |
| `snapshot.js` | Pull / manage first-screen snapshots |
| `jsRenderer.js` / `reconcilerPatch.js` / `jsAdapters.js` | JS-renderer and adapter wiring during materialize |

### `babel/` — compile-time transforms

Entry: `babel/index.js`. Features (all on by default):

| File | Role |
|------|------|
| `reactive.js` | Signal/store reads → bindings or re-renders (no hooks required) |
| `fold.js` | Host JSX trees → hoisted descriptors + `LoomBlock` |
| `listBind.js` | Prop-binding programs for LoomList cell recycle (in `packages/list/babel/`) |
| `paint.js` / `paintEval.js` | Hoist static `paint(...)` programs (in `packages/paint/babel/`) |
| `signals.js` | Dev names/source for signals |
| `flow.js` / `flowIndex.js` / `rowIndex.js` / `noAnimated.js` | Supporting transforms |

### `integration/` — app build hooks

| Path | Role |
|------|------|
| `metro.js` | Metro resolver / serializer: eager Loom renderer, materialize path, adapters |
| `babelTransformer.js` | Wraps the app Babel pipeline (incl. Loom plugin + CJS lowering) |
| `launchModules.js` | Startup module list for Metro |
| `android/loom.settings.gradle` | Include Loom prebuilt or `includeBuild` from source |
| `android/loom-view-managers.gradle` | View-manager registration / keep rules |
| `ios/loom_pods.rb` | CocoaPods: prebuilt tarball or source pods |

### `adapters/`

| Path | Role |
|------|------|
| `reanimated/` | Source/JS patches so Reanimated talks to Loom |
| `unistyles/` / `uniwind/` | Style-library compatibility |
| `js.json` | Which JS adapters materialize installs |

### `hosts/headless/`

Reference `LoomHost` with no UIKit/Android views. Used to build and test the C++ core on desktop
(`cmake` under this folder). Start here when adding a new platform.

---

## Overrides (`src/`)

Paths under `src/` match React Native's package layout. Every file must be listed in
`overrides.json` or `loom materialize` ignores it.

| Prefix | Layer | Contents |
|--------|-------|----------|
| `src/Libraries/` | JS | Components, lists, Animated, StyleSheet, and **Loom's JS renderer** |
| `src/ReactCommon/` | C++ (shared) | Renderer core, binding, runtime, public `Loom.h` |
| `src/ReactAndroid/` | Android | Kotlin/Java views, JNI host, paint, list, mounting |
| `src/React/` | iOS | Fabric mounting, splash, paint, LoomList views |
| `src/scripts/` | iOS build | CocoaPods / prebuild scripts (`rncore.rb`, …) |
| `src/types_generated/` | Types | Generated Flow/TS helpers shipped with overrides |
| `src/src/private/` | Private JS | RN private modules Loom patches (feature flags, animated, …) |

### JavaScript renderer — `src/Libraries/Renderer/loom/`

This is the Loom JS side of a commit (when `jsRenderer: 'loom'`).

| File (group) | Role |
|--------------|------|
| `LoomRenderer.js` / `LoomHostConfig.js` | React reconciler host config → commit ops |
| `LoomBuffer.js` | Commit wire format (keep in sync with C++ `LoomCommitFormat.h`) |
| `LoomBlock.js` / `LoomBlockRuntime.js` | Folded host trees (`LoomBlock`) |
| `LoomSignals.js` / `LoomStore.js` / `LoomBind.js` | Signals, stores, prop bindings without React render |
| `LoomSources.js` | Native-value expressions (scroll, keyboard, sticky, …) |
| `LoomPaint.js` / `LoomPaintSvg.js` | Paint / warp programs from JS |
| `LoomSnapshot.js` / `LoomSnapshotSplash.js` | First-screen snapshot capture & splash |
| `LoomEvents.js` / `LoomResponder.js` / `LoomSyntheticEvent.js` | Event routing / responder |
| `LoomListHost.js` | JS host surface for LoomList |
| `LoomAnimated.js` | Animated integration with Loom |
| `LoomPerformance.js` / `LoomReporter.js` | Perf attribution / reporting UI |
| `LoomSelect.js` / `LoomJsRendererChoice.js` | Whether the Loom JS renderer is enabled |
| `LoomHooks.js` / `LoomComponent.js` / `LoomJsxRuntime.js` | Public-ish JS helpers used by the transform output |
| `../shims/ReactFabric.js` | Shim so stock Fabric host calls still resolve under Loom |

Public JS helpers also live in `src/Libraries/Loom/` (`LoomScreenSnapshot`, prerender).

The list, paint, transition and startup code (JS, C++, Kotlin and Objective-C) lives in the feature packages under `packages/<name>/src/`, at the same relative paths it has once materialized. Core keeps inert stand-ins at those paths so an app that does not install a package still builds.

### Lists — `packages/list/js/`

| File | Role |
|------|------|
| `LoomList.js` / `LoomListNativeComponent.js` | Public list component |
| `LoomListBind.js` / `LoomListController.js` / `LoomListDiff.js` | Binding programs, controller, diffs |
| `LoomVirtualizedList.js` / patches of `FlatList` / `VirtualizedList` | Drop-in list path |

### Stock component overrides — `src/Libraries/Components/`, `Text/`, `Animated/`, …

Thin patches so View, Text, Pressable, TextInput, Animated, StyleSheet, etc. cooperate with
Loom (folding, signals, native props). Prefer the smallest change that preserves Fabric behavior.

### C++ core — `src/ReactCommon/react/renderer/loom/`

| Directory | Role |
|-----------|------|
| `core/` | `LoomRenderer` (tree, commit, Yoga, text, emit), `LoomSources`, signals, snapshots, paint, transitions |
| `binding/` | JSI / Fabric bridge: `LoomBinding`, commit reader/apply, events, transitions |
| `host/` | `LoomHost` contract, `LoomPlatformTraits`, settings host hooks |
| `mounting/` | `LoomMountBatch` and layout-animation helpers |
| `props/` | `LoomProps`, prop keys (`.def` → generated tables via `scripts/gen-prop-keys.js`) |
| `list/` | Native LoomList controller / bind / core |
| `text/` | Text measurement services used by hosts |
| `worker/` | Worker-thread commit scheduling |
| `compat/` | Fabric-compat shims on Loom's tree |
| `tests/` | C++ unit tests (also run via headless CMake) |

Public native API for libraries: `src/ReactCommon/react/loom/Loom.h`.

Related (outside `loom/` but Loom-owned):

| Path | Role |
|------|------|
| `…/runtimescheduler/LoomSettings.h` | Native settings atomics (`Loom.*` from JS) |
| `…/runtimescheduler/LoomFrameMonitor.*` / `JankReporter.*` | Frame / jank reporting |
| `…/runtimescheduler/LoomJavaScriptThread.h` | JS-on-main / background threading hooks |
| `…/runtime/` | Hermes / instance wiring patches |

### Android host — `src/ReactAndroid/`

| Area | Role |
|------|------|
| `…/fabric/mounting/LoomViewApplier.kt` | Applies mount batches on the UI thread |
| `…/fabric/mounting/LoomProp*.kt` / `LoomPropsTable.kt` | Packed prop keys → view updates |
| `…/jni/…/LoomAndroidHost.*` | `LoomHost` implementation + JNI |
| `…/jni/…/LoomPropsWire.*` / `LoomPaintJni.cpp` / `LoomListJni.cpp` | Cross-boundary wires |
| `…/views/loomlist/` | `LoomListView` + view manager |
| `…/views/view/paint/` | Paint / warp / curl rendering |
| `…/views/text/TextLayoutManager.kt` | Text layout and measuring |
| `…/fabric/LoomSplash.java` / `LoomSnapshotEvents.java` | Splash + snapshot first-frame hooks |
| `…/runtime/LoomNativePreload.kt` / `LoomTextWarm.kt` | Startup warmup |

### iOS host — `src/React/`

| Area | Role |
|------|------|
| `Fabric/RCTSurfacePresenter.mm` / `Surface/RCTFabricSurface.mm` | Receives batches and mounts |
| `Fabric/Mounting/ComponentViews/LoomList/` | Fabric component view for LoomList |
| `Views/LoomList/` | UIKit list view + manager |
| `Fabric/Paint/` | Paint host + renderer |
| `Fabric/RCTLoomSplash.*` / `RCTLoomSources.mm` / `RCTLoomDisplayLink.mm` | Splash, sources, display link |
| `Fabric/RCTLoomViewTransition.*` | View transitions |

---

## Where to change what

| Goal | Start here |
|------|------------|
| Commit / layout / mount-batch behavior | `src/ReactCommon/react/renderer/loom/core/` |
| JSI host calls, Fabric bridge, commit protocol | `…/loom/binding/` (+ `LoomBuffer.js`) |
| JS reconciler / fold output / bindings | `src/Libraries/Renderer/loom/` |
| Babel compile behavior | `babel/` |
| Android view apply / props | `ReactAndroid/.../LoomViewApplier.kt`, `LoomPropApplier.kt` |
| iOS mounting | `React/Fabric/RCTSurfacePresenter.mm` |
| LoomList (JS → native) | `Libraries/Lists/` + `…/loom/list/` + platform `loomlist` views |
| Signals / stores | `LoomSignals.js`, `LoomStore.js`, `…/core/LoomSignalTable.*` |
| Native values / sticky | `LoomSources.js`, `…/core/LoomSources.*` |
| Snapshots | `LoomSnapshot.js`, `…/core/LoomSnapshot.*`, platform splash hooks |
| Paint / warp | `LoomPaint.js`, `…/core/LoomPaint.*`, platform `Paint/` |
| App install / Metro / Gradle / Pods | `integration/`, `plugin/`, `lib/setup.js` |
| Override listing / upgrade RN | `overrides.json`, `lib/upgrade.js`, `bin/loom.js` |
| New platform host | Copy `hosts/headless/`, implement `LoomHost` ([platforms doc](website/architecture/platforms.md)) |
| Docs for users / design | `website/` |
| Runtime settings surface | `index.js` ↔ `LoomSettings.h` |

Keep wire formats in sync when you touch them:

- Commit buffer: `LoomBuffer.js` `PROTOCOL_VERSION` ↔ `LoomCommitFormat.h` `kProtocolVersion`
- Prop keys: edit `LoomPropKeyTable.h`, then `node packages/react-native-loom/scripts/gen-prop-keys.js`

---

## Conceptual docs (website)

| Page | Topic |
|------|-------|
| [`overview.md`](website/architecture/overview.md) | React → pixels, threads, feature plug-in map |
| [`overrides.md`](website/architecture/overrides.md) | Override types, materialize, validate |
| [`platforms.md`](website/architecture/platforms.md) | `LoomHost` contract |
| [`js-renderer.md`](website/architecture/js-renderer.md) | Loom JS renderer / commit buffer |
| [`signals.md`](website/architecture/signals.md) | Signals without React render |
| [`lists.md`](website/architecture/lists.md) | LoomList binding programs |
| [`snapshots.md`](website/architecture/snapshots.md) | First-screen snapshots |
| [`native-sources.md`](website/architecture/native-sources.md) | UI-thread expressions |
| [`paint.md`](website/architecture/paint.md) | Paint and warp |
| [`text.md`](website/architecture/text.md) / [`transitions.md`](website/architecture/transitions.md) / [`performance.md`](website/architecture/performance.md) | Text, transitions, frame monitor |

---

## Mental model for a first contribution

1. **Decide the layer**: Babel (compile) → JS renderer → C++ core → platform host.
2. **If the file is under `src/`**, register or update it in `overrides.json` (`loom add …`).
3. **Materialize** in the app you use (`npx loom materialize --force`), reset Metro if JS changed, rebuild native if C++/Kotlin/ObjC++ changed.
4. **Verify** on Android emulator and/or iOS simulator; run package tests from `packages/react-native-loom`.
5. **Update** the matching page under `website/` when behavior or setup changes.
