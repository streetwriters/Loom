/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <react/renderer/core/ReactPrimitives.h>

#include <folly/dynamic.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace facebook::react {

/**
 * The `paint` prop of a View: a draw list of shapes, gradients and shadows whose numbers and colors may be native
 * values. `LoomPaint` compiles the program once, then evaluates it into a flat float frame (opcodes in LoomPaint.cpp,
 * documented in the design notes) that the platform backends rasterize: a hardware canvas on Android, Metal on iOS.
 * Both platforms read the same frame, so a number or color cannot differ between them.
 *
 * Process-wide, any thread. A view without a program costs nothing.
 */
class LoomPaint {
 public:
  /**
   * The frame's header: `[version, bleedT, bleedR, bleedB, bleedL, aboveStart, total, belowRunStart, belowRunEnd,
   * aboveRunStart, aboveRunEnd, programId]`. Each section has a run of consecutive ops that hold no native value, so
   * they are the same in every frame of the program `programId`: a platform can draw them once and keep the result,
   * and draw the ops before and after the run each frame. An empty run starts and ends at its section's start.
   */
  static constexpr int kHeader = 12;

  enum Op : int {
    kRRect = 1,
    kCircle = 2,
    kOval = 3,
    kLine = 4,
    kArc = 5,
    kPath = 6,
    /** `[x, y, size, weight, align, familyLength, family..., textLength, text...]`, code points as floats, then a style. */
    kText = 7,
    kPush = 10,
    kPop = 11,
    kClipRRect = 12,
  };
  enum TouchPhase : int { kDown = 0, kMove = 1, kUp = 2, kCancel = 3 };
  /** What a shape's handlers are told: a finger went down on it, lifted off it, or tapped it. */
  enum HitKind : int { kPressIn = 0, kPressOut = 1, kPress = 2 };

  static LoomPaint& shared();
  /** True once any program was set. */
  static bool used() {
    return used_.load(std::memory_order_relaxed);
  }

  /** Called with a tag whose frame changed (any thread); the platform marks the view for redraw on the UI thread. */
  using Invalidator = std::function<void(Tag tag)>;
  /** Asks the platform to run its display link until `animating` is false for every tag. */
  using ClockDriver = std::function<void()>;
  /** Starts (true) or stops (false) the platform's motion sensors, which write `LoomPaint::kMotionSignal` channels: they run while a motion channel is read. */
  using MotionHandler = std::function<void(bool on)>;
  /** The numbers a warp effect takes, and the floats `warpFor` writes: `[kind, args..., width, height]`. */
  static constexpr int kWarpArgs = 8;
  static constexpr int kWarpFloats = kWarpArgs + 3;
  /** The signal id of motion channel `n`: gravity x y z (g), rotation rate x y z (rad/s), shake. */
  static constexpr uint32_t kMotionSignal = 0x0F000000u;
  static constexpr uint32_t kMotionChannels = 7;
  /** Renders `frame` offscreen into an image file and completes with its uri (or an error message). */
  using ExportHandler = std::function<void(
      std::vector<float> frame,
      int width,
      int height,
      double scale,
      std::string format,
      double quality,
      std::function<void(bool ok, std::string uriOrError)> done)>;
  static void setInvalidator(Invalidator invalidator);
  static void setClockDriver(ClockDriver driver);
  static void setMotionHandler(MotionHandler handler);
  /** Called (UI thread) with the handler ids of the shapes a touch pressed, innermost first, and the view-local point. */
  using HitHandler = std::function<void(Tag tag, int kind, std::vector<int> ids, double x, double y)>;
  static void setHitHandler(HitHandler handler);
  /** JavaScript: the first reader starts the sensors, the last one stops them. */
  static void motion(bool on);
  static void setExportHandler(ExportHandler handler);

  // The renderer (worker thread).
  /** The view's `paint` prop, or null to remove it. Throws `std::invalid_argument` for a malformed program. */
  void setProgram(Tag tag, const folly::dynamic& program);
  /** Compiles (or finds) `program`; the handle goes to `setProgram(Tag, handle)` for every view that paints the same. */
  std::shared_ptr<const void> compileProgram(const folly::dynamic& program);
  void setProgram(Tag tag, const std::shared_ptr<const void>& compiled);
  void removeProgram(Tag tag);
  /** The view's laid-out size in points. */
  void setSize(Tag tag, double width, double height);
  void dropTag(Tag tag);
  /** True when the view has shapes to draw (a `warp` alone does not count). */
  bool has(Tag tag) const;
  bool hasWarp(Tag tag) const;

  // The platform (UI thread).
  /**
   * Evaluates `tag`'s program now into `out`; false when `tag` has none. `width` and `height` are the view's size
   * as drawn (points), which can trail the laid-out size while a mount is pending; negative means the laid-out size.
   */
  /** Evaluates `tag`'s warp now into `out` (`kWarpFloats` floats); false when it has none. */
  bool warpFor(Tag tag, double nowSeconds, double width, double height, float* out);
  bool frameFor(Tag tag, double nowSeconds, std::vector<float>& out, double width = -1, double height = -1);
  /**
   * Whether a frame is due now for `tag`: always, unless its program asks for fewer frames per second (`fps`), in which
   * case false until the interval has passed. The platform's frame loop asks once per display frame, and draws if true.
   */
  bool frameDue(Tag tag, double nowSeconds);
  /** True while the program reads the clock, a touch list or a follower: the platform draws every display frame. */
  bool animating(Tag tag) const;
  /** True when the program reads touch values: the platform observes the view's touches and reports them. */
  bool wantsTouch(Tag tag) const;
  /** Every tag that must be drawn each display frame now; the platform's frame loop stops when this is empty. */
  void animatingTags(std::vector<Tag>& out) const;
  /** The platform reports a touch on `tag`, in the view's own coordinates. */
  void touched(Tag tag, TouchPhase phase, double x, double y, double nowSeconds);
  /** A native source channel changed: invalidates the views whose program reads it. */
  void sourceChanged(uint64_t key);

  // JavaScript (any thread).
  /** Evaluates `program` at `width` by `height` with no view (touch idle, source values as they are now). */
  bool evaluate(const folly::dynamic& program, double width, double height, double nowSeconds, std::vector<float>& out);
  void exportImage(
      std::vector<float> frame,
      int width,
      int height,
      double scale,
      std::string format,
      double quality,
      std::function<void(bool ok, std::string uriOrError)> done);

 public:
  struct Program;
  struct Touch;

 private:
  struct State {
    std::shared_ptr<const Program> program;
    double width{0};
    double height{0};
    std::shared_ptr<Touch> touch;
    bool animating{false};
    double clock0{-1};
    double lastNow{0};
    double lastDraw{-1};
    /** The handler ids the finger went down on. */
    std::vector<int> pressed;
  };
  static void pruneTouch(Touch& touch, double now);

  void invalidate(Tag tag);

  static std::atomic<bool> used_;
  mutable std::mutex mutex_;

  /** Programs compiled before, by content: views that paint the same thing share one compiled program. */
  struct CachedProgram {
    folly::dynamic source;
    std::shared_ptr<const Program> program;
  };
  std::mutex programCacheMutex_;
  std::unordered_map<size_t, std::vector<CachedProgram>> programCache_;
  size_t programCacheSize_{0};
  std::shared_ptr<const Program> compiled(const folly::dynamic& source);
  std::unordered_map<Tag, State> states_;
  std::unordered_map<uint64_t, std::vector<Tag>> readers_;
};

} // namespace facebook::react
