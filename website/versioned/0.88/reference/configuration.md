---
outline: [2, 3]
---

# Advanced and tuning

Build-time options, how prebuilt artifacts are laid out, the per-platform startup overrides and tuning for snapshots. An app does not need any of it; what an app sets is on [Settings](/reference/settings).

## `loom.releaseProfiling`

Release builds that keep DevTools and tracing, so a release build can be profiled.

<p class="api-meta"><code>true</code>, <code>false</code> (default)</p>

## Prebuilt artifacts

The prebuilt Loom core is the default. It is published as one artifact per build type, for debug,
debugOptimized, release and release profiling (Android) and Debug, Release and ReleaseProfiling (iOS).
Where JavaScript runs is not a build axis: one prebuilt serves both `loom.js` values, and switching it
changes only the app (a generated resource on Android, a generated one-file pod on iOS). No
`AppDelegate` or `MainApplication` edits are needed.

## Android

Set the switches in `android/gradle.properties`, or on the command line with `-P<name>=<value>`
(which wins):

```properties
# JavaScript on its own thread (the default)
loom.renderer=true
loom.js=background

# JavaScript on the main thread
loom.renderer=true
loom.js=main
```

`loom.settings.gradle` (see [Getting started](/docs/start/getting-started)) reads them. The prebuilt is
`io.github.ammarahm-ed:react-android` (plus `-profiling` for
`loom.releaseProfiling`), and Hermes keeps React Native's own `com.facebook` coordinates. The
build comes from the GitHub release of your Loom version. `LOOM_RELEASES_URL` names a mirror of
the releases, and `LOOM_MAVEN_REPOSITORY` a Maven repository to use instead (a local directory
works).

`loom.profile` (C++ and mount timers) and `loom.cppTests` exist only in a build of Loom from source, which is for developing Loom itself.

Runtime settings are on [Settings](/reference/settings#runtime-settings). The `debug.loom.*` system properties are the
overrides with the highest precedence short of JavaScript (`adb shell setprop <name> <value>`, then
restart the app).

## iOS

Set the switches in `ios/Podfile.properties.json` (`{"loom.js": "main"}`), or in the environment at
`pod install` time, where the environment wins:

```bash
# JavaScript on the main thread
env loom.js=main pod install

# Plain React Native
env loom.renderer=false pod install
```

`Loom.react_native_path` in the Podfile reads the switches and sets up the build. `loom.js` is written, at
`pod install`, into a generated `LoomRuntimeConfig` pod (one Objective-C file, added to your app target
automatically) whose `+load` hands it to Loom before `main`; changing it needs a `pod install` and a rebuild
of that pod only. The prebuilt is
`react-native-artifacts` under the `io.github.ammarahm-ed` group, with React Native's classifiers
(`reactnative-core-release`, ...); `loom.releaseProfiling` selects the
`release-profiling` core for Release. The internal `RCT_LOOM_*_IOS` variables are derived from the
switches; do not set them.

iOS draws paragraph text on a background queue when it changes inside a box of the same size
([Asynchronous text on iOS](/docs/rendering/async-text)).

Runtime settings are on [Settings](/reference/settings#runtime-settings). `NSUserDefaults` keys, also accepted as launch
arguments such as `-LoomAsyncText NO`, are the overrides with the highest precedence short of JavaScript.

## Compile-time options

Three settings exist only when the build defines them to `1` for every target of the core:
`LOOM_PARALLEL_TEXT` (`parallelText`), `LOOM_INLINE_COMMITS` (`inlineCommits`) and
`LOOM_ASYNC_MEASURE` (`asyncMeasure`). They are off in the prebuilt and in a normal source build
because they had no measured gain, or break libraries. Without the define the setting keeps its name
(so code that writes it keeps working), reads `false`, and a write is refused as read-only. With it
built in, the per-platform defaults are: `parallelText` on for iOS and desktop hosts, off on Android;
`inlineCommits` and `asyncMeasure` on.

- **`parallelText`**: Measure the paragraphs of a large commit on several cores before the real layout pass. On a desktop host it also needs `LoomPlatformTraits::parallelFor`.
- **`inlineCommits`**: Compute every commit on the submitting thread when the worker is idle, not only small ones. Needs `computeAhead` to be useful.
- **`asyncMeasure`**: Deliver `measure`, `measureInWindow` and `measureLayout` callbacks after pending commits apply, instead of making JavaScript wait. Breaks libraries that rely on `measure` answering synchronously, as Fabric does.

## Snapshot tuning

These are read when a snapshot is captured or replayed. They are properties of the process, not
`Loom` settings: they cannot be set from JavaScript or the manifest.

### `debug.loom.prune_margin` / env `LOOM_PRUNE_MARGIN`

Screens of content kept below the top of the window when the tail of a children list is cut from a snapshot. Accepted range above 0.1 and below 10; anything else is ignored.

<p class="api-meta">Android system property / iOS environment · default <code>1.0</code></p>

### `debug.loom.prune_min_rows` / env `LOOM_PRUNE_MIN_ROWS`

Children kept past the fold of a cut container, so a slightly taller window still finds replayed rows. Accepted range 0 to 100.

<p class="api-meta">Android system property / iOS environment · default <code>2</code></p>

### `-LoomReplaySliceMs <ms>`

Time budget of one main-queue slice while the replayed tree is mounted (up to 48 operations per slice). `100` or more mounts the replay in one pass.

<p class="api-meta">iOS launch argument or <code>NSUserDefaults</code> · default <code>4</code></p>

### `-LoomSnapshotLaunchKey <key>` / `LoomSnapshotLaunchKey`

Names the launch key. See [Setup](/docs/startup/setup#name-the-launch).

<p class="api-meta">iOS launch argument / <code>NSUserDefaults</code> · default the deep link, else <code>default</code></p>


Example: `adb shell setprop debug.loom.prune_margin 1.5`, then restart the app. On iOS set
`LOOM_PRUNE_MARGIN` in the scheme's environment (or `SIMCTL_CHILD_LOOM_PRUNE_MARGIN` with
`simctl launch`).

Snapshots are stored under `loom-snapshots` in the app's files directory (Android) or Caches
directory (iOS), at most 16 files and 4 environments per route. A runtime snapshot is used only when
the app version, build number, color scheme, variant, locale, font scale and window size (within one
dp) match the launch. Bundled snapshots match more loosely; see
[Bundled snapshots](/docs/startup/bundled).

## Signals

Signals have no runtime setting of their own and need the Loom JS renderer, the default; see [Loom state](/docs/state/).

## Desktop and headless hosts

A host that has no Gradle or CocoaPods configuration sets the mode from its own config, before the first
binding or runtime scheduler exists, with `LoomHost::setJavaScriptOnUIThread(bool)`
(`react/renderer/loom/host/LoomHost.h`; it wraps `LoomJavaScriptThread::set`). Nothing set means the UI
thread. The value is fixed once read; changing it later is a debug assertion. It also names its
platform with `LoomSettings::configurePlatform(kLoomPlatformDesktop)`; see
[Implementing a platform](/architecture/platforms#startup-for-a-third-party-host).
