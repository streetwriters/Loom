/* Copyright (c) Meta Platforms, Inc. and its affiliates. */

#include "../binding/LoomBinding.h"

#if LOOM_RENDERER

namespace facebook::react {

LoomBinding::MeasureValues LoomBinding::measureValues(
    const std::string& method,
    Tag tag,
    Tag relativeTag,
    bool hasValidRelativeTarget) {
  MeasureValues result;
  const auto owner = rendererOwning(tag);
  if (owner == nullptr || owner->componentRoles(tag).isRawText()) {
    return result;
  }
  LoomRenderer::Metrics metrics;
  // `measureLayout` is Fabric's DOM measureLayout: layout offsets only, without transforms or the scroll offsets of
  // the ScrollViews in between.
  const bool layoutOnly = method == "measureLayout";
  const bool measured =
      hasValidRelativeTarget && owner->metricsRelativeTo(tag, relativeTag, metrics, !layoutOnly, !layoutOnly);
  if (layoutOnly) {
    result.ok = measured;
    result.values[0] = metrics.x;
    result.values[1] = metrics.y;
    result.values[2] = metrics.width;
    result.values[3] = metrics.height;
    return result;
  }
  LoomRenderer::Metrics pageMetrics;
  const bool hasPage = windowMetrics(tag, pageMetrics, true, method == "measureInWindow");
  if (method == "measureInWindow") {
    result.values[0] = hasPage ? pageMetrics.x : 0;
    result.values[1] = hasPage ? pageMetrics.y : 0;
    result.values[2] = hasPage ? pageMetrics.width : 0;
    result.values[3] = hasPage ? pageMetrics.height : 0;
    return result;
  }
  LoomRenderer::Metrics localMetrics;
  const bool hasLocal = parentMetrics(tag, localMetrics);
  result.values[0] = hasLocal ? localMetrics.x : 0;
  result.values[1] = hasLocal ? localMetrics.y : 0;
  result.values[2] = measured ? metrics.width : 0;
  result.values[3] = measured ? metrics.height : 0;
  result.values[4] = hasPage ? pageMetrics.x : 0;
  result.values[5] = hasPage ? pageMetrics.y : 0;
  return result;
}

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
