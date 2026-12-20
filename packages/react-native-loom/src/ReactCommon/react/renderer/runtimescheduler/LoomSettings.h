/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

/*
 * Compile-time options. Each one is off and compiled out unless the build defines it to 1 for
 * every target that includes this header (a project-wide define, or edit the default here). A
 * compiled-out setting keeps its name, so apps and JavaScript that write it keep working: it
 * reads 0 and writes are refused as read-only.
 *
 * Compiled in and on by default is the best measured setting: earlyCreate, deferHiddenViews, the
 * jank reporter, (iOS) async text, computeAhead (Android -21 ms to the first frame, iOS less JS
 * blocking in `measure`) and presentFirst (iOS first frame 286 vs 365 ms). These are left out:
 */
#ifndef LOOM_PARALLEL_TEXT
#define LOOM_PARALLEL_TEXT 0 // no gain on iOS in the final runs; lost on the low-end Android phone
#endif
#ifndef LOOM_INLINE_COMMITS
#define LOOM_INLINE_COMMITS 0 // no measured gain
#endif
#ifndef LOOM_ASYNC_MEASURE
#define LOOM_ASYNC_MEASURE 0 // breaks libraries that rely on `measure` answering synchronously
#endif

namespace facebook::react {

/**
 * Loom's runtime settings: a fixed set of named values in atomics.
 *
 * Dependency free (no renderer, folly or platform headers) so the runtime
 * scheduler layer (the jank reporter) and the renderer read the same values.
 * A read is one relaxed load, the cost of the `static const` it replaced, and
 * takes no lock. A write changes what work that starts afterwards sees.
 *
 * Resolution, by the host at startup (see `configurePlatform`): the built-in
 * default, the app's native config, the legacy overrides (user defaults,
 * launch arguments, system properties, environment), and then JavaScript
 * writes through `write`. The hosts do the first three with `set`.
 *
 * A third-party host (desktop, embedded) calls
 * `configurePlatform(kLoomPlatformDesktop)` and gets that column's defaults:
 *   - `earlyCreate` on: large mounts send their creates to the host before
 *     layout finishes, so view creation overlaps layout.
 *   - `parallelText` on: new paragraphs of a large commit are measured in
 *     parallel. It only takes effect when the host sets
 *     `LoomPlatformTraits::parallelFor` and its text services can measure
 *     off the UI thread (`LoomTextServices::canMeasureOnWorker`).
 * The `asyncText*` settings are iOS text-drawing switches; other platforms
 * report their default and ignore writes.
 */
enum class LoomSettingId : uint8_t {
  AsyncText,
  AsyncTextFirstDraw,
  AsyncTextResize,
  EarlyCreate,
  ParallelText,
  JankReporter,
  JankBudgetMs,
  ProfileWorker,
  /**
   * `measure`, `measureInWindow` and `measureLayout` deliver their callback after the pending commits
   * apply instead of making JavaScript wait for them. Off by default: Fabric calls these callbacks
   * before `measure` returns, and libraries rely on it (LegendList collects every row's `measure` in one
   * layout effect and applies the sizes as a batch; a late callback positions the rows one by one).
   */
  AsyncMeasure,
  /** A view that is `display: none` (or offscreen-hidden) when it first mounts is not created until it is shown; a view hidden after it was created stays, hidden. */
  DeferHiddenViews,
  /**
   * The worker computes the next commit without waiting for the UI thread to apply the previous
   * result, and (with JavaScript on its own thread) `measure` waits only for layout to be computed,
   * not for views to be mounted. `measure` stays synchronous. Off by default.
   */
  ComputeAhead,
  /**
   * Every commit is computed on the thread that submits it when the worker is idle (as Fabric does
   * inside its commit), not only the small ones. Needs `computeAhead` to be useful: without it the
   * worker is still marked busy until the UI thread has applied the previous result. Off by default.
   */
  InlineCommits,
  /**
   * After the UI thread has applied results, hand the frame to the render server right away
   * (at most once per 16 ms) instead of when the run loop turn ends. Work queued behind the
   * apply, such as another library's setup, then no longer holds up what was just mounted.
   * Only where the host provides `presentNow` (iOS). Off by default.
   */
  PresentFirst,
  /**
   * Which JS renderer React runs on: 0 the Fabric one (`ReactFabric`), 1 Loom's own. A startup
   * setting: the renderer is chosen before React loads, so JavaScript sees it as read-only
   * (`'fabric' | 'loom'`). Set by the manifest / `Loom` dictionary, `debug.loom.js_renderer` or
   * the `LoomJsRenderer` user default.
   */
  JsRenderer,
  /**
   * With the Loom JS renderer: fold host-only `View` / `Text` subtrees into one block fiber (compiled by react-native-loom/babel, see LoomBlockRuntime.js).
   * Ignored when the Fabric JS renderer runs. A startup setting, read-only for JavaScript: `debug.loom.js_fold`, the manifest
   * `loom.jsFold` or the `LoomJsFold` user default.
   */
  JsFold,
  /**
   * First-screen snapshots (see the snapshot blueprint): capture the native tree after a screen is
   * ready and replay it before JS on the next launch of the same route. Off by default; with it off
   * nothing in the snapshot path runs and a launch behaves exactly as before.
   */
  Snapshot,
  /**
   * Snapshot diagnostics: one trace line per step of capture/replay/hydration, through the platform
   * logger. Off by default; it only narrows what `snapshot` already enables.
   */
  SnapshotTrace,
  /**
   * Snapshots ignore the system light/dark scheme: one file serves both, for an app that draws its own
   * theme. Off by default (each scheme keeps its own snapshot). A startup setting.
   */
  SnapshotIgnoreSystemScheme,
  /**
   * Development builds: report style values native would drop or misread, with the component and JSX line
   * that passed them. Off by default.
   */
  PropCheck,
  /**
   * `transition` styles animate. Off: every transition applies at once (tests, an app-level reduce-animations
   * switch). On by default.
   */
  Transitions,
  /**
   * Android 15+: text sized to its content is as wide as its glyph bounds when they exceed the advances,
   * so a glyph that overhangs the last advance (some cursive fonts) is not clipped. Off by default: Fabric
   * sizes the text to its advances.
   */
  TextGlyphBounds,
  /** Read-only build info. */
  JsOnMainThread,
  Worker,
  Count,
};

enum class LoomSettingType : uint8_t { Bool, Int };

enum LoomPlatform : uint8_t {
  /** No host configured (headless tests): every setting applies. */
  kLoomPlatformAny = 0,
  kLoomPlatformIOS = 1,
  kLoomPlatformAndroid = 2,
  /**
   * Any other host (desktop, embedded): its own default column, so a third-party
   * host gets sensible defaults from `configurePlatform(kLoomPlatformDesktop)`
   * without naming settings. The host still sets `LoomPlatformTraits::parallelFor`
   * for `parallelText` to take effect.
   */
  kLoomPlatformDesktop = 3,
};

struct LoomSettingInfo {
  /** The name JavaScript uses; also the native config key (`loom.<name>` in an Android manifest, `<name>` in the iOS `Loom` dictionary). */
  const char* name;
  LoomSettingType type;
  /** Bit mask of `1 << LoomPlatform` for the platforms that act on it. */
  uint8_t platforms;
  bool readOnly;
  /** Default with no platform configured, and what a platform that does not own the setting reports. */
  int defaultValue;
  int iosDefault;
  int androidDefault;
  int desktopDefault;
  /** Smallest accepted value (Int settings). */
  int minimum;
  /** Legacy NSUserDefaults / launch-argument key (iOS), or null. */
  const char* iosKey;
  /** Legacy system property (Android), or null. */
  const char* androidProperty;
};

class LoomSettings {
 public:
  using Id = LoomSettingId;
  static constexpr size_t kCount = static_cast<size_t>(Id::Count);

  static constexpr uint8_t kBoth = (1 << kLoomPlatformIOS) | (1 << kLoomPlatformAndroid);
  static constexpr uint8_t kIOS = 1 << kLoomPlatformIOS;
  static constexpr uint8_t kAll = kBoth | (1 << kLoomPlatformDesktop);

  // Columns: name, type, platforms, readOnly, default (no platform), iOS, Android, desktop,
  // minimum, iOS key, Android property.
  static constexpr LoomSettingInfo kTable[kCount] = {
      {"asyncText", LoomSettingType::Bool, kIOS, false, 1, 1, 1, 1, 0, "LoomAsyncText", nullptr},
      {"asyncTextFirstDraw", LoomSettingType::Bool, kIOS, false, 1, 1, 1, 1, 0, "LoomAsyncTextFirstDraw", nullptr},
      {"asyncTextResize", LoomSettingType::Bool, kIOS, false, 1, 1, 1, 1, 0, "LoomAsyncTextResize", nullptr},
      {"earlyCreate", LoomSettingType::Bool, kAll, false, 0, 1, 1, 1, 0, "LoomEarlyCreate", "debug.loom.earlycreate"},
      {"parallelText", LoomSettingType::Bool, kAll, false, 0, 1, 0, 1, 0, "LoomParallelText", "debug.loom.paralleltext"},
      {"jankReporter", LoomSettingType::Bool, kAll, false, 1, 1, 1, 1, 0, "LoomJankReporter", "debug.loom.jank"},
      {"jankBudgetMs", LoomSettingType::Int, kAll, false, 50, 50, 50, 50, 1, "LoomJankBudgetMs", "debug.loom.jank_budget_ms"},
      {"profileWorker", LoomSettingType::Bool, kAll, false, 0, 0, 0, 0, 0, "LoomProfileWorker", nullptr},
      // Compile-time options: built in means on (the defaults below); left out, they read 0.
      {"asyncMeasure", LoomSettingType::Bool, kAll, false, 0, 1, 1, 1, 0, "LoomAsyncMeasure", nullptr},
      {"deferHiddenViews", LoomSettingType::Bool, kAll, false, 0, 1, 1, 1, 0, "LoomDeferHiddenViews", "debug.loom.deferhidden"},
      {"computeAhead", LoomSettingType::Bool, kAll, false, 1, 1, 1, 1, 0, "LoomComputeAhead", "debug.loom.computeahead"},
      {"inlineCommits", LoomSettingType::Bool, kAll, false, 0, 1, 1, 1, 0, "LoomInlineCommits", "debug.loom.inlinecommits"},
      {"presentFirst", LoomSettingType::Bool, kAll, false, 1, 1, 1, 1, 0, "LoomPresentFirst", "debug.loom.presentfirst"},
      {"jsRenderer", LoomSettingType::Bool, kAll, false, 0, 0, 0, 0, 0, "LoomJsRenderer", "debug.loom.js_renderer"},
      {"jsFold", LoomSettingType::Bool, kAll, false, 1, 1, 1, 1, 0, "LoomJsFold", "debug.loom.js_fold"},
      {"snapshot", LoomSettingType::Bool, kAll, false, 0, 0, 0, 0, 0, "LoomSnapshot", "debug.loom.snapshot"},
      {"snapshotTrace", LoomSettingType::Bool, kAll, false, 0, 0, 0, 0, 0, "LoomSnapshotTrace", "debug.loom.snapshot_trace"},
      {"snapshotIgnoreSystemScheme", LoomSettingType::Bool, kAll, false, 0, 0, 0, 0, 0, "LoomSnapshotIgnoreSystemScheme", "debug.loom.snapshot_ignore_system_scheme"},
      {"propCheck", LoomSettingType::Bool, kAll, false, 0, 0, 0, 0, 0, "LoomPropCheck", "debug.loom.prop_check"},
      {"transitions", LoomSettingType::Bool, kAll, false, 1, 1, 1, 1, 0, "LoomTransitions", "debug.loom.transitions"},
      {"textGlyphBounds", LoomSettingType::Bool, kAll, false, 0, 0, 0, 0, 0, "LoomTextGlyphBounds", "debug.loom.text_glyph_bounds"},
      {"jsOnMainThread", LoomSettingType::Bool, kAll, true, 1, 1, 1, 1, 0, nullptr, nullptr},
      {"worker", LoomSettingType::Bool, kAll, true, 0, 0, 0, 0, 0, nullptr, nullptr},
  };

  enum class WriteResult : uint8_t {
    Ok,
    /** The setting is read-only. */
    ReadOnly,
    /** Another platform owns the setting; nothing was written. */
    NotApplicable,
  };

  /** Called after a successful `write`, on the writing thread. Null: none. */
  using ChangeListener = void (*)(Id id, int value);

  static const LoomSettingInfo& info(Id id) {
    return kTable[static_cast<size_t>(id)];
  }

  /** The setting named `name`, or `Id::Count` when there is none. */
  static Id find(const char* name) {
    for (size_t i = 0; i < kCount; ++i) {
      if (std::strcmp(kTable[i].name, name) == 0) {
        return static_cast<Id>(i);
      }
    }
    return Id::Count;
  }

  /** The hot-path read: one relaxed load. */
  static int get(Id id) {
    return values()[static_cast<size_t>(id)].load(std::memory_order_relaxed);
  }
  static bool enabled(Id id) {
    return compiledIn(id) && get(id) != 0;
  }

  /**
   * Whether the build includes the setting's code (see the compile-time options above). With a
   * constant id this folds, so `enabled` of a compiled-out setting is `false` at compile time and
   * the code behind it is dropped.
   */
  static constexpr bool compiledIn(Id id) {
    switch (id) {
      case Id::ParallelText:
        return LOOM_PARALLEL_TEXT != 0;
      case Id::InlineCommits:
        return LOOM_INLINE_COMMITS != 0;
      case Id::AsyncMeasure:
        return LOOM_ASYNC_MEASURE != 0;
      default:
        return true;
    }
  }

  static uint8_t platform() {
    return platform_().load(std::memory_order_relaxed);
  }

  /** Whether the current platform acts on the setting. */
  static bool applies(Id id) {
    const auto current = platform();
    return current == kLoomPlatformAny || (info(id).platforms & (1 << current)) != 0;
  }

  /** What JavaScript sees: the stored value, or the default for a setting this platform does not own. */
  static int valueForJS(Id id) {
    return applies(id) ? get(id) : info(id).defaultValue;
  }

  /** The built-in default on the current platform. */
  static int builtInDefault(Id id) {
    const auto& entry = info(id);
    switch (platform()) {
      case kLoomPlatformIOS:
        return entry.iosDefault;
      case kLoomPlatformAndroid:
        return entry.androidDefault;
      case kLoomPlatformDesktop:
        return entry.desktopDefault;
      default:
        return entry.defaultValue;
    }
  }

  /**
   * Host startup, first step: names the platform and resets every writable
   * setting to its built-in default. The host then applies native config and
   * legacy overrides with `set`. Call before any surface starts.
   */
  static void configurePlatform(uint8_t platform) {
    platform_().store(platform, std::memory_order_relaxed);
    for (size_t i = 0; i < kCount; ++i) {
      const auto id = static_cast<Id>(i);
      if (!info(id).readOnly) {
        store(id, builtInDefault(id));
      }
    }
  }

  /** Host-side write (config, overrides): ignores platform and read-only. */
  static void set(Id id, int value) {
    store(id, value);
  }

  /** The JavaScript write. */
  static WriteResult write(Id id, int value) {
    const auto& entry = info(id);
    if (entry.readOnly || !compiledIn(id)) {
      return WriteResult::ReadOnly;
    }
    if (!applies(id)) {
      return WriteResult::NotApplicable;
    }
    value = normalize(entry, value);
    store(id, value);
    const auto listener = listener_().load(std::memory_order_acquire);
    if (listener != nullptr) {
      listener(id, value);
    }
    return WriteResult::Ok;
  }

  /** Fills the read-only build info. */
  static void setBuildInfo(bool jsOnMainThread, bool worker) {
    store(Id::JsOnMainThread, jsOnMainThread ? 1 : 0);
    store(Id::Worker, worker ? 1 : 0);
  }

  static void setChangeListener(ChangeListener listener) {
    listener_().store(listener, std::memory_order_release);
  }

  /** Back to the unconfigured state (tests). */
  static void resetForTesting() {
    listener_().store(nullptr, std::memory_order_relaxed);
    platform_().store(kLoomPlatformAny, std::memory_order_relaxed);
    for (size_t i = 0; i < kCount; ++i) {
      store(static_cast<Id>(i), kTable[i].defaultValue);
    }
  }

 private:
  static int normalize(const LoomSettingInfo& entry, int value) {
    if (entry.type == LoomSettingType::Bool) {
      return value != 0 ? 1 : 0;
    }
    return value < entry.minimum ? entry.minimum : value;
  }

  static void store(Id id, int value) {
    values()[static_cast<size_t>(id)].store(
        compiledIn(id) ? normalize(info(id), value) : 0, std::memory_order_relaxed);
  }

  // Constant-initialised (no guard on the read path); keep in `kTable` order,
  // each entry its `defaultValue`.
  static std::atomic<int>* values() {
    return values_;
  }
  // Defined once (LoomFrameMonitor.cpp): with dynamic frameworks, a header-defined static would be one copy per framework.
  static std::atomic<int> values_[kCount];

  static std::atomic<uint8_t>& platform_() {
    return platformSlot_;
  }
  static std::atomic<uint8_t> platformSlot_;

  static std::atomic<ChangeListener>& listener_() {
    return listenerSlot_;
  }
  static inline std::atomic<ChangeListener> listenerSlot_{nullptr};
};

static_assert(
    sizeof(LoomSettings::kTable) / sizeof(LoomSettingInfo) == LoomSettings::kCount,
    "one table entry per setting");

} // namespace facebook::react
