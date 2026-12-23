/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomBinding.h"
#include <react/renderer/loom/core/LoomFunction.h>

#include <react/renderer/loom/binding/LoomEventManager.h>

namespace facebook::react {

namespace {

using Offset = ViewEvents::Offset;

/** The renderer's tree as the pointer processor reads it, as the renderer keeps it. */
class RendererPointerTree final : public LoomPointerTree {
 public:
  explicit RendererPointerTree(const LoomRenderer& renderer) : renderer_(renderer) {}

  bool exists(Tag tag) const override {
    return renderer_.propsOf(tag) != nullptr;
  }
  Tag parentOf(Tag tag) const override {
    return renderer_.parentOf(tag);
  }
  bool listens(Tag tag, Offset offset) const override {
    return (renderer_.viewEventBitsOf(tag) >> static_cast<size_t>(offset) & 1) != 0;
  }
  bool origin(Tag tag, Point& out) const override {
    LoomRenderer::Metrics metrics;
    if (!renderer_.metricsRelativeTo(tag, renderer_.rootTag(), metrics, true, true)) {
      return false;
    }
    out = {metrics.x, metrics.y};
    return true;
  }

 private:
  const LoomRenderer& renderer_;
};

} // namespace

void LoomBinding::interceptPointerEvent(
    EventTarget* target,
    const std::string& type,
    ReactEventPriority priority,
    const PointerEvent& event,
    const LoomFunction<void(EventTarget*, const std::string&, ReactEventPriority, const EventPayload&)>& toJS) const {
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
    // The last computed layout, as Fabric's processor reads the committed revision: a compute in progress finishes first, no
    // submitted commit is waited for (the event's target is a mounted node, so it is in the computed tree).
    LoomComputeGateLock gate;
    if (worker_->computesAhead() && !worker_->onUIThread()) {
      gate = worker_->readLock();
    } else {
      worker_->synchronize();
    }
    RendererPointerTree tree(*renderer);
    pointerEvents_.intercept(
        surfaceId,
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
