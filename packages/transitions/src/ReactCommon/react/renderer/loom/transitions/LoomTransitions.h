/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <folly/dynamic.h>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <react/renderer/loom/mounting/LoomLayoutAnimations.h>
#include <react/renderer/loom/mounting/LoomMountBatch.h>

namespace facebook::react {

/**
 * The `transition` style: a view whose props carry one animates its changed `opacity`, `backgroundColor`,
 * `borderRadius`, `transform` and layout frame from the value on screen to the committed one, natively.
 *
 * `processBatch` sees each mount batch before the platform applies it (where the renderer commits): for an animated
 * key it writes the value on screen into the batch instead of the new one and starts an animation. The display link
 * then writes each frame on the UI thread: paint through the host's direct props (`applyPaint`), frames as an
 * animation-frame batch (`applyBatch`). Views without `transition` whose frame changes in the same batch and that
 * are siblings of the animating view or of one of its ancestors (the views its size change pushes) follow it with
 * its timing, from their frame on screen. A surface that never sends `transition` pays one key lookup per batch.
 */
class LoomTransitions : public std::enable_shared_from_this<LoomTransitions> {
 public:
  struct Host {
    std::function<void(SurfaceId, LoomMountBatch)> applyBatch;
    std::function<void(const std::vector<std::pair<Tag, LoomProps>>&)> applyPaint;
    std::function<bool(SurfaceId)> isSurfaceActive;
    /** Writes a text node's props natively (a relayout of its text); false when the node is gone. */
    std::function<bool(SurfaceId, Tag, LoomProps)> applyText;
  };

  explicit LoomTransitions(Host host);
  ~LoomTransitions();

  /** True once any props carried `transition` (registered the key). */
  static bool used();

  /**
   * `LayoutAnimation.configureNext`: the part of a config (`create`, `update` or `delete`), with its timing.
   * `type` is spring, linear, easeInEaseOut, easeIn, easeOut or keyboard; `property` is opacity, scaleX, scaleY or
   * scaleXY.
   */
  struct NextPart {
    bool present{false};
    std::string type{"easeInEaseOut"};
    std::string property{"opacity"};
    double duration{0.3};
    double delay{0};
    double springDamping{0.5};
  };
  struct NextAnimation {
    NextPart create;
    NextPart update;
    NextPart remove;
    /** Runs (on any thread) once everything it started has ended, or at once when nothing started. */
    std::function<void()> onEnd;
  };

  /** Reads the config JavaScript passes; false when it is not an object. */
  static bool parseNext(const folly::dynamic& config, NextAnimation& out);
  /** The next commit that creates, lays out or removes views animates as `next` says. */
  static void armNext(NextAnimation next);

  void processBatch(SurfaceId surfaceId, LoomMountBatch& batch, const LoomLayoutAnimationGeometry& geometry);

  /**
   * A paragraph's `color` changes from `from` to `to` under `transition` (`LoomRenderer::textTransition`): returns
   * the color to commit now (the one on screen) and writes the following frames through `applyText`, or nothing
   * when the change applies at once.
   */
  std::optional<LoomValue>
  textColor(SurfaceId surfaceId, Tag tag, const LoomValue& from, const LoomValue& to, const LoomValue& transition);

 private:
  struct Config;
  struct PropAnimation;
  struct ViewState;
  struct Surface;
  struct TextAnimation;

  bool applyNext(SurfaceId surfaceId, LoomMountBatch& batch, const LoomLayoutAnimationGeometry& geometry, double now);

  bool follow(
      Surface& surface,
      std::vector<std::pair<DirectLayoutOperation*, std::optional<DirectLayoutOperation>>>& moved,
      const std::vector<std::pair<Tag, Config>>& triggers,
      const LoomLayoutAnimationGeometry& geometry,
      double now);
  static bool stepFrame(ViewState& state, LoomMountBatch& batch, double now);
  void frame();
  void ensureRunning();

  Host host_;
  std::mutex mutex_;
  std::unordered_map<SurfaceId, Surface> surfaces_;
  std::unordered_map<Tag, TextAnimation> texts_;
  /** The callbacks waiting for animations to end. */
  struct PendingEnd {
    double at;
    std::function<void()> run;
  };
  std::vector<PendingEnd> pendingEnds_;
  /** Removals held until a delete animation has run: `SurfaceId`, the batch to mount, and when. */
  struct HeldRemoval {
    SurfaceId surface;
    LoomMountBatch batch;
    double at;
  };
  std::vector<HeldRemoval> heldRemovals_;
  uint64_t subscription_{0};
};

} // namespace facebook::react
