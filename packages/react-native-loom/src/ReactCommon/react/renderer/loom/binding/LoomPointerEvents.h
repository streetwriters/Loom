/* Copyright (c) Meta Platforms, Inc. and affiliates. */
#pragma once

#include <react/renderer/loom/core/LoomFunction.h>
#include <mutex>
#include <unordered_set>
#include <unordered_map>
#include <vector>

#include <react/renderer/components/view/PointerEvent.h>
#include <react/renderer/components/view/primitives.h>
#include <react/renderer/core/ReactEventPriority.h>
#include <react/renderer/core/ReactPrimitives.h>

namespace facebook::react {

/** The facts of a surface's tree the pointer processor reads. */
class LoomPointerTree {
 public:
  virtual ~LoomPointerTree() = default;
  /** Whether the node is still in the tree. */
  virtual bool exists(Tag tag) const = 0;
  /** The node's parent, 0 for the surface root. */
  virtual Tag parentOf(Tag tag) const = 0;
  /** Whether the node listens to an event (its `onPointer…` prop is set). */
  virtual bool listens(Tag tag, ViewEvents::Offset offset) const = 0;
  /** The node's frame origin in the surface (transforms included), or false. */
  virtual bool origin(Tag tag, Point& out) const = 0;
};

/**
 * Fabric's `PointerEventsProcessor` for Loom's nodes: pointer capture, the hover path's enter, leave, over and out events,
 * and the offsets of a retargeted event, with the same rules and the same order of events. It runs on the JavaScript thread,
 * where Fabric's does, and keeps state only for pointers that send events.
 */
class LoomPointerEvents {
 public:
  using Dispatch = LoomFunction<void(Tag, const std::string&, ReactEventPriority, const PointerEvent&)>;

  /**
   * Pointer capture, as the processor keeps it: a node asks for a pointer that is down with a button pressed, the request takes
   * effect with the pointer's next event, and the pointer's up or cancel releases it. The registries are per process, keyed by
   * (surface, pointer): the DOM entry points reach them without a binding.
   */
  /** Android's Fabric applies no capture: there a request is ignored. */
  static void setAppliesPointerCapture(bool applies);
  static void setPointerCapture(SurfaceId, Tag, int32_t pointerId);
  static void releasePointerCapture(SurfaceId, Tag, int32_t pointerId);
  static bool hasPointerCapture(SurfaceId, Tag, int32_t pointerId);
  /** Drops the captures held by or for the given (surface << 32 | tag) targets. */
  static void forgetTargets(const std::unordered_set<uint64_t>& targets);
  static void clearSurface(SurfaceId);

  void intercept(
      SurfaceId surface,
      Tag target,
      const std::string& type,
      ReactEventPriority priority,
      const PointerEvent& event,
      const Dispatch& dispatch,
      const LoomPointerTree& tree);

 private:
  struct ActivePointer {
    PointerEvent event;
    bool shouldLeaveWhenReleased{false};
  };
  /** The node a pointer hovers and the path from it to the root, as of the last event. */
  struct Hover {
    Tag target{0};
    std::vector<Tag> path;
  };

  void processPendingCapture(SurfaceId, const PointerEvent&, const Dispatch&, const LoomPointerTree&);
  void handleHover(const PointerEvent&, Tag target, const std::vector<Tag>& path, const Dispatch&, const LoomPointerTree&);

  std::unordered_map<int, ActivePointer> activePointers_;
  std::unordered_map<int, Hover> hovers_;
  /** The scratch of one event: the target's path to the root, and the nodes a hover change leaves and enters. */
  std::vector<Tag> path_;
  std::vector<Tag> leaving_;
  std::vector<Tag> entering_;
  Hover previous_;
};

} // namespace facebook::react
