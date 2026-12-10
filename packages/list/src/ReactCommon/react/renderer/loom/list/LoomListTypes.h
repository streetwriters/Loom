/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// LoomList core types. Platform-free: nothing here knows about the renderer, Yoga or a host.
// Spec: .local/loom-list-v2-plan.md (rows) and .local/loom-list-plan.md (layout, sections 5, 9 and 18).

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace facebook::react::loom_list {

/** An interned item key. JS keeps the string-to-ID map; 0 is "no key". */
using Key = uint64_t;
constexpr Key kNoKey = 0;
/** The placeholder a list holds while a row from another list is dragged over it. */
constexpr Key kForeignKey = ~Key(0);
constexpr int kMaxLanes = 8;

enum class LayoutKind : uint8_t { List, Grid, Masonry };
enum class Align : uint8_t { Start, Center, End };

/** Row flags, as JS sends them with each item. */
enum RowFlag : uint8_t {
  /** The row spans every column (headers, footers, `getItemSpan === 'full'`). Ends a grid segment, levels masonry lanes. */
  FullSpan = 1,
  /** The row sticks to the viewport start while its section is in view. */
  Sticky = 2,
  /** The row cannot be lifted (`isItemDraggable` returned false). */
  NoDrag = 4,
  /** A lifted row cannot be moved onto or past it (`isItemDroppable` returned false). */
  NoDrop = 8,
};

/** What JS says about one item in a splice. */
struct RowInfo {
  Key key{kNoKey};
  uint32_t type{0};
  uint8_t flags{0};
};

/** One data change relative to the store's current keys. */
struct Splice {
  uint32_t start{0};
  uint32_t deleteCount{0};
  std::vector<RowInfo> inserted;
};

/** Everything the core keeps per key. Sizes survive scrolling away, so scrolling back never re-estimates. */
struct Record {
  uint32_t type{0};
  uint8_t flags{0};
  bool measured{false};
  /** Main-axis size, valid when `measured`. */
  float size{0};
  /** The cross-axis width `size` was measured at. A different width makes it an estimate again. */
  float sizeWidth{0};
  /** The advance this row contributes to the running sums (size or estimate, scaled and with the gap). */
  float counted{0};
  /** Sticky placement for grid and masonry: the lane the row was first placed in, -1 when never. */
  int16_t lane{-1};
};

/**
 * Measures a row as the core places it: the controller binds a cell for `key`, lays it out at `width`
 * and writes its main-axis size. `mustFill` is true for a row that intersects the viewport: it is always measured.
 * False means the row cannot be shown yet (no free cell, no fields, a values-mode cell waiting for JS); the core
 * places it at its estimate as pending and asks again on the next plan.
 */
using Measurer = std::function<bool(Key key, float width, bool mustFill, float& size)>;

/** A row the core wants attached, with its geometry in content space. */
struct Placement {
  Key key{kNoKey};
  uint32_t index{0};
  /** Main-axis start in content coordinates. */
  float start{0};
  /** Cross-axis start (padding, and the column offset for grid and masonry). */
  float cross{0};
  /** Cross-axis size the row is measured and laid out at. */
  float width{0};
  /** Main-axis size. */
  float size{0};
  uint8_t flags{0};
  /** The row could not be measured yet: its slot is blank at its estimate. */
  bool pending{false};

  bool sameGeometry(const Placement& o) const {
    return start == o.start && cross == o.cross && width == o.width && size == o.size;
  }
};

/** Maps the host's native offset `x` to the reported (virtual) offset, plan 5.6. */
struct OffsetMap {
  /** At and above `x0` the map is `x + bias`; below it, `x * (x0 + bias) / x0`. */
  double x0{0};
  double bias{0};
  double toReported(double x) const {
    if (x >= x0 || x0 <= 0) {
      return x + bias;
    }
    return x * (x0 + bias) / x0;
  }
  double toNative(double reported) const {
    if (x0 <= 0 || reported >= x0 + bias) {
      return reported - bias;
    }
    const double scale = (x0 + bias) / x0;
    return scale > 0 ? reported / scale : reported;
  }
  bool operator==(const OffsetMap& o) const {
    return x0 == o.x0 && bias == o.bias;
  }
};

/** The sticky row for the frame: the host translates it by the scroll every frame. */
struct StickyInfo {
  bool present{false};
  Key key{kNoKey};
  uint32_t index{0};
  /** Where the row would sit in flow, clamped to at most the viewport start when it is far above the window. */
  float flowStart{0};
  float size{0};
  /** The next sticky row's flow start, or +inf. */
  float nextStart{std::numeric_limits<float>::infinity()};
};

struct Viewable {
  std::vector<Key> entered;
  std::vector<Key> left;
};

/** What `plan` returns: the diff against the previous frame, ready to apply as one mount batch. */
struct Frame {
  /** Rows entering the placed range, in index order. */
  std::vector<Placement> attach;
  /** Rows that stay but whose geometry changed. */
  std::vector<Placement> move;
  /** Rows leaving the placed range. */
  std::vector<Key> detach;
  /** The native offset to set in this batch (a jump, an edge correction), or NaN. Applied last. */
  double setOffset{std::numeric_limits<double>::quiet_NaN()};
  /** The content size on the main axis (estimated total, plan 5.5). */
  float contentSize{0};
  OffsetMap map;
  StickyInfo sticky;
  /** The frame is a jump: the old rows are detached in the same batch that attaches the destination. */
  bool jump{false};
  /** Rows of the frame that could not be measured (pending): the controller steps again. */
  uint32_t pendingRows{0};
  /** Of those, rows that intersect the viewport. */
  uint32_t pendingVisible{0};
  /** An edge correction: add this to the host's current offset, in the same batch as the moved rows. */
  double shift{0};
  bool startReached{false};
  bool endReached{false};
  Viewable viewable;
  /** The reported (virtual) offset of the frame's scroll position. */
  double reportedOffset{0};
  /** Per-frame work counters for the bounded-work tests. */
  uint32_t rowsPlaced{0};
  uint32_t rowsTrimmed{0};

  bool empty() const {
    return attach.empty() && move.empty() && detach.empty() && !hasOffset();
  }
  bool hasOffset() const {
    return !std::isnan(setOffset);
  }
};

struct Config {
  LayoutKind kind{LayoutKind::List};
  int columns{1};
  float columnGap{0};
  /** Gap between rows (lines in a grid) on the main axis. */
  float gap{0};
  float padStart{0};
  float padEnd{0};
  float padCrossStart{0};
  /** The x-axis start padding under right-to-left (`padStart` or `padCrossStart` are left-to-right). */
  float padStartRtl{0};
  float padCrossEnd{0};
  float estimated{64};
  bool alignAtEnd{false};
  /** Prepare zone, in viewports. */
  float backZone{0.25f};
  float minLead{0.5f};
  float maxLead{3.0f};
  float hysteresis{0.25f};
  /** Threshold, in viewports, for start and end reached events. */
  float startThreshold{1.0f};
  float endThreshold{1.0f};
  /** `maintainScrollAtEnd`: follow appends while within this many viewports of the end; <0 keeps the position. */
  float maintainThreshold{-1.0f};
  /** `viewabilityConfig`: 0 any visible pixel, 1 the item's share (`itemVisiblePercentThreshold`), 2 the viewport's. */
  int viewabilityMode{0};
  /** Percent the item's (or the viewport's) visible part must reach; a fully visible item is always viewable. */
  float viewabilityThreshold{0};
};

/** Input of one planning step. */
struct PlanInput {
  /** The native offset on the main axis, in content coordinates. */
  double scroll{0};
  /** Pixels per second, signed. */
  double velocity{0};
  /** Viewport size on the main and cross axes. */
  float viewport{0};
  float cross{0};
  /** How long a frame takes, in seconds, for the lead calculation. */
  float frameSeconds{1.0f / 60.0f};
  /** Work out the viewable set too (the controller asks at most every 100 ms). */
  bool wantViewable{false};
};

}  // namespace facebook::react::loom_list
