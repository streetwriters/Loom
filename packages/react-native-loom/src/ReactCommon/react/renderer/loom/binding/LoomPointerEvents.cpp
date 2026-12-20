/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomPointerEvents.h"

#include <algorithm>
#include <initializer_list>

namespace facebook::react {

namespace {

using Offset = ViewEvents::Offset;

std::vector<Tag> pathOf(Tag tag, const LoomPointerTree& tree) {
  std::vector<Tag> path;
  for (; tag != 0 && tree.exists(tag); tag = tree.parentOf(tag)) {
    path.push_back(tag);
  }
  return path;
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
    if (tree.exists(tag) && listens(tag, offsets, tree)) {
      return true;
    }
  }
  return false;
}

bool shouldEmit(Tag target, const std::string& type, const LoomPointerTree& tree) {
  const auto path = pathOf(target, tree);
  if (type == "topPointerDown") return pathListens(path, {Offset::PointerDown, Offset::PointerDownCapture}, tree);
  if (type == "topPointerUp") return pathListens(path, {Offset::PointerUp, Offset::PointerUpCapture}, tree);
  if (type == "topPointerMove") return pathListens(path, {Offset::PointerMove, Offset::PointerMoveCapture}, tree);
  if (type == "topPointerEnter") {
    // The whole capturing phase, but the bubbling one only at the target.
    return listens(target, {Offset::PointerEnter}, tree) || pathListens(path, {Offset::PointerEnterCapture}, tree);
  }
  if (type == "topPointerLeave") {
    return listens(target, {Offset::PointerLeave}, tree) || pathListens(path, {Offset::PointerLeaveCapture}, tree);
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

} // namespace

namespace {

/** A capturing node that left the tree behaves as if its capture was released. */
Tag liveCapture(Tag tag, const LoomPointerTree& tree) {
  return tag != 0 && tree.exists(tag) ? tag : 0;
}

} // namespace

void LoomPointerEvents::processPendingCapture(const PointerEvent& event, const Dispatch& dispatch, LoomPointerTree& tree) {
  const auto pending = liveCapture(tree.pendingCapture(event.pointerId), tree);
  const auto active = liveCapture(tree.activeCapture(event.pointerId), tree);
  if (pending == 0 && active == 0) {
    tree.setActiveCapture(event.pointerId, 0);
    return;
  }
  if (active != 0 && active != pending && shouldEmit(active, "topLostPointerCapture", tree)) {
    dispatch(active, "topLostPointerCapture", ReactEventPriority::Discrete, retarget(event, active, tree));
  }
  if (pending != 0 && active != pending && shouldEmit(pending, "topGotPointerCapture", tree)) {
    dispatch(pending, "topGotPointerCapture", ReactEventPriority::Discrete, retarget(event, pending, tree));
  }
  tree.setActiveCapture(event.pointerId, pending);
}

void LoomPointerEvents::handleHover(const PointerEvent& event, Tag target, const Dispatch& dispatch, const LoomPointerTree& tree) {
  Hover previous;
  if (const auto found = hovers_.find(event.pointerId); found != hovers_.end()) {
    previous = std::move(found->second);
  }
  Hover current;
  if (target != 0) {
    current.target = target;
    current.path = pathOf(target, tree);
  }
  const bool sameTarget = previous.target != 0 && current.target != 0 && previous.target == current.target;

  const auto anyListens = [&](const Hover& hover, std::initializer_list<Offset> offsets) {
    return pathListens(hover.path, offsets, tree);
  };

  // Out
  if (!sameTarget && anyListens(previous, {Offset::PointerOut, Offset::PointerOutCapture}) && previous.target != 0 &&
      tree.exists(previous.target)) {
    dispatch(previous.target, "topPointerOut", ReactEventPriority::Discrete, event);
  }

  // The paths run from the target to the root; compare them from the root down.
  size_t common = 0;
  while (common < previous.path.size() && common < current.path.size() &&
         previous.path[previous.path.size() - 1 - common] == current.path[current.path.size() - 1 - common]) {
    ++common;
  }
  // The nodes below the common ancestor, from the root down.
  std::vector<Tag> leaving;
  for (size_t index = previous.path.size() - common; index-- > 0;) {
    if (tree.exists(previous.path[index])) leaving.push_back(previous.path[index]);
  }
  std::vector<Tag> entering;
  for (size_t index = current.path.size() - common; index-- > 0;) {
    entering.push_back(current.path[index]);
  }

  // Leaving: from the target to the root, to the nodes that listen or sit below one that listens in the capturing phase.
  bool parentLeaveCapture = false;
  std::vector<Tag> emitLeave;
  for (const auto tag : leaving) {
    const bool capturing = tree.listens(tag, Offset::PointerLeaveCapture);
    if (parentLeaveCapture || capturing || tree.listens(tag, Offset::PointerLeave)) {
      emitLeave.push_back(tag);
    }
    parentLeaveCapture = parentLeaveCapture || capturing;
  }
  for (auto it = emitLeave.rbegin(); it != emitLeave.rend(); ++it) {
    dispatch(*it, "topPointerLeave", ReactEventPriority::Discrete, event);
  }

  // Over
  if (!sameTarget && anyListens(current, {Offset::PointerOver, Offset::PointerOverCapture}) && current.target != 0) {
    dispatch(current.target, "topPointerOver", ReactEventPriority::Discrete, event);
  }

  // Entering: from the root to the target.
  bool parentEnterCapture = false;
  for (const auto tag : entering) {
    const bool capturing = tree.listens(tag, Offset::PointerEnterCapture);
    if (parentEnterCapture || capturing || tree.listens(tag, Offset::PointerEnter)) {
      dispatch(tag, "topPointerEnter", ReactEventPriority::Discrete, event);
    }
    parentEnterCapture = parentEnterCapture || capturing;
  }

  if (target != 0) {
    hovers_[event.pointerId] = std::move(current);
  } else {
    hovers_.erase(event.pointerId);
  }
}

void LoomPointerEvents::intercept(
    Tag target,
    const std::string& type,
    ReactEventPriority priority,
    const PointerEvent& event,
    const Dispatch& dispatch,
    LoomPointerTree& tree) {
  processPendingCapture(event, dispatch, tree);

  PointerEvent pointerEvent(event);
  const auto override = liveCapture(tree.pendingCapture(pointerEvent.pointerId), tree);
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
    tree.pointerMoved(pointerEvent.pointerId, pointerEvent.buttons);
  } else if (type == "topPointerMove") {
    if (const auto found = activePointers_.find(pointerEvent.pointerId); found != activePointers_.end()) {
      found->second.event = pointerEvent;
      tree.pointerMoved(pointerEvent.pointerId, pointerEvent.buttons);
    }
  }

  if (type == "topPointerLeave") {
    // The pointer left the surface: not forwarded, but run through the hover tracking with no target.
    handleHover(pointerEvent, 0, dispatch, tree);
  } else {
    handleHover(pointerEvent, target, dispatch, tree);
    if (shouldEmit(target, type, tree)) {
      dispatch(target, type, priority, pointerEvent);
    }
    const auto active = activePointers_.find(pointerEvent.pointerId);
    if (type == "topPointerCancel" ||
        (type == "topPointerUp" && active != activePointers_.end() && active->second.shouldLeaveWhenReleased)) {
      handleHover(pointerEvent, 0, dispatch, tree);
    }
  }

  // Implicit release of the capture.
  if (override != 0 && (type == "topPointerUp" || type == "topPointerCancel")) {
    tree.releasePending(pointerEvent.pointerId, override);
    processPendingCapture(pointerEvent, dispatch, tree);
  }
  if (type == "topPointerUp" || type == "topPointerCancel") {
    activePointers_.erase(pointerEvent.pointerId);
    tree.pointerEnded(pointerEvent.pointerId);
  }
}

} // namespace facebook::react
