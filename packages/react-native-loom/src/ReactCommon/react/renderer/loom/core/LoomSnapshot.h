/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// Only the Loom renderer build (LOOM_RENDERER) compiles this header; without it Fabric is untouched.
#if LOOM_RENDERER

#include <cstdint>
#include <filesystem>
#include <folly/dynamic.h>
#include <mutex>
#include <optional>
#include <functional>
#include <future>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <react/renderer/core/ReactPrimitives.h>

namespace facebook::react {

/**
 * One node of a first-screen snapshot: what the native renderer held after the captured screen was
 * ready. `jsType` and `propsHash` come from the JS capture records (the JS host type and a digest of
 * the JS-form props); a replay uses everything else.
 */
struct SnapshotNode {
  Tag tag{0};
  std::string componentName; // the renderer's component name (View, Paragraph, ...)
  std::string jsType; // the host type React passes (RCTView, LoomText, ...)
  /**
   * The renderer type the replay creates when it differs from `jsType` (an elided `Text` passes
   * `LoomText` but is a `RCTText`/`RCTVirtualText` node). Empty: `jsType` is the renderer type too.
   */
  std::string nativeType;
  uint32_t propsHash{0}; // the JS records' digest of the JS-form props (0 for raw text)
  folly::dynamic props; // the renderer node's merged props
  std::string text; // raw text nodes
  bool isText{false};
  /**
   * A `<LoomShell>` root: `shellId` names the region and `shellColor` is its placeholder color,
   * already processed by the JS capture (an ARGB int, or a dynamic-colour object) - native has no
   * CSS colour parser, so the placeholder props carry the value the props writer would have sent.
   * Null means the capture resolved none. The region's own subtree is never stored: `children` are
   * the synthetic placeholders (`placeholder=true`), which replace it on screen.
   */
  std::string shellId;
  folly::dynamic shellColor;
  /**
   * Suspense boundaries (React-side, not host nodes): how many boundaries open before this node
   * (`boundaryOpen`) and close after it (`boundaryClose`). React hydrates a boundary's content in a
   * later pass, so hydration needs to know where each ends. Both are 0 for most nodes.
   */
  uint8_t boundaryOpen{0};
  uint8_t boundaryClose{0};
  /** A synthetic placeholder inside a shell region: created at replay, never adopted by React. */
  bool placeholder{false};
  std::vector<Tag> children;
  /**
   * The replay mirror only (never serialised): a shell root's top-level placeholder tags, in order.
   * The hydration tree reports them next to a shell root with no children, so React claims none.
   */
  std::vector<Tag> shellPlaceholders;
};

/** A captured screen: one tree, the environment it was captured in, and when. */
struct Snapshot {
  /**
   * 2: the capture before the JS-number merge fix wrote nodes with no types; those files are misses.
   * 3: LoomShell regions (`shellId`, `placeholder`) and Suspense boundary marks (`boundaryOpen/Close`).
   * 4: `appKey`, the module name of the surface that captured it (a replay must run the same app),
   * and `buildNumber` in the environment.
   * 5: `variant`, the app's own key for an environment the system does not expose (a theme, a plan).
   * 6: `osVersion` in the environment (libraries render differently per OS version).
   */
  static constexpr uint32_t kVersion = 6;

  uint32_t version{kVersion};
  std::string routeKey;
  std::string appKey;
  std::string appVersion;
  std::string buildNumber; // a new native build never replays an older build's snapshot
  std::string scheme; // light / dark ("" when the app ignores the system scheme)
  std::string variant; // the app's variant key at capture ("" when it never set one)
  std::string locale;
  float width{0}; // dp / pt
  float height{0};
  float fontScale{1};
  /** What JS reads as `Platform.Version`: the iOS version ("18.6"), the Android API level ("34"). */
  std::string osVersion;
  int64_t capturedAtMs{0};
  /** How long this snapshot stays fresh; set by the capture call. */
  int64_t maxAgeMs{24 * 60 * 60 * 1000};
  std::vector<Tag> rootChildren;
  /** Parents before children (a preorder walk of `rootChildren`). */
  std::vector<SnapshotNode> nodes;
};

/**
 * The replayed tree with its replay tags, in the shape JS hydrates from: no props (a prop difference
 * is a hydration mismatch by design), only what `canHydrate*` compares and `Adopt` needs.
 */
struct SnapshotMirror {
  std::vector<Tag> rootChildren;
  /** Parents before children. */
  std::vector<SnapshotNode> nodes;
};

/**
 * A `<LoomShell>` region the JS capture reported: the tag of its root, its label, and the processed
 * color for its placeholders. The binding fills in the capture's scheme default when the app gave
 * none, so `color` is never null when the export runs.
 */
struct SnapshotShell {
  Tag tag{0};
  std::string id;
  folly::dynamic color;
};

/**
 * True when the tree is sound: unique non-zero tags, every child reference names a node, each node
 * has at most one parent, raw text has no children, and every node is reachable from `rootChildren`
 * (so no cycle). A file that fails is a miss; a replay never builds from one.
 */
bool snapshotIsSound(const Snapshot& snapshot);

/** The JSON form; `fromDynamic` returns false on any shape error (a corrupt file is a miss). */
folly::dynamic toDynamic(const Snapshot& snapshot);
bool fromDynamic(const folly::dynamic& value, Snapshot& snapshot);

/**
 * The capture prune keeps the first window plus this many more window heights of the tree (the
 * default; a debug property tunes it). A bundled snapshot covers a taller replay window as long as
 * `capturedHeight * (1 + margin) >= replayHeight`.
 */
constexpr float kSnapshotPruneMarginScreens = 1.0f;

/** What a snapshot is only valid in: every field must match, sizes within one dp. */
struct LoomSnapshotEnv {
  std::string appVersion;
  std::string buildNumber;
  std::string scheme;
  std::string variant; // empty: the store fills in the app's variant (native, else the persisted one)
  std::string locale;
  float fontScale{1};
  float width{0};
  float height{0};
  /**
   * `Platform.Version`. Libraries branch on it (react-native-screens wraps each screen in a safe-area
   * view on iOS 26 and later), so an OS update is a new environment: a miss that captures again,
   * never a mismatch that disables the route.
   */
  std::string osVersion;
};

/** `now` in ms since the epoch. */
int64_t snapshotNowMs();

/** One snapshot file a build ships (`loom-snapshots/manifest.json`), read by `setBundledManifest`. */
struct BundledSnapshot {
  std::string file;
  std::string route;
  std::string launchKey;
  std::string scheme;
  std::string variant;
  std::string locale;
  float fontScale{1};
  float width{0};
  float height{0};
  /** The capture's OS version; a bundled file matches the same major version ("" matches any). */
  std::string osVersion;
};

/**
 * The on-disk store: one JSON file per (route, environment), an index that maps a launch key to the
 * route it led to and keeps each route's variants (one per environment, at most four) with their
 * mismatch/disabled counters, and an LRU bound of 16 files over all variants.
 *
 * One directory, set once by the platform. `load` runs at surface start (a few KB of JSON, once);
 * `save` and the counters run on the worker job that captures. Thread safe: the two may overlap.
 * A miss is nullopt, never an exception: a corrupt or stale file is deleted and the launch is normal.
 *
 * Policy (blueprint S7), all in this class:
 * - Mismatch fallback: a mismatched snapshot is never replayed again: `recordMismatch` deletes its
 *   file at once, and the next replay needs two identical captures in a row. Twice without a
 *   `recordHydrated` between disables that variant (the other variants of the route are untouched);
 *   a disabled variant never loads and is never captured again until a new app version, build or bundle.
 * - Stability: a capture replays only after a second capture of the same environment hashed alike
 *   (`VariantInfo::confirmed`), so a first render that changes between launches (a restored tab, a
 *   clock, cached against fresh data) never reaches a replay, and so never mismatches.
 * - Privacy: capture is refused for `sensitive` screens by the JS API before it gets here, and the
 *   environment has no personal data in it. There is no string setting type, so no native deny list:
 *   the JS `sensitive` flag is the whole policy.
 * - Freshness: `Snapshot::maxAgeMs`, set by the capture call; an older file is a miss and deleted.
 * - Invalidation: every environment field (including the app version and the variant) must match,
 *   sizes within 1 dp.
 * - Bundled files (shipped in the build): consulted only when the runtime store has nothing for the
 *   environment, matched tolerantly (see `loadBundledLocked`); a mismatch on one disables bundled
 *   lookup for that route and environment until the build number changes.
 */
class LoomSnapshotStore {
 public:
  static constexpr size_t kMaxSnapshots = 16;
  static constexpr size_t kMaxVariantsPerRoute = 4;
  static LoomSnapshotStore& shared();

  /** The platform's storage directory (created on demand). Called once at host init. */
  void setDirectory(std::string directory);
  /** The launching deep link (or "default"), set at surface start; the capture learns its route. */
  void setLaunchKey(std::string launchKey);
  std::string launchKey() const;
  /** The launch's environment (version, scheme, locale, font scale, size), set once by the host. */
  void setEnv(LoomSnapshotEnv env);
  LoomSnapshotEnv env() const;

  /**
   * The app's variant key (a theme, a plan): part of the environment. It is persisted in the index
   * and applies to the next launch's load; a capture records the variant active when it runs.
   * `setNativeVariant` (native, before the first surface) wins over the persisted one for this
   * launch.
   */
  void setVariant(std::string variant);
  void setNativeVariant(std::string variant);
  std::string effectiveVariant();

  /**
   * The snapshots the build ships: `manifestJson` lists them, `loader(file)` reads one (nullopt when
   * missing). A missing or corrupt manifest is a normal launch.
   */
  using BundledLoader = std::function<std::optional<std::string>(const std::string& file)>;
  void setBundledManifest(const std::string& manifestJson, BundledLoader loader);

  /**
   * Starts the read+parse for `launchKey` on a background thread so the surface's replay does not
   * pay it. Only the file is read and parsed; the environment is checked when the replay takes the
   * result, against the values live at surface start.
   */
  void preload(const std::string& launchKey);
  /** Waits (bounded) for that preload; null when it is not ready or its environment changed. */
  std::optional<Snapshot> takePreloaded(const std::string& launchKey, const LoomSnapshotEnv& env);

  /** The snapshot this launch key led to, when it is fresh and the environment matches. */
  std::optional<Snapshot> load(const std::string& launchKey, const LoomSnapshotEnv& env);
  /** Stores `snapshot` for its route and teaches `launchKey` that route. */
  void save(const Snapshot& snapshot, const std::string& launchKey);

  /** A hydration mismatch: the file goes now; at 2 in a row (no hydration between) the current variant is disabled. */
  void recordMismatch(const std::string& routeKey);
  /** A successful hydration ends the mismatch streak. */
  void recordHydrated(const std::string& routeKey);
  /** Forgets the route's snapshots now (`LoomSnapshot.disable`): every variant, for good. */
  void disable(const std::string& routeKey);
  /** True when the route (or its current variant) has no usable snapshot any more. */
  bool disabled(const std::string& routeKey);
  /** Deletes the route's files (all variants) but leaves it enabled (the next capture writes again). */
  void remove(const std::string& routeKey);
  /** Deletes every snapshot file and the index; the store is empty (in memory too). */
  void clearAll();
  /** The stored snapshot files: how many and their bytes on disk (reads the directory; `LoomPerformance`). */
  std::pair<size_t, uint64_t> storedSize();
  /**
   * The modules the previous launch of this bundle evaluated before its first commit and that JS
   * evaluates ahead of the first render (see integration/launchModules.js), as JS wrote them; empty
   * when none were saved for this bundle.
   */
  std::string launchModules();
  void setLaunchModules(const std::string& modules);
  /**
   * `<LoomSnapshotSplash>`: the platform draws the splash view `tag` and stores it with `animation` (sampled
   * tracks, see LoomSnapshotSplash.js), to play over a replayed screen. Called on the JS thread; the platform
   * hops to its UI thread. A platform without the hook ignores it.
   */
  using SplashCapturer = std::function<void(Tag tag, const folly::dynamic& animation)>;
  void setSplashCapturer(SplashCapturer capturer);
  void captureSplash(Tag tag, const folly::dynamic& animation);
  /** `clearAll` for an app that knows its content changed (the reason is traced). */
  void invalidate(const std::string& reason);
  /**
   * The JS bundle (and build) this process runs, as an identity string. It never invalidates a
   * snapshot (a snapshot stays valid until the view tree mismatches); it only re-enables a disabled
   * route whose recorded bundle is another one, so a fixed release gets its snapshot back.
   */
  void noteBundle(const std::string& identity);
  /**
   * What the store holds, for development tools: `{launchRoute, variant, bundled, lastLaunch:
   * {launchKey, outcome, readMs, parseMs}, routes: [{route, disabled, variants: [{file, envKey, bytes,
   * ageMs, nodes, appVersion, buildNumber, scheme, variant, locale, width, height, fontScale,
   * mismatches, disabled}]}]}`.
   */
  folly::dynamic describe();
  /** How the last `load` ended (`hit`, `bundled-hit`, `route-disabled`, ...), for the replay trace. */
  std::string lastOutcome() const;

 private:
  LoomSnapshotStore() = default;
  /** What a route or one of its variants keeps when it is switched off. */
  struct DisableState {
    bool disabled{false};
    /** The app version the route was disabled under: a different version enables it again. */
    std::string disabledAtVersion;
    std::string disabledAtBuild;
  };
  /** One environment's file of a route, with its own mismatch streak and disable. */
  struct VariantInfo : DisableState {
    std::string file;
    std::string envKey;
    std::string appVersion; // so a capture under a new version drops the older ones
    std::string buildNumber;
    int mismatches{0};
    /** What the capture's structure hashes to: types, texts and child counts, never props, tags or geometry. */
    uint64_t digest{0};
    /**
     * Two captures in a row hashed alike, so the screen's first render is stable and a launch may replay
     * it. A file from before this field counts as confirmed until the next capture replaces it.
     */
    bool confirmed{true};
    int64_t lastUsedMs{0};
    /** The bundle identity noted when the variant was last saved or seen (see `noteBundle`). */
    std::string bundle;
  };
  struct RouteInfo : DisableState {
    std::vector<VariantInfo> variants;
  };
  void applyBundleLocked();
  /** A disabled route comes back on a new app version: one bad release must not disable it forever. */
  static void reEnableOnNewVersion(
      DisableState& state,
      const std::string& appVersion,
      const std::string& buildNumber);

  /** The route's variant for `envKey`, or nullptr. */
  static VariantInfo* findVariant(RouteInfo& route, const std::string& envKey);
  /** `env` with the app's variant filled in. */
  LoomSnapshotEnv withVariantLocked(LoomSnapshotEnv env);
  std::string effectiveVariantLocked() const;
  /** What a file is valid for, minus the route: every field `envMatches` compares. */
  static std::string envKeyOf(const LoomSnapshotEnv& env);
  /** The file name for (route, env): a stable 32-bit FNV-1a of the route and the environment. */
  static std::string fileNameFor(const std::string& routeKey, const LoomSnapshotEnv& env);
  static uint32_t envHash(const std::string& routeKey, const LoomSnapshotEnv& env);
  static bool envMatches(const Snapshot& snapshot, const LoomSnapshotEnv& env);

  std::optional<Snapshot> loadRuntimeLocked(const std::string& launchKey, const LoomSnapshotEnv& env);
  std::optional<Snapshot> loadBundledLocked(const std::string& launchKey, const LoomSnapshotEnv& env);

  std::filesystem::path filePath(const std::string& name) const;
  void readIndexLocked();
  void writeIndexLocked();
  void eraseFileLocked(const std::string& file);
  void trimLocked();
  bool writeFileAtomically(const std::filesystem::path& path, const std::string& contents);

  /** How the last `load` ended: a hit, or the reason for a miss. */
  struct LaunchOutcome {
    std::string launchKey;
    std::string outcome;
    double readMs{0};
    double parseMs{0};
  };

  mutable std::mutex mutex_;
  LaunchOutcome lastLaunch_;
  std::filesystem::path directory_;
  std::string launchKey_{"default"};
  std::shared_future<std::optional<Snapshot>> preloaded_;
  std::string preloadedKey_;
  LoomSnapshotEnv preloadedEnv_;
  LoomSnapshotEnv env_;
  bool indexLoaded_{false};
  std::string bundle_;
  std::string variant_; // the persisted variant (index.json)
  bool variantSet_{false}; // set by the app this launch: the index's value must not replace it
  std::string nativeVariant_;
  std::unordered_map<std::string, std::string> launchKeys_; // launch key -> route key
  std::unordered_map<std::string, RouteInfo> routes_; // route key -> variants + counters
  std::vector<BundledSnapshot> bundledFiles_;
  SplashCapturer splashCapturer_;
  BundledLoader bundledLoader_;
  /** "route|envKey" -> the build number a bundled mismatch disabled it under (persisted). */
  std::unordered_map<std::string, std::string> bundledDisabled_;
  /** "route|envKey" the current launch loaded from a bundled file (a mismatch then disables bundled). */
  std::unordered_set<std::string> bundledLoaded_;
};

} // namespace facebook::react

#endif // LOOM_RENDERER
