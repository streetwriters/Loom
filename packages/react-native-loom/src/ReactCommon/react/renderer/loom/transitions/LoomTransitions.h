/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <folly/dynamic.h>

#include <react/renderer/loom/core/LoomFunction.h>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <react/loom/Loom.h>
#include <react/loom/LoomMount.h>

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
    LoomFunction<void(SurfaceId, loom::MountBatch)> applyBatch;
    LoomFunction<void(const std::vector<std::pair<Tag, loom::Props>>&)> applyPaint;
    LoomFunction<bool(SurfaceId)> isSurfaceActive;
    /** Writes a text node's props natively (a relayout of its text); false when the node is gone. */
    LoomFunction<bool(SurfaceId, Tag, loom::Props)> applyText;
  };

  /** A view's frame in a batch: the view, its mounted parent and the frame. */
  struct FrameOp {
    Tag tag{0};
    Tag parentTag{0};
    loom::ViewFrame frame{};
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
    LoomFunction<void()> onEnd;
  };

  /** Reads the config JavaScript passes; false when it is not an object. */
  static bool parseNext(const folly::dynamic& config, NextAnimation& out);
  /** The next commit that creates, lays out or removes views animates as `next` says. */
  static void armNext(NextAnimation next);

  /** The `transition` style of a batch (called while `used()`). */
  void processBatch(SurfaceId surfaceId, loom::MountBatch& batch, const loom::MountGeometry& geometry);

  /** The animation `armNext` armed, applied to the batch that creates, lays out or removes views (called while armed). */
  void applyNextBatch(SurfaceId surfaceId, loom::MountBatch& batch, const loom::MountGeometry& geometry);

  /** Whether a removed view stays mounted until its delete animation has run: every batch then goes through `aroundHeld`. */
  static bool holdsViews();
  /** Fits a batch to the parents that still have held views: React's child indices do not count those. */
  void aroundHeld(loom::MountBatch& batch);

  /** Whether `armNext`'s animation still moves a text somewhere: later commits then go through `continueTexts`. */
  static bool followsTexts();
  /** A commit while it does: a moving text it published again keeps its size on screen, and goes on toward its content. */
  void continueTexts(SurfaceId surfaceId, loom::MountBatch& batch, const loom::MountGeometry& geometry);

  /**
   * A paragraph's `color` changes from `from` to `to` under `transition` (`Api::onTextPatch`): returns
   * the color to commit now (the one on screen) and writes the following frames through `applyText`, or nothing
   * when the change applies at once.
   */
  std::optional<loom::PropValue> textColor(
      SurfaceId surfaceId,
      Tag tag,
      const loom::PropValue& from,
      const loom::PropValue& to,
      const loom::PropValue& transition);

 private:
  struct Config;
  struct PropAnimation;
  struct ViewState;
  struct Surface;
  struct TextAnimation;
  struct Moved;

  void dropInactiveSurfaces(SurfaceId surfaceId);

  bool applyNext(SurfaceId surfaceId, loom::MountBatch& batch, const loom::MountGeometry& geometry, double now);

  bool follow(
      Surface& surface,
      loom::MountBatch& batch,
      std::vector<Moved>& moved,
      const std::vector<std::pair<Tag, Config>>& triggers,
      const loom::MountGeometry& geometry,
      double now);
  /** Text sizes this commit changed under a `transition` start to move; those moving keep the size on screen. */
  static bool resizeTexts(
      Surface& surface,
      loom::MountBatch& batch,
      const loom::MountGeometry& geometry,
      const std::unordered_set<Tag>& fresh,
      double now);
  static void stopFollowing(Surface& surface, Tag tag, loom::MountBatch& batch, const loom::MountGeometry& geometry);
  static bool stepFrame(ViewState& state, loom::MountBatch& batch, double now);
  static bool stepText(Tag tag, ViewState& state, loom::MountBatch& batch, double now);
  void countFollowingTexts();
  void frame();
  void ensureRunning();

  Host host_;
  std::mutex mutex_;
  std::unordered_map<SurfaceId, Surface> surfaces_;
  std::unordered_map<Tag, TextAnimation> texts_;
  /** The callbacks waiting for animations to end. */
  struct PendingEnd {
    double at;
    LoomFunction<void()> run;
  };
  std::vector<PendingEnd> pendingEnds_;
  /** Removals held until a delete animation has run: `SurfaceId`, the batch to mount, and when. */
  struct HeldRemoval {
    SurfaceId surface;
    loom::MountBatch batch;
    double at;
  };
  std::vector<HeldRemoval> heldRemovals_;
  /**
   * The root of a held removal: still in `parent` natively, after `before` of the children React has there. Entries of
   * one parent are in native order.
   */
  struct HeldView {
    Tag parent;
    Tag tag;
    size_t before;
  };
  std::vector<HeldView> heldViews_;
  void hold(Tag parent, Tag tag, size_t index);
  size_t nativeIndex(Tag parent, size_t index, bool insert);
  void placeHeld(HeldRemoval& removal);
  std::vector<HeldRemoval> releaseHeldInDeleted(const loom::MountBatch& batch);
  void mapIndices(loom::MountBatch& batch);
  void applyRemovals(std::vector<HeldRemoval>& removals);
  loom::Subscription subscription_;
  bool running_{false};
  int followingTexts_{0};
};

/** The transitions engine of `host`'s runtime, shared by LayoutAnimation (core) and the `transition` style. */
std::shared_ptr<LoomTransitions> loomTransitionsOf(const loom::MountHost& host);

} // namespace facebook::react
