/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomBinding.h"

#include <react/renderer/loom/binding/LoomEventManager.h>

namespace facebook::react {

namespace {

using Offset = ViewEvents::Offset;

const char* propName(Offset offset) {
  switch (offset) {
    case Offset::PointerEnter: return "onPointerEnter";
    case Offset::PointerEnterCapture: return "onPointerEnterCapture";
    case Offset::PointerLeave: return "onPointerLeave";
    case Offset::PointerLeaveCapture: return "onPointerLeaveCapture";
    case Offset::PointerMove: return "onPointerMove";
    case Offset::PointerMoveCapture: return "onPointerMoveCapture";
    case Offset::PointerOver: return "onPointerOver";
    case Offset::PointerOverCapture: return "onPointerOverCapture";
    case Offset::PointerOut: return "onPointerOut";
    case Offset::PointerOutCapture: return "onPointerOutCapture";
    case Offset::PointerDown: return "onPointerDown";
    case Offset::PointerDownCapture: return "onPointerDownCapture";
    case Offset::PointerUp: return "onPointerUp";
    case Offset::PointerUpCapture: return "onPointerUpCapture";
    case Offset::Click: return "onClick";
    case Offset::ClickCapture: return "onClickCapture";
    case Offset::GotPointerCapture: return "onGotPointerCapture";
    case Offset::LostPointerCapture: return "onLostPointerCapture";
    default: return nullptr;
  }
}

/** The renderer's tree as the pointer processor reads it, with the capture registries `measure` and the DOM calls share. */
class RendererPointerTree final : public LoomPointerTree {
 public:
  RendererPointerTree(const LoomRenderer& renderer, SurfaceId surfaceId) : renderer_(renderer), surfaceId_(surfaceId) {}

  bool exists(Tag tag) const override {
    return renderer_.propsOf(tag) != nullptr;
  }
  Tag parentOf(Tag tag) const override {
    return renderer_.parentOf(tag);
  }
  bool listens(Tag tag, Offset offset) const override {
    const auto* props = renderer_.propsOf(tag);
    const auto* name = propName(offset);
    if (props == nullptr || name == nullptr) {
      return false;
    }
    const auto* value = props->get(std::string_view(name));
    return value != nullptr && !value->isNull() && value->asBool();
  }
  bool origin(Tag tag, Point& out) const override {
    LoomRenderer::Metrics metrics;
    if (!renderer_.metricsRelativeTo(tag, renderer_.rootTag(), metrics, true, true)) {
      return false;
    }
    out = {metrics.x, metrics.y};
    return true;
  }
  Tag pendingCapture(int pointerId) const override {
    return LoomEventManager::pendingCaptureOf(surfaceId_, pointerId);
  }
  Tag activeCapture(int pointerId) const override {
    return LoomEventManager::activeCaptureOf(surfaceId_, pointerId);
  }
  void setActiveCapture(int pointerId, Tag tag) override {
    LoomEventManager::setActiveCapture(surfaceId_, pointerId, tag);
  }
  void releasePending(int pointerId, Tag tag) override {
    LoomEventManager::releasePendingCapture(surfaceId_, pointerId, tag);
  }
  void pointerMoved(int pointerId, int buttons) override {
    LoomEventManager::notePointerButtons(surfaceId_, pointerId, buttons);
  }
  void pointerEnded(int pointerId) override {
    LoomEventManager::endPointer(surfaceId_, pointerId);
  }

 private:
  const LoomRenderer& renderer_;
  SurfaceId surfaceId_;
};

} // namespace

void LoomBinding::interceptPointerEvent(
    EventTarget* target,
    const std::string& type,
    ReactEventPriority priority,
    const PointerEvent& event,
    const std::function<void(EventTarget*, const std::string&, ReactEventPriority, const EventPayload&)>& toJS) const {
  if (target == nullptr) {
    return;
  }
  const auto surfaceId = target->getSurfaceId();
  const auto renderer = findRenderer(surfaceId);
  if (renderer == nullptr) {
    return;
  }

  struct Pending {
    Tag tag;
    std::string type;
    ReactEventPriority priority;
    PointerEvent event;
  };
  std::vector<Pending> events;
  {
    // As the DOM's tree readers: the layout of every submitted commit, not its mount.
    LoomComputeGateLock gate;
    if (worker_->computesAhead() && !worker_->onUIThread() && worker_->awaitComputed()) {
      gate = worker_->readLock();
    } else {
      worker_->synchronize();
    }
    RendererPointerTree tree(*renderer, surfaceId);
    pointerEvents_.intercept(
        target->getTag(),
        type,
        priority,
        event,
        [&events](Tag tag, const std::string& eventType, ReactEventPriority eventPriority, const PointerEvent& payload) {
          events.push_back({tag, eventType, eventPriority, payload});
        },
        tree);
  }
  // JavaScript runs with the tree unlocked, so a handler can read it.
  for (const auto& pending : events) {
    if (const auto eventTarget = LoomEventManager::targetOf(surfaceId, pending.tag)) {
      toJS(eventTarget.get(), pending.type, pending.priority, pending.event);
    }
  }
}

} // namespace facebook::react
