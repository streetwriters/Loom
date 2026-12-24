/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

// Only the Loom renderer build (LOOM_RENDERER) compiles this header; without it Fabric is untouched.
#if LOOM_RENDERER

#include <react/renderer/loom/core/LoomObserverSignals.h>
#include <react/renderer/loom/core/LoomFunction.h>
#include <react/renderer/loom/worker/LoomWorker.h>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <folly/dynamic.h>
#include <jsi/jsi.h>
#include <ReactCommon/RuntimeExecutor.h>
#include <react/renderer/components/view/PointerEvent.h>
#include <react/renderer/loom/binding/LoomPointerEvents.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/renderer/loom/compat/LoomCompat.h>
#include <react/renderer/loom/host/LoomHost.h>
#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/core/LoomReplayGate.h>

namespace facebook::react::loom::internal {
struct Instance;
} // namespace facebook::react::loom::internal

namespace facebook::react::loom_commit {
class Tables;
struct SurfaceState;
struct Stats;
} // namespace facebook::react::loom_commit

namespace facebook::react {
struct LoomLibrarySurface;

class RuntimeScheduler;
class LoomMountHooks;
struct LoomMountHost;

/**
 * The `nativeFabricUIManager` JavaScript talks to when the direct UI-thread
 * renderer is enabled.
 *
 * There is no shadow tree behind it, so every method of the `FabricUIManager`
 * spec that receives a node is answered from `LoomRenderer`'s own tree.
 * Only the methods that take no node at all - event handler registration,
 * layout animation configuration and the event priority constants - are
 * forwarded to `UIManagerBinding`.
 */
/**
 * A base for `publishSequence_` that no other binding instance shares. Drafts are
 * reachable only through this binding's `NodeRef` host objects, so a collision is
 * not reachable today; this makes it impossible rather than argued.
 */
// An inline variable, not a function-local static: see LoomPlatformTraits.h.
inline std::atomic<uint64_t> gLoomNextPublishSequenceBase{1};
inline uint64_t nextPublishSequenceBase() {
  return gLoomNextPublishSequenceBase.fetch_add(uint64_t{1} << 40);
}

/**
 * A one-byte lock for the few loads and stores of a NodeRef's cached Fabric node (never held across
 * other work): uncontended it is one atomic exchange. Lockable, for std::lock_guard.
 */
struct NodeRefSpinLock {
  void lock() noexcept {
    while (flag_.test_and_set(std::memory_order_acquire)) {
    }
  }
  void unlock() noexcept {
    flag_.clear(std::memory_order_release);
  }

 private:
  std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
};

class LoomBinding final : public UIManagerBinding {
 public:
  /**
   * Fabric's `PointerEventsProcessor` for a pointer event on a Loom node (`LoomPointerEvents`): capture, hover
   * enter/leave/over/out and the retargeted offsets. Runs on the JavaScript thread; `toJS` delivers each event.
   */
  /** The Loom binding that is the given UIManagerBinding, or null: set at construction, so no type test per event. */
  static const LoomBinding* registered(const UIManagerBinding* binding);

  void interceptPointerEvent(
      EventTarget* target,
      const std::string& type,
      ReactEventPriority priority,
      const PointerEvent& event,
      const LoomFunction<void(EventTarget*, const std::string&, ReactEventPriority, const EventPayload&)>& toJS) const;

  struct Lifetime;
  /**
   * What a surface is laid out against, plus what text measurement and
   * `measureInWindow` need in order to answer in the same coordinate space the
   * shadow-tree path does.
   */
  struct SurfaceConstraints {
    float minWidth{0};
    float minHeight{0};
    float maxWidth{0};
    float maxHeight{0};
    bool isRTL{false};
    float viewportOffsetX{0};
    float viewportOffsetY{0};
  };

  explicit LoomBinding(std::shared_ptr<UIManager> uiManager);

  /**
   * Runs a function on the JavaScript thread with the runtime. Set by the code that creates the
   * binding (`UIManagerBinding::createAndInstallIfNeeded`), which can reach the UI manager's own.
   * `measure` callbacks use it to be delivered from the UI thread.
   */
  void setRuntimeExecutor(RuntimeExecutor executor) {
    runtimeExecutor_ = std::move(executor);
  }
  ~LoomBinding() override;

  /**
   * Creates the binding as soon as a `UIManager` exists (the `Scheduler` constructor), before the
   * JavaScript runtime installs it: the platform surface hooks then always find a binding, so a
   * snapshot replay starts at surface registration instead of after bundle evaluation. Returns the
   * binding already made for this UI manager, or null when no Loom host is registered yet (the
   * binding is then created at install, as before).
   */
  static std::shared_ptr<LoomBinding> createEarly(std::shared_ptr<UIManager> uiManager);
  /** Takes the early binding for this UI manager (null when none), removing it from the map. */
  static std::shared_ptr<LoomBinding> takeEarly(const std::shared_ptr<UIManager>& uiManager);

  /**
   * Publishes a surface's viewport. Static because the Fabric binding that
   * receives it has no handle on any particular JS binding; constraints are
   * keyed by surface, and the binding that owns the surface picks them up -
   * either immediately, or when it creates that surface's renderer.
   */
  static void setSurfaceConstraints(
      SurfaceId surfaceId,
      float minWidth,
      float minHeight,
      float maxWidth,
      float maxHeight,
      bool isRTL,
      float viewportOffsetX,
      float viewportOffsetY);

  /**
   * The size a Modal is expected to have before its native dialog reports one: what is left of the
   * screen once the system bars the dialog does not draw under are removed. Fabric seeds the same
   * thing so a Modal's first layout is close to its last. A platform that has such a size installs
   * a provider (empty result: unknown); the native size still replaces it when it arrives.
   */
  using ModalSeedSizeProvider = LoomFunction<std::optional<std::pair<float, float>>(
      SurfaceId surfaceId,
      Tag tag,
      bool statusBarTranslucent,
      bool navigationBarTranslucent)>;
  static void setModalSeedSizeProvider(ModalSeedSizeProvider provider);

  /**
   * Told the size a Modal's dialog reported, so the platform can start the next Modal of the same
   * kind from it instead of from an estimate. `tag` is a tag the seed provider was asked about.
   */
  using ModalSizeObserver = LoomFunction<void(SurfaceId surfaceId, Tag tag, float width, float height)>;
  static void setModalSizeObserver(ModalSizeObserver observer);
  static void reportModalSize(SurfaceId surfaceId, Tag tag, float width, float height);

  static void setPointScaleFactor(float pointScaleFactor);
  /** The system's text size changed: every surface's text is parsed and measured again. */
  static void setFontSizeMultiplier(float fontSizeMultiplier);
  static float fontSizeMultiplier();

  /** Drops a surface's renderer and everything it mounted on the host. */
  static void releaseSurface(SurfaceId surfaceId);
  /**
   * First-screen snapshots: starts the replay for a surface at native surface start (before JS),
   * as one async worker job. `manager` selects the binding that owns the surface. Called by the
   * Android and iOS surface-start hooks; a surface without a usable snapshot is a normal launch.
   */
  static void startSnapshotReplay(UIManager& manager, SurfaceId surfaceId, std::string appKey);
  /** A surface started before its binding existed (iOS bridgeless): replayed when it is installed. */
  struct PendingSnapshotReplay {
    UIManager* manager{nullptr};
    SurfaceId surfaceId{0};
    std::string appKey;
  };
  static constexpr size_t kMaxPendingSnapshotReplays = 8;
  static std::mutex pendingReplaysMutex_;
  static std::vector<PendingSnapshotReplay> pendingReplays_;
  /** Bindings made before the JS runtime: keyed by UI manager until `createAndInstallIfNeeded`. */
  static std::mutex earlyBindingsMutex_;
  static std::unordered_map<UIManager*, std::shared_ptr<LoomBinding>> earlyBindings_;
  /** Drains the pending list for this binding's UIManager (constructor time, before JS runs). */
  void drainPendingSnapshotReplays();
  /** Diagnostic: how many surface starts are waiting for a binding (normally 0 after the first ask). */
  static size_t pendingReplayCount();
  /** Drops a pending entry (surface released before its binding came up). */
  static void forgetPendingSnapshotReplay(SurfaceId surfaceId);
  /**
   * A size the platform measured for a mounted view (a Modal's dialog reports the screen it covers):
   * it replaces the node's width and height, as a size the node was seeded with would otherwise keep
   * hiding it. The binding that owns the surface takes it; false when none does.
   */
  static bool recordMeasuredSize(SurfaceId surfaceId, Tag tag, LoomMeasuredSize size);
  /**
   * A native `TextInput` changed its own text. Queued to the renderer of the surface, which measures that text and
   * lays the field out again. False when no binding owns the surface.
   */
  static bool recordNativeTextInput(
      SurfaceId surfaceId,
      Tag tag,
      int64_t contentId,
      std::shared_ptr<const AttributedStringBox> content);

  static void recordNativeProps(Tag tag, folly::dynamic props);
  static void recordNativeProps(Tag tag, LoomProps props);
  /**
   * Same, for a payload the platform already knows holds only paint keys
   * (opacity, transform, colours) in their final flat form: no `style`
   * hoisting and no key classification.
   */
  static void recordNativePaintProps(Tag tag, folly::dynamic paint);
  static void recordNativePaintProps(Tag tag, LoomProps paint);

  /**
   * One animated view's props from the shared animation backend (Reanimated).
   * `viewApplied` says the platform puts them on the view in the same frame
   * (one batched call for every paint-only view); otherwise the lane writes
   * their paint keys to the view itself, and lays out their layout keys.
   */
  static void recordAnimationProps(Tag tag, LoomProps props, bool viewApplied);
  /**
   * One view's animated text from the shared animation backend (`AnimatedProps::text`): written to its
   * first raw text child by a job for its surface, which lays the paragraph out again and mounts it,
   * as Fabric's backend commits it.
   */
  static void recordAnimatedText(Tag tag, std::string text, LoomValue prop = {});
  /**
   * The values an animation library has for `tag` at the React commit being built, such as a CSS
   * transition React's own change just started: on Fabric, the library's commit hook merges them into
   * that commit. JS thread, before the commit is submitted. The next commit `surfaceId` submits takes
   * them, and they cover React's values if it updates `tag` (they are dropped otherwise), so the
   * frame that shows React's change already shows the animation instead of the new value.
   */
  static void stageCommitAnimationProps(SurfaceId surfaceId, Tag tag, LoomProps props);
  /**
   * A native interaction state of a mounted view changed (`:pressed`, `:hovered`, `:focused`, `:placeholderShown`,
   * `:stuck`): the binding that has `tag` mounted swaps the declared styles in a renderer job, without React.
   * Any thread. A view no binding has mounted is ignored.
   */
  static void recordInteraction(Tag tag, LoomStateKind kind, bool on);
  /** The device media state changed (`colorScheme`, `reduceMotion`): every query matches again. Any thread. */
  static void recordMediaState(LoomMediaState state);
  /** Env values changed (`loom_style_math::Dependency` bits): each live surface re-resolves the styles reading them. */
  static void recordEnv(uint8_t changed);
  /** Runs `work` with the surface's renderer on its worker, in order with commits (nothing when it is gone). */
  void onSurfaceWorker(SurfaceId surface, LoomFunction<void(LoomRenderer&)> work);
  /** Once per process: `LoomSources` writes its paint through the bindings and reports `:stuck` to them. */
  void installSourceHooks();
  /** `loom_diagnostics::reportViewProblem`: hands the problem to development JavaScript, which names the component. */
  static bool reportViewProblem(Tag tag, const std::string& message, bool isError);
  /** Set by development JavaScript (`loomEnableProblemReports`). */
  static std::atomic<bool> problemReports_;
  /**
   * Writes an animation frame's paint to the views now, in one host call per binding (UI thread).
   * The lane records the same props with `viewApplied`.
   */
  static void applyPaintFrame(std::vector<std::pair<Tag, LoomProps>> frame);
  /**
   * Records an animation frame's paint, already written to the views (`applyPaintFrame`): kept in
   * the surface's paint ledger and folded into the nodes by the next job that runs for the surface
   * (`foldPaintLedger`), not per frame. Until then a batch that touches such a view re-asserts it.
   */
  static void recordPaintFrame(const std::vector<std::pair<Tag, LoomProps>>& frame);

  /**
   * Animation fast lane (design §5.2): folds every surface's collected
   * animation frame into the Loom renderer. Installed as the runtime
   * scheduler's rendering-update listener (end of a JS task) and called from the
   * host's before-frame hook (see LoomHost.h), so it must be safe to call at any
   * point between frames and cheap when nothing was written.
   */
  static void flushAnimationFrames();
  /**
   * Input frame sync (JavaScript on its own thread). The UI thread calls `noteInputSent` when it hands an
   * urgent input event to JavaScript; a JS task queued right behind the event's task calls
   * `noteInputHandled` with the same number, and how long JavaScript took, once the handlers and React's
   * synchronous render are done. The frame callback then calls `waitForInputResponse`: it waits until
   * that input is handled and every commit it made is applied, up to half of \p framePeriod after
   * \p frameTime, so a 120 Hz display gets half the budget of a 60 Hz one. It does not wait while
   * JavaScript's recent answers took longer than that budget (it would only miss and delay the frame),
   * and resumes as soon as they fit again. Returns 0 nothing pending, 1 answered, 2 timed out, 3 skipped.
   */
  static uint64_t noteInputSent();
  static void noteInputHandled(uint64_t sequence, std::chrono::nanoseconds took);
  /**
   * The platform's call when it has just handed urgent input to JavaScript (the event beat's task is
   * queued): notes it and queues the task that marks it handled behind the event's task on \p scheduler.
   */
  static void inputSent(RuntimeScheduler* scheduler);
  static int waitForInputResponse(
      std::chrono::steady_clock::time_point frameTime,
      std::chrono::nanoseconds framePeriod);
  /**
   * The same wait with an explicit \p deadline and \p budget (skipped while JavaScript's recent answers
   * took longer than \p budget). For input answered inside the platform's own edit (iOS TextInput).
   */
  static int waitForInputResponseUntil(
      std::chrono::steady_clock::time_point deadline,
      std::chrono::nanoseconds budget);
  /**
   * UI thread: applies results as they are ready until nothing is left to compute or apply, or until
   * \p deadline. For JavaScript that just ran on the UI thread (main-thread mode) answering input.
   */
  static void applyResultsUntil(std::chrono::steady_clock::time_point deadline);

  /**
   * Fabric compatibility layer: takes a native state update
   * (`State::updateState` -> event dispatcher -> state pipe) addressed to a
   * node of a Loom surface and applies it to that node's ShadowNode in the
   * Loom renderer. False when no Loom surface owns the update's family, so the
   * caller hands it to Fabric's `UIManager::updateState` as usual.
   */
  static bool dispatchComponentState(const StateUpdate& stateUpdate);

  // -------------------------------------------------------------------------
  // Fabric compatibility layer, tree contracts (LoomFabricBridge.cpp).
  //
  // Libraries that address nodes through Fabric (Reanimated, Unistyles,
  // gesture-handler) get real ShadowNodes for the nodes they ask about, built
  // on demand from Loom's renderer. Nothing is built for any other node, and
  // React commits never pay for this.
  // -------------------------------------------------------------------------

  /**
   * The ShadowNode behind a Loom JS node handle (`Bridging::fromJs`). Its
   * family is stable for as long as a library holds it. Null for any object
   * that is not a Loom node handle.
   */
  static std::shared_ptr<const ShadowNode> shadowNodeFromJs(
      jsi::Runtime& runtime,
      const jsi::Object& object);

  /**
   * `UIManager::getNewestCloneOfShadowNode` for a node of a Loom surface: a
   * ShadowNode of its family with its current props and layout. Null when no
   * Loom surface owns the node.
   */
  static std::shared_ptr<const ShadowNode> newestShadowNode(
      const ShadowNode& shadowNode);

  /**
   * `UIManager::getRelativeLayoutMetrics` for a node of a Loom surface, from
   * Loom's layout. Nullopt when no Loom surface owns the node.
   */
  static std::optional<LayoutMetrics> relativeLayoutMetrics(
      const ShadowNode& shadowNode,
      const ShadowNode* ancestorShadowNode,
      LayoutableShadowNode::LayoutInspectingPolicy policy);

  /**
   * `ShadowTree::commit` on a Loom surface that has nodes a library holds: the
   * transaction runs against a tree of those nodes and their ancestors, and
   * the props it changes are applied to Loom's renderer. Nullopt when the
   * surface is not Loom's, holds no such nodes, or the transaction changed no
   * node of them (the caller then commits as usual).
   */
  /**
   * A frame of the surface's layout animations (`ShadowTree::
   * notifyDelegatesOfUpdates`, which Reanimated calls per frame): the
   * surface's layout-animation driver appends the frame and Loom mounts it.
   * False when the surface has no driver (the caller notifies as usual).
   */
  static bool layoutAnimationFrame(SurfaceId surfaceId);

  static std::optional<ShadowTreeCommitStatus> commitOnDemand(
      const ShadowTree& shadowTree,
      const ShadowTreeCommitTransaction& transaction);

  // ---- Support for the library API (react/loom/Loom.h, implemented in LoomApi.cpp) ----------------
  // Members, not statics: a `loom::Renderer` addresses one React instance, whose binding this is.

  /** This instance's library-API state (listeners, the handle `loom::Renderer` holds). Never null. */
  const std::shared_ptr<loom::internal::Instance>& apiInstance() const {
    return apiInstance_;
  }
  /** Calls `visit` for the id of every running surface of this binding. */
  void apiForEachSurface(const LoomFunction<void(SurfaceId)>& visit);
  /** The surface of this binding with a mounted node `tag`. Never blocks. */
  std::optional<SurfaceId> apiSurfaceOf(Tag tag);
  /**
   * Runs `read` with `surfaceId`'s renderer and constraints. `synced`: after the commits already
   * submitted were applied (`LoomWorker::readSynced`); otherwise as of the latest computed commit
   * without waiting (`LoomWorker::readLatest`). False when `read` was not run.
   */
  bool apiRead(
      SurfaceId surfaceId,
      bool synced,
      const LoomFunction<void(const LoomRenderer&, const SurfaceConstraints&)>& read);
  /** A JS-lane props write of a node of the surface (any thread). */
  void apiUpdateProps(SurfaceId surfaceId, Tag tag, LoomProps props);
  /** A native-lane (`viewApplied` false) or animation-lane write of a node of the surface. */
  bool apiRecordNativeProps(SurfaceId surfaceId, Tag tag, LoomProps props, bool knownPaint, bool viewApplied);
  /**
   * The library API's animation frame (`loom::Renderer::updateAnimatedFrame`). On the UI thread, paint-only
   * writes to mounted views take the animation backend's path: one host call for the frame, then the
   * paint ledger. Anything else (layout or text keys, a view not mounted yet, a write off the UI thread)
   * takes `apiRecordNativeProps`' lane.
   */
  void apiAnimatedFrame(SurfaceId surfaceId, const std::vector<std::pair<Tag, LoomProps>>& frame);
  /**
   * Sets (empty size: clears) the host-measured size of a node that is mounted or that a submitted
   * commit created. It rides the animation frame, so writes of one UI frame are laid out together.
   * False when the surface has no such node.
   */
  bool apiSetMeasuredSize(SurfaceId surfaceId, Tag tag, const LoomMeasuredSize& size);
  /** A native state update for a node of the surface. */
  bool apiUpdateState(SurfaceId surfaceId, const StateUpdate& update) {
    return submitComponentState(surfaceId, update);
  }

  static void shutdownWorkerForUIManager(UIManager& manager);
  static void synchronizeWorkerForUIManager(UIManager& manager);

  jsi::Value get(jsi::Runtime& runtime, const jsi::PropNameID& name) override;

  /** A node an observer module keeps: found by tag, reported by its instance handle, also once it has unmounted. */
  struct ObservedNode {
    SurfaceId surface{0};
    Tag tag{0};
    InstanceHandle::Shared handle;
    jsi::Value instanceHandle(jsi::Runtime& runtime) const {
      return handle == nullptr ? jsi::Value::null() : handle->getInstanceHandle(runtime);
    }
  };
  LoomObserverSignals& observerSignals() {
    return observerSignals_;
  }
  /** The node a native node reference stands for, or none when it is not mounted. JavaScript thread. */
  std::optional<ObservedNode> observedNode(jsi::Runtime& runtime, const jsi::Value& reference);
  std::shared_ptr<LoomRenderer> observedRenderer(SurfaceId surface) const {
    return findRenderer(surface);
  }
  /** Runs `read` once every submitted commit is laid out, with no compute in progress. JavaScript thread. */
  void readComputedLayout(const LoomFunction<void()>& read);
  /** Runs `work` on the UI thread once every submitted commit has mounted. */
  void afterMounted(SurfaceId surface, LoomFunction<void()> work);
  /** Where the surface sits in the window. */
  std::pair<float, float> viewportOffset(SurfaceId surface);

  /** Dispatches NativeDOMCxx calls against direct node references. */
  jsi::Value getDirectDOM(
      jsi::Runtime& runtime,
      const std::string& method,
      const jsi::Value* arguments,
      size_t count);

 private:
  struct NodeRef;

  /**
   * The reconciler below is private to this class and depends only on the
   * renderer and the draft model, which is exactly what makes it testable
   * without a JSI runtime or a UIManager. The native suite drives it through
   * this named accessor rather than duplicating the draft model.
   */
  friend struct LoomBindingTestAccess;
  friend class LoomMountHooks;

  struct SurfaceToken {
    SurfaceId surfaceId{0};
    uint64_t generation{0};
    std::atomic<bool> active{true};
    /** UI thread: the surface's first content has been applied (see `presentIfAsked`). */
    bool presented{false};
    /** JS thread: the surface has made its first commit. */
    bool committed{false};
  };

  struct PropsPatch {
    std::shared_ptr<const PropsPatch> previous;
    LoomProps props;
    std::optional<std::string> rawText;
    // Set once when the patch is created so that publication and the
    // text-safety decision never re-scan a props payload.
    bool unsafeText{false};
    // Written by the computation owner. A later commit reads the boundary on
    // the UI thread while an earlier job may still be computing, so the marker
    // is atomic.
    mutable std::atomic<bool> applied{false};
  };

  struct RetainedLiveChild {
    Tag tag{0};
    uint64_t identity{0};
  };

  /** React-facing speculative data only; it owns no Yoga or mounted state. */
  struct DraftNode {
    SurfaceId surfaceId{0};
    uint64_t surfaceGeneration{0};
    uint64_t identity{0};
    Tag tag{0};
    std::shared_ptr<const std::string> componentName;
    /** Resolved from `componentName` once, when the draft is created. */
    LoomComponentTable::Roles roles;
    InstanceHandle::Shared instanceHandle;
    LoomProps initialProps;
    std::shared_ptr<const std::string> initialRawText;
    bool hasInitialProps{false};
    std::shared_ptr<const PropsPatch> propsTail;
    /**
     * Components with their own descriptor only: that descriptor, and the props
     * it parsed from the JSI values of this version (as Fabric parses them on
     * the JS thread). Kept across compaction: the next props diff is parsed on
     * top of them.
     */
    const ComponentDescriptor* compatDescriptor{nullptr};
    std::shared_ptr<const Props> compatProps;
    std::shared_ptr<std::vector<std::shared_ptr<DraftNode>>> children{
        std::make_shared<std::vector<std::shared_ptr<DraftNode>>>()};
    std::shared_ptr<const std::vector<RetainedLiveChild>> retainedLiveChildren;
    bool childrenExplicit{true};
    bool committedSnapshot{false};
    /**
     * A hidden clone (`cloneNodeHidden`): this version is the source version
     * hidden by an offscreen boundary. Committing the source version again
     * shows the node with exactly its own props, as Fabric does.
     */
    bool offscreenHidden{false};
    // Sticky record of text effects in this node's already-committed props. The
    // applied patch chain is dropped once it has been reconciled, so this keeps
    // the text-safety decision stable without retaining the whole history.
    bool retainedUnsafeTextProps{false};
    /**
     * Cached result of the text-effects scan over `initialProps`. That scan is a
     * full recursive walk of the props, and the worker path never drops
     * `initialProps` (it does not compact), so without this it repeats for every
     * unchanged node on every commit. A published draft is immutable by contract,
     * and `initialProps` is only ever written when the host builds a version, so
     * the answer cannot change while this version is live.
     */
    bool initialPropsTextScanned{false};
    bool initialPropsHasTextEffects{false};
    /**
     * Subtree-wide answers `freeze` accumulates: whether the subtree contains a
     * text component, whether anything in it depends on host text state, and
     * whether it retains a live snapshot. Cached per draft version so a version
     * that was already published is reused instead of walked again - a change
     * builds a new version object, so the answers cannot change while this one is
     * live.
     */
    struct FreezeFacts {
      bool hasText{false};
      bool unsafeTextProps{false};
      bool retainsLiveSnapshot{false};
    };
    FreezeFacts freezeFacts;
    /**
     * Set once the commit that published this version has been *applied*, so the
     * live renderer is known to hold this subtree. This is the worker path's
     * equivalent of `committedSnapshot`; it must not be set at publish time,
     * because a published commit can still be in flight with the live tree
     * reflecting an older revision.
     */
    bool workerCommitted{false};
    bool published{
        false}; // UI staging only; mutate a new version after publication.
    /**
     * The last publication that froze this draft. A draft is reachable from more
     * than one place during a commit (several roots, shared versions), and this
     * replaces the visited set that deduplicated them: one comparison instead of
     * a hash insert per node per commit.
     */
    uint64_t frozenCommit{0};
  };

  /** The only thing JavaScript ever sees of a rendered node. */
  struct NodeRef : jsi::HostObject {
    NodeRef(
        SurfaceId surfaceId,
        Tag tag,
        std::shared_ptr<SurfaceToken> surfaceToken,
        std::shared_ptr<DraftNode> draft)
        : surfaceId(surfaceId),
          tag(tag),
          surfaceToken(std::move(surfaceToken)),
          draft(std::move(draft)) {}
    SurfaceId surfaceId;
    Tag tag;
    std::shared_ptr<SurfaceToken> surfaceToken;
    std::shared_ptr<DraftNode> draft;
    /**
     * The Fabric node last handed out for this handle (`shadowNodeFromJs`), reused while its family and
     * props are the ones the handle resolves to: as in Fabric, a library holding the handle gets the
     * same node every time (Reanimated asks for it on every frame of every animated view).
     */
    mutable std::shared_ptr<const ShadowNode> fabricNode;
    /** What `fabricNode` was made from: the draft's identity and compat props then. */
    mutable uint64_t fabricNodeIdentity{0};
    mutable const Props* fabricNodeCompatProps{nullptr};
    mutable NodeRefSpinLock fabricNodeLock;
  };

  /** The child list React accumulates over a commit, handed to `completeRoot`.
   */
  struct ChildSet : jsi::HostObject {
#if LOOM_PROFILE
    std::chrono::steady_clock::time_point createdAt{
        std::chrono::steady_clock::now()};
    int64_t createdAtEpochNanoseconds{0};
    uint64_t createCallNanoseconds{0};
#endif
    SurfaceId surfaceId{0};
    std::shared_ptr<SurfaceToken> surfaceToken;
    std::vector<std::shared_ptr<NodeRef>> nodes;
  };

  struct PendingRootCommit {
    std::shared_ptr<SurfaceToken> surfaceToken;
    std::vector<std::shared_ptr<NodeRef>> children;
    uint64_t profileGeneration{0};
  };

#if LOOM_PROFILE
  enum class ProfiledHostMethod : size_t {
    CreateNode,
    CloneNode,
    CloneNodeWithNewProps,
    CloneNodeWithNewChildren,
    CloneNodeWithNewChildrenAndProps,
    CreateChildSet,
    AppendChildToSet,
    AppendChild,
    CompleteRoot,
    Count,
  };

  struct HostMethodStats {
    uint64_t calls{0};
    uint64_t totalNanoseconds{0};
  };

  struct HostProfile {
    std::array<HostMethodStats, static_cast<size_t>(ProfiledHostMethod::Count)>
        methods{};
    int64_t firstHostCallEpochNanoseconds{0};
    int64_t firstHostCallSteadyNanoseconds{0};
  };

  struct HostCallScope {
    HostCallScope(
        LoomBinding& binding,
        SurfaceId surfaceId,
        ProfiledHostMethod method);
    ~HostCallScope();
    LoomBinding& binding;
    SurfaceId surfaceId;
    uint64_t generation;
    ProfiledHostMethod method;
    std::chrono::steady_clock::time_point start;
  };
#endif

  struct WorkerCommit {
    SurfaceId surfaceId;
    std::shared_ptr<SurfaceToken> token;
    /** The instance's library-API state: commit listeners run from the worker's reconcile. */
    std::shared_ptr<loom::internal::Instance> api;
    std::vector<std::shared_ptr<DraftNode>> roots;
    InstanceHandle::Shared documentHandle;
    /** Made by requestAnimationFrame work (AnimationFrameWork). */
    bool animationFrame{false};
    /** Versions this publish newly froze: sizes the commit's selection. */
    size_t publishedDrafts{0};
    /** What animations staged for this commit (`stageCommitAnimationProps`), or null. */
    std::shared_ptr<const TagMap<LoomProps>> animationProps;
  };
  void publishWorkerCommit(
      SurfaceId,
      const std::vector<std::shared_ptr<NodeRef>>&,
      bool);
  static void reconcileWorkerCommit(
      LoomRenderer&,
      const WorkerCommit&);
  /**
   * Reconciles one surface's mounted bookkeeping against the identity set a
   * commit produced, as a delta: entries that already agree are left in place
   * rather than erased and re-inserted. `identities` is the complete
   * post-reconciliation live set, so absence still means "removed" even once the
   * freeze walk is allowed to skip unchanged subtrees.
   */
  void applyPublishedIdentities(
      const std::shared_ptr<SurfaceToken>& token,
      const TagMap<uint64_t>& identities,
      const std::vector<std::shared_ptr<DraftNode>>& committedDrafts,
      const std::vector<Tag>* removedTags = nullptr);
  void submitWorkerJob(
      std::shared_ptr<SurfaceToken>,
      std::unique_ptr<LoomWorker::Job>,
      /** Set when the job ran on the UI thread instead of being queued. */
      bool* ranSynchronously = nullptr);
  /** `recordAnimatedText` for the binding that has `tag` mounted; false when it has not. */
  bool recordAnimatedTextHere(Tag tag, std::string& text, LoomValue& prop);
  bool stageCommitAnimationPropsHere(SurfaceId surfaceId, Tag tag, LoomProps& props);
  /** Moves out what `stageCommitAnimationProps` kept for the next commit of `surfaceId` (null when nothing). */
  std::shared_ptr<const TagMap<LoomProps>> takeCommitAnimationProps(SurfaceId surfaceId);
  bool recordInteractionHere(Tag tag, LoomStateKind kind, bool on);
  void submitWorkerOperation(
      std::shared_ptr<SurfaceToken>,
      LoomWorker::Task,
      LoomFunction<void()> = {},
      bool synchronous = false,
      bool profileCommit = false,
      bool inlineEligible = false,
      uint64_t task = 0);
  /** JS thread. The worker task of the running JavaScript task, ended by its rendering update. */
  uint64_t workerTaskFor(jsi::Runtime& rt, SurfaceToken& surface);
  uint64_t openWorkerTask_{0};
  std::unique_ptr<LoomWorker> worker_;
  /** Hover state of the pointers that sent events; touched only on the JavaScript thread. */
  mutable LoomPointerEvents pointerEvents_;
  // The UI-thread batch apply, for a batch parked on a compute in progress (`LoomWorker::park`).
  LoomFunction<void(SurfaceId, LoomMountBatch)> applyBatchOnUI_;

  /** UI thread. `presentFirst`: commits a surface's first content as soon as it is applied. */
  void presentIfAsked();
  bool presentAsked_{false};
  /** Fabric compatibility layer; created with the first renderer. */
  std::shared_ptr<LoomCompat> compat_;
  bool submitComponentState(SurfaceId surfaceId, const StateUpdate& update);
  bool submitNativeTextInput(
      SurfaceId surfaceId,
      Tag tag,
      int64_t contentId,
      std::shared_ptr<const AttributedStringBox> content);
  /**
   * Loom: smoothed compute time of recent small commits (few changed
   * nodes), in ms. While it stays under `kInlineBudgetMs` a small commit is
   * computed on the submitting thread when the worker is idle, where the
   * hand-off (two wakeups, a JNI thread attach per job) costs more than the
   * work. Written by whichever thread computed the commit.
   */
  std::atomic<float> smallCommitMs_{0.0f};
  static constexpr double kInlineBudgetMs = 3.0;
  static constexpr double kInlineMaxUnits = 64.0;
  /** Longest the pre-traversal drain waits for the worker (main mode only). */
  static constexpr std::chrono::microseconds kFrameDrainBudget{8000};
  /**
   * Whether text can be measured on the worker. Java answers on the UI thread
   * only, so off-UI JS reads the last answer the UI thread produced (unknown
   * counts as "no", which merely computes that commit on the UI thread).
   */
  std::atomic<int> canMeasureTextOnWorker_{-1};
  /**
   * The platform host registered in the UI manager's context container
   * (`LoomHost::registerIn`), resolved once when the binding is created. Never
   * null; its text services may be.
   */
  LoomHost* host() const {
    return host_;
  }
  /** Hands the platform the text content a batch carries (`LoomMountBatch::texts`), ahead of the batch. UI thread. */
  void publishTexts(SurfaceId surfaceId, LoomMountBatch& batch);
  LoomTextServices* text() const {
    return text_;
  }
  std::shared_ptr<LoomHost> hostOwner_;
  LoomHost* host_{nullptr};
  LoomTextServices* text_{nullptr};
  bool canMeasureTextOnWorker();
  void refreshCanMeasureTextOnWorker();
  /**
   * In-place updates: a node whose children did not change but whose props (or
   * raw text) did keeps its React instance, so React clones none of its
   * ancestors. React reports the change in its commit phase (`loomPatchNode`)
   * and ends the commit with `loomFlushPatches`, which hands every recorded
   * patch to the worker as one job. JS-thread state.
   */
  struct PendingPatch {
    Tag tag{0};
    uint64_t identity{0};
    LoomProps props;
    std::optional<std::string> rawText;
  };
  std::unordered_map<SurfaceId, std::vector<PendingPatch>> pendingPatches_;
  void flushPendingPatches(SurfaceId surfaceId);
  /** Moves out what `stageCommitAnimationProps` kept for the nodes `patches` update; the rest stays staged. */
  TagMap<LoomProps> takeCommitAnimationProps(SurfaceId surfaceId, const std::vector<PendingPatch>& patches);
  /**
   * The platform's UI-thread executor, resolved on first use and cached. Null
   * until the UI manager's delegate is installed.
   */
  LoomFunction<void(LoomFunction<void()>)> platformUIExecutor();
  std::mutex uiExecutorMutex_;
  LoomFunction<void(LoomFunction<void()>)> uiExecutor_;
  /**
   * Runs `read` on the UI thread and returns its answer. On the UI thread it is
   * a direct call; elsewhere the caller waits for the UI thread (JS to UI only),
   * and a stalled UI thread yields `fallback` after a logged timeout. With
   * `LoomPlatformTraits::liveReadsOnAnyThread` it is a direct call everywhere.
   */
  template <typename T>
  std::optional<T> readOnUIThread(
      LoomFunction<std::optional<T>(LoomHost&)> read,
      std::optional<T> fallback);
  /** Runs \p read with the host on the UI thread and waits for it; false when it could not be answered. */
  bool askUIThread(LoomFunction<void(LoomHost&)> read);
  bool forceNextCommitSync_{false};
  Tag replayingNativePropsTag_{0};
  const LoomProps* replayingNativeProps_{nullptr};
  /** Stages the write as an overlay and queues it; empty when the surface is gone. */
  std::optional<LoomProps> stageNativeProps(
      Tag,
      uint64_t,
      std::shared_ptr<SurfaceToken>,
      LoomProps);
  void setWorkerNativeProps(const NodeRef&, LoomProps);
  /**
   * Queues a native-signal operation on the renderer's thread, ordered with the commits: the
   * signal table is renderer state like the node tree.
   */
  void submitSignalJob(SurfaceId, LoomFunction<void(LoomRenderer&)>);

  // ---- first-screen snapshots (see core/LoomSnapshot.h) ----
  /** The capture job: export the surface's tree, merge the JS records by tag, save the snapshot. */
  void snapshotCapture(SurfaceId, std::string routeKey, folly::dynamic records, int64_t maxAgeMs);
  /** Trace line from JS (`loomSnapshotTrace`), only with `snapshot` + `snapshotTrace` on. */
  void snapshotTrace(std::string message);
  /** Temporary diagnostic (H1-H3): one warning-level line, only with the snapshot setting on. */
  void snapshotDebug(std::string message);
  void snapshotDisable(std::string routeKey);
  /** The launch route a replayed surface came from is never replayed again (`reason` is for the log). No-op without the startup package. */
  void disableSnapshotRoute(SurfaceId, const std::string& reason);
  /** Files and bytes the snapshot store holds; zero without the startup package. */
  static std::pair<size_t, uint64_t> snapshotStoredSize();
  /** The JavaScript functions of first-screen snapshots; nothing without the startup package. */
  std::optional<jsi::Value> startupHostMethod(jsi::Runtime&, const jsi::PropNameID&, const std::string& method);
  void snapshotMismatch(SurfaceId);
  void snapshotHydrated(SurfaceId);
  /** The platform's replay hook hands the mirror here; JS takes it once (S5). */
  void storeHydrationMirror(SurfaceId, SnapshotMirror mirror);
  std::optional<SnapshotMirror> takeHydrationMirror(SurfaceId);
  bool hasHydrationMirror(SurfaceId) const;
  /**
   * First-screen snapshots, started at native surface start (before JS runs, so the replay is on
   * screen while the bundle loads). One async worker job per surface start; the caller only starts
   * it. `manager` selects the binding that owns the surface. A surface with no snapshot, the
   * setting off, or an error is a plain launch.
   */
  void startSnapshotReplayInternal(SurfaceId surfaceId, std::string appKey);
  /**
   * The query JS makes at render: done -> true; nothing/failed -> false; in flight -> waits for the
   * replay job (it only ever runs for the length of one commit).
   */
  bool snapshotReplayed(SurfaceId);
  /** False when this surface's launch screen is disabled for this build: a capture would be thrown away. */
  bool snapshotCaptures(SurfaceId);
  /** Drops a surface's replay state and mirror (surface stop/reload). */
  void clearSnapshotReplay(SurfaceId);
  /** The route a replayed surface corresponds to, for the mismatch/hydrated counters. */
  void rememberSnapshotRoute(SurfaceId, std::string routeKey);
  std::string snapshotRouteFor(SurfaceId) const;
  mutable std::mutex snapshotMutex_;
  std::unordered_map<SurfaceId, SnapshotMirror> hydrationMirrors_;
  std::unordered_map<SurfaceId, std::string> snapshotRoutes_;
  /** Native start kicked the replay off; JS's query either sees the outcome or waits for it. */
  struct SnapshotReplayState {
    LoomReplayGate gate;
    std::shared_future<void> done;
    /** The launch's route is disabled (repeated mismatches, or `LoomSnapshot.disable`): JS records nothing. */
    bool routeDisabled{false};
  };
  /** The module name each started surface runs: a capture stores it, a replay must match it. */
  std::unordered_map<SurfaceId, std::string> surfaceAppKeys_;
  std::unordered_map<SurfaceId, SnapshotReplayState> snapshotReplays_;
  /**
   * Published-but-not-yet-mounted identities, nested per surface. Every access
   * already knows the surface (the identity check itself is against
   * `{surfaceId, identity}`), and nothing looks a tag up without one, so the
   * surface can be the key and the value shrinks to the identity alone.
   */
  std::unordered_map<SurfaceId, TagMap<uint64_t>>
      submittedIdentities_;
  /** createNode: component name -> one shared string (JS thread only). */
  std::unordered_map<std::string, std::shared_ptr<const std::string>>
      internedComponentNames_;
  /**
   * The JS renderer's commit buffer (`loomCommit`): what its definitions have
   * defined, and per surface what the apply step keeps between commits. Created
   * by the first `loomCommit`. `loomCommitTables_` is JS thread only;
   * `loomSurfaceStates_` is guarded by `stateMutex_`, and its pointees are shared with the
   * job that applies a commit (see LoomCommitApply.h).
   */
  std::shared_ptr<loom_commit::Tables> loomCommitTables_;
  std::unordered_map<SurfaceId, std::shared_ptr<loom_commit::SurfaceState>>
      loomSurfaceStates_;
  /** Each surface's library state, for `CommitPhase::SurfaceStopped`. Guarded by `stateMutex_`. */
  std::unordered_map<SurfaceId, std::weak_ptr<LoomLibrarySurface>> librarySurfaces_;
  /**
   * Per-commit numbers of the recent `loomCommit`s (newest last), kept only
   * when profiling. A commit's entry is filled by the JS thread (read) and by
   * whoever applies it (apply), so every access takes `loomCommitStatsMutex_`.
   */
  std::deque<std::shared_ptr<loom_commit::Stats>> loomCommitStatsLog_;
  std::mutex loomCommitStatsMutex_;
  /** `loomCommitStats()`: the recent commits' numbers, as objects; clears them. */
  jsi::Value loomCommitStats(jsi::Runtime& runtime);
  void loomCommit(
      jsi::Runtime& runtime,
      const jsi::Value* arguments,
      size_t count);
  struct NodeIdentity {
    SurfaceId surface{0};
    uint64_t identity{0};
    std::shared_ptr<SurfaceToken> token;
  };
  /** Where `tag` lives and its identity (0 when no surface has it); see `makeLoomNodeRef`. */
  NodeIdentity resolveNodeIdentity(Tag tag, SurfaceId containerSurface);
  /**
   * A node handle for `tag` from what the binding already knows (the identity a
   * `loomCommit` recorded, or the mounted one), without waiting for the worker.
   * Null for a tag it has never seen, unless `surface` has stopped: its views still have a node, which never mounts,
   * as a Fabric node of a stopped surface.
   */
  std::shared_ptr<NodeRef> makeLoomNodeRef(
      jsi::Runtime& runtime,
      Tag tag,
      const std::string& componentName,
      const jsi::Value& fiber,
      SurfaceId surface = 0);
  /**
   * createNode: interned component name -> its compat descriptor (null for a
   * component that has none). Looked up once per name (JS thread only).
   */
  std::unordered_map<const std::string*, const ComponentDescriptor*>
      compatDescriptorByName_;
  /** The compat descriptor for an interned component name (JS thread). */
  const ComponentDescriptor* compatDescriptorFor(
      const std::shared_ptr<const std::string>& componentName);
  /** Parses `value` with the draft's compat descriptor on top of its props. */
  void parseCompatProps(jsi::Runtime& rt, DraftNode& draft, const jsi::Value& value);
  /** What the UI has mounted under a tag: its identity and its surface's token. */
  struct MountedEntry {
    uint64_t identity{0};
    std::shared_ptr<SurfaceToken> token;
  };
  TagMap<MountedEntry> mounted_;
  /**
   * The last native props written for one tag, replayed onto the view after a
   * commit. `identity` and `props` must be initialized here: a fresh entry is
   * value-initialized by `nativePropsOverlays_[surfaceId][tag]`, and writers
   * only clear `props` when the identity changes, so an uninitialized `props`
   * (a null dynamic) would be indexed as an object on the very first write for
   * a tag whose published identity is zero, throwing
   * "TypeError: expected dynamic type 'object', but had type 'null'".
   */
  struct NativePropsOverlay {
    SurfaceId surfaceId{0};
    uint64_t identity{0};
    uint64_t sequence{0};
    LoomProps props;
  };
  uint64_t nativePropsSequence_{0};
  /**
   * Identifies one publication. `freeze` stamps every draft it visits with it so
   * a shared version is only processed once, without a visited set.
   */
  // Started from a process-wide counter so a stamp can never be reissued with
  // the same value by a later binding, which would make `freeze` mistake a draft
  // stamped by an earlier binding for one it had already visited this commit.
  uint64_t publishSequence_{nextPublishSequenceBase()};
  /**
   * Staged immediate-update overlays, nested per surface. They are read per
   * surface - the replay after every applied batch, and teardown - so a flat map
   * made both scans O(all overlays on all surfaces).
   */
  std::unordered_map<SurfaceId, TagMap<NativePropsOverlay>>
      nativePropsOverlays_;
  /** `stageCommitAnimationProps`: per surface, until its next submitted commit takes them. */
  std::unordered_map<SurfaceId, TagMap<LoomProps>> commitAnimationProps_;
  /**
   * The tags each surface has mounted: the per-surface index of `mounted_`
   * (which stays keyed by tag, for the platform's tag-only lookups). Commits and
   * surface release walk only their own surface through it, never every mounted
   * tag of every surface. Maintained only by `setMountedLocked` and
   * `eraseMountedLocked`.
   */
  std::unordered_map<SurfaceId, TagMap<bool>> mountedTagsBySurface_;
  /** Records `tag` as mounted with `identity` by `token`'s surface. `stateMutex_` held. */
  void setMountedLocked(Tag tag, uint64_t identity, const std::shared_ptr<SurfaceToken>& token);
  /**
   * Forgets a mounted `tag` and everything kept for it (its native-props overlay).
   * `stateMutex_` held.
   */
  void eraseMountedLocked(Tag tag);

  // ---------------------------------------------------------------------
  // Animation fast lane.
  //
  // Animated prop writes are not one worker job per call. They are
  // collected into a per-frame buffer keyed by tag, paint keys reach the native
  // view immediately, and one flush per frame either borrows the renderer when
  // the worker is idle or merges the frame into the single animation job a
  // surface may have queued.
  // ---------------------------------------------------------------------

  /**
   * One tag's collected animated props for the frame being gathered, split by
   * the class the key table assigned (design §5.1). `identity` is the draft
   * identity at write time, so a write that outlives its node is dropped
   * instead of landing on whoever holds the tag now.
   */
  struct AnimatedWrite {
    uint64_t identity{0};
    LoomProps paint;
    LoomProps layout;
    /** Paint keys no native view has received yet (see writeAnimatedProps). */
    LoomProps view;
    bool text{false};
  };

  /** The frame being collected, nested per surface: every access knows it. */
  std::unordered_map<SurfaceId, TagMap<AnimatedWrite>>
      animationFrameBuffer_;

  /**
   * The one animation job that may be queued per surface. Until the worker
   * claims this frame a flush merges the newer writes into it instead of
   * appending another job, which is what keeps the queue at one entry however
   * many nodes and frames are animating (design §5.4). The claim is the mutex,
   * so it is race-free with the compute that is about to run.
   */
  struct AnimationFrame {
    std::mutex mutex;
    bool claimed{false};
    TagMap<LoomProps> paint;
    TagMap<LoomProps> layout;
    TagMap<LoomProps> view;
    std::vector<Tag> tags;

    /** Merges newer patches; false once this frame has been claimed. */
    bool merge(
        std::vector<std::pair<Tag, LoomProps>>& paintPatches,
        std::vector<std::pair<Tag, LoomProps>>& layoutPatches,
        std::vector<std::pair<Tag, LoomProps>>& viewPatches);
    /**
     * Takes the merged frame exactly once, on the thread that will apply it.
     */
    bool take(
        std::vector<std::pair<Tag, LoomProps>>& paintPatches,
        std::vector<std::pair<Tag, LoomProps>>& layoutPatches,
        std::vector<std::pair<Tag, LoomProps>>& viewPatches);
  };

  std::unordered_map<SurfaceId, std::shared_ptr<AnimationFrame>>
      pendingAnimationFrames_;

  /**
   * Per-surface cost of the synchronous lane and its adaptive state
   * (design §5.7). The lane runs on the UI thread only while its measured cost
   * stays inside the budget; past it, layout frames take the coalesced async
   * job, which costs at most a frame of lag and never blocks the UI thread.
   */
  struct AnimationLaneStats {
    double emaMicros{0};
    int overBudgetFrames{0};
    int asyncProbeCounter{0};
    bool asyncMode{false};
  };

  std::unordered_map<SurfaceId, AnimationLaneStats> animationLaneStats_;

  /**
   * The lane's entry point: classifies one animated write into the frame being
   * collected, keeps its paint keys as the replayable overlay, and (when the
   * platform has not applied them already) puts them on the native view before
   * returning (design §5.1). Called on the UI thread.
   */
  void writeAnimatedProps(
      SurfaceId surfaceId,
      Tag tag,
      uint64_t identity,
      ClassifiedAnimatedProps classified,
      bool applyPaintToView,
      bool viewAlreadyApplied = false);

  static void recordNativePropsImpl(
      Tag tag,
      LoomProps props,
      bool knownPaint,
      bool viewApplied = true);
  /**
   * One binding's part of `recordNativePropsImpl`: true when this binding owns a mounted node `tag`
   * (of `surfaceId`, when given) and took the write.
   */
  bool recordNativePropsHere(
      std::optional<SurfaceId> surfaceId,
      Tag tag,
      LoomProps& props,
      bool knownPaint,
      bool viewApplied);

  /** Flushes one surface's collected frame (design §5.2). */
  void flushAnimationFrame(SurfaceId surfaceId);
  /** Flushes every surface's collected frame of this binding. */
  void flushOwnAnimationFrames();
  /**
   * Makes sure collected animation writes reach the screen even when no platform frame hook flushes
   * them (iOS has none; Android's choreographer flush makes this a no-op there): the first write
   * after a flush posts one flush to the UI thread. `stateMutex_` may be held.
   */
  void scheduleAnimationFlush();
  std::atomic<bool> animationFlushPosted_{false};

  struct PaintLedgerEntry {
    uint64_t identity{0};
    LoomProps props;
  };
  /** Animated paint not yet folded into the nodes, per surface (state lock). */
  std::unordered_map<SurfaceId, TagMap<PaintLedgerEntry>> paintLedger_;
  /** This binding's part of `recordPaintFrame`. */
  void recordPaintFrameHere(const std::vector<std::pair<Tag, LoomProps>>& frame);
  /** Folds the surface's paint ledger into its nodes. Only inside a job of the surface. */
  void foldPaintLedger(SurfaceId surfaceId);

  /** Queues or runs the frame as the surface's single animation job. */
  void deferAnimationFrame(
      SurfaceId surfaceId,
      std::vector<std::pair<Tag, LoomProps>>& paintPatches,
      std::vector<std::pair<Tag, LoomProps>>& layoutPatches,
      std::vector<std::pair<Tag, LoomProps>>& viewPatches,
      bool needsAsync);

  /** Applies paint keys to the native view through the synchronous delegate. */
  void applyAnimatedPaintToView(Tag tag, const LoomProps& props);

  /** Drops the paint overlays of tags whose frame is folded. */
  void erasePaintOverlays(SurfaceId surfaceId, const std::vector<Tag>& tags);

  /** Records an observed synchronous cost and updates the adaptive mode. */
  void recordAnimationLaneCost(SurfaceId surfaceId, double micros);

  /** True while this surface's lane may still run synchronously. */
  bool animationLaneAllowsSync(SurfaceId surfaceId);

  /** Emits one `LoomAnimLane` profile line when profiling is enabled. */
  void traceAnimationLane(
      SurfaceId surfaceId,
      bool synchronous,
      double micros,
      size_t nodes);
  /**
   * Fabric families handed to libraries, per surface and tag. Held for as long
   * as the node is mounted, as a shadow tree holds its nodes' families:
   * libraries key by the family and treat one nobody else holds as unmounted
   * (Unistyles drops those). Released when the renderer removes the node.
   */
  struct FabricFamily {
    ShadowNodeFamily::Shared family;
    uint64_t identity{0};
    /** Props parsed for the last node built from the renderer. */
    Props::Shared props;
    uint64_t propsGeneration{0};
    const ComponentDescriptor* propsDescriptor{nullptr};
  };
  std::mutex fabricFamiliesMutex_;
  std::unordered_map<SurfaceId, TagMap<FabricFamily>> fabricFamilies_;
  /** Set once any family was handed out: removals only pay for this after. */
  std::atomic<bool> hasFabricFamilies_{false};
  /**
   * Families of removed nodes, destroyed on the JS thread: a family holds the
   * node's instance handle, a JS reference that must not die on the UI thread.
   */
  std::vector<ShadowNodeFamily::Shared> releasedFabricFamilies_;
  /** Drops the families of nodes a commit removed. Under `stateMutex_`. */
  void releaseFabricFamilies(
      SurfaceId surfaceId,
      const std::vector<Tag>* removedTags,
      const TagMap<uint64_t>& identities);
  /**
   * Props of the node handed for a JS node handle, per component: parsed once,
   * since such a node only has to carry its identity and kind.
   */
  std::unordered_map<const ComponentDescriptor*, Props::Shared> handleProps_;
  /** Calls `body` with each live binding until it returns true; false when none did. */
  static bool withAnyBinding(const LoomFunction<bool(LoomBinding&)>& body);
  /**
   * Runs `body` with the binding and live renderer that own `surfaceId`; the
   * binding cannot be torn down meanwhile. False when no binding owns it.
   */
  static bool withSurfaceRenderer(
      SurfaceId surfaceId,
      const LoomFunction<
          void(LoomBinding&, const std::shared_ptr<LoomRenderer>&)>& body);
  /**
   * The ShadowNode handed out for a JS node handle. The Fabric node of a Loom node handle. With `surfaceLive` false the surface is gone (stopped, or failed):
   * the node gets a family of its own that is not remembered, so a library that still holds the handle (an
   * animation frame on the UI thread) gets a node whose updates find nothing mounted, as with Fabric.
   */
  std::shared_ptr<const ShadowNode> handleShadowNode(const NodeRef& ref, bool surfaceLive = true);
  /**
   * `fabricFamilies_` entry for `tag`, (re)created for `identity`. Locked. With `latest` false the caller read a
   * published view, which may be older than the entry: the entry is kept whatever its identity, and without one
   * the family is made for this call only.
   */
  ShadowNodeFamily::Shared fabricFamilyLocked(
      const ComponentDescriptor& descriptor,
      SurfaceId surfaceId,
      Tag tag,
      uint64_t identity,
      const InstanceHandle::Shared& instanceHandle,
      bool latest = true);
  /** Where a Fabric read gets the tree from: the live renderer, or the view the last compute published. */
  struct FabricSource;
  struct LiveFabricSource;
  struct PublishedFabricSource;
  /**
   * A ShadowNode of `tag` built from `source` (props, layout relative to
   * its parent, `children`). Null when the source does not know `tag`.
   */
  std::shared_ptr<ShadowNode> fabricNodeFrom(
      const FabricSource& source,
      Tag tag,
      std::shared_ptr<const std::vector<std::shared_ptr<const ShadowNode>>>
          children);
  /** `computeGate` (held, or not needed) is released before `transaction` runs caller code. */
  std::optional<ShadowTreeCommitStatus> commitOnDemandImpl(
      const FabricSource& source,
      LoomComputeGateLock& computeGate,
      const ShadowTree& shadowTree,
      const ShadowTreeCommitTransaction& transaction);
  /** Waits for every submitted commit to be applied (any thread). */
  void synchronizeForFabricRead();
  /**
   * For a JavaScript read of the renderer's own state (layout, tree). With `computeAhead` and JavaScript on its own
   * thread it waits only for the commits already submitted to be computed, not mounted: a read made in a layout
   * effect must not put the commit it belongs to on screen before the update that effect makes (Fabric reads the
   * committed revision and mounts at the end of the task). Otherwise it applies them, as `synchronize()`.
   * `lock` is the compute gate held for the read when the first applies; the caller keeps it while it reads.
   */
  void awaitLayoutRead(LoomComputeGateLock& lock);
  /**
   * Runs `live` between computes. On the UI thread with JavaScript on its own thread, a compute in progress
   * is not waited for (it may be waiting for this thread): `published` reads what the last one published.
   */
  void readForFabric(
      const std::shared_ptr<LoomRenderer>& renderer,
      const LoomFunction<void()>& live,
      const LoomFunction<void(const LoomRenderer::PublishedView&)>& published);
  /**
   * The nodes libraries hold, and their ancestors, as the renderer has them now: what UI-thread reads use while
   * the next compute runs. The compute gate is held. Only with JavaScript off the UI thread, once a family exists.
   */
  void publishHeld();
  void publishSurface(const std::shared_ptr<LoomRenderer>& renderer);
  /** `publishSurface` when a family of its surface was handed out since its last publish. The gate is held. */
  void publishIfFamiliesAdded(const std::shared_ptr<LoomRenderer>& renderer);
  /** What \p renderer last published; null when it published nothing (another renderer's view never counts). */
  std::shared_ptr<const LoomRenderer::PublishedView> publishedView(const std::shared_ptr<LoomRenderer>& renderer);
  /** Loom API props the UI thread could not resolve to a node while a compute ran; that compute stages them. */
  struct PendingApiProps {
    SurfaceId surfaceId;
    Tag tag;
    LoomProps props;
  };
  std::mutex pendingApiPropsMutex_;
  std::vector<PendingApiProps> pendingApiProps_;
  std::atomic<bool> hasPendingApiProps_{false};
  /** With the gate held: stages them for the node each tag names now. */
  void stagePendingApiProps();
  /** UI thread: `stagePendingApiProps` if the gate is free, else once it is released. */
  void stagePendingApiPropsOnUI();
  /** Serializes publishes: each builds on the last. */
  std::mutex publishMutex_;
  struct PublishedEntry {
    std::weak_ptr<const LoomRenderer> renderer;
    std::shared_ptr<const LoomRenderer::PublishedView> view;
  };
  std::mutex publishedMutex_;
  std::unordered_map<SurfaceId, PublishedEntry> published_;
  /** Surfaces with families handed out since their last publish. Under `fabricFamiliesMutex_`. */
  std::unordered_set<SurfaceId> familiesAdded_;

  /** The surface's renderer, created on first use. The caller shares ownership (see `rendererOwning`). */
  std::shared_ptr<LoomRenderer> renderer(SurfaceId surfaceId);
  /** Reuses the source ref's live token instead of taking `stateMutex_` for it. */
  std::shared_ptr<NodeRef> makeNodeRef(
      const NodeRef& source,
      std::shared_ptr<DraftNode> draft);
  std::shared_ptr<NodeRef> makeNodeRef(
      SurfaceId surfaceId,
      Tag tag,
      std::shared_ptr<DraftNode> draft = nullptr);
  std::shared_ptr<DraftNode> cloneDraft(
      const std::shared_ptr<NodeRef>& source,
      bool replaceChildren = false);
  /** True when a props payload carries text effects anywhere inside it. */
  static bool propsContainTextEffects(const LoomProps& props);
  static bool propsContainTextEffects(const LoomValue& value);
  static bool propsContainTextEffects(const folly::dynamic& value);
  /**
   * Links a newly created patch to the oldest patch that is still pending and
   * folds the text effects of the applied prefix it drops into the draft. The
   * live renderer node already holds every applied patch's result, so keeping
   * that prefix would only grow the retained chain with app uptime.
   */
  static void linkPendingPatches(DraftNode& draft, PropsPatch& patch);

  /**
   * The draft graph a commit selected, resolved against the live renderer.
   * Shared by both reconcilers: the worker one runs it on the worker thread,
   * the synchronous one borrows the same computation owner on the UI thread.
   */
  struct CommitSelection {
    struct Entry {
      std::shared_ptr<DraftNode> draft;
      std::vector<Tag> childTags;
      bool childrenChanged{false};
    };
    std::vector<Entry> selected;
    std::vector<Tag> rootChildren;
    Tag rootTag{0};
    /** Selected tag -> live identity, for removed-edge capture. */
    TagMap<uint64_t> selectedIdentities;
    /**
     * Live subtrees that can lose nodes in this commit: the old children a
     * changed parent no longer lists, and the old version of a node whose
     * identity changed. Removed-edge capture walks only these.
     */
    std::vector<Tag> removalRoots;
  };

  /**
   * Walks `rootDrafts` and the live tree, validates the draft graph and returns
   * what the commit has to reconcile. Throws on a stale, cyclic, multiply-parented
   * or identity-conflicting draft.
   */
  static CommitSelection selectCommitDrafts(
      LoomRenderer& liveRenderer,
      SurfaceId surfaceId,
      const SurfaceToken& surfaceToken,
      const std::vector<std::shared_ptr<DraftNode>>& rootDrafts,
      size_t expectedDrafts = 0);

  /**
   * Applies a selection to the live renderer: captures the cleanup edges the
   * removed parents own, creates or re-identifies each selected node, replays its
   * pending props patches, commits the new child order, marks those patches
   * applied and completes the root.
   *
   * `compact` additionally drops the applied history and the creation-time draft
   * fields. Only the synchronous path may do that: the worker path leaves the
   * drafts to the host, which still owns them while the result is in flight.
   */
  static void reconcileSelectedDrafts(
      LoomRenderer& liveRenderer,
      SurfaceId surfaceId,
      const CommitSelection& selection,
      bool compact,
      loom::internal::Instance& api,
      const TagMap<LoomProps>* animationProps = nullptr);
  bool isRawTextRef(const NodeRef& ref) const;
  std::shared_ptr<SurfaceToken> tokenFor(SurfaceId surfaceId);
  SurfaceConstraints constraintsFor(SurfaceId surfaceId) const;
  /**
   * The renderer that owns `tag`; tags are unique across surfaces. The caller shares ownership: a surface
   * teardown on the UI thread erases the binding's reference, and a reader on the JavaScript thread must not
   * be left holding a destroyed renderer.
   */
  std::shared_ptr<LoomRenderer> rendererOwning(Tag tag);
  RuntimeExecutor runtimeExecutor_;

  void applyConstraints(
      SurfaceId surfaceId,
      const SurfaceConstraints& constraints);
  /** Propagates the host point scale factor to every renderer. UI thread only. */
  void applyPointScaleFactor(float pointScaleFactor);
  void applyFontSizeMultiplier(float fontSizeMultiplier);

  /**
   * Runs `effect` on the UI thread after every commit the worker already owns,
   * without blocking the calling thread.
   *
   * Host calls such as commands, accessibility events and the JS responder flag
   * need to observe the renderer only after the in-flight computation has been
   * applied, because the checks that guard them read the renderer's node
   * registry, which the worker mutates while it computes. Publication
   * bookkeeping runs on the UI thread in the same order the results are applied,
   * so ordering the work there is equivalent to blocking in `synchronize()` -
   * and a surface that stops, or a job whose surface went stale, simply never
   * runs it, which is what the blocking version did as well.
   */
  void submitOrderedUIEffect(SurfaceId surfaceId, LoomFunction<void()> effect);
  void releaseSurfaceInternal(SurfaceId surfaceId);
  void publishRootCommit(
      SurfaceId surfaceId,
      const std::vector<std::shared_ptr<NodeRef>>& children,
      const std::shared_ptr<SurfaceToken>& surfaceToken,
      uint64_t profileGeneration);
  void drainPendingRootCommits(SurfaceId surfaceId);

  std::shared_ptr<NodeRef> nodeRef(
      jsi::Runtime& runtime,
      const jsi::Value& value) const;
  bool isLiveNodeRef(const NodeRef& ref) const;
  static std::vector<Tag> tagsOf(const std::shared_ptr<ChildSet>& set);

  /** What `measure`, `measureInWindow` and `measureLayout` hand their callback: `ok` is `measureLayout`'s success. */
  struct MeasureValues {
    bool ok{false};
    double values[6]{0, 0, 0, 0, 0, 0};
  };
  /**
   * Reads the renderer's laid-out tree, on whichever thread holds the layout: the caller has waited for the
   * commits it needs and holds any live-read scope.
   */
  MeasureValues measureValues(const std::string& method, Tag tag, Tag relativeTag, bool hasValidRelativeTarget);
  /** `measure()` semantics: own size, origin relative to the parent. */
  bool parentMetrics(Tag tag, LoomRenderer::Metrics& out);
  /** `measureInWindow()` semantics: own size, origin relative to the surface.
   */
  bool windowMetrics(
      Tag tag,
      LoomRenderer::Metrics& out,
      bool includeTransform = true,
      bool includeViewportOffset = true);

  /**
   * Guards the bookkeeping below when JavaScript runs off the UI thread, where
   * host calls (JS) and platform callbacks (UI) both reach it: `renderers_`,
   * `surfaceTokens_`, `surfaceGenerations_`, `submittedIdentities_`,
   * `mounted_`, `nativePropsOverlays_`, `commitAnimationProps_`,
   * `animationFrameBuffer_`, `pendingAnimationFrames_` and
   * `animationLaneStats_`. Recursive because the UI thread re-enters through
   * synchronous view updates. Hold it only around map accesses: never across a
   * worker barrier, a JNI call, or a view effect.
   */
  mutable std::recursive_mutex stateMutex_;
  /** `renderers_` lookup that is safe against a concurrent surface teardown. */
  std::shared_ptr<LoomRenderer> findRenderer(SurfaceId surfaceId) const;
  std::unordered_map<SurfaceId, std::shared_ptr<LoomRenderer>> renderers_;
  /** Signal binds and writes that arrived before the surface's renderer existed (`stateMutex_`). */
  std::unordered_map<SurfaceId, std::vector<LoomFunction<void(LoomRenderer&)>>> pendingSignalJobs_;
  std::unordered_map<SurfaceId, std::shared_ptr<SurfaceToken>> surfaceTokens_;
  /** Released surfaces: `tokenFor` hands them an inactive token until the UIManager runs them again. */
  std::unordered_set<SurfaceId> releasedSurfaces_;
  // One counter for the binding, not one per surface: identities stay unique across a surface
  // restart and nothing per surface is left behind when it is released.
  uint64_t nextDraftIdentity_{0};
  std::unordered_map<SurfaceId, uint64_t> surfaceGenerations_;
#if LOOM_PROFILE
  std::unordered_map<SurfaceId, uint64_t> profileCommitGeneration_;
  std::unordered_map<SurfaceId, std::unordered_map<uint64_t, HostProfile>>
      profileHostCalls_;
#endif
  std::unordered_map<SurfaceId, std::deque<PendingRootCommit>>
      pendingRootCommits_;
  std::unordered_set<SurfaceId> drainingRootCommits_;
  // A surface may stop and restart synchronously from a Java mount/event
  // callback. Serialize publications by surface even when restart creates a
  // new renderer while the old renderer is still unwinding.
  std::unordered_set<SurfaceId> publishingRootCommits_;
  /** Guarded by `stateMutex_`: a surface can stop on another thread than JavaScript's. */
  std::unordered_map<SurfaceId, InstanceHandle::Shared>
      pendingDocumentInstanceHandles_;
  std::unordered_map<SurfaceId, InstanceHandle::Shared>
      documentInstanceHandles_;
  /** The surface's document handle, or null. */
  InstanceHandle::Shared documentHandle(SurfaceId surfaceId) const;
  /** The handle the surface's next commit gives its root, or null. */
  InstanceHandle::Shared takePendingDocumentHandle(SurfaceId surfaceId);
  bool hasPendingDocumentHandle(SurfaceId surfaceId) const;
  LoomObserverSignals observerSignals_;
  std::shared_ptr<Lifetime> lifetime_;
  std::shared_ptr<loom::internal::Instance> apiInstance_;
  /** The `transition` style's animations, made on the first batch after any props carried one. */
  std::shared_ptr<LoomMountHost> mountHost_;
  std::once_flag mountHostOnce_;
  LoomMountHost& mountHost();
};

/**
 * Lets static callbacks and library handles reach a binding safely: they hold the gate shared while
 * they use `binding`; the destructor takes it exclusively and nulls `binding`.
 */
struct LoomBinding::Lifetime {
  std::shared_mutex gate;
  LoomBinding* binding{nullptr};
};

} // namespace facebook::react

#endif // LOOM_RENDERER
