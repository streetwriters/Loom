/* Copyright (c) Meta Platforms, Inc. and affiliates. */
#pragma once

#include <functional>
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
  /** The node a pointer asked to capture (pending) and the one that has it (active), or 0. */
  virtual Tag pendingCapture(int pointerId) const = 0;
  virtual Tag activeCapture(int pointerId) const = 0;
  virtual void setActiveCapture(int pointerId, Tag tag) = 0;
  /** Drops the pending capture of a pointer if it is for `tag`. */
  virtual void releasePending(int pointerId, Tag tag) = 0;
  /** A pointer that is down, with the buttons of its last event; capture requests are for these only. */
  virtual void pointerMoved(int pointerId, int buttons) = 0;
  /** The pointer's up or cancel: ends its capture request and its activity. */
  virtual void pointerEnded(int pointerId) = 0;
};

/**
 * Fabric's `PointerEventsProcessor` for Loom's nodes: pointer capture, the hover path's enter, leave, over and out events,
 * and the offsets of a retargeted event, with the same rules and the same order of events. It runs on the JavaScript thread,
 * where Fabric's does, and keeps state only for pointers that send events.
 */
class LoomPointerEvents {
 public:
  using Dispatch = std::function<void(Tag, const std::string&, ReactEventPriority, const PointerEvent&)>;

  void intercept(
      Tag target,
      const std::string& type,
      ReactEventPriority priority,
      const PointerEvent& event,
      const Dispatch& dispatch,
      LoomPointerTree& tree);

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

  void processPendingCapture(const PointerEvent&, const Dispatch&, LoomPointerTree&);
  void handleHover(const PointerEvent&, Tag target, const Dispatch&, const LoomPointerTree&);

  std::unordered_map<int, ActivePointer> activePointers_;
  std::unordered_map<int, Hover> hovers_;
};

} // namespace facebook::react
