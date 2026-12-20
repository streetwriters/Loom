/* Copyright (c) Meta Platforms, Inc. and its affiliates. */

#include "../binding/LoomBinding.h"

#if LOOM_RENDERER

namespace facebook::react {

bool LoomBinding::parentMetrics(
    Tag tag,
    LoomRenderer::Metrics& out) {
  auto liveRenderer = rendererOwning(tag);
  if (liveRenderer == nullptr) {
    return false;
  }
  // The node's own layout origin in its parent, as Fabric's `measure` reports it: neither the node's transform nor
  // the parent's scroll position moves it.
  return liveRenderer->metricsRelativeTo(tag, liveRenderer->parentOf(tag), out, false, false);
}

bool LoomBinding::windowMetrics(
    Tag tag,
    LoomRenderer::Metrics& out,
    bool includeTransform,
    bool includeViewportOffset) {
  auto liveRenderer = rendererOwning(tag);
  if (liveRenderer == nullptr ||
      !liveRenderer->metricsRelativeTo(tag, 0, out, includeTransform)) {
    return false;
  }
  // On Android, the direct Yoga tree does not always have the mounted
  // ScrollView as a layout ancestor (for example, when list cells are hosted
  // by a separate scroll-content view). Use the host view's live root-relative
  // origin for window/responder measurements so native scrolling is reflected.
  if (const auto liveLocation = liveRenderer->viewLocationInSurface(tag)) {
    out.x = liveLocation->first;
    out.y = liveLocation->second;
  }
  // The surface itself sits at the window offset the host last reported; `measure` leaves it out, as Fabric's does.
  if (includeViewportOffset) {
    const auto constraints = constraintsFor(liveRenderer->surfaceId());
    out.x += constraints.viewportOffsetX;
    out.y += constraints.viewportOffsetY;
  }
  return true;
}

} // namespace facebook::react

#endif // LOOM_RENDERER
