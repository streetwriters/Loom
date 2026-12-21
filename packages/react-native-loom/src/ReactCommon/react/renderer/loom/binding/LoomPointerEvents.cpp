/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomPointerEvents.h"

#include <algorithm>
#include <atomic>
#include <initializer_list>

namespace facebook::react {

namespace {

using Offset = ViewEvents::Offset;

constexpr uint64_t kSurfaceMask = 0xffffffff00000000ULL;

uint64_t keyOf(SurfaceId surface, int64_t low) {
  return (static_cast<uint64_t>(static_cast<uint32_t>(surface)) << 32) | static_cast<uint32_t>(low);
}

Tag tagOf(uint64_t key) {
  return static_cast<Tag>(static_cast<uint32_t>(key));
}

// The registries behind pointer capture; `pointerCaptureMutex` guards all three.
std::mutex pointerCaptureMutex;
/** A pointer's pending capture request: (surface, pointer) -> (surface, node). */
std::unordered_map<uint64_t, uint64_t> pendingTargets;
/** The node a pointer is delivered to now. */
std::unordered_map<uint64_t, uint64_t> activeTargets;
/** Pointers between their down and up/cancel, with the buttons of the last event. */
std::unordered_map<uint64_t, int32_t> downPointers;

#ifdef __ANDROID__
std::atomic<bool> appliesPointerCapture{false};
#else
std::atomic<bool> appliesPointerCapture{true};
#endif

Tag pendingOf(SurfaceId surface, int pointerId) {
  std::lock_guard lock(pointerCaptureMutex);
  const auto it = pendingTargets.find(keyOf(surface, pointerId));
  return it == pendingTargets.end() ? 0 : tagOf(it->second);
}

Tag activeOf(SurfaceId surface, int pointerId) {
  std::lock_guard lock(pointerCaptureMutex);
  const auto it = activeTargets.find(keyOf(surface, pointerId));
  return it == activeTargets.end() ? 0 : tagOf(it->second);
}

void setActive(SurfaceId surface, int pointerId, Tag tag) {
  std::lock_guard lock(pointerCaptureMutex);
  if (tag == 0) {
    activeTargets.erase(keyOf(surface, pointerId));
  } else {
    activeTargets[keyOf(surface, pointerId)] = keyOf(surface, tag);
  }
}

void releasePending(SurfaceId surface, int pointerId, Tag tag) {
  std::lock_guard lock(pointerCaptureMutex);
  const auto it = pendingTargets.find(keyOf(surface, pointerId));
  if (it != pendingTargets.end() && it->second == keyOf(surface, tag)) {
    pendingTargets.erase(it);
  }
}

void noteDown(SurfaceId surface, int pointerId, int buttons) {
  std::lock_guard lock(pointerCaptureMutex);
  downPointers[keyOf(surface, pointerId)] = buttons;
}

void endPointer(SurfaceId surface, int pointerId) {
  std::lock_guard lock(pointerCaptureMutex);
  downPointers.erase(keyOf(surface, pointerId));
}

/** The path from `tag` to the root through the nodes that still exist, into `path`. */
void fillPath(Tag tag, const LoomPointerTree& tree, std::vector<Tag>& path) {
  path.clear();
  for (; tag != 0 && tree.exists(tag); tag = tree.parentOf(tag)) {
    path.push_back(tag);
  }
}

bool listens(Tag tag, std::initializer_list<Offset> offsets, const LoomPointerTree& tree) {
  for (const auto offset : offsets) {
    if (tree.listens(tag, offset)) {
      return true;
    }
  }
  return false;
}

/** The node or one of its ancestors listens. */
bool pathListens(const std::vector<Tag>& path, std::initializer_list<Offset> offsets, const LoomPointerTree& tree) {
  for (const auto tag : path) {
    if (listens(tag, offsets, tree)) {
      return true;
    }
  }
  return false;
}

/** Whether an event for the path's target reaches a listener; `path` runs from the target to the root. */
bool shouldEmit(const std::vector<Tag>& path, const std::string& type, const LoomPointerTree& tree) {
  if (type == "topPointerDown") return pathListens(path, {Offset::PointerDown, Offset::PointerDownCapture}, tree);
  if (type == "topPointerUp") return pathListens(path, {Offset::PointerUp, Offset::PointerUpCapture}, tree);
  if (type == "topPointerMove") return pathListens(path, {Offset::PointerMove, Offset::PointerMoveCapture}, tree);
  if (type == "topPointerEnter") {
    // The whole capturing phase, but the bubbling one only at the target.
    return (!path.empty() && listens(path.front(), {Offset::PointerEnter}, tree)) ||
        pathListens(path, {Offset::PointerEnterCapture}, tree);
  }
  if (type == "topPointerLeave") {
    return (!path.empty() && listens(path.front(), {Offset::PointerLeave}, tree)) ||
        pathListens(path, {Offset::PointerLeaveCapture}, tree);
  }
  if (type == "topPointerOver") return pathListens(path, {Offset::PointerOver, Offset::PointerOverCapture}, tree);
  if (type == "topPointerOut") return pathListens(path, {Offset::PointerOut, Offset::PointerOutCapture}, tree);
  if (type == "topClick") return pathListens(path, {Offset::Click, Offset::ClickCapture}, tree);
  return true;
}

/** The event as the retargeted node sees it: offsets relative to the node's frame. */
PointerEvent retarget(const PointerEvent& event, Tag node, const LoomPointerTree& tree) {
  PointerEvent result(event);
  Point origin;
  if (tree.origin(node, origin)) {
    result.offsetPoint = {event.clientPoint.x - origin.x, event.clientPoint.y - origin.y};
  }
  return result;
}

/** A capturing node that left the tree behaves as if its capture was released. */
Tag liveCapture(Tag tag, const LoomPointerTree& tree) {
  return tag != 0 && tree.exists(tag) ? tag : 0;
}

} // namespace

void LoomPointerEvents::setAppliesPointerCapture(bool applies) {
  appliesPointerCapture = applies;
}

void LoomPointerEvents::setPointerCapture(SurfaceId surface, Tag tag, int32_t pointerId) {
  if (!appliesPointerCapture) {
    return;
  }
  std::lock_guard lock(pointerCaptureMutex);
  // As the processor: silently ignored unless the pointer is down with a button pressed.
  const auto pointer = downPointers.find(keyOf(surface, pointerId));
  if (pointer == downPointers.end() || pointer->second == 0) {
    return;
  }
  pendingTargets[keyOf(surface, pointerId)] = keyOf(surface, tag);
}

void LoomPointerEvents::releasePointerCapture(SurfaceId surface, Tag tag, int32_t pointerId) {
  std::lock_guard lock(pointerCaptureMutex);
  if (downPointers.find(keyOf(surface, pointerId)) == downPointers.end()) {
    return;
  }
  const auto it = pendingTargets.find(keyOf(surface, pointerId));
  if (it != pendingTargets.end() && it->second == keyOf(surface, tag)) {
    pendingTargets.erase(it);
  }
}

bool LoomPointerEvents::hasPointerCapture(SurfaceId surface, Tag tag, int32_t pointerId) {
  std::lock_guard lock(pointerCaptureMutex);
  const auto it = pendingTargets.find(keyOf(surface, pointerId));
  return it != pendingTargets.end() && it->second == keyOf(surface, tag);
}

void LoomPointerEvents::forgetTargets(const std::unordered_set<uint64_t>& targets) {
  std::lock_guard lock(pointerCaptureMutex);
  for (auto* map : {&pendingTargets, &activeTargets}) {
    for (auto it = map->begin(); it != map->end();) {
      it = targets.count(it->second) != 0 ? map->erase(it) : std::next(it);
    }
  }
}

void LoomPointerEvents::clearSurface(SurfaceId surface) {
  const auto prefix = static_cast<uint64_t>(static_cast<uint32_t>(surface)) << 32;
  std::lock_guard lock(pointerCaptureMutex);
  for (auto* map : {&pendingTargets, &activeTargets}) {
    for (auto it = map->begin(); it != map->end();) {
      const bool owned = (it->first & kSurfaceMask) == prefix || (it->second & kSurfaceMask) == prefix;
      it = owned ? map->erase(it) : std::next(it);
    }
  }
  for (auto it = downPointers.begin(); it != downPointers.end();) {
    it = (it->first & kSurfaceMask) == prefix ? downPointers.erase(it) : std::next(it);
  }
}

void LoomPointerEvents::processPendingCapture(
    SurfaceId surface,
    const PointerEvent& event,
    const Dispatch& dispatch,
    const LoomPointerTree& tree) {
  const auto requested = pendingOf(surface, event.pointerId);
  const auto pending = liveCapture(requested, tree);
  if (requested != 0 && pending == 0) {
    releasePending(surface, event.pointerId, requested);
  }
  const auto active = liveCapture(activeOf(surface, event.pointerId), tree);
  if (pending == 0 && active == 0) {
    setActive(surface, event.pointerId, 0);
    return;
  }
  std::vector<Tag> path;
  if (active != 0 && active != pending) {
    fillPath(active, tree, path);
    if (shouldEmit(path, "topLostPointerCapture", tree)) {
      dispatch(active, "topLostPointerCapture", ReactEventPriority::Discrete, retarget(event, active, tree));
    }
  }
  if (pending != 0 && active != pending) {
    fillPath(pending, tree, path);
    if (shouldEmit(path, "topGotPointerCapture", tree)) {
      dispatch(pending, "topGotPointerCapture", ReactEventPriority::Discrete, retarget(event, pending, tree));
    }
  }
  setActive(surface, event.pointerId, pending);
}

void LoomPointerEvents::handleHover(
    const PointerEvent& event,
    Tag target,
    const std::vector<Tag>& currentPath,
    const Dispatch& dispatch,
    const LoomPointerTree& tree) {
  previous_.target = 0;
  previous_.path.clear();
  if (const auto found = hovers_.find(event.pointerId); found != hovers_.end()) {
    std::swap(previous_, found->second);
  }
  const Tag currentTarget = target;
  const std::vector<Tag> noPath;
  const auto& path = target != 0 ? currentPath : noPath;
  const bool sameTarget = previous_.target != 0 && currentTarget != 0 && previous_.target == currentTarget;

  // Out
  if (!sameTarget && previous_.target != 0 && tree.exists(previous_.target) &&
      pathListens(previous_.path, {Offset::PointerOut, Offset::PointerOutCapture}, tree)) {
    dispatch(previous_.target, "topPointerOut", ReactEventPriority::Discrete, event);
  }

  // The paths run from the target to the root; compare them from the root down.
  size_t common = 0;
  while (common < previous_.path.size() && common < path.size() &&
         previous_.path[previous_.path.size() - 1 - common] == path[path.size() - 1 - common]) {
    ++common;
  }
  // The nodes below the common ancestor, from the root down.
  leaving_.clear();
  for (size_t index = previous_.path.size() - common; index-- > 0;) {
    if (tree.exists(previous_.path[index])) leaving_.push_back(previous_.path[index]);
  }
  entering_.clear();
  for (size_t index = path.size() - common; index-- > 0;) {
    entering_.push_back(path[index]);
  }

  // Leaving: from the target to the root, to the nodes that listen or sit below one that listens in the capturing phase.
  bool parentLeaveCapture = false;
  size_t emitted = 0;
  for (const auto tag : leaving_) {
    const bool capturing = tree.listens(tag, Offset::PointerLeaveCapture);
    if (parentLeaveCapture || capturing || tree.listens(tag, Offset::PointerLeave)) {
      leaving_[emitted++] = tag;
    }
    parentLeaveCapture = parentLeaveCapture || capturing;
  }
  for (size_t index = emitted; index-- > 0;) {
    dispatch(leaving_[index], "topPointerLeave", ReactEventPriority::Discrete, event);
  }

  // Over
  if (!sameTarget && currentTarget != 0 && pathListens(path, {Offset::PointerOver, Offset::PointerOverCapture}, tree)) {
    dispatch(currentTarget, "topPointerOver", ReactEventPriority::Discrete, event);
  }

  // Entering: from the root to the target.
  bool parentEnterCapture = false;
  for (const auto tag : entering_) {
    const bool capturing = tree.listens(tag, Offset::PointerEnterCapture);
    if (parentEnterCapture || capturing || tree.listens(tag, Offset::PointerEnter)) {
      dispatch(tag, "topPointerEnter", ReactEventPriority::Discrete, event);
    }
    parentEnterCapture = parentEnterCapture || capturing;
  }

  if (target != 0) {
    auto& hover = hovers_[event.pointerId];
    hover.target = target;
    hover.path.assign(path.begin(), path.end());
  } else {
    hovers_.erase(event.pointerId);
  }
}

void LoomPointerEvents::intercept(
    SurfaceId surface,
    Tag target,
    const std::string& type,
    ReactEventPriority priority,
    const PointerEvent& event,
    const Dispatch& dispatch,
    const LoomPointerTree& tree) {
  processPendingCapture(surface, event, dispatch, tree);

  PointerEvent pointerEvent(event);
  const auto override = liveCapture(pendingOf(surface, pointerEvent.pointerId), tree);
  if (override != 0 && override != target) {
    pointerEvent = retarget(pointerEvent, override, tree);
    target = override;
  }

  if (type == "topClick") {
    // A synthetic event: passed on as it is.
    dispatch(target, type, priority, pointerEvent);
    return;
  }

  if (type == "topPointerDown") {
    ActivePointer active;
    active.event = pointerEvent;
    // A pointer the hover tracking has not seen leaves the screen entirely when it is released.
    active.shouldLeaveWhenReleased = hovers_.find(pointerEvent.pointerId) == hovers_.end();
    activePointers_[pointerEvent.pointerId] = active;
    noteDown(surface, pointerEvent.pointerId, pointerEvent.buttons);
  } else if (type == "topPointerMove") {
    if (const auto found = activePointers_.find(pointerEvent.pointerId); found != activePointers_.end()) {
      found->second.event = pointerEvent;
      noteDown(surface, pointerEvent.pointerId, pointerEvent.buttons);
    }
  }

  if (type == "topPointerLeave") {
    // The pointer left the surface: not forwarded, but run through the hover tracking with no target.
    handleHover(pointerEvent, 0, path_, dispatch, tree);
  } else {
    // One walk of the target's path serves the hover tracking and the listener test.
    fillPath(target, tree, path_);
    handleHover(pointerEvent, target, path_, dispatch, tree);
    // A handler may have changed nothing here (dispatch only queues), so the path is still the target's.
    if (shouldEmit(path_, type, tree)) {
      dispatch(target, type, priority, pointerEvent);
    }
    const auto active = activePointers_.find(pointerEvent.pointerId);
    if (type == "topPointerCancel" ||
        (type == "topPointerUp" && active != activePointers_.end() && active->second.shouldLeaveWhenReleased)) {
      handleHover(pointerEvent, 0, path_, dispatch, tree);
    }
  }

  // Implicit release of the capture.
  if (override != 0 && (type == "topPointerUp" || type == "topPointerCancel")) {
    releasePending(surface, pointerEvent.pointerId, override);
    processPendingCapture(surface, pointerEvent, dispatch, tree);
  }
  if (type == "topPointerUp" || type == "topPointerCancel") {
    activePointers_.erase(pointerEvent.pointerId);
    endPointer(surface, pointerEvent.pointerId);
  }
}

} // namespace facebook::react
