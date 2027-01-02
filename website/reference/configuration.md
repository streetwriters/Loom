---
outline: [2, 3]
---

# Configuration

Loom has four build switches, set per platform as shown below. They have the same names and meaning on Android and iOS. Startup and runtime behaviour (JS renderer, snapshots, text, jank reporter) is set with the [runtime settings](#runtime-settings) below.

## Build switches

### `loom.renderer`

Loom's renderer, or plain React Native (Fabric). With `false` the app uses React Native's own artifacts and no Loom code.

<p class="api-meta"><code>true</code> (default), <code>false</code></p>

### `loom.js`

JavaScript on its own thread, or on the main thread. Decided at app startup; the Loom binaries are the same for both. See [Choosing a mode](/guide/start/modes).

<p class="api-meta"><code>background</code> (default), <code>main</code></p>

### `loom.compileFromSource`

Build Loom from source instead of using the prebuilt.

<p class="api-meta"><code>true</code>, <code>false</code> (default)</p>

### `loom.releaseProfiling`

Release builds that keep DevTools and tracing, so a release build can be profiled.

<p class="api-meta"><code>true</code>, <code>false</code> (default)</p>

### Prebuilt artifacts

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

`loom.settings.gradle` (see [Getting started](/guide/start/getting-started)) reads them. The prebuilt is
`io.github.ammarahm-ed:react-android` (plus `-profiling` for
`loom.releaseProfiling`), and Hermes keeps React Native's own `com.facebook` coordinates. The
build comes from the GitHub release of your Loom version. `LOOM_RELEASES_URL` names a mirror of
the releases, and `LOOM_MAVEN_REPOSITORY` a Maven repository to use instead (a local directory
works).

Diagnostics that only exist in a source build, `loom.profile` (C++ and mount timers) and
`loom.cppTests`, imply `loom.compileFromSource=true`.

Runtime settings have their own section below. The `debug.loom.*` system properties are the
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
([Asynchronous text on iOS](/guide/rendering/async-text)).

Runtime settings have their own section below. `NSUserDefaults` keys, also accepted as launch
arguments such as `-LoomAsyncText NO`, are the overrides with the highest precedence short of JavaScript.

## Runtime settings

The build switches above are fixed when the app is built. These settings are held in one native table
and read by the renderer, the hosts and JavaScript:

```js
import {Loom} from 'react-native-loom';

Loom.asyncText = false;
Loom.jankBudgetMs = 30;
Loom.jsOnMainThread; // read-only build info
Loom.jsRenderer; // 'loom' | 'fabric', a startup setting, read-only
```

Each setting is a native atomic read with a relaxed load, so a read costs what a constant would. A
write applies to work that starts afterwards: the next text draw, the next commit. Nothing is done
per node. Settings that matter mostly at startup (`earlyCreate`, `asyncTextFirstDraw`) should be
written at the top of `index.js`, before the first screen renders. The startup settings (`jsRenderer`,
`jsFold`) and the read-only build info cannot be written from JavaScript at all; set them natively.

### Summary

Defaults are per platform: iOS / Android. "Native key" is the key in the `Loom` dictionary of
`Info.plist` and the suffix of `loom.<name>` in the Android manifest.

Each setting below lists its type, default (iOS / Android when they differ), platforms, native config key and debugging override.

### Resolution order

At startup the host resolves each setting in this order, each step replacing the last:

1. the built-in default;
2. the app's native config: iOS `Info.plist`, a `Loom` dictionary keyed by setting name; Android,
   `<meta-data android:name="loom.<name>" android:value="...">` in `AndroidManifest.xml`;
3. the debugging overrides: iOS `NSUserDefaults` (including launch arguments) and the
   `LOOM_PROFILE_WORKER` environment variable; Android `debug.loom.*` system properties;
4. JavaScript writes, at any time after.

```xml
<application ...>
  <meta-data android:name="loom.jsRenderer" android:value="true" />
  <meta-data android:name="loom.jankBudgetMs" android:value="30" />
</application>
```

```xml
<!-- Info.plist -->
<key>Loom</key>
<dict>
  <key>asyncText</key><false/>
  <key>jankBudgetMs</key><integer>30</integer>
</dict>
```

With Expo, the config plugin writes `jsRenderer` for you (plugin option `jsRenderer: "loom"`; see
[Getting started](/guide/start/getting-started#install)).

Rules for the JS object:

- An unknown name throws. Assigning to a read-only value throws a `TypeError`.
- Assigning a setting the current platform does not use does nothing; reading it returns its
  default.
- A boolean setting takes a boolean and a number setting takes a number; anything else throws a
  `TypeError`.
- A [compile-time option](#compile-time-options) that is not built in reads `false`, and a write is
  refused as read-only.
- Under stock React Native (`loom.renderer=false`) `Loom` still imports. `renderer` is `'fabric'`,
  the other settings report their defaults, and writes do nothing (with a development warning).

### `asyncText`

Draw paragraph text on a background queue when it changes inside a box of the same size; see
[Asynchronous text on iOS](/guide/rendering/async-text). With it off, drawings run in `drawRect:` and the
text counters report `syncDisabled`. Read on every draw, so a change applies to the next one.

<p class="api-meta">boolean · default <code>true</code> · iOS · config key <code>asyncText</code> · override <code>NSUserDefaults</code> <code>LoomAsyncText</code>, launch argument <code>-LoomAsyncText NO</code></p>

### `asyncTextFirstDraw`

Draw a paragraph's first appearance in the background too, so its text appears a frame after the
view. Applies to views that draw for the first time after the write; set it at the top of
`index.js` to cover the first screen.

<p class="api-meta">boolean · default <code>true</code> (build default <code>LOOM_IOS_ASYNC_TEXT_FIRST_DRAW</code>) · iOS · config key <code>asyncTextFirstDraw</code> · override <code>NSUserDefaults</code> <code>LoomAsyncTextFirstDraw</code></p>

### `asyncTextResize`

Redraw a one-off resize (a commit, not an animation) in the background. Applies to the next resize.

<p class="api-meta">boolean · default <code>true</code> · iOS · config key <code>asyncTextResize</code> · override <code>NSUserDefaults</code> <code>LoomAsyncTextResize</code></p>

### `earlyCreate`

A commit that creates many views (a first screen, a navigation) sends their creates to the UI
thread as soon as it knows them, so views are built while the worker lays them out. Read per
commit; it only matters for large commits, so set it at the top of `index.js` to cover the first
screen.

<p class="api-meta">boolean · default <code>true</code> · iOS, Android, desktop hosts (<code>kLoomPlatformDesktop</code>) · config key <code>earlyCreate</code> (Android: <code>loom.earlyCreate</code>) · override <code>NSUserDefaults</code> <code>LoomEarlyCreate</code>; <code>debug.loom.earlycreate</code></p>

### `deferHiddenViews`

A view that is `display: none` (or hidden offscreen) when it first mounts is not created until it
is shown. A view hidden after it was created stays, hidden.

<p class="api-meta">boolean · default <code>true</code> · iOS, Android, desktop hosts · config key <code>deferHiddenViews</code> (Android: <code>loom.deferHiddenViews</code>) · override <code>NSUserDefaults</code> <code>LoomDeferHiddenViews</code>; <code>debug.loom.deferhidden</code></p>

### `computeAhead`

The worker computes the next commit without waiting for the UI thread to apply the previous result,
and, with JavaScript on its own thread, `measure` waits only for layout to be computed, not for views
to be mounted. `measure` stays synchronous.

<p class="api-meta">boolean · default <code>true</code> · iOS, Android, desktop hosts · config key <code>computeAhead</code> (Android: <code>loom.computeAhead</code>) · override <code>NSUserDefaults</code> <code>LoomComputeAhead</code>; <code>debug.loom.computeahead</code></p>

### `presentFirst`

After the UI thread has applied results, hand the frame to the render server right away (at most once
per 16 ms) instead of when the run loop turn ends, so work queued behind the apply, such as another
library's setup, does not hold up what was just mounted.

<p class="api-meta">boolean · default <code>true</code> · iOS (only where the host provides <code>presentNow</code>) · config key <code>presentFirst</code> · override <code>NSUserDefaults</code> <code>LoomPresentFirst</code>; <code>debug.loom.presentfirst</code></p>

### `jankReporter`

Report main-thread tasks over the budget; see [Finding main-thread jank](/guide/tools/jank-reporter). Read
on every task, so it can be switched while running.

<p class="api-meta">boolean · default <code>true</code> · Android, debug builds (iOS has no jank reporter yet) · config key <code>jankReporter</code> (Android: <code>loom.jankReporter</code>) · override <code>NSUserDefaults</code> <code>LoomJankReporter</code>; <code>debug.loom.jank</code> (<code>0</code> turns it off)</p>

### `jankBudgetMs`

Milliseconds a main-thread task may take before the jank reporter reports it. On Android the Java
half of the reporter is updated with each write.

<p class="api-meta">number · default <code>50</code>; minimum <code>1</code> · Android, debug builds · config key <code>jankBudgetMs</code> (Android: <code>loom.jankBudgetMs</code>) · override <code>NSUserDefaults</code> <code>LoomJankBudgetMs</code>; <code>debug.loom.jank_budget_ms</code></p>

### `profileWorker`

Print worker and commit timing. Most of the timing code is compiled in only with
`loom.profile=true` on Android; the setting then switches its output.

<p class="api-meta">boolean · default <code>false</code> (Android: <code>true</code> when built with <code>loom.profile=true</code>) · iOS, Android · config key <code>profileWorker</code> (Android: <code>loom.profileWorker</code>) · override iOS environment <code>LOOM_PROFILE_WORKER=1</code>, <code>NSUserDefaults</code> <code>LoomProfileWorker</code>; Android build flag <code>loom.profile</code></p>

### `jsRenderer`

Which JavaScript renderer React runs on: React Native's own `ReactFabric` (default) or Loom's own.
The renderer is chosen before React loads, so a restart applies a change and JavaScript sees the
value as read-only (`Loom.jsRenderer` is `'loom'` or `'fabric'`). It is independent of
`loom.renderer`, which replaces the native renderer. See [Loom's JS renderer](/guide/rendering/js-renderer).

<p class="api-meta">startup setting, <code>false</code> (reads as <code>&#x27;fabric&#x27;</code>; <code>true</code> reads as <code>&#x27;loom&#x27;</code>) · iOS, Android · config key <code>jsRenderer</code> (Android: <code>loom.jsRenderer</code>; Expo plugin option <code>jsRenderer: &quot;fabric&quot; \ · override </code>NSUserDefaults<code> </code>LoomJsRenderer<code>, launch argument </code>-LoomJsRenderer loom<code>; </code>debug.loom.js_renderer`</p>

### `jsFold`

With Loom's JS renderer, run the `View` and `Text` trees that `react-native-loom/babel` compiled into
blocks as one fiber each. Without the setting the compiled code builds the plain elements. Ignored
under the Fabric JS renderer. Read-only for JavaScript (`Loom.jsFold`). See
[Loom's JS renderer](/guide/rendering/js-renderer).

<p class="api-meta">startup setting, <code>false</code> natively; the Expo plugin option <code>jsFold</code> defaults to <code>true</code> and writes it · iOS, Android · config key <code>jsFold</code> (Android: <code>loom.jsFold</code>) · override <code>NSUserDefaults</code> <code>LoomJsFold</code>; <code>debug.loom.js_fold</code></p>

### `snapshot`

First-screen snapshots: capture the native tree once a screen is ready and replay it before
JavaScript runs on the next launch of the same route. With it off nothing in the snapshot path runs
and a launch is unchanged. Needs `jsRenderer: 'loom'`: under ReactFabric, `capture` records nothing. See [First-screen snapshots](/guide/startup/), [Setup](/guide/startup/setup) and the
[tuning properties](#snapshot-tuning) below.

<p class="api-meta">boolean · default <code>false</code> · iOS, Android · config key <code>snapshot</code> (Android: <code>loom.snapshot</code>) · override <code>NSUserDefaults</code> <code>LoomSnapshot</code>; <code>debug.loom.snapshot</code></p>

### `snapshotTrace`

Log one trace line per capture, replay and hydration step through the platform logger. It only
narrows what `snapshot` already enables. See [Debugging](/guide/startup/debugging).

<p class="api-meta">boolean · default <code>false</code> · iOS, Android · config key <code>snapshotTrace</code> (Android: <code>loom.snapshotTrace</code>) · override <code>NSUserDefaults</code> <code>LoomSnapshotTrace</code>; <code>debug.loom.snapshot_trace</code></p>

### `snapshotIgnoreSystemScheme`

Snapshots ignore the system light/dark scheme, so one file serves both. Use it when the app draws
its own theme. It is a startup setting.

<p class="api-meta">boolean · default <code>false</code> · iOS, Android · config key <code>snapshotIgnoreSystemScheme</code> (Android: <code>loom.snapshotIgnoreSystemScheme</code>; Expo plugin option <code>snapshotIgnoreSystemScheme</code>) · override <code>NSUserDefaults</code> <code>LoomSnapshotIgnoreSystemScheme</code>; <code>debug.loom.snapshot_ignore_system_scheme</code></p>

### `propCheck`

Report style values native would drop or misread (`color: 'reed'`, `width: '10px'`) as a warning,
with the component and the JSX line that passed them. Set `Loom.propCheck = true` at runtime.

<p class="api-meta">boolean · default <code>false</code> · iOS, Android (development builds) · config key <code>propCheck</code> (Android: <code>loom.propCheck</code>) · override <code>NSUserDefaults</code> <code>LoomPropCheck</code>; <code>debug.loom.prop_check</code></p>

### `transitions`

`false` makes every `transition` style apply at once: for tests and screenshots, or an app's own
reduce-animations switch. The system's reduce motion setting does the same while it is on.
Set `Loom.transitions = false` at runtime.

<p class="api-meta">boolean · default <code>true</code> · iOS, Android · config key <code>transitions</code> (Android: <code>loom.transitions</code>) · override <code>NSUserDefaults</code> <code>LoomTransitions</code>; <code>debug.loom.transitions</code></p>

### Compile-time options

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

### Snapshot tuning

These are read when a snapshot is captured or replayed. They are properties of the process, not
`Loom` settings: they cannot be set from JavaScript or the manifest.

#### `debug.loom.prune_margin` / env `LOOM_PRUNE_MARGIN`

Screens of content kept below the top of the window when the tail of a children list is cut from a snapshot. Accepted range above 0.1 and below 10; anything else is ignored.

<p class="api-meta">Android system property / iOS environment · default <code>1.0</code></p>

#### `debug.loom.prune_min_rows` / env `LOOM_PRUNE_MIN_ROWS`

Children kept past the fold of a cut container, so a slightly taller window still finds replayed rows. Accepted range 0 to 100.

<p class="api-meta">Android system property / iOS environment · default <code>2</code></p>

#### `-LoomReplaySliceMs <ms>`

Time budget of one main-queue slice while the replayed tree is mounted (up to 48 operations per slice). `100` or more mounts the replay in one pass.

<p class="api-meta">iOS launch argument or <code>NSUserDefaults</code> · default <code>4</code></p>

#### `-LoomSnapshotLaunchKey <key>` / `LoomSnapshotLaunchKey`

Names the launch key. See [Setup](/guide/startup/setup#name-the-launch).

<p class="api-meta">iOS launch argument / <code>NSUserDefaults</code> · default the deep link, else <code>default</code></p>


Example: `adb shell setprop debug.loom.prune_margin 1.5`, then restart the app. On iOS set
`LOOM_PRUNE_MARGIN` in the scheme's environment (or `SIMCTL_CHILD_LOOM_PRUNE_MARGIN` with
`simctl launch`).

Snapshots are stored under `loom-snapshots` in the app's files directory (Android) or Caches
directory (iOS), at most 16 files and 4 environments per route. A runtime snapshot is used only when
the app version, build number, color scheme, variant, locale, font scale and window size (within one
dp) match the launch. Bundled snapshots match more loosely; see
[Bundled snapshots](/guide/startup/bundled).

### Signals

Signals have no runtime setting of their own and need `jsRenderer` on; see [Loom state](/guide/state/).

### Read-only build info

- **`renderer`** (`'loom'` or `'fabric'`): The renderer the app runs (`loom.renderer`).
- **`jsRenderer`** (`'loom'` or `'fabric'`): The JavaScript renderer (see [`jsRenderer`](#jsrenderer)).
- **`jsFold`** (boolean): See [`jsFold`](#jsfold).
- **`jsOnMainThread`** (boolean): JavaScript runs on the thread that owns native views (`loom.js=main`).
- **`worker`** (boolean): Layout, text and diffing run on a worker thread (always `true` with the Loom renderer).
- **`version`** (string): The `react-native-loom` package version.

## Desktop and headless hosts

A host that has no Gradle or CocoaPods configuration sets the mode from its own config, before the first
binding or runtime scheduler exists, with `LoomHost::setJavaScriptOnUIThread(bool)`
(`react/renderer/loom/host/LoomHost.h`; it wraps `LoomJavaScriptThread::set`). Nothing set means the UI
thread. The value is fixed once read; changing it later is a debug assertion. It also names its
platform with `LoomSettings::configurePlatform(kLoomPlatformDesktop)`; see
[Implementing a platform](/architecture/platforms#startup-for-a-third-party-host).
