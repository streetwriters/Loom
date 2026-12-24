/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <atomic>
#include <optional>
#include <string>
#include <unordered_map>

#include <folly/dynamic.h>
#include <react/renderer/loom/props/LoomProps.h>
#include <react/renderer/core/Props.h>
#include <react/renderer/mounting/ShadowTree.h>

namespace facebook::react {

/**
 * The raw props each props clone applied while it was active, keyed by the
 * props object the clone produced (`ConcreteComponentDescriptor::cloneProps`).
 * Loom runs a library's shadow-tree commit with one active to learn which props
 * the commit changed, as the props Loom's renderer understands.
 */
struct LoomRawPropsCapture {
  std::unordered_map<const Props*, folly::dynamic> rawProps;
};

/** Makes `capture` the active capture of this thread for its lifetime. */
class LoomRawPropsCaptureScope {
 public:
  explicit LoomRawPropsCaptureScope(LoomRawPropsCapture& capture);
  ~LoomRawPropsCaptureScope();
  LoomRawPropsCaptureScope(const LoomRawPropsCaptureScope&) = delete;
  LoomRawPropsCaptureScope& operator=(const LoomRawPropsCaptureScope&) = delete;

 private:
  LoomRawPropsCapture* previous_;
};

/**
 * The hook `ShadowTree::commit` consults on Loom builds (ShadowTree.cpp);
 * `installLoomFabricBridge` points it at `LoomBinding::commitOnDemand`.
 */
using LoomShadowTreeCommitInterceptor = std::optional<ShadowTreeCommitStatus> (*)(
    const ShadowTree& shadowTree,
    const ShadowTreeCommitTransaction& transaction);
std::atomic<LoomShadowTreeCommitInterceptor>& loomShadowTreeCommitInterceptor();

/**
 * The hook `ShadowTree::notifyDelegatesOfUpdates` consults on Loom builds;
 * true when Loom handled the update (a layout-animation frame).
 */
using LoomShadowTreeNotifyInterceptor = bool (*)(SurfaceId surfaceId);
std::atomic<LoomShadowTreeNotifyInterceptor>& loomShadowTreeNotifyInterceptor();

/** Installs the Fabric bridge's hooks into the layers below the UI manager. */
void installLoomFabricBridge();

/** `LoomBinding::recordAnimationProps`, for the animation backend. */
void loomRecordAnimationProps(Tag tag, LoomProps props, bool viewApplied);

/** `LoomBinding::recordAnimatedText`, for the animation backend. */
void loomRecordAnimatedText(Tag tag, std::string text, LoomValue prop);

/** `LoomBinding::applyPaintFrame`, for the animation backend. */
void loomApplyPaintFrame(std::vector<std::pair<Tag, LoomProps>> frame);

/** `LoomBinding::flushAnimationFrames`, for the animation backend. */
void loomFlushAnimationFrames();

/**
 * `LoomBinding::stageCommitAnimationProps`, for animation libraries: the props (a props object, as
 * `setNativeProps` takes) an animation has for `tag` at the React commit being built. JS thread.
 * Without the Loom renderer it does nothing.
 */
void loomStageCommitAnimationProps(SurfaceId surfaceId, Tag tag, const folly::dynamic& props);

} // namespace facebook::react
