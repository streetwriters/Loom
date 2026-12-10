/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// The LoomList core: keyed store, anchor-relative layout (list, grid, masonry), window, virtual offset, jumps, sticky
// rows and the drag overlay. One instance per list, used from one thread (the worker). It knows nothing about views:
// it decides which keys are placed where, and the controller (LoomListController) turns a `Frame` into mount ops.
// Each row is measured as it is placed (`setMeasurer`), so a plan is final: no rounds, no staged jumps.
// Spec: .local/loom-list-v2-plan.md 7.1, .local/loom-list-plan.md 5, 9, 18.

#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "LoomListTypes.h"

namespace facebook::react::loom_list {

class ListCore {
 public:
  explicit ListCore(Config config = {});

  const Config& config() const {
    return cfg_;
  }
  /** Changes the layout settings; the placed rows are laid out again around the same anchor. */
  void setConfig(const Config& config);
  /** The controller's measure-as-placed callback (see `Measurer`). Without one every unmeasured row is pending. */
  void setMeasurer(Measurer measurer) {
    measurer_ = std::move(measurer);
  }

  // ---- Data
  void splice(const Splice& splice);
  /** Replaces all rows (a new data set). The anchor is kept when its key survives, else reset to the start (or end). */
  void replaceAll(const std::vector<RowInfo>& rows);
  uint32_t size() const {
    return static_cast<uint32_t>(keys_.size());
  }
  Key keyAt(uint32_t index) const {
    return index < keys_.size() ? keys_[index] : kNoKey;
  }
  /** -1 when the key is unknown. O(n) once per data version (lazy map). */
  int64_t indexOf(Key key) const;
  const Record* record(Key key) const;
  Record* mutableRecord(Key key);
  /** Updates a row's type and flags (an item whose kind changed). */
  void setRowInfo(const RowInfo& info);

  /**
   * A row's measured main-axis size at cross width `width`, from outside a plan. Returns true when the layout around it
   * changed (the row is placed and its size differs, or it was pending), so the caller should plan again.
   */
  bool setRowSize(Key key, float size, float width);
  /** The row's content changed: its size is unknown again (and the layout around it is re-placed). */
  void invalidateSize(Key key);

  // ---- Viewing
  /** The diff against the previous frame, for the offset in `input`. */
  Frame plan(const PlanInput& input);

  /** The average row advance (estimate + gap): the animated far scroll's window size. */
  float averageAdvance() const;
  /** The average main-axis size of the rows measured so far, or 0 when none (the remembered-size value, plan 9.2). */
  float measuredAverage() const;
  /** Extends the placed window to include `index` (bounded), so a jump's destination rows can be prepared. */
  void ensurePlacedThrough(uint32_t index);
  /**
   * The content offset (host coordinates) that places `index` at `align`, with `offset` extra pixels toward the
   * alignment, among the rows the core has placed. False when the index is not placed.
   */
  bool offsetOfIndex(uint32_t index, Align align, float offset, float viewport, double& out);

  /**
   * A jump: the next plan places and measures the destination and returns it in one frame that detaches the
   * old rows and sets the offset. `offset` is extra pixels toward the alignment.
   */
  void jumpToIndex(uint32_t index, Align align, float offset = 0);
  /** Jumps to the content's end: the last row aligned at the viewport's end with the trailing padding below it. */
  void jumpToEnd();
  void jumpToKey(Key key, Align align, float offset = 0);
  /** The first mount: the anchor and its alignment before anything is placed. */
  void setInitialAnchor(uint32_t index, Align align, float offset = 0);
  bool jumpPending() const {
    return jump_.active;
  }

  struct AnchorInfo {
    Key key{kNoKey};
    uint32_t index{0};
    /** The anchor row's leading edge relative to the viewport's leading edge. */
    float offset{0};
  };
  AnchorInfo anchor() const;
  /** The reported (virtual) offset for a native offset. */
  double reportedOffset(double nativeOffset) const {
    return map_.toReported(nativeOffset);
  }
  /** The native offset a `scrollToOffset(reported)` call needs: the inverse mapping. */
  double nativeOffsetFor(double reported) const {
    return map_.toNative(reported);
  }
  const OffsetMap& offsetMap() const {
    return map_;
  }
  float contentSize() const;
  /** Bench: main-axis pixels of visible rows that could not be measured (the blank area of this frame). */
  float visiblePendingPx(double scroll, float viewport) const;
  /** True when a placed row intersecting [start, end) could not be measured (the animated scroll's readiness). */
  bool anyPendingInRange(double start, double end) const;

  // ---- Drag overlay
  struct DragState {
    Key key{kNoKey};
    uint32_t fromIndex{0};
    uint32_t toIndex{0};
    bool active{false};
    /** The row left its list (it is over another one): its slot is closed, `fromIndex` is where it was. */
    bool floating{false};
    /** A row of another list is over this one: `kForeignKey` holds its place. */
    bool foreign{false};
  };
  /** False when the row cannot be dragged (unknown, or a full-span row). */
  bool beginDrag(Key key);
  /**
   * The dragged row's centre moved to `center` (content coordinates). Moves it one step at a time through the overlay
   * order while the centre crosses a neighbour's midpoint. Returns true when the order changed.
   */
  bool dragTo(double center, double cross);
  /** The lifted row follows the finger on both axes (grid and masonry). */
  bool freeDrag() const {
    return cfg_.kind != LayoutKind::List;
  }
  /** Ends the drag; the overlay stays until the data confirms it (`settleOverlay`) or `cancelOverlay`. */
  DragState endDrag();
  /** Closes the lifted row's slot: it is over another list. */
  bool floatDrag();
  /** The lifted row came back over this list: it takes a slot again and follows `center` and `cross`. */
  bool unfloatDrag(double center, double cross);
  /** A row of another list, `size` long, is over this list at `center` and `cross`: a gap of its size follows it. */
  bool enterForeign(float size, double center, double cross);
  bool foreignActive() const {
    return drag_.active && drag_.foreign;
  }
  bool dragging() const {
    return drag_.active && dragLive_;
  }
  bool overlayActive() const {
    return drag_.active;
  }
  const DragState& dragState() const {
    return drag_;
  }
  /** Drops the overlay: rows return to the JS order. */
  void cancelOverlay();

  // ---- Bookkeeping for tests and the controller
  size_t placedCount() const {
    return placed_.size();
  }
  const std::unordered_map<Key, Placement>& attachedRows() const;
  /** The placement of an attached row, or null. For the controller: content that arrives after its row attached. */
  const Placement* attachedPlacement(Key key) const;
  /** Counts for the bounded-work tests: operations of the last plan. */
  uint32_t lastWorkUnits() const {
    return workUnits_;
  }

 private:
  struct Placed {
    Placement p;
    /** The unit's main-axis extent: the line height in a grid, the size otherwise. */
    float extent{0};
    /** The first index of the unit (the row itself for lists and masonry). */
    uint32_t unitFirst{0};
    /** The column or lane (grid, masonry). */
    int lane{0};
  };

  struct JumpState {
    bool active{false};
    Align align{Align::Start};
    float offset{0};
  };

  struct Attached {
    Placement p;
    uint32_t stamp{0};
  };

  // geometry helpers
  float crossAvailable() const;
  float columnWidth() const;
  float widthFor(uint32_t index) const;
  float crossStartFor(uint32_t index, int lane) const;
  float typeEstimate(uint32_t type) const;
  float estimateOf(const Record& record) const;
 public:
  /** Tests: where the estimated top of the content sits relative to the origin (0 when the estimates above are exact). */
  double debugTopEdge() const { return cAnchor_ - above_; }
 private:
  float advanceOf(const Record& record) const;
  float scale() const;
  bool isFull(uint32_t index) const;
  bool hasFlag(uint32_t index, uint8_t flag) const;
  uint32_t unitFirstOf(uint32_t index) const;
  uint32_t unitLastOf(uint32_t first) const;
  uint32_t nextFullAfter(uint32_t index) const;
  /** The row's size at `width`: its cached size, or measured now through the measurer (`mustFill` for visible rows). */
  float rowSize(uint32_t index, float width, bool mustFill, bool& pending);
  /** Whether a row starting at `start` (forward) or ending at `start` (backward) intersects this plan's viewport. */
  bool inViewport(float start, bool forward) const;
  /** Records a size measured while placing: the running sums take it like `setRowSize`, without re-placing. */
  void applyMeasured(uint32_t index, Record& record, float size, float width);
  /** Applies `pendingShift_` (rows above the anchor changed size): the placed rows and the offset move together. */
  void applyPendingShift(Frame& frame, double& scroll);
  /** Rows placed while they could not be measured are placed again (the measurer may succeed now). */
  void retryPending();

  // sums and averages
  void countRow(uint32_t index, Record& record, bool add);
  void noteMeasured(const Record& record, bool add);
  void retarget(Record& record);

  // placement
  void clearPlaced();
  void placeAnchorUnit();
  bool placeForwardUnit();
  bool placeBackwardUnit();
  void layoutUnit(uint32_t first, uint32_t last, bool forward, bool isAnchor, std::vector<Placed>& out);
  void recomputeFrontiers();
  float forwardFrontier() const;
  float backwardFrontier() const;
  void dropBeyond(uint32_t index);
  void popBackUnit();
  void popFrontUnit();
  uint32_t placedLo() const {
    return placed_.empty() ? 0 : placed_.front().p.index;
  }
  uint32_t placedHi() const {
    return placed_.empty() ? 0 : placed_.back().p.index;
  }
  Placed* placedAt(uint32_t index);
  void shiftPlaced(double delta);
  void advanceAnchor(double scroll);
  void moveAnchorForward();
  void moveAnchorBackward();
  void extendTo(double wantStart, double wantEnd, uint32_t& budget);
  void trimTo(double keepStart, double keepEnd, Frame& frame);
  void fixEdges(Frame& frame, double& scroll);
  void composeMap(double reportedBefore, double scrollAfter);
  void countPending(double scroll, float viewport, Frame& frame) const;
  void computeSticky(double scroll, Frame& frame);
  void computeViewable(double scroll, float viewport, Frame& frame);
  void computeEdgeEvents(double scroll, float viewport, Frame& frame);
  void diffAttached(Frame& frame, const std::vector<Placement>& extra);
  void applyEndInset(float viewport);
  Placement output(const Placed& placed) const;

  // jump
  void beginJumpAt(uint32_t index);
  /** Places the jump's destination around its anchor and returns the offset that shows it at its alignment. */
  double placeJump(const PlanInput& input);

  // store
  void rebuildIndexMap() const;
  void rebuildFlagIndexes();
  void recomputeSums();
  void moveOverlay(uint32_t from, uint32_t to);
  bool dragToPoint(double center, double cross);
  double maxScrollFor(float viewport) const;

  Config cfg_;
  std::vector<Key> keys_;
  std::unordered_map<Key, Record> records_;
  /** Sorted indices of full-span and sticky rows. */
  std::vector<uint32_t> fullIdx_;
  std::vector<uint32_t> stickyIdx_;

  // averages per type
  std::vector<double> typeSum_;
  std::vector<uint32_t> typeCount_;
  double totSum_{0};
  uint32_t totCount_{0};

  // anchor and running sums
  uint32_t anchorIndex_{0};
  Key anchorKey_{kNoKey};
  /** The anchor unit's start in content coordinates. */
  /** Growth of rows measured above the anchor, not yet moved into the content origin: applied as one shift. */
  double pendingShift_{0};
  double cAnchor_{0};
  /** Estimated advance of rows before the anchor, and from the anchor on. */
  double above_{0};
  double below_{0};
  bool anchorValid_{false};

  std::deque<Placed> placed_;
  float fwdEdge_{0};
  float bwdEdge_{0};
  std::array<float, kMaxLanes> fwdLane_{};
  std::array<float, kMaxLanes> bwdLane_{};

  std::unordered_map<Key, Attached> attached_;
  uint32_t stamp_{0};

  OffsetMap map_;
  float insetStart_{0};
  /** A splice added rows at the end since the last plan (`maintainScrollAtEnd` decides whether to follow them). */
  bool appendedAtEnd_{false};
  /** The content size the last plan reported: an append is compared with where the view was before it. */
  double lastPlannedSize_{0};
  float lastViewport_{0};
  float lastCross_{-1};

  JumpState jump_;
  double lastScroll_{0};

  // events
  bool startFired_{false};
  bool endFired_{false};
  std::unordered_set<Key> visible_;

  // drag overlay: `keys_` holds the displayed order, `base_` the JS order while an overlay is active
  DragState drag_;
  bool dragLive_{false};
  std::vector<Key> base_;

  mutable std::unordered_map<Key, uint32_t> indexMap_;
  mutable bool indexDirty_{true};

  /** Where a pinned sticky row that is outside the window sits in the layout, so it is not re-placed every frame. */
  Key stickyHomeKey_{kNoKey};
  float stickyHomeStart_{0};

  uint32_t workUnits_{0};
  std::vector<Placed> unitScratch_;

  Measurer measurer_;
  /** The scroll offset and viewport of the plan in progress: which rows must be measured (`inViewport`). */
  double planScroll_{0};
  float planViewport_{0};
};

}  // namespace facebook::react::loom_list
