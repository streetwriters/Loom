/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/**
 * The Loom API for libraries (LOOM_API_VERSION 1): the renderer handle and native values here, definitions in
 * LoomApi.h, the mount pipeline in LoomMount.h, value types in LoomTypes.h.
 *
 * With `LOOM_RENDERER` defined, a library talks to Loom directly instead of going through the Fabric
 * compatibility layer (which stays as the fallback for libraries that have not adopted this API).
 *
 *   #if __has_include(<react/renderer/LoomConfig.h>)
 *   #include <react/renderer/LoomConfig.h>
 *   #endif
 *   #if defined(LOOM_RENDERER) && LOOM_RENDERER
 *   #include <react/loom/Loom.h>
 *   static_assert(LOOM_API_VERSION >= 1, "needs Loom API 1");
 *   // ... facebook::react::loom::Renderer ...
 *   #else
 *   // ... Fabric ...
 *   #endif
 *
 * Concepts. A surface is one root: it owns a node tree, a Yoga tree and a mount queue. A node is a
 * retained, mutable node identified by its `Tag`; a library holding a Tag writes props to the node and
 * Loom schedules layout only if a prop affects layout (nothing is cloned or committed). A frame is the
 * layout result of a surface, applied to the views on the UI thread as one batch.
 *
 * Instances. A `Renderer` belongs to one React instance (one JS runtime). Tags are only unique within
 * an instance; every call is answered by that instance alone.
 *
 * Reads. `latest()` never blocks, on any thread: it answers from the latest computed commit, and
 * returns nullopt for everything while a commit is being computed at that instant (try again next
 * frame). `synced()` first waits until every commit submitted before the call has been applied, so the
 * JS thread reads its own writes. On the UI thread it returns nullopt (use `latest()`), except with
 * `loom.js=main`, where the UI thread is the JS thread and applies the pending commits itself first.
 * Inside an `onLayoutCommitted` listener both read the commit being reported, at once.
 *
 * Threading. JS thread: `Renderer::from(jsi::Runtime&)`. Any thread: `latest()` reads, `updateProps`,
 * `updateAnimatedProps`, `updateNativeProps`, subscriptions. `synced()`: the JS thread, or any thread
 * but the UI thread (with `loom.js=main` the JS thread is the UI thread). UI thread: `onFrameApplied` and
 * `beforeNextFrame` callbacks. Commit thread (the JS thread, or the Loom worker when it runs):
 * `onLayoutCommitted` callbacks; do not touch views there. With `loom.js=main` those threads are the
 * same thread and the rules above still hold; do not assume they differ.
 *
 * Props. Every prop write and read has two forms. `folly::dynamic` is React Native's: convenient, and
 * converted at the boundary (a map of strings per call). `loom::Props` is Loom's own form, the one its
 * renderer, lanes and platform hosts use end to end: a sorted list of (key id, value), shared and
 * copy-on-write, so passing one costs a reference count and nothing is converted on any lane. Use it on
 * hot paths (every frame, every list cell):
 *
 *   using namespace facebook::react::loom;
 *   Props props;
 *   props.set(Key::Opacity, 0.5);                                // fixed keys: compile-time ids
 *   props.set(PropKeys::idOf("myCustomProp"), "on");             // any name: look the id up once, keep it
 *   props.set(Key::Transform, PropValue::transform({{TransformOp::Op::TranslateX, TransformOp::Unit::Number, 0, 12}}));
 *   renderer.updateAnimatedProps(surfaceId, tag, props);
 *
 * A key's value takes the form the same JS prop takes (numbers, strings such as "50%" or "auto", colors
 * as processed ints, objects, arrays, a parsed transform), and `style` is never nested: its keys are
 * top-level, as `Props::hoisted` makes them from a React props object. A null value resets the prop.
 * An animation that writes the same keys every frame can keep its `Props` and overwrite the values
 * (`setValueAt`, or `assignValues`): once the frame that carried them is done the list is the
 * caller's alone again and no allocation happens.
 *
 * Value types are React Native's own (`Tag`, `SurfaceId`, `LayoutMetrics`, `Size`, `folly::dynamic`)
 * and Loom's props (`Props`). No ShadowNode, ShadowTree, ShadowNodeFamily or MountingCoordinator appears
 * in this API.
 *
 * Native values. `Source` and `Expression` are the two halves of Loom's native values, for a library. They
 * belong to the `Renderer` they came from and end with it: after the renderer instance is gone every call does nothing,
 * and what the library registered (hooks, observers, bindings) is released.
 *
 *   // Produce: publish numbers; an app binds any prop to them from JavaScript, with no JavaScript per frame.
 *   auto yaw = loom::Source::create(renderer, "acme.scene.yaw", 1);   // nullopt: the name has another channel count
 *   yaw->set(0, 0.35);                                               // any thread; cheap when nothing reads it
 *
 *   // Consume: evaluate a native value's expression (`toSpec(value)` in JavaScript) on your own frame loop.
 *   auto expression = loom::Expression::compile(renderer, spec);      // nullopt when the spec is malformed
 *   double now = expression->value();                                // any thread
 *
 * Sources are found by name within the instance, so name them `vendor.library.thing`.
 */

#pragma once

#if __has_include(<react/renderer/LoomConfig.h>)
#include <react/renderer/LoomConfig.h>
#endif

#if !defined(LOOM_RENDERER) || !LOOM_RENDERER
#error "<react/loom/Loom.h> needs the Loom renderer: guard the include with `#if defined(LOOM_RENDERER) && LOOM_RENDERER`."
#endif

#include <chrono>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <folly/dynamic.h>
#include <jsi/jsi.h>
#include <react/renderer/animationbackend/AnimatedProps.h>
#include <react/renderer/core/LayoutMetrics.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/core/StateUpdate.h>
#include <react/renderer/graphics/Size.h>
#include <react/loom/LoomTypes.h>
#include <react/utils/ContextContainer.h>

namespace facebook::react::loom {

/**
 * The typed prop bag of the animation lane: React Native's animated props (opacity, transform, colors,
 * layout props, ...), with no `folly::dynamic` on the per-frame path.
 */
using AnimatedPropBag = facebook::react::AnimatedProps;

/**
 * A size the host measured natively (a native view tree laid out on the UI thread, for instance).
 * Loom keeps it on the node, apart from the style and from React's props: a React commit that carries
 * the same key does not replace it. An axis that is set replaces that axis of the style; an axis that
 * is not set falls back to the style. Sizes are in DIP.
 */
struct MeasuredSize {
  std::optional<float> width;
  std::optional<float> height;
  std::optional<float> minWidth;
};

/** What `onFrameApplied` reports. */
struct FrameInfo {
  SurfaceId surfaceId{0};
  /** When the frame's batch was applied. */
  std::chrono::steady_clock::time_point frameTime;
  /** Tags the commits since the previous applied frame of this surface changed (may be empty). */
  std::vector<Tag> changed;
};

/** RAII handle of a subscription: destroying it (or `cancel()`) unsubscribes. Movable. */
class Subscription {
 public:
  Subscription() = default;
  explicit Subscription(std::function<void()> cancel) : cancel_(std::move(cancel)) {}
  Subscription(Subscription&& other) noexcept : cancel_(std::move(other.cancel_)) {
    other.cancel_ = nullptr;
  }
  Subscription& operator=(Subscription&& other) noexcept {
    if (this != &other) {
      cancel();
      cancel_ = std::move(other.cancel_);
      other.cancel_ = nullptr;
    }
    return *this;
  }
  Subscription(const Subscription&) = delete;
  Subscription& operator=(const Subscription&) = delete;
  ~Subscription() {
    cancel();
  }
  void cancel() {
    if (cancel_) {
      auto cancel = std::move(cancel_);
      cancel_ = nullptr;
      cancel();
    }
  }

 private:
  std::function<void()> cancel_;
};

namespace internal {
struct Instance;
/** Exported entry points behind the inline `Renderer::from`, with the caller's compiled API version. */
std::shared_ptr<Instance> instanceFrom(jsi::Runtime& runtime, int libraryApiVersion);
std::shared_ptr<Instance> instanceFrom(const ContextContainer& contextContainer, int libraryApiVersion);
/** Exported entry points behind `Source`, `SourceKind`, `Expression` and `Binding`. */
struct SourceInfo {
  uint32_t id{0};
  uint8_t channels{0};
};
struct SettleSpec {
  double to{0};
  double velocity{0};
  double stiffness{170};
  double damping{26};
  double mass{1};
  std::vector<double> snap;
};
/** The renderer instance a handle belongs to, at the epoch it was made: it stops working when the instance ends. */
struct Scope {
  std::shared_ptr<Instance> instance;
  uint64_t epoch{0};
};
Scope scopeOf(const std::shared_ptr<Instance>& instance);
bool live(const Scope& scope);
/** Releases what `token` registered (an observer, a hook, a binding), unless the instance ended and did already. */
void disown(const Scope& scope, uint64_t token);
bool sourceCreate(const Scope& scope, const std::string& name, uint8_t channels, bool typed, SourceInfo& out);
bool sourceFind(const Scope& scope, const std::string& name, bool typed, SourceInfo& out);
void sourcePublish(const Scope& scope, uint32_t id, uint8_t channel, double value);
void sourcePublishAll(const Scope& scope, uint32_t id, const double* values, size_t count);
double sourceRead(const Scope& scope, uint32_t id, uint8_t channel);
void sourceSettle(const Scope& scope, uint32_t id, uint8_t channel, const SettleSpec& spec);
void sourceHalt(const Scope& scope, uint32_t id, uint8_t channel);
/** The token for `disown`, or 0 when the instance ended. */
uint64_t sourceDemand(const Scope& scope, uint32_t id, std::function<void(bool)> hook, bool onUIThread);
/** The token for `disown`, or 0 when the name is not allowed (`loom.` is Loom's own) or the instance ended. */
uint64_t kindDefine(
    const Scope& scope,
    const std::string& name,
    uint8_t channels,
    std::function<void(Tag, SourceInfo)> attach,
    std::function<void(Tag)> detach,
    bool onUIThread);
std::shared_ptr<void> expressionCompile(const Scope& scope, const folly::dynamic& spec);
double expressionValue(const Scope& scope, const std::shared_ptr<void>& compiled);
std::vector<std::pair<uint32_t, uint8_t>> expressionInputs(const std::shared_ptr<void>& compiled);
folly::dynamic expressionSpec(const std::shared_ptr<void>& compiled);
uint64_t expressionObserve(
    const Scope& scope,
    const std::shared_ptr<void>& compiled,
    std::function<void(double)> callback,
    bool onUIThread);
uint64_t bindingCreate(const Scope& scope, Tag tag, const folly::dynamic& spec);
void valuePublish(const Scope& scope, uint32_t id, uint8_t channel, PropValue value);
PropValue valueRead(const Scope& scope, uint32_t id, uint8_t channel);
std::shared_ptr<void> valueCompile(const Scope& scope, const folly::dynamic& spec);
PropValue valueEvaluate(const Scope& scope, const std::shared_ptr<void>& compiled);
std::vector<std::pair<uint32_t, uint8_t>> valueInputs(const std::shared_ptr<void>& compiled);
folly::dynamic valueSpec(const std::shared_ptr<void>& compiled);
uint64_t valueObserve(
    const Scope& scope,
    const std::shared_ptr<void>& compiled,
    std::function<void(const PropValue&)> callback,
    bool onUIThread);
uint64_t valueBind(const Scope& scope, Tag tag, std::vector<std::pair<std::string, std::shared_ptr<void>>> entries);
std::shared_ptr<void> expressionCompileValue(const Scope& scope, const PropValue& spec);
std::optional<int> settingNamed(const Scope& scope, std::string_view name);
} // namespace internal

class Renderer;

/**
 * Node reads of one instance, in one mode (`Renderer::latest()` or `Renderer::synced()`). Every read
 * returns nullopt when it cannot be answered: no such surface or node, a commit computing right now
 * (`latest`), or a `synced` read on the UI thread.
 */
class Reads {
 public:
  /**
   * The surface of this instance whose tree has a node with `tag`, in this mode: from `synced()` it
   * includes nodes the caller's own commits just created (not mounted yet).
   */
  std::optional<SurfaceId> surfaceOf(Tag tag) const;
  /** The surface's layout size in DIP. */
  std::optional<Size> surfaceSize(SurfaceId surfaceId) const;
  std::optional<bool> hasNode(SurfaceId surfaceId, Tag tag) const;
  /** The node's merged props. */
  std::optional<folly::dynamic> props(SurfaceId surfaceId, Tag tag) const;
  /** The node's props in Loom's form, shared (no copy, no conversion). `style` is hoisted. */
  std::optional<Props> typedProps(SurfaceId surfaceId, Tag tag) const;
  /** The node's frame in its parent. */
  std::optional<LayoutMetrics> layout(SurfaceId surfaceId, Tag tag) const;
  /** The node's frame relative to `ancestor` (nullopt: the surface root). Nullopt when `ancestor` is not one. */
  std::optional<LayoutMetrics> layoutRelativeTo(SurfaceId surfaceId, Tag tag, std::optional<Tag> ancestor) const;
  std::optional<std::string> componentName(SurfaceId surfaceId, Tag tag) const;
  std::optional<std::vector<Tag>> children(SurfaceId surfaceId, Tag tag) const;
  std::optional<Tag> parent(SurfaceId surfaceId, Tag tag) const;

 private:
  friend class Renderer;
  Reads(std::shared_ptr<internal::Instance> instance, bool synced)
      : instance_(std::move(instance)), synced_(synced) {}
  std::shared_ptr<internal::Instance> instance_;
  bool synced_;
};

/**
 * Handle to the Loom renderer of one React instance. Cheap to copy; safe to hold on any thread. Calls
 * on a handle whose instance was torn down do nothing and return nullopt.
 */
class Renderer {
 public:
  /** From the JS runtime (JS thread). Nullopt when the app does not run the Loom renderer. */
  static std::optional<Renderer> from(jsi::Runtime& runtime) {
    return wrap(internal::instanceFrom(runtime, LOOM_API_VERSION));
  }
  /** From the instance's ContextContainer (any thread), e.g. in a TurboModule provider. */
  static std::optional<Renderer> from(const ContextContainer& contextContainer) {
    return wrap(internal::instanceFrom(contextContainer, LOOM_API_VERSION));
  }

  // ---- Surfaces ----------------------------------------------------------------------------------
  /** Calls `visit` for every running surface of this instance. Any thread. */
  void forEachSurface(const std::function<void(SurfaceId)>& visit) const;
  /**
   * The surface of this instance on which a node with `tag` is mounted (on screen). Any thread, never
   * blocks. A node the JS thread just created is not mounted yet: use `synced().surfaceOf(tag)`.
   */
  std::optional<SurfaceId> surfaceOf(Tag tag) const;

  // ---- Reads ---------------------------------------------------------------------------------------
  /** Never blocks; any thread. See "Reads" above. */
  Reads latest() const {
    return Reads(instance_, /*synced=*/false);
  }
  /** Waits for the caller's submitted commits; never on the UI thread. See "Reads" above. */
  Reads synced() const {
    return Reads(instance_, /*synced=*/true);
  }

  // ---- Prop writes: the three lanes ----------------------------------------------------------------
  /** JS lane, any thread: the same as a React commit of those props; layout runs if a prop needs it. */
  void updateProps(SurfaceId surfaceId, Tag tag, folly::dynamic props) const;
  /** `updateProps` with typed props: nothing is converted. */
  void updateProps(SurfaceId surfaceId, Tag tag, Props props) const;
  /**
   * Animation lane, any thread: not committed, no JS work. Coalesced into the frame; a layout prop in the
   * bag makes Loom lay the node out, a paint-only bag is written to the view directly.
   */
  void updateAnimatedProps(SurfaceId surfaceId, Tag tag, AnimatedPropBag props) const;
  /**
   * `updateAnimatedProps` with typed props: nothing is converted, the cheapest way to animate a view from
   * native code. A bag's `loomProps` member is taken the same way, for a library that already
   * builds a bag.
   */
  void updateAnimatedProps(SurfaceId surfaceId, Tag tag, Props props) const;
  /**
   * A whole animation frame of one surface: every view's typed props in one call (the way an animation
   * driver produces them). On the UI thread, paint-only writes to mounted views reach the views in one
   * host call, the same path as React Native's animation backend; any other write takes the animation
   * lane as `updateAnimatedProps` would. The props are shared, not copied: a driver can keep its `Props`
   * per view and write new values into them every frame (they are its alone again once this returns
   * and the frame is applied), so a running animation allocates nothing.
   */
  void updateAnimatedFrame(SurfaceId surfaceId, const std::vector<std::pair<Tag, Props>>& frame) const;
  /**
   * Native lane, any thread: paint props are applied to the view and remembered, so the next commit does
   * not undo it. Layout props are applied once (like `updateAnimatedProps`): a later React commit that
   * carries the same key replaces them. For a size that must survive commits use `setMeasuredSize`.
   * Writes of one UI frame are laid out together, in one pass and one batch.
   *
   * Accepted for a mounted node and for one a submitted commit created that is not mounted yet (paint
   * waits for the view; layout is applied at the next layout). Returns false when the surface has no such
   * node, so the caller knows to retry.
   */
  bool updateNativeProps(SurfaceId surfaceId, Tag tag, folly::dynamic props) const;
  /** `updateNativeProps` with typed props: nothing is converted. */
  bool updateNativeProps(SurfaceId surfaceId, Tag tag, Props props) const;
  /**
   * Sets the node's host-measured size (see `MeasuredSize`); an empty size clears it. Native lane, any
   * thread, with the same acceptance and the same one-pass-per-frame batching as `updateNativeProps`.
   * Returns false when the surface has no such node.
   */
  bool setMeasuredSize(SurfaceId surfaceId, Tag tag, const MeasuredSize& size) const;
  /**
   * Asks `provider` for the starting size of every node of `componentName` when it is created, from its
   * props, before its first layout (the way a component's adopt() applies a hint under Fabric). Nullopt
   * leaves the style in charge. Called on the commit thread: do not call back into Loom or touch views.
   * Replaces an earlier provider of the same component; destroy the subscription to remove it.
   */
  using MeasuredSizeProvider = std::function<std::optional<MeasuredSize>(const folly::dynamic& props)>;
  Subscription setInitialMeasuredSize(std::string componentName, MeasuredSizeProvider provider) const;
  /**
   * `setInitialMeasuredSize` with the node's props in Loom's form: the provider reads the keys it needs
   * (`props.get(PropKeys::idOf("text"))`) and no props map is built for each created node.
   */
  using TypedMeasuredSizeProvider = std::function<std::optional<MeasuredSize>(const Props& props)>;
  Subscription setInitialMeasuredSizeTyped(std::string componentName, TypedMeasuredSizeProvider provider) const;

  // ---- Frames --------------------------------------------------------------------------------------
  using FrameListener = std::function<void(const FrameInfo&)>;
  using CommitListener = std::function<void(SurfaceId, const std::vector<Tag>& changed)>;
  /** `listener` runs on the UI thread right after a frame's batch of this instance was applied. */
  Subscription onFrameApplied(FrameListener listener) const;
  /** `listener` runs on the commit thread when a commit of this instance completed layout. Do not touch views there. */
  Subscription onLayoutCommitted(CommitListener listener) const;
  /** Runs `callback` once on the UI thread just before the next batch of `surfaceId` is applied. */
  void beforeNextFrame(SurfaceId surfaceId, std::function<void()> callback) const;

  // ---- Components with native state (custom component descriptors) -----------------------------------
  /** Delivers a state update to the node's component. False when no node of the surface has that tag. */
  bool updateState(SurfaceId surfaceId, Tag tag, const StateUpdate& update) const;

  // ---- Settings ------------------------------------------------------------------------------------
  /**
   * A Loom setting's value by the name apps set it under (`transitions`, `earlyCreate`, ...); bool settings are 0 or 1.
   * Nullopt for a name this version does not have.
   */
  std::optional<int> setting(std::string_view name) const {
    return internal::settingNamed(scope(), name);
  }


 private:
  friend class Source;
  friend class SourceKind;
  friend class Expression;
  friend class Binding;
  friend class ValueSource;
  friend class ValueExpression;
  internal::Scope scope() const {
    return {instance_, epoch_};
  }
  explicit Renderer(std::shared_ptr<internal::Instance> instance)
      : instance_(std::move(instance)), epoch_(internal::scopeOf(instance_).epoch) {}
  static std::optional<Renderer> wrap(std::shared_ptr<internal::Instance> instance) {
    if (instance == nullptr) {
      return std::nullopt;
    }
    return Renderer(std::move(instance));
  }
  // The only member: the handle's size and layout never change as the API grows.
  std::shared_ptr<internal::Instance> instance_;
  uint64_t epoch_{0};
};

/**
 * Where a callback runs. `Publisher`: on the thread that changed the value (the UI thread for the platform's own
 * sources), at once. `UI`: on the UI thread, in its next frame, in the order they happened.
 */
enum class Thread { Publisher, UI };

/** How a channel moves by itself once a producer lets go: a spring, in Loom's frame loop. */
struct Settle {
  /** Where it rests, when `snap` is empty. */
  double to{0};
  /** Where it is heading now, in units per second. */
  double velocity{0};
  double stiffness{170};
  double damping{26};
  double mass{1};
  /** Rest points: it settles on the one nearest where `velocity` is taking it. */
  std::vector<double> snap;
};

class Expression;

/**
 * A source of numbers: `channels` numbers under one name, in one renderer instance. JavaScript gets the same
 * source with `createSource(name, [...channel names])` and binds any prop to a channel
 * (`<Thing speed={source.speed.mul(2)} />`). Other native code reads it with `get`, `observe` or an `Expression`.
 * Cheap to copy, any thread. It ends with the instance: after that every call does nothing and `get` reads 0.
 */
class Source {
 public:
  /**
   * The source called `name` in `renderer`'s instance, made if it does not exist. Nullopt when `name` exists with
   * another channel count, so two libraries cannot share a name by accident: prefix yours (`vendor.library.thing`).
   */
  static std::optional<Source> create(const Renderer& renderer, const std::string& name, uint8_t channels) {
    auto scope = renderer.scope();
    internal::SourceInfo info;
    if (!internal::sourceCreate(scope, name, channels, false, info)) {
      return std::nullopt;
    }
    return Source(std::move(scope), info);
  }
  /** The source called `name` when JavaScript or another library made it. */
  static std::optional<Source> find(const Renderer& renderer, const std::string& name) {
    auto scope = renderer.scope();
    internal::SourceInfo info;
    if (!internal::sourceFind(scope, name, false, info)) {
      return std::nullopt;
    }
    return Source(std::move(scope), info);
  }

  uint32_t id() const {
    return info_.id;
  }
  uint8_t channels() const {
    return info_.channels;
  }
  /** Publishes a channel's value, from any thread. Views and props that read it follow in the next frame. Stops a `settle`. */
  void set(uint8_t channel, double value) const {
    internal::sourcePublish(scope_, info_.id, channel, value);
  }
  /** Publishes the first channels in one update. */
  void set(std::initializer_list<double> values) const {
    internal::sourcePublishAll(scope_, info_.id, values.begin(), values.size());
  }
  /** A channel's current value (0 before anything published it). */
  double get(uint8_t channel) const {
    return internal::sourceRead(scope_, info_.id, channel);
  }
  /** Lets Loom's frame loop move a channel from its value now to a rest point, as a spring, until it settles. */
  void settle(uint8_t channel, const Settle& motion) const {
    internal::sourceSettle(scope_, info_.id, channel, {motion.to, motion.velocity, motion.stiffness, motion.damping, motion.mass, motion.snap});
  }
  /** Stops a settling channel where it is. */
  void halt(uint8_t channel) const {
    internal::sourceHalt(scope_, info_.id, channel);
  }
  /**
   * `hook(true)` when something starts reading this source (a bound prop, an observer, a compiled expression) and
   * `hook(false)` when nothing does: run a sensor or a decoder only while it is wanted. Called at once when it is
   * wanted already. Runs on `thread`.
   */
  Subscription onDemand(std::function<void(bool wanted)> hook, Thread thread = Thread::Publisher) const {
    return subscription(internal::sourceDemand(scope_, info_.id, std::move(hook), thread == Thread::UI));
  }
  /** `callback(value)` on `thread` whenever the channel changes. */
  inline Subscription observe(uint8_t channel, std::function<void(double)> callback, Thread thread = Thread::Publisher) const;

 private:
  friend class SourceKind;
  friend class Expression;
  friend class Binding;
  friend class ValueSource;
  friend class ValueExpression;
  Source(internal::Scope scope, internal::SourceInfo info) : scope_(std::move(scope)), info_(info) {}
  static Subscription subscription(const internal::Scope& scope, uint64_t token) {
    return Subscription([scope, token] { internal::disown(scope, token); });
  }
  Subscription subscription(uint64_t token) const {
    return subscription(scope_, token);
  }
  internal::Scope scope_;
  internal::SourceInfo info_;
};

/** What a kind of per-view source does when a view starts or stops producing it. */
struct KindHooks {
  /** A view `tag` produces `source`. Publish into it. */
  std::function<void(Tag tag, Source source)> attach;
  /** The view stopped producing it, or was deleted. */
  std::function<void(Tag tag)> detach;
  /** Where the hooks run: `Publisher` is the JavaScript thread, `UI` the UI thread (where you can touch the view). */
  Thread thread{Thread::Publisher};
};

/**
 * A kind of source each view can produce, like a scroll view's offset or a view's pan: JavaScript defines
 * the kind with `defineSourceKind(name, {channels, prop})` and passes one of its sources in a view's `prop`; the
 * library's native side gets `attach(tag, source)` and publishes into it for as long as the view produces it. Loom's
 * scroll, pan, gesture and pointer sources are kinds defined this way.
 */
class SourceKind {
 public:
  /**
   * Defines `name` (`vendor.library.kind`; `loom.` is Loom's own) with `channels` channels. Keep the subscription for
   * as long as the library wants the hooks; it ends with the instance.
   */
  static Subscription define(const Renderer& renderer, const std::string& name, uint8_t channels, KindHooks hooks) {
    const auto scope = renderer.scope();
    auto attach = hooks.attach;
    auto detach = hooks.detach;
    const auto token = internal::kindDefine(
        scope,
        name,
        channels,
        [attach, scope](Tag tag, internal::SourceInfo info) {
          if (attach) {
            attach(tag, Source(scope, info));
          }
        },
        [detach](Tag tag) {
          if (detach) {
            detach(tag);
          }
        },
        hooks.thread == Thread::UI);
    return Source::subscription(scope, token);
  }
};

/**
 * A native value's expression, compiled once. JavaScript turns a native value into its spec with
 * `toSpec(value)` and hands it to the library, which compiles it here, then reads `value()` on its own frame loop,
 * observes it, or binds a view's props to it. A `timing` or `spring` in the expression gives its target when read:
 * a reader has no Loom frame to follow it over. A spec from a newer version, or with a node this version does not
 * know, does not compile. Cheap to copy; while one is alive the sources it reads count as wanted.
 */
class Expression {
 public:
  /** Nullopt when `spec` is not a valid expression. */
  static std::optional<Expression> compile(const Renderer& renderer, const folly::dynamic& spec) {
    auto scope = renderer.scope();
    auto compiled = internal::expressionCompile(scope, spec);
    if (compiled == nullptr) {
      return std::nullopt;
    }
    return Expression(std::move(scope), std::move(compiled));
  }
  /** The same, from a spec a prop carried (a native value in a prop's value). */
  static std::optional<Expression> compile(const Renderer& renderer, const PropValue& spec) {
    auto scope = renderer.scope();
    auto compiled = internal::expressionCompileValue(scope, spec);
    if (compiled == nullptr) {
      return std::nullopt;
    }
    return Expression(std::move(scope), std::move(compiled));
  }
  /** The value now, from any thread. */
  double value() const {
    return internal::expressionValue(scope_, compiled_);
  }
  /** The `(source id, channel)` pairs it reads. */
  std::vector<std::pair<uint32_t, uint8_t>> inputs() const {
    return internal::expressionInputs(compiled_);
  }
  /** The expression as data (without the version wrapper). */
  folly::dynamic spec() const {
    return internal::expressionSpec(compiled_);
  }
  /** `callback(value)` on `thread` whenever the value changes. */
  Subscription observe(std::function<void(double)> callback, Thread thread = Thread::Publisher) const {
    return Source::subscription(scope_, internal::expressionObserve(scope_, compiled_, std::move(callback), thread == Thread::UI));
  }

 private:
  friend class Source;
  friend class Binding;
  Expression(internal::Scope scope, std::shared_ptr<void> compiled)
      : scope_(std::move(scope)), compiled_(std::move(compiled)) {}
  internal::Scope scope_;
  std::shared_ptr<void> compiled_;
};

inline Subscription Source::observe(uint8_t channel, std::function<void(double)> callback, Thread thread) const {
  const auto expression = internal::expressionCompile(scope_, folly::dynamic::array("source", static_cast<int64_t>(info_.id), static_cast<int64_t>(channel)));
  if (expression == nullptr) {
    return Subscription();
  }
  return Expression(scope_, expression).observe(std::move(callback), thread);
}

class ValueExpression;

/**
 * A source of values that are not numbers: `channels` slots under one name, each holding a `PropValue`
 * (a string, a boolean, an array, an object; scalars are inline, the rest shared, so a copy never copies contents). It is separate from `Source`, whose channels are numbers evaluated every
 * frame on the fast path, and nothing about numbers changes for it. Publish from any thread; a value equal to the
 * current one is not an update. Read it, observe it, or bind a view's prop to it with a `ValueExpression`. A name is
 * either numeric or typed, never both. Cheap to copy; it ends with the instance like `Source`.
 */
class ValueSource {
 public:
  static std::optional<ValueSource> create(const Renderer& renderer, const std::string& name, uint8_t channels) {
    auto scope = renderer.scope();
    internal::SourceInfo info;
    if (!internal::sourceCreate(scope, name, channels, true, info)) {
      return std::nullopt;
    }
    return ValueSource(std::move(scope), info);
  }
  static std::optional<ValueSource> find(const Renderer& renderer, const std::string& name) {
    auto scope = renderer.scope();
    internal::SourceInfo info;
    if (!internal::sourceFind(scope, name, true, info)) {
      return std::nullopt;
    }
    return ValueSource(std::move(scope), info);
  }

  uint32_t id() const {
    return info_.id;
  }
  uint8_t channels() const {
    return info_.channels;
  }
  /** Publishes a channel's value, from any thread. */
  void set(uint8_t channel, PropValue value) const {
    internal::valuePublish(scope_, info_.id, channel, std::move(value));
  }
  /** A channel's value now (null before anything published it). */
  PropValue get(uint8_t channel) const {
    return internal::valueRead(scope_, info_.id, channel);
  }
  /** As `Source::onDemand`: `hook(true)` when something starts reading this source, `hook(false)` when nothing does. */
  Subscription onDemand(std::function<void(bool wanted)> hook, Thread thread = Thread::Publisher) const {
    return Source::subscription(scope_, internal::sourceDemand(scope_, info_.id, std::move(hook), thread == Thread::UI));
  }
  /** `callback(value)` on `thread` whenever the channel changes. */
  inline Subscription observe(uint8_t channel, std::function<void(const PropValue&)> callback, Thread thread = Thread::Publisher) const;

 private:
  friend class ValueExpression;
  ValueSource(internal::Scope scope, internal::SourceInfo info) : scope_(std::move(scope)), info_(info) {}
  internal::Scope scope_;
  internal::SourceInfo info_;
};

/**
 * A typed expression, compiled once, the typed counterpart of `Expression`: `{v: 1, e: node}` or a bare node,
 * where a node is one of
 *
 *   ["value", sourceId, channel]               a `ValueSource` channel
 *   ["const", literal]                         any JSON value
 *   ["pick", numericExpression, [node, ...]]   the node at the numeric expression's value (floored, clamped): a number
 *                                              (a scroll offset, a `Source` channel) chooses among typed values
 *
 * Read it, observe it, or bind a prop of a view to it with `Binding::bindValues`. Nullopt from `compile` for a spec
 * that is malformed, newer, or has a node this version does not know.
 */
class ValueExpression {
 public:
  static std::optional<ValueExpression> compile(const Renderer& renderer, const folly::dynamic& spec) {
    auto scope = renderer.scope();
    auto compiled = internal::valueCompile(scope, spec);
    if (compiled == nullptr) {
      return std::nullopt;
    }
    return ValueExpression(std::move(scope), std::move(compiled));
  }
  /** The value now, from any thread. */
  PropValue value() const {
    return internal::valueEvaluate(scope_, compiled_);
  }
  /** The `(source id, channel)` pairs it reads, typed and numeric. */
  std::vector<std::pair<uint32_t, uint8_t>> inputs() const {
    return internal::valueInputs(compiled_);
  }
  folly::dynamic spec() const {
    return internal::valueSpec(compiled_);
  }
  /** `callback(value)` on `thread` whenever the value changes. */
  Subscription observe(std::function<void(const PropValue&)> callback, Thread thread = Thread::Publisher) const {
    return Source::subscription(scope_, internal::valueObserve(scope_, compiled_, std::move(callback), thread == Thread::UI));
  }

 private:
  friend class ValueSource;
  friend class Binding;
  ValueExpression(internal::Scope scope, std::shared_ptr<void> compiled)
      : scope_(std::move(scope)), compiled_(std::move(compiled)) {}
  internal::Scope scope_;
  std::shared_ptr<void> compiled_;
};

inline Subscription ValueSource::observe(uint8_t channel, std::function<void(const PropValue&)> callback, Thread thread) const {
  auto compiled = internal::valueCompile(scope_, folly::dynamic::array("value", static_cast<int64_t>(info_.id), static_cast<int64_t>(channel)));
  if (compiled == nullptr) {
    return Subscription();
  }
  return ValueExpression(scope_, std::move(compiled)).observe(std::move(callback), thread);
}

/**
 * Expressions compiled into one table and evaluated together: a library that draws a whole program of native values
 * each frame (a draw list whose numbers and colors follow sources). Process-wide, as native values are: a table is
 * not tied to a renderer. Confine one table to one thread at a time; reads lock the values for the reader's life.
 */
class ExpressionTable {
 public:
  ExpressionTable();
  ~ExpressionTable();
  ExpressionTable(ExpressionTable&& other) noexcept;
  ExpressionTable& operator=(ExpressionTable&& other) noexcept;
  ExpressionTable(const ExpressionTable&) = delete;
  ExpressionTable& operator=(const ExpressionTable&) = delete;

  /**
   * Compiles `spec` (a native value's `toSpec`) into the table: its index, or -1 when it is not an expression (with
   * why in `error`).
   */
  int32_t add(const folly::dynamic& spec, std::string* error = nullptr);
  /** The sources the table reads, as opaque keys (what `onSourceChanged` reports). */
  const std::vector<uint64_t>& sourceKeys() const;
  /** True when an expression moves on its own (a `timing`, a `spring`): it needs `step` per frame. */
  bool hasMotion() const;
  /** The table's sources count as read until the subscription ends: their producers (a sensor) run meanwhile. */
  Subscription activate() const;

  /** Reads values consistently: one at a time per thread, never two readers at once. */
  class Reader {
   public:
    ~Reader();
    Reader(Reader&& other) noexcept;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    /** What the expressions' `ext(index)` slots read from now on in this read. */
    void setContext(const double* context);
    double value(int32_t index) const;
    /** Advances the table's motions by `seconds`; true while any of them still moves. */
    bool step(double seconds) const;
    /** True while a motion still moves (after `value` or `step`). */
    bool moving() const;

   private:
    friend class ExpressionTable;
    Reader(const ExpressionTable& table, const double* context);
    const ExpressionTable* table_;
    const double* previous_;
    bool locked_;
  };
  Reader read(const double* context = nullptr) const;

  /** `callback(key)` whenever a source changes, on the thread that changed it. Process-wide. */
  static Subscription onSourceChanged(std::function<void(uint64_t key)> callback);

 private:
  std::shared_ptr<void> impl_;
};

/**
 * Numbered process-wide numbers JavaScript reads as `signal(id)` in native values (a sensor, a device motion). Setting
 * one redraws what reads it, without a commit.
 */
namespace Signals {
void set(uint32_t id, double value);
/** `hook(true)` when something starts reading the signal, `hook(false)` when nothing does. */
Subscription onDemand(uint32_t id, std::function<void(bool wanted)> hook, Thread thread = Thread::Publisher);
} // namespace Signals

/**
 * `callback(timestampSeconds)` on the UI thread at every display frame (the platform's display link) until the
 * subscription ends: for native motion a library drives itself. Any thread.
 */
Subscription onDisplayFrame(std::function<void(double timestampSeconds)> callback);

/** True when a native-value binding drives `key` of `tag` (a write of that key would be overwritten). */
bool isBound(Tag tag, PropKey key);

/** A scroll view's content offset changed (DIP): scroll-driven native values and sticky views follow. UI thread. */
void reportScroll(Tag scrollTag, double x, double y);

/**
 * Binds a view's props to expressions, so Loom writes them natively every time an input changes: paint keys
 * (`opacity`, colors) in the UI frame, layout lengths and any other prop of any view through a props patch,
 * `transform` operations in the same frame. A view can have several bindings, JavaScript's style bindings and each
 * `Binding` among them, and they work together. For a prop two of them bind, the most recently created wins; when it
 * is destroyed the next one takes the prop over at once. `transform` operations merge by name the same way (all of one
 * binding's operations stay, in order). Destroying the handle removes only this binding; the view's deletion ends all,
 * and so does the end of the instance.
 */
class Binding {
 public:
  using Entries = std::vector<std::pair<std::string, Expression>>;
  /** Nullopt when a transform operation cannot take an expression, or the instance ended. */
  static std::optional<Binding> bind(const Renderer& renderer, Tag tag, const Entries& props, const Entries& transform = {}) {
    folly::dynamic spec = folly::dynamic::object("props", folly::dynamic::object());
    for (const auto& [name, expression] : props) {
      spec["props"][name] = expression.spec();
    }
    folly::dynamic operations = folly::dynamic::array();
    for (const auto& [name, expression] : transform) {
      operations.push_back(folly::dynamic::array(name, expression.spec()));
    }
    spec["transform"] = std::move(operations);
    auto scope = renderer.scope();
    const auto token = internal::bindingCreate(scope, tag, spec);
    if (token == 0) {
      return std::nullopt;
    }
    return Binding(std::move(scope), token);
  }
  using ValueEntries = std::vector<std::pair<std::string, ValueExpression>>;
  /**
   * Binds props of a view to typed expressions: Loom writes each with its value now and again every time it changes, the
   * way a bound layout length is written. It is independent of the numeric bindings, so do not bind one key both ways;
   * a view's deletion, destroying the handle, or the end of the instance removes it.
   */
  static std::optional<Binding> bindValues(const Renderer& renderer, Tag tag, const ValueEntries& props) {
    std::vector<std::pair<std::string, std::shared_ptr<void>>> entries;
    for (const auto& [name, expression] : props) {
      entries.emplace_back(name, expression.compiled_);
    }
    auto scope = renderer.scope();
    const auto token = internal::valueBind(scope, tag, std::move(entries));
    if (token == 0) {
      return std::nullopt;
    }
    return Binding(std::move(scope), token);
  }
  Binding(Binding&& other) noexcept : scope_(std::move(other.scope_)), token_(other.token_) {
    other.token_ = 0;
  }
  Binding& operator=(Binding&& other) noexcept {
    if (this != &other) {
      release();
      scope_ = std::move(other.scope_);
      token_ = other.token_;
      other.token_ = 0;
    }
    return *this;
  }
  Binding(const Binding&) = delete;
  Binding& operator=(const Binding&) = delete;
  ~Binding() {
    release();
  }

 private:
  Binding(internal::Scope scope, uint64_t token) : scope_(std::move(scope)), token_(token) {}
  void release() {
    if (token_ != 0) {
      internal::disown(scope_, std::exchange(token_, 0));
    }
  }
  internal::Scope scope_;
  uint64_t token_{0};
};


} // namespace facebook::react::loom

#include <react/loom/LoomApi.h>
