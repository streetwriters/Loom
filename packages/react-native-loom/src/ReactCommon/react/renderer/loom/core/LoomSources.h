/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/loom/props/LoomProps.h>

#include <folly/dynamic.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <react/renderer/loom/core/LoomFunction.h>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace facebook::react {

/**
 * Native signal sources: values produced on the UI thread (a scroll offset, a pan translation, the keyboard height)
 * and the styles computed from them, written to the views in the same UI frame without JavaScript or a commit.
 *
 * JavaScript binds a view's paint keys (`opacity`, transform operations) to expressions over sources
 * (`scroll.y.interpolate([0, 100], [1, 0])`); the platform reports source changes (`scrolled`, `setValue`) and each
 * bound view's new paint is evaluated and applied at once. `position: 'sticky'` views use the same path: the renderer
 * hands over their laid-out geometry after each commit, and the scroll offset of their scroll view pins them.
 *
 * Process-wide, any thread. With nothing bound every producer call is one relaxed load.
 */
class LoomSources {
  friend class LoomValues;
  /** The expression evaluation of a feature that draws from sources (defined by that feature). */
  friend struct LoomSourcesAccess;

 public:
  /**
   * The built-in kinds of per-view sources (a kind is a source type a view can produce: its channels, and the hooks that
   * start and stop the platform's recognizers). Libraries define more with `registerKind`, from `kFirstCustomKind` up.
   */
  enum Kind : uint32_t { Scroll = 1, Pan = 2, Gesture = 3, Pointer = 4 };
  static constexpr uint32_t kFirstCustomKind = 16;
  /** A gesture source's channels: scale - 1, rotation in degrees, the focal point, and 1 while a finger is down. */
  enum GestureChannel : uint8_t {
    kGestureScale = 0,
    kGestureRotation,
    kGestureFocalX,
    kGestureFocalY,
    kGesturePressed,
    kGestureFingers
  };

  /** The keyboard: a global source (channel 0 height in points, 1 progress 0..1 of the final height). */
  static constexpr uint32_t kKeyboardSource = 1;
  /** The window's safe area: a global source (channels 0..3 top, right, bottom, left), stored even before use. */
  static constexpr uint32_t kEnvSource = 2;

  /** Where a sticky view sits in its scroll view's content, laid out (no transform, no scroll). */
  struct StickyGeometry {
    Tag scrollTag{0};
    bool vertical{true};
    /** The view's start and size along the scroll axis, in content coordinates. */
    double start{0};
    double size{0};
    /** Its parent's content box along the axis: the view stays inside it. */
    double parentStart{0};
    double parentEnd{0};
    /** The scroll view's own size along the axis. */
    double viewport{0};
    /** `top`/`left` (pins to the viewport start) and `bottom`/`right` (pins to its end). */
    std::optional<double> inset;
    std::optional<double> endInset;
    bool operator==(const StickyGeometry& other) const;
  };

  using Frame = std::vector<std::pair<Tag, LoomProps>>;
  /** Writes a frame of paint. `onUIThread` false: the caller is not the UI thread and the platform must hop. */
  using Applier = LoomFunction<void(Frame frame, bool onUIThread)>;
  /** Patches bound non-paint keys (layout lengths, other props) into the renderer's nodes and commits (worker). */
  using LayoutApplier = LoomFunction<void(Frame frame)>;
  /** A view crossed into or out of its pinned position (`:stuck`). */
  using StuckReporter = LoomFunction<void(Tag tag, bool stuck)>;

  static LoomSources& shared();
  /** True once anything was attached, bound or made sticky. */
  /** Calls `listener` with each source key a producer changed (a feature that follows sources, once, at registration). */
  static void setChangeListener(LoomFunction<void(uint64_t)> listener);
  static bool used() {
    return used_.load(std::memory_order_relaxed);
  }

  static void setApplier(Applier applier);
  static void setLayoutApplier(LayoutApplier applier);
  static void setStuckReporter(StuckReporter reporter);

  // JavaScript (any thread).
  /** `tag` produces `sourceId` of kind `kind` (a ScrollView's `scrollSource`, a View's `panSource`...), one per kind. */
  void attach(Tag tag, uint32_t sourceId, uint32_t kind);
  void detach(Tag tag, uint32_t kind);
  /** Every source `tag` produces. */
  void detach(Tag tag);
  /** The source of kind `kind` that `tag` produces, or 0. */
  uint32_t sourceOf(Tag tag, uint32_t kind);

  /**
   * A kind of per-view source. `attach` runs when a view starts producing it (JavaScript thread; hop to the main thread
   * to add a recognizer), `detach` when it stops or the view is deleted. A built-in kind (`Kind`) and a library's are
   * the same: the platform's pan, gesture and pointer recognizers are hooks of the built-in kinds.
   */
  struct KindHooks {
    LoomFunction<void(Tag tag, uint32_t sourceId)> attach;
    LoomFunction<void(Tag tag, uint32_t sourceId)> detach;
    /** Run the hooks on the UI thread (in its next frame) instead of the thread that attached the view. */
    bool onUIThread{false};
  };
  /** The kind called `name` (made if new, with `channels` channels), with `hooks` added to it. */
  uint32_t registerKind(const std::string& name, uint8_t channels);
  uint32_t registerKind(const std::string& name, uint8_t channels, KindHooks hooks);
  /** The channel count of a kind, 0 when it does not exist. */
  uint8_t kindChannels(uint32_t kind);
  /** More hooks for an existing kind; the token removes them. */
  uint64_t addKindHooks(uint32_t kind, KindHooks hooks);
  void removeKindHooks(uint64_t token);

  /**
   * Called with true when something starts reading `sourceId` (a binding, a watch, a compiled expression) and false when
   * nothing reads it any more: a producer that is expensive (a sensor, the keyboard) runs only while it is wanted.
   * Called at once with true when the source is already read. Any thread, outside the lock.
   */
  uint64_t addDemandHook(uint32_t sourceId, LoomFunction<void(bool wanted)> hook, bool onUIThread = false);
  void removeDemandHook(uint64_t token);
  /** True while something reads `sourceId`. */
  bool demanded(uint32_t sourceId);

  /** A channel that moves to a value by itself: a spring from `velocity` to `to`, or to the `snap` point nearest where it heads. */
  struct Settle {
    double to{0};
    double velocity{0};
    double stiffness{170};
    double damping{26};
    double mass{1};
    std::vector<double> snap;
  };
  /** Moves the channel from its value now, in the platform's frame loop, until it rests. Any thread. */
  void settle(uint32_t sourceId, uint8_t channel, Settle settle);
  /** Stops a settling channel where it is. A new `publish` of the channel does the same. */
  void halt(uint32_t sourceId, uint8_t channel);

  struct Compiled;
  /**
   * Runs `task` on the UI thread in its next frame (the platform's frame loop, `SpringDriver`, runs it from
   * `stepSprings`). Tasks keep their order. Any thread.
   */
  void postToUI(LoomFunction<void()> task);
  /**
   * Native observers: `callback` runs with the expression's value whenever it changes, on the thread that changed
   * it. Returns an id for `unobserve`. `follow`: a `timing` or `spring` reports each value it passes, else its target.
   */
  uint32_t observe(
      const std::shared_ptr<Compiled>& compiled,
      LoomFunction<void(double)> callback,
      bool onUIThread = false,
      bool follow = false);
  /** Runs `task` once the change this thread is reporting has reached every observer; at once outside one. */
  static void afterObservers(LoomFunction<void()> task);
  void unobserve(uint32_t id);
  /**
   * Binds `tag`'s props to expressions: `{props: {opacity: expr, height: expr, progress: expr}, transform:
   * [[operation, expr], ...]}`. Paint is written in the same UI frame; any other key goes to `LayoutApplier`. An expression
   * is a number, `['source', id, channel]`, `['add'|'sub'|'mul'|'div'|'min'|'max', a, b]`, `['clamp', a, lo, hi]` or
   * `['interpolate', a, [inputs], [outputs], clampStart, clampEnd, [x1, y1, x2, y2]?]`, or `'interpolateColor'` with host colors as
   * outputs (only as a color key's whole expression). Throws `std::invalid_argument` with what was
   * wrong for a malformed spec (JavaScript validates first, so this is a Loom bug).
   */
  void bind(Tag tag, const folly::dynamic& spec) {
    bind(tag, spec, kJsOwner);
  }
  void unbind(Tag tag) {
    unbind(tag, kJsOwner);
  }
  /**
   * A view can have several bindings, one per owner: JavaScript's style bindings are owner `kJsOwner`, each library or
   * feature takes its own from `newOwner`. For a key two owners both bind, the most recently created owner wins; when
   * it unbinds, the next one takes the key over at once. Transform operations merge by name the same way (an owner's
   * own operations all stay, in order). Rebinding an owner keeps its place.
   */
  static constexpr uint64_t kJsOwner = 0;
  uint64_t newOwner();
  void bind(Tag tag, const folly::dynamic& spec, uint64_t owner);
  void unbind(Tag tag, uint64_t owner);
  /** A node was deleted: everything about it goes. */
  void dropTag(Tag tag);

  // The renderer, after a commit (worker thread). The new pin is applied by `flushSticky` with that commit's batch.
  void setSticky(Tag tag, const StickyGeometry& geometry);
  /** UI thread, right after a batch is mounted: pins the sticky views whose geometry changed, in the same frame. */
  void flushSticky();
  void clearSticky(Tag tag);

  // The platform (UI thread).
  void scrolled(Tag scrollTag, double x, double y);
  void setValue(uint32_t sourceId, uint8_t channel, double value);
  /**
   * Several channels of a source in one update (the platform's pan, gesture and pointer report this way). Only changed
   * values count. `markUsed` false keeps a source nothing reads from turning Loom's native sources on.
   */
  void publishBatch(uint32_t sourceId, const std::pair<uint8_t, double>* values, size_t count, bool onUIThread, bool markUsed);
  void publishBatch(uint32_t sourceId, std::initializer_list<std::pair<uint8_t, double>> values, bool onUIThread, bool markUsed) {
    publishBatch(sourceId, values.begin(), values.size(), onUIThread, markUsed);
  }
  /**
   * While one is alive on the UI thread, values given to `publishCollected` there wait; its end applies them together,
   * so a view that follows several is written once. One inside another adds to the outer one.
   */
  class Batch {
   public:
    Batch();
    ~Batch();
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;

   private:
    friend class LoomSources;
    std::vector<std::pair<uint64_t, double>> values_;
    bool outermost_;
  };
  /** Channel 0 of a source another library owns: collected by a `Batch` of this thread, else applied now. */
  void publishCollected(uint32_t sourceId, double value, bool onUIThread);
  /** Drops the value of a source nothing will read again. */
  void forget(uint32_t sourceId);
  /** Two channels' values under one lock. */
  void read2(uint32_t sourceId, uint8_t first, uint8_t second, double& a, double& b);
  /**
   * A Loom signal's number, from JavaScript (any thread): readable by native expressions as the source
   * `kSignalBase | signalId` channel 0. Views that read it are redrawn without a commit.
   */
  void signalSet(uint32_t signalId, double value);
  static constexpr uint32_t kSignalBase = 0x80000000u;
  /** Ids of named sources (`registerNamed`) start here; scroll, pan and the other built-in sources count up from 3. */
  static constexpr uint32_t kNamedBase = 0x40000000u;

  /** A source a library or an app names (`"vendor.library.thing"`): found by name within one renderer instance, `channels` numbers. */
  struct NamedSource {
    uint32_t id{0};
    uint8_t channels{0};
    /** Its channels hold any value (`LoomValues`), not numbers. */
    bool typed{false};
  };
  /**
   * The source called `name`; the same name is the same id. Nullopt when `name` exists with another channel count (two
   * libraries picked one name for different things). Ids are never reused, so a stale id reads nothing. Any thread.
   */
  std::optional<NamedSource> registerNamed(const std::string& name, uint8_t channels, bool typed = false);
  /** Writes props of views through the layout lane, the way a bound layout length is written. */
  static void applyLayout(Frame frame);
  /** The channels a compiled expression reads, as keys. */
  static const std::vector<uint64_t>& sourceKeysOf(const std::shared_ptr<Compiled>& compiled);
  /**
   * The renderer instance ended: releases what it owned (bindings, watches, motions, named sources and their values,
   * custom kinds, sticky state). The platform's own sources, kinds and hooks stay. Libraries' own hooks and observers
   * are released through their handles before this.
   */
  void endInstance();
  std::optional<NamedSource> findNamed(const std::string& name);
  /**
   * A new value of a source channel from any thread (the platform's own sources use `setValue` on the UI thread). Views
   * that read it are redrawn without a commit, props that read it follow the way a layout length does.
   */
  void publish(uint32_t sourceId, uint8_t channel, double value);

  /** The expression spec version `compile` reads: `{v: 1, e: expression}`, or a bare expression (version 1). */
  static constexpr int kSpecVersion = 1;
  /** An expression (`bind`'s form) compiled once, to be read from any thread. */
  /** Nullptr when `spec` is malformed, from a newer version, or has a node this version does not know. */
  static std::shared_ptr<Compiled> compile(const folly::dynamic& spec);
  /** The `[source id, channel]` pairs an expression reads. */
  static std::vector<std::pair<uint32_t, uint8_t>> inputsOf(const std::shared_ptr<void>& compiled);
  /** The expression in `bind`'s form. */
  static folly::dynamic specOf(const std::shared_ptr<void>& compiled);
  /** The value now. `timing` and `spring` give their target: a reader has no frame to follow them over. */
  double valueOf(const std::shared_ptr<void>& compiled);
  /** The safe area changed: kept for bindings made later, re-applied to those bound now. */
  void setSafeArea(double top, double right, double bottom, double left);
  /** UI thread, every frame while a settle or a follower runs; false when everything rests. */
  bool stepSprings(double dt);
  /** Starts the platform's frame loop, which calls `stepSprings` until it returns false. */
  using SpringDriver = LoomFunction<void()>;
  static void setSpringDriver(SpringDriver driver);
  // Reads and listeners (JavaScript, any thread).
  /** The current value of a source channel (0 before it reports). */
  double read(uint32_t sourceId, uint8_t channel);
  /**
   * Watches an expression (the same form as `bind`'s): its value is queued whenever it changes, and the notifier
   * (`setWatchNotifier`) is called once until `takeWatchChanges` drains the queue. `timing`/`spring` pass their
   * target through.
   */
  void watch(uint32_t watchId, const folly::dynamic& expression);
  void unwatch(uint32_t watchId);
  std::vector<std::pair<uint32_t, double>> takeWatchChanges();
  using WatchNotifier = LoomFunction<void()>;
  static void setWatchNotifier(WatchNotifier notifier);

  /** True when native sources write `key` of `tag` (a sticky view's transform, a bound key): no style transition animates it. */
  bool owns(Tag tag, LoomPropKey key) const;
  /** A style reads `env(keyboard-inset-height)`: the keyboard stays demanded for good. */
  void trackKeyboard();
  /** True when something reads the keyboard, so the platform tracks it. */
  bool keyboardUsed() {
    return demanded(kKeyboardSource);
  }

 private:
  struct Expr {
    enum class Op : uint8_t {
      Const, Source, Add, Sub, Mul, Div, Min, Max, Clamp, Interpolate,
      Above, Below, Between, And, Or, Not, Select, Timing, Spring, Ext, Mod, Noise
    };
    Op op{Op::Const};
    double value{0};
    uint64_t source{0};
    std::vector<uint32_t> args;
    std::vector<double> inputs;
    std::vector<double> outputs;
    bool clampStart{true};
    bool clampEnd{true};
    /** `interpolateColor`: the outputs are host colors (ARGB), mixed per channel. */
    bool color{false};
    /** `interpolate`'s easing: a cubic bezier applied within each segment. */
    bool eased{false};
    std::array<double, 4> easing{};
    /** `timing` (ms, with `easing`) and `spring` parameters. */
    double duration{0};
    double stiffness{0};
    double damping{0};
    double mass{1};
    /** A follower's state: where it is, where it goes, and how far along (written while evaluating and stepping). */
    struct Follow {
      bool started{false};
      bool moving{false};
      double value{0};
      double from{0};
      double to{0};
      double elapsed{0};
      double velocity{0};
    };
    mutable Follow follow;
  };
  struct Binding {
    std::vector<Expr> nodes;
    std::vector<std::pair<LoomPropKey, uint32_t>> props;
    std::vector<std::pair<LoomPropKey, uint32_t>> layout;
    std::vector<std::pair<std::string, uint32_t>> transform;
    std::vector<uint64_t> sources;
    /** Holds a `timing` or `spring` node. */
    bool followers{false};
  };
  struct Watch {
    std::vector<Expr> nodes;
    uint32_t root{0};
    std::vector<uint64_t> sources;
    double last{0};
    /** Set for a native observer; JavaScript's watches are queued instead. */
    LoomFunction<void(double)> callback;
    bool onUIThread{false};
    /** `timing` and `spring` are followed, not read as their target. */
    bool follow{false};
  };
  using Observed = std::vector<std::tuple<LoomFunction<void(double)>, double, bool>>;
  /** Holds the tasks of `afterObservers` on this thread until the outermost one ends. */
  class ObserverScope {
   public:
    ObserverScope();
    ~ObserverScope();
    ObserverScope(const ObserverScope&) = delete;
    ObserverScope& operator=(const ObserverScope&) = delete;

   private:
    friend class LoomSources;
    std::vector<LoomFunction<void()>> tasks_;
    bool outermost_;
  };
  static thread_local ObserverScope* observerScope_;
  void notifyObservers(const Observed& observed, bool onUIThread);
  struct KindInfo {
    std::string name;
    uint8_t channels{0};
    std::vector<std::pair<uint64_t, KindHooks>> hooks;
  };
  struct DemandHook {
    uint64_t token{0};
    LoomFunction<void(bool)> hook;
    bool onUIThread{false};
  };
  struct Motion {
    double velocity{0};
    double target{0};
    double stiffness{170};
    double damping{26};
    double mass{1};
  };
  struct Sticky {
    StickyGeometry geometry;
    double translate{0};
    bool stuck{false};
  };

  using DemandChanges = std::vector<std::pair<uint32_t, bool>>;

  static uint64_t keyOf(uint32_t sourceId, uint8_t channel) {
    return (uint64_t{sourceId} << 8) | channel;
  }
  static uint32_t parse(const folly::dynamic& value, std::vector<Expr>& nodes, std::vector<uint64_t>& sources);
  /** `follow` false: a follower is its target (a watch, a read). */
  double evaluate(const std::vector<Expr>& nodes, uint32_t index, bool follow = true) const;
  /** Advances the moving followers of `nodes` by `dt` seconds; true while any still moves. */
  static bool stepFollowers(const std::vector<Expr>& nodes, double dt);
  /** Builds and applies the paint and props of `tags` now; takes the lock. */
  void apply(const std::unordered_set<Tag>& tags, bool onUIThread);
  void unwatchLocked(uint32_t watchId, DemandChanges& changes);
  void dropBindings(Tag tag);
  /** The paint of `tag` now (its bindings and sticky offset). */
  LoomProps paintOf(Tag tag) const;
  /** The bound non-paint props of `tag` now. */
  LoomProps layoutOf(Tag tag) const;
  double stickyTranslate(const Sticky& sticky) const;
  /** Recomputes the views that depend on `keys` and the stickies of `scrollTag` (0: none); takes the lock. */
  void update(const std::vector<uint64_t>& keys, Tag scrollTag, bool onUIThread);
  /** Counts a reader of every source in `keys` (once each); the sources whose demand changed are appended to `changes`. */
  void acquireLocked(const std::vector<uint64_t>& keys, DemandChanges& changes);
  void releaseLocked(const std::vector<uint64_t>& keys, DemandChanges& changes);
  void fireDemand(const DemandChanges& changes);
  void retainSources(const std::vector<uint64_t>& keys);
  void releaseSources(const std::vector<uint64_t>& keys);
  void defineBuiltin(uint32_t id, const char* name, uint8_t channels);
  /** The channel's motion stopped or a new value replaced it. */
  void haltLocked(uint64_t key);

  /** The values `Op::Ext` leaves read (`['ext', index]`), set by the feature that evaluates around an evaluation. */
  static thread_local const double* ext_;
  static thread_local Batch* batch_;
  static std::atomic<const LoomFunction<void(uint64_t)>*> changeListener_;
  static std::atomic<bool> used_;
  mutable std::mutex mutex_;
  std::unordered_map<uint64_t, double> values_;
  std::unordered_map<std::string, NamedSource> named_;
  uint32_t nextNamed_{1};
  struct Owned {
    uint64_t owner{0};
    Binding binding;
  };
  std::unordered_map<Tag, std::vector<Owned>> bindings_;
  uint64_t nextOwner_{1};
  /** Every source a view's bindings read (lock held). */
  std::vector<uint64_t> sourcesOfLocked(Tag tag) const;
  /** Brings `dependents_` of `tag` in line with its bindings now; `before` are the sources it read before. */
  void reindexLocked(Tag tag, const std::vector<uint64_t>& before);
  std::unordered_map<uint64_t, std::unordered_set<Tag>> dependents_;
  std::unordered_map<Tag, std::vector<std::pair<uint32_t, uint32_t>>> producers_;
  /** The source of kind `kind` that `tag` produces, or 0 (lock held). */
  uint32_t producerOf(Tag tag, uint32_t kind) const;
  std::unordered_map<uint32_t, KindInfo> kinds_;
  std::unordered_map<std::string, uint32_t> kindByName_;
  uint32_t nextKind_{kFirstCustomKind};
  uint64_t nextToken_{1};
  std::unordered_map<uint64_t, Motion> motions_;
  /** How many readers each source has, and who wants to hear when that goes from or to none. */
  std::unordered_map<uint32_t, int> demand_;
  std::unordered_map<uint32_t, std::vector<DemandHook>> demandHooks_;
  std::vector<LoomFunction<void()>> uiTasks_;
  uint32_t nextObserver_{0xC0000000u};
  bool keyboardPinned_{false};
  std::unordered_map<Tag, Sticky> stickies_;
  /** The last offset of each scroll view that holds a sticky view or produces a source. */
  std::unordered_map<Tag, std::pair<double, double>> scrollOffsets_;
  std::unordered_map<Tag, std::unordered_set<Tag>> stickiesByScroll_;
  std::unordered_set<Tag> dirtySticky_;
  /** Bindings whose followers still move: stepped by `stepSprings` every frame. */
  std::unordered_set<Tag> following_;
  std::unordered_map<uint32_t, Watch> watches_;
  /** Observers whose followers still move. */
  std::unordered_set<uint32_t> followingWatches_;
  std::unordered_map<uint64_t, std::unordered_set<uint32_t>> watchDependents_;
  std::vector<std::pair<uint32_t, double>> watchChanges_;
  bool watchNotified_{false};
  std::atomic<bool> stickyDirty_{false};
};

} // namespace facebook::react
