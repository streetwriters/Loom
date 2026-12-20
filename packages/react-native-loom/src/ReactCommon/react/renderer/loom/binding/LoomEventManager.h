/* Copyright (c) Meta Platforms, Inc. and affiliates. */
#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <folly/dynamic.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/core/EventEmitter.h>
#include <react/renderer/core/RawEvent.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/components/view/TouchEventEmitter.h>

namespace facebook::react {

/** Direct-renderer event target and pointer-capture registry. */
class RuntimeScheduler;

class LoomEventManager final {
 public:
  explicit LoomEventManager(EventDispatcher::Shared eventDispatcher);
  ~LoomEventManager();
  void registerTarget(SurfaceId, Tag, InstanceHandle::Shared);
  void unregisterTarget(SurfaceId, Tag);
  /** A touch emitter for a registered node that has no component view (a text span), or null. */
  static SharedTouchEventEmitter touchEmitter(SurfaceId, Tag);
  /** Removes every target of the surface and returns them: they hold JS references, so the caller frees them on the JS thread. */
  std::vector<SharedEventTarget> takeSurfaceTargets(SurfaceId);
  static void clearSurface(SurfaceId);
  static void setPointerCapture(SurfaceId, Tag, int32_t pointerId);
  static void releasePointerCapture(SurfaceId, Tag, int32_t pointerId);
  static bool hasPointerCapture(SurfaceId, Tag, int32_t pointerId);
  /**
   * Whether pointer events that arrive as plain payloads get Fabric's capture treatment (retargeting, got/lost). Fabric applies
   * it only to the PointerEvent structs iOS builds, so it is off on Android, where capture requests are accepted and never
   * applied; the setting exists for tests.
   */
  static void setAppliesPointerCapture(bool);
  /** The pointer state `LoomPointerEvents` runs on: the same capture and active-pointer registries the node events use. */
  static Tag pendingCaptureOf(SurfaceId, int32_t pointerId);
  static Tag activeCaptureOf(SurfaceId, int32_t pointerId);
  static void setActiveCapture(SurfaceId, int32_t pointerId, Tag);
  static void releasePendingCapture(SurfaceId, int32_t pointerId, Tag);
  static void notePointerButtons(SurfaceId, int32_t pointerId, int32_t buttons);
  static void endPointer(SurfaceId, int32_t pointerId);
  /** The event target registered for (surface, tag), or null. */
  static SharedEventTarget targetOf(SurfaceId, Tag);
  /**
   * iOS: a replayed view is created with an emitter before JS has adopted it, and may report right away
   * (a once-only reporter such as safe-area-context's provider). Those emitters are built from component
   * descriptors that use this private dispatcher, so an event they emit never reaches the app's shared
   * dispatcher (whose listeners expect a target with a JS instance handle, which a replayed view does not
   * have yet). The dispatcher parks the event under its node (surface, tag), and `registerTarget` replays it
   * to the real target, exactly as Android's native events are. Created once; null before that.
   */
  EventDispatcher::Shared replayDispatcher(RuntimeScheduler& runtimeScheduler);
  /** An event whose payload the caller built (layout events): no map, no pointer-capture handling. */
  void dispatchPayload(SurfaceId, Tag, const std::string&, SharedEventPayload, RawEvent::Category, bool unique);

  /** Handles an event that came through the replay dispatcher: parked under its node. Always true (swallowed). */
  bool parkReplayEmitted(const RawEvent& event);

  void dispatch(
      SurfaceId,
      Tag,
      const std::string&,
      folly::dynamic,
      RawEvent::Category = RawEvent::Category::Unspecified,
      bool unique = false,
      HighResTimeStamp eventTimestamp = HighResTimeStamp::now(),
      bool synchronous = false);

  /**
   * An event aimed at a replayed node before JS adopted it (the safe-area insets event fires as
   * soon as the replayed view attaches, seconds before JS). Kept per tag until `registerTarget`
   * replays it; only non-pointer events, latest per type, at most 8 types per tag.
   */
  struct DeferredEvent {
    std::string type;
    folly::dynamic payload;
    /** Set instead of `payload` for an event a view's own emitter produced (its payload needs a runtime). */
    SharedEventPayload sharedPayload;
    RawEvent::Category category{RawEvent::Category::Unspecified};
    bool unique{false};
    HighResTimeStamp timestamp{HighResTimeStamp::now()};
    bool synchronous{false};
  };
  /** Test/diagnostic: how many events are waiting for (surface, tag). */
  static size_t deferredEventCount(SurfaceId, Tag);
  /** Test/diagnostic: whether a complete tap on (surface, tag) waits to be replayed when it is adopted. */
  static bool hasPendingTap(SurfaceId, Tag);

 private:
  static uint64_t key(SurfaceId, Tag);
  void enqueue(
      const SharedEventTarget&,
      const std::string&,
      SharedEventPayload,
      RawEvent::Category,
      bool unique,
      HighResTimeStamp);
  void park(uint64_t targetKey, DeferredEvent);
  /**
   * A touch on a replayed node before JS adopted it (a snapshot launch: the screen shows before React runs). Only a
   * tap is kept: its sequence in order (start, at most 3 moves, end within 500 ms); a drag, a long hold or a cancel
   * drops it. `registerTarget` replays a complete tap that ended at most 3 s before, so the press the user made on
   * the snapshot runs once React has the screen (as React replays discrete events on the web).
   */
  static void parkTouch(uint64_t targetKey, DeferredEvent);
  struct PendingTap {
    std::vector<DeferredEvent> events;
    HighResTimeStamp start;
    HighResTimeStamp end;
    int moves{0};
    bool complete{false};
  };
  EventDispatcher::Shared eventDispatcher_;
  static std::mutex instanceMutex_;
  static LoomEventManager* instance_;
  EventDispatcher::Shared replayDispatcher_;
  std::mutex targetsMutex_;
  std::unordered_map<uint64_t, SharedEventTarget> targets_;
  /** As Fabric's PointerEventsProcessor: the node a pointer asked to capture (pending) and the one it is delivered to (active). */
  static std::unordered_map<uint64_t, uint64_t> pointerCaptureTargets_;
  static std::unordered_map<uint64_t, uint64_t> activeCaptureTargets_;
  /** Pointers between their down and up/cancel, with the buttons of the last event; capture only works for these. */
  static std::unordered_map<uint64_t, int32_t> activePointers_;
  static std::mutex pointerCaptureMutex_;
  static std::atomic<bool> appliesPointerCapture_;
  /** Moves a pointer's pending capture to active, telling the node that lost it and the one that got it. */
  void processPendingCapture(SurfaceId, uint64_t pointerKey, const folly::dynamic& payload, const HighResTimeStamp&);
  void deliver(
      SurfaceId,
      Tag,
      const std::string&,
      folly::dynamic,
      RawEvent::Category,
      bool unique,
      HighResTimeStamp,
      bool synchronous);
  void dispatchTo(uint64_t targetKey, const char* type, const folly::dynamic& payload, const HighResTimeStamp&);
  static std::unordered_map<uint64_t, std::vector<DeferredEvent>> deferred_;
  static std::unordered_map<uint64_t, PendingTap> taps_;
  static std::mutex deferredMutex_;
};

} // namespace facebook::react
