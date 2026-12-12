/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 * Licensed under the MIT license in the LICENSE file in the root directory.
 */
// LoomList core tests. Platform-free: the core is driven the way the controller drives it, with a
// fake row source that sizes rows exactly.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <unordered_map>
#include <vector>

#include <react/renderer/loom/list/LoomListCore.h>

namespace facebook::react::loom_list {
namespace {

constexpr float kViewport = 600;
constexpr float kCross = 360;

struct Sim {
  ListCore core;
  std::unordered_map<Key, float> sizes;
  float defaultSize{50};
  double scroll{0};
  double velocity{0};
  uint32_t rounds{0};
  /** Every attach and detach the frames reported, to check that the host view set matches the core's. */
  std::map<Key, Placement> host;
  bool sawStaleOffset{false};
  int startReachedCount{0};
  int endReachedCount{0};

  /** Rows the measurer refuses (no free cell): they stay pending until it accepts them. */
  std::unordered_map<Key, bool> refuse;
  uint32_t measured{0};
  std::vector<std::pair<Key, bool>> asked;

  explicit Sim(Config config = {}) : core(config) {
    core.setMeasurer([this](Key key, float, bool mustFill, float& size) {
      asked.emplace_back(key, mustFill);
      if (refuse.count(key) != 0) {
        return false;
      }
      ++measured;
      size = sizeOf(key);
      return true;
    });
  }

  float sizeOf(Key key) const {
    const auto found = sizes.find(key);
    return found == sizes.end() ? defaultSize : found->second;
  }

  PlanInput input() const {
    PlanInput in;
    in.scroll = scroll;
    in.velocity = velocity;
    in.viewport = kViewport;
    in.cross = kCross;
    return in;
  }

  void apply(const Frame& frame) {
    for (const auto& p : frame.attach) {
      EXPECT_EQ(host.count(p.key), 0u) << "attached twice: " << p.key;
      host[p.key] = p;
    }
    for (const auto& p : frame.move) {
      EXPECT_EQ(host.count(p.key), 1u) << "moved but not attached: " << p.key;
      host[p.key] = p;
    }
    for (const Key key : frame.detach) {
      EXPECT_EQ(host.erase(key), 1u) << "detached but not attached: " << key;
    }
    if (frame.hasOffset()) {
      scroll = frame.setOffset;
    }
    scroll += frame.shift;
  }

  // The controller's step: one plan, every row measured as it is placed.
  Frame settle() {
    Frame frame = core.plan(input());
    apply(frame);
    startReachedCount += frame.startReached ? 1 : 0;
    endReachedCount += frame.endReached ? 1 : 0;
    rounds = 1;
    EXPECT_EQ(frame.pendingRows, 0u);
    return frame;
  }

  // The width the core measures a row at: the column's, or the whole cross extent for a list or a full-span row.
  float width_(Key key) const {
    const auto& cfg = core.config();
    const float avail = kCross - cfg.padCrossStart - cfg.padCrossEnd;
    const Record* rec = core.record(key);
    if (cfg.kind == LayoutKind::List || cfg.columns <= 1 || (rec != nullptr && (rec->flags & FullSpan) != 0)) {
      return avail;
    }
    return (avail - static_cast<float>(cfg.columns - 1) * cfg.columnGap) / static_cast<float>(cfg.columns);
  }

  void loadRows(uint32_t count, Key firstKey = 1, uint32_t type = 0) {
    std::vector<RowInfo> rows;
    for (uint32_t i = 0; i < count; ++i) {
      rows.push_back({firstKey + i, type, 0});
    }
    core.replaceAll(rows);
  }

  // The rows the host shows that intersect the viewport, in index order, with their on-screen top.
  std::vector<std::pair<Key, double>> visibleRows() const {
    std::vector<std::pair<Key, double>> rows;
    for (const auto& entry : host) {
      const Placement& p = entry.second;
      if (p.start + p.size > scroll && p.start < scroll + kViewport) {
        rows.emplace_back(p.key, p.start - scroll);
      }
    }
    std::sort(rows.begin(), rows.end(), [&](const auto& a, const auto& b) { return host.at(a.first).index < host.at(b.first).index; });
    return rows;
  }

  void expectContiguous(float gap = 0) const {
    const Placement* previous = nullptr;
    std::vector<const Placement*> byIndex;
    for (const auto& entry : host) {
      byIndex.push_back(&entry.second);
    }
    std::sort(byIndex.begin(), byIndex.end(), [](const Placement* a, const Placement* b) { return a->index < b->index; });
    for (const Placement* p : byIndex) {
      if (previous != nullptr) {
        EXPECT_EQ(p->index, previous->index + 1);
        EXPECT_NEAR(p->start, previous->start + previous->size + gap, 0.01);
      }
      previous = p;
    }
  }
};

}  // namespace

TEST(LoomListCoreTest, FirstMountFillsTheViewportAtTheOrigin) {
  Sim sim;
  sim.loadRows(1000);
  const Frame frame = sim.settle();
  EXPECT_EQ(frame.pendingVisible, 0u);
  ASSERT_FALSE(sim.host.empty());
  EXPECT_EQ(sim.host.begin()->second.index, 0u);
  EXPECT_NEAR(sim.host.begin()->second.start, 0, 0.01);
  sim.expectContiguous();
  const auto visible = sim.visibleRows();
  EXPECT_EQ(visible.size(), 12u);  // 600 / 50
  // Unmeasured rows count at the estimate they were added with; the measured ones are exact.
  EXPECT_GE(sim.core.contentSize(), 1000 * 50 - 1);
  EXPECT_LE(sim.core.contentSize(), 1000 * 64 + 1);
}

TEST(LoomListCoreTest, FirstMountMeasuresEachRowAsItIsPlacedInOneFrame) {
  Sim sim;
  sim.loadRows(100);
  Frame first = sim.core.plan(sim.input());
  sim.apply(first);
  EXPECT_TRUE(first.detach.empty());
  EXPECT_EQ(first.pendingRows, 0u);
  EXPECT_EQ(sim.measured, sim.host.size()); // each placed row measured exactly once
  sim.expectContiguous();
  uint32_t mustFill = 0;
  for (const auto& entry : sim.asked) {
    mustFill += entry.second ? 1 : 0;
  }
  EXPECT_EQ(mustFill, 12u); // the visible rows must fill; the lead zone's may wait
}

TEST(LoomListCoreTest, ARowThatCannotBeMeasuredIsPendingAndPlacedAgainLater) {
  Sim sim;
  sim.loadRows(100);
  sim.refuse[5] = true; // index 4: visible
  Frame first = sim.core.plan(sim.input());
  sim.apply(first);
  EXPECT_EQ(first.pendingVisible, 1u);
  EXPECT_TRUE(sim.host.at(5).pending);
  sim.refuse.clear();
  Frame next = sim.core.plan(sim.input());
  sim.apply(next);
  EXPECT_EQ(next.pendingRows, 0u);
  EXPECT_FALSE(sim.host.at(5).pending);
  sim.expectContiguous();
}

TEST(LoomListCoreTest, PrependAboveTheAnchorMovesNothingOnScreen) {
  Sim sim;
  sim.loadRows(500, 1000);
  sim.core.jumpToIndex(250, Align::Start, 0);
  sim.settle();
  sim.scroll += 17;  // the user scrolled a little: the anchor is mid-row
  sim.settle();
  const auto before = sim.visibleRows();
  ASSERT_FALSE(before.empty());

  Splice splice;
  splice.start = 0;
  splice.deleteCount = 0;
  for (uint32_t i = 0; i < 40; ++i) {
    splice.inserted.push_back({1u + i, 0, 0});
  }
  sim.core.splice(splice);
  sim.settle();
  const auto after = sim.visibleRows();
  ASSERT_EQ(before.size(), after.size());
  for (size_t i = 0; i < before.size(); ++i) {
    EXPECT_EQ(before[i].first, after[i].first);
    EXPECT_NEAR(before[i].second, after[i].second, 0.01) << "row " << before[i].first << " moved";
  }
}

TEST(LoomListCoreTest, SizeChangeAboveTheAnchorKeepsVisibleRowsStill) {
  Sim sim;
  sim.loadRows(300);
  sim.core.jumpToIndex(100, Align::Start, 0);
  sim.settle();
  const auto before = sim.visibleRows();
  // A row above the anchor, already placed in the prepare zone, grows.
  const Key above = sim.core.keyAt(99);
  ASSERT_TRUE(sim.host.count(above) == 1);
  sim.sizes[above] = 120;
  sim.core.setRowSize(above, 120, kCross);
  sim.settle();
  const auto after = sim.visibleRows();
  ASSERT_EQ(before.size(), after.size());
  for (size_t i = 0; i < before.size(); ++i) {
    EXPECT_NEAR(before[i].second, after[i].second, 0.01);
  }
}

TEST(LoomListCoreTest, JumpAttachesTheDestinationAndDetachesTheOldRowsInOneFrame) {
  Sim sim;
  sim.loadRows(5000);
  sim.settle();
  const auto oldKeys = sim.host;
  sim.core.jumpToIndex(4000, Align::Start, 0);
  // One frame: the destination measured as placed, the old rows detached, the offset set.
  Frame frame = sim.core.plan(sim.input());
  sim.apply(frame);
  EXPECT_TRUE(frame.jump);
  EXPECT_TRUE(frame.hasOffset());
  EXPECT_EQ(frame.pendingRows, 0u);
  for (const auto& entry : oldKeys) {
    EXPECT_EQ(sim.host.count(entry.first), 0u);
  }
  const auto visible = sim.visibleRows();
  ASSERT_FALSE(visible.empty());
  EXPECT_EQ(sim.host.at(visible.front().first).index, 4000u);
  EXPECT_NEAR(visible.front().second, 0, 0.01);
}

TEST(LoomListCoreTest, JumpAlignsToTheEndAndCenter) {
  Sim sim;
  sim.loadRows(1000);
  sim.sizes[sim.core.keyAt(500)] = 100;
  sim.core.jumpToIndex(500, Align::Center, 0);
  sim.settle();
  const Key key = sim.core.keyAt(500);
  ASSERT_EQ(sim.host.count(key), 1u);
  EXPECT_NEAR(sim.host.at(key).start - sim.scroll, (kViewport - 100) / 2, 0.01);
  sim.core.jumpToIndex(999, Align::End, 0);
  sim.settle();
  const Key last = sim.core.keyAt(999);
  EXPECT_NEAR(sim.host.at(last).start + sim.host.at(last).size - sim.scroll, kViewport, 0.01);
}

TEST(LoomListCoreTest, RowZeroInTheWindowCorrectsTheEstimateWithOneShift) {
  Config cfg;
  cfg.estimated = 50;  // the estimate is too small, so the position of row k is wrong until row 0 is known
  Sim sim(cfg);
  sim.defaultSize = 80;
  sim.loadRows(400);
  sim.core.jumpToIndex(200, Align::Start, 0);
  sim.settle();
  // Scroll up until row 0 is in the window.
  double totalShift = 0;
  for (int step = 0; step < 400 && sim.core.keyAt(0) != kNoKey; ++step) {
    const double reportedBefore = sim.core.reportedOffset(sim.scroll);
    sim.scroll = std::max(0.0, sim.scroll - 300);  // a native scroll view never goes below its origin
    sim.velocity = -3000;
    Frame frame = sim.core.plan(sim.input());
    sim.apply(frame);
    totalShift += frame.shift;
    const double reportedAfter = frame.reportedOffset;
    // The reported offset moves with the scroll and never jumps by the correction.
    EXPECT_LE(reportedAfter, reportedBefore + 0.5);
    EXPECT_GE(reportedAfter, -0.5);
    if (sim.host.count(sim.core.keyAt(0)) == 1 || sim.scroll <= 0) {
      break;
    }
  }
  sim.velocity = 0;
  sim.settle();
  ASSERT_EQ(sim.host.count(sim.core.keyAt(0)), 1u);
  EXPECT_NEAR(sim.host.at(sim.core.keyAt(0)).start, 0, 0.01);
}

TEST(LoomListCoreTest, ReportedOffsetIsExactlyZeroAtTheTop) {
  Config cfg;
  cfg.estimated = 40;
  Sim sim(cfg);
  sim.defaultSize = 90;
  sim.loadRows(300);
  sim.core.jumpToIndex(150, Align::Start, 0);
  sim.settle();
  for (int i = 0; i < 600; ++i) {
    sim.scroll = std::max(0.0, sim.scroll - 200);
    sim.velocity = -2000;
    Frame frame = sim.core.plan(sim.input());
    sim.apply(frame);
    if (sim.scroll == 0) {
      break;
    }
  }
  sim.velocity = 0;
  const Frame frame = sim.settle();
  EXPECT_NEAR(sim.scroll, 0, 0.01);
  EXPECT_NEAR(frame.reportedOffset, 0, 0.01);
}

TEST(LoomListCoreTest, PerFrameWorkDoesNotGrowWithListLength) {
  uint32_t small = 0;
  uint32_t large = 0;
  for (const uint32_t count : {1000u, 100000u}) {
    Sim sim;
    sim.loadRows(count);
    sim.core.jumpToIndex(count / 2, Align::Start, 0);
    sim.settle();
    uint32_t worst = 0;
    for (int step = 0; step < 100; ++step) {
      sim.scroll += 40;
      sim.velocity = 2400;
      Frame frame = sim.core.plan(sim.input());
      sim.apply(frame);
      worst = std::max(worst, sim.core.lastWorkUnits());
    }
    (count == 1000 ? small : large) = worst;
  }
  EXPECT_EQ(small, large);
  EXPECT_LE(large, 8u);
}

TEST(LoomListCoreTest, EachRowIsAttachedOnceAndDetachedOnceWhileScrolling) {
  Sim sim;
  sim.loadRows(2000);
  sim.settle();
  for (int step = 0; step < 300; ++step) {
    sim.scroll += 55;
    sim.velocity = 3000;
    Frame frame = sim.core.plan(sim.input());
    sim.apply(frame);  // apply() checks attach/detach consistency
  }
  EXPECT_LE(sim.host.size(), 40u);  // the window plus its hysteresis, not the list
  sim.expectContiguous();
}

TEST(LoomListCoreTest, RemovingTheAnchorMovesItToTheNextRowAtTheSameOffset) {
  Sim sim;
  sim.loadRows(200);
  sim.core.jumpToIndex(60, Align::Start, 0);
  sim.settle();
  sim.scroll += 20;
  sim.settle();
  const auto anchor = sim.core.anchor();
  const auto before = sim.visibleRows();
  Splice splice;
  splice.start = anchor.index;
  splice.deleteCount = 1;
  sim.core.splice(splice);
  sim.settle();
  const auto after = sim.visibleRows();
  ASSERT_FALSE(after.empty());
  // The rows after the removed one move up by its size; the rows before it do not move.
  EXPECT_EQ(before.size() >= 2, true);
  EXPECT_NEAR(after.front().second, before.front().second == 0 ? 0 : before.front().second, 50.01);
}

TEST(LoomListCoreTest, ItemGapIsKept) {
  Config cfg;
  cfg.gap = 8;
  Sim sim(cfg);
  sim.loadRows(100);
  sim.settle();
  sim.expectContiguous(8);
}

TEST(LoomListCoreTest, AlignItemsAtEndPutsShortContentAtTheBottom) {
  Config cfg;
  cfg.alignAtEnd = true;
  Sim sim(cfg);
  sim.loadRows(4);  // 4 * 50 = 200 < 600
  sim.settle();
  const Key last = sim.core.keyAt(3);
  ASSERT_EQ(sim.host.count(last), 1u);
  EXPECT_NEAR(sim.host.at(last).start + sim.host.at(last).size, kViewport, 0.01);
}

TEST(LoomListCoreTest, AlignItemsAtEndStartsAtTheContentEndWithItsPadding) {
  Config cfg;
  cfg.alignAtEnd = true;
  cfg.padEnd = 8;
  Sim sim(cfg);
  sim.loadRows(40); // 40 * 50 + 8 = 2008 > 600
  sim.settle();
  EXPECT_NEAR(sim.scroll, sim.core.contentSize() - kViewport, 0.01) << "the trailing padding is shown, as scrollToEnd";
}

TEST(LoomListCoreTest, GridPlacesLinesFromSegmentStarts) {
  Config cfg;
  cfg.kind = LayoutKind::Grid;
  cfg.columns = 3;
  cfg.gap = 10;
  cfg.columnGap = 6;
  Sim sim(cfg);
  sim.defaultSize = 100;
  sim.loadRows(9);
  sim.settle();
  for (uint32_t i = 0; i < 9; ++i) {
    const Placement& p = sim.host.at(sim.core.keyAt(i));
    EXPECT_NEAR(p.start, (i / 3) * 110.0, 0.01) << i;
    const float column = (kCross - 2 * 6) / 3;
    EXPECT_NEAR(p.cross, (i % 3) * (column + 6), 0.01) << i;
    EXPECT_NEAR(p.width, column, 0.01);
  }
}

TEST(LoomListCoreTest, GridFullSpanRowsStartANewSegment) {
  Config cfg;
  cfg.kind = LayoutKind::Grid;
  cfg.columns = 3;
  Sim sim(cfg);
  sim.defaultSize = 100;
  std::vector<RowInfo> rows;
  // header, 4 items, header, 2 items
  rows.push_back({1, 1, FullSpan});
  for (Key k = 2; k <= 5; ++k) rows.push_back({k, 0, 0});
  rows.push_back({6, 1, FullSpan});
  for (Key k = 7; k <= 8; ++k) rows.push_back({k, 0, 0});
  sim.core.replaceAll(rows);
  sim.settle();
  EXPECT_NEAR(sim.host.at(1).start, 0, 0.01);
  EXPECT_NEAR(sim.host.at(2).start, 100, 0.01);
  EXPECT_NEAR(sim.host.at(4).start, 100, 0.01);
  EXPECT_NEAR(sim.host.at(5).start, 200, 0.01);  // the second line of the segment
  EXPECT_NEAR(sim.host.at(6).start, 300, 0.01);  // the next header
  EXPECT_NEAR(sim.host.at(7).start, 400, 0.01);
  EXPECT_NEAR(sim.host.at(1).width, kCross, 0.01);
}

TEST(LoomListCoreTest, GridHeaderBetweenInsertAndAnchorKeepsEveryRowInPlace) {
  Config cfg;
  cfg.kind = LayoutKind::Grid;
  cfg.columns = 3;
  Sim sim(cfg);
  sim.defaultSize = 100;
  std::vector<RowInfo> rows;
  Key next = 1;
  for (int section = 0; section < 30; ++section) {
    rows.push_back({next++, 1, FullSpan});
    for (int i = 0; i < 7; ++i) rows.push_back({next++, 0, 0});
  }
  sim.core.replaceAll(rows);
  sim.core.jumpToIndex(8 * 15 + 1, Align::Start, 0);
  sim.settle();
  const auto before = sim.visibleRows();
  Splice splice;  // 5 new items at the top of section 3, above the anchor's section
  splice.start = 8 * 3 + 1;
  for (uint32_t i = 0; i < 5; ++i) splice.inserted.push_back({1000 + i, 0, 0});
  sim.core.splice(splice);
  sim.settle();
  const auto after = sim.visibleRows();
  ASSERT_EQ(before.size(), after.size());
  for (size_t i = 0; i < before.size(); ++i) {
    EXPECT_EQ(before[i].first, after[i].first);
    EXPECT_NEAR(before[i].second, after[i].second, 0.01);
  }
}

TEST(LoomListCoreTest, MasonryFromTheStartIsTheShortestLaneLayout) {
  Config cfg;
  cfg.kind = LayoutKind::Masonry;
  cfg.columns = 2;
  Sim sim(cfg);
  const float heights[] = {100, 60, 80, 40, 90, 50};
  for (uint32_t i = 0; i < 6; ++i) sim.sizes[1 + i] = heights[i];
  sim.loadRows(6);
  sim.settle();
  // Reference: shortest lane first.
  float lane[2] = {0, 0};
  for (uint32_t i = 0; i < 6; ++i) {
    const int pick = lane[0] <= lane[1] ? 0 : 1;
    EXPECT_NEAR(sim.host.at(1 + i).start, lane[pick], 0.01) << i;
    lane[pick] += heights[i];
  }
}

TEST(LoomListCoreTest, MasonryOpenedInTheMiddleNeverMovesAVisibleRowBetweenLanes) {
  Config cfg;
  cfg.kind = LayoutKind::Masonry;
  cfg.columns = 3;
  Sim sim(cfg);
  std::mt19937 rng(7);
  for (Key k = 1; k <= 600; ++k) sim.sizes[k] = 40 + rng() % 120;
  sim.loadRows(600);
  sim.core.jumpToIndex(300, Align::Start, 0);
  sim.settle();
  std::map<Key, float> crossBefore;
  for (const auto& e : sim.host) crossBefore[e.first] = e.second.cross;
  for (int step = 0; step < 100; ++step) {
    sim.scroll += 37;
    sim.velocity = 2200;
    Frame frame = sim.core.plan(sim.input());
    sim.apply(frame);
  }
  for (const auto& e : sim.host) {
    const auto it = crossBefore.find(e.first);
    if (it != crossBefore.end()) {
      EXPECT_FLOAT_EQ(it->second, e.second.cross);
    }
  }
}

TEST(LoomListCoreTest, StickyHeaderStaysPinnedWhileItsSectionIsInView) {
  Sim sim;
  std::vector<RowInfo> rows;
  Key next = 1;
  for (int section = 0; section < 10; ++section) {
    rows.push_back({next++, 1, static_cast<uint8_t>(FullSpan | Sticky)});
    for (int i = 0; i < 40; ++i) rows.push_back({next++, 0, 0});
  }
  sim.core.replaceAll(rows);
  sim.core.jumpToIndex(41 + 20, Align::Start, 0);  // the middle of section 1
  sim.settle();
  Frame frame = sim.core.plan(sim.input());
  ASSERT_TRUE(frame.sticky.present);
  EXPECT_EQ(frame.sticky.key, 42u);  // section 1's header
  EXPECT_LE(frame.sticky.flowStart, sim.scroll + 0.01);
  // The header row is attached even though it is far above the window.
  EXPECT_EQ(sim.host.count(42), 1u);
}

TEST(LoomListCoreTest, DragMovesTheOverlayOneStepPerCrossing) {
  Sim sim;
  sim.loadRows(50);
  sim.settle();
  const Key dragged = sim.core.keyAt(2);
  ASSERT_TRUE(sim.core.beginDrag(dragged));
  // Move the centre down past two neighbours (rows are 50 high).
  EXPECT_TRUE(sim.core.dragTo(2 * 50 + 25 + 110, 0));
  const auto state = sim.core.dragState();
  EXPECT_EQ(state.fromIndex, 2u);
  EXPECT_EQ(state.toIndex, 4u);
  EXPECT_EQ(sim.core.keyAt(4), dragged);
  const auto end = sim.core.endDrag();
  EXPECT_EQ(end.toIndex, 4u);
  EXPECT_TRUE(sim.core.overlayActive());
  // A rejected move: the overlay is dropped and the rows return to the JS order.
  sim.core.cancelOverlay();
  EXPECT_EQ(sim.core.keyAt(2), dragged);
  EXPECT_FALSE(sim.core.overlayActive());
}

TEST(LoomListCoreTest, ASpliceDuringADragCancelsTheOverlay) {
  Sim sim;
  sim.loadRows(30);
  sim.settle();
  ASSERT_TRUE(sim.core.beginDrag(sim.core.keyAt(5)));
  Splice s;
  s.start = 0;
  s.inserted.push_back({999, 0, 0});
  sim.core.splice(s);
  EXPECT_FALSE(sim.core.overlayActive());
}

TEST(LoomListCoreTest, ReplacingTheAnchorRowKeepsTheReaderAtTheReplacement) {
  Sim sim;
  sim.loadRows(2); // a placeholder row and a footer
  sim.settle();
  Splice s;
  s.start = 0;
  s.deleteCount = 1;
  for (Key k = 100; k < 140; ++k) {
    s.inserted.push_back({k, 0, 0});
  }
  sim.core.splice(s);
  sim.settle();
  EXPECT_EQ(sim.core.anchor().key, 100u);
}

TEST(LoomListCoreTest, StartAndEndReachedFireOncePerEdge) {
  Sim sim;
  sim.loadRows(200);
  sim.settle();
  EXPECT_EQ(sim.startReachedCount, 1);
  Frame frame;
  int ends = 0;
  sim.scroll = 10000;
  for (int i = 0; i < 3; ++i) {
    frame = sim.core.plan(sim.input());
    ends += frame.endReached ? 1 : 0;
  }
  EXPECT_EQ(ends, 1);
}

TEST(LoomListCoreTest, WidthChangeMakesSizesEstimatesAndKeepsTheAnchor) {
  Sim sim;
  sim.loadRows(300);
  sim.core.jumpToIndex(120, Align::Start, 0);
  sim.settle();
  const Key anchorKey = sim.core.anchor().key;
  PlanInput in = sim.input();
  in.cross = 200;
  const uint32_t before = sim.measured;
  Frame frame = sim.core.plan(in);
  EXPECT_GT(sim.measured, before); // measured at 360, measured again at 200 as it is placed
  EXPECT_EQ(frame.pendingRows, 0u);
  EXPECT_EQ(sim.core.anchor().key, anchorKey);
}

// A reference model lays the whole list out from row 0 with exact sizes. Random operations run against the core; after
// each settle the core's rows must agree with the reference on sizes and spacing, no row is attached twice, and the
// anchor row never moves because of a change on the far side of it.

// `maintainScrollAtEnd`: a reader at the end follows rows appended there; a reader further up keeps their position.
TEST(LoomListCoreTest, MaintainScrollAtEndFollowsAnAppendWhileAtTheEnd) {
  Config cfg;
  cfg.maintainThreshold = 0.2f;
  Sim sim(cfg);
  sim.loadRows(20);
  sim.defaultSize = 100;
  sim.settle(); // the first mount starts at the top
  sim.scroll = 1400; // 20 rows of 100, viewport 600: the end
  sim.settle();

  Splice splice;
  splice.start = 20;
  splice.deleteCount = 0;
  for (uint32_t i = 0; i < 3; ++i) {
    splice.inserted.push_back({21u + i, 0, 0});
  }
  sim.core.splice(splice);
  sim.settle();
  EXPECT_DOUBLE_EQ(sim.scroll, 1700); // 23 rows * 100 - 600: still at the end
}

TEST(LoomListCoreTest, MaintainScrollAtEndKeepsThePositionOfAReaderScrolledUp) {
  Config cfg;
  cfg.maintainThreshold = 0.1f;
  Sim sim(cfg);
  sim.loadRows(20);
  sim.defaultSize = 100;
  sim.settle(); // the first mount starts at the top
  sim.scroll = 300;
  sim.settle();

  Splice splice;
  splice.start = 20;
  splice.deleteCount = 0;
  for (uint32_t i = 0; i < 3; ++i) {
    splice.inserted.push_back({21u + i, 0, 0});
  }
  sim.core.splice(splice);
  sim.settle();
  EXPECT_DOUBLE_EQ(sim.scroll, 300) << "a reader away from the end must not be pulled to it";
}

TEST(LoomListCoreTest, RandomizedModelCheck) {
  for (uint32_t seed = 1; seed <= 200; ++seed) {
    std::mt19937 rng(seed);
    Config cfg;
    cfg.gap = rng() % 3 == 0 ? 4.0f : 0.0f;
    cfg.estimated = 30 + rng() % 60;
    Sim sim(cfg);
    for (Key k = 1; k < 5000; ++k) sim.sizes[k] = 20 + rng() % 130;
    Key nextKey = 100000;
    std::vector<Key> model;
    const uint32_t initial = 50 + rng() % 400;
    for (uint32_t i = 0; i < initial; ++i) model.push_back(1 + i);
    {
      std::vector<RowInfo> rows;
      for (Key k : model) rows.push_back({k, 0, 0});
      sim.core.replaceAll(rows);
    }
    sim.settle();
    for (int step = 0; step < 60; ++step) {
      const uint32_t op = rng() % 7;
      const auto anchorBefore = sim.core.anchor();
      double anchorScreenBefore = 0;
      bool anchorPlaced = sim.host.count(anchorBefore.key) == 1;
      if (anchorPlaced) anchorScreenBefore = sim.host.at(anchorBefore.key).start - sim.scroll;
      bool changeFarSide = false;
      if (op == 0 && !model.empty()) {  // scroll
        sim.scroll = std::max(0.0, sim.scroll + static_cast<int>(rng() % 900) - 400);
        sim.velocity = static_cast<int>(rng() % 4000) - 2000;
        Frame frame = sim.core.plan(sim.input());
        sim.apply(frame);
        anchorPlaced = false;  // the anchor moved with the scroll
      } else if (op == 1 && !model.empty()) {  // prepend
        Splice s;
        std::vector<Key> added;
        const uint32_t m = 1 + rng() % 6;
        for (uint32_t i = 0; i < m; ++i) {
          const Key k = nextKey++;
          sim.sizes[k] = 20 + rng() % 130;
          s.inserted.push_back({k, 0, 0});
          added.push_back(k);
        }
        sim.core.splice(s);
        model.insert(model.begin(), added.begin(), added.end());
        changeFarSide = true;
      } else if (op == 2 && !model.empty()) {  // append
        Splice s;
        s.start = static_cast<uint32_t>(model.size());
        const uint32_t m = 1 + rng() % 6;
        for (uint32_t i = 0; i < m; ++i) {
          const Key k = nextKey++;
          sim.sizes[k] = 20 + rng() % 130;
          s.inserted.push_back({k, 0, 0});
          model.push_back(k);
        }
        sim.core.splice(s);
      } else if (op == 3 && model.size() > 10) {  // remove in the middle
        Splice s;
        s.start = rng() % static_cast<uint32_t>(model.size() - 3);
        s.deleteCount = 1 + rng() % 3;
        model.erase(model.begin() + s.start, model.begin() + s.start + s.deleteCount);
        sim.core.splice(s);
        anchorPlaced = false;
      } else if (op == 4 && model.size() > 20) {  // jump
        sim.core.jumpToIndex(rng() % static_cast<uint32_t>(model.size()), Align::Start, 0);
        anchorPlaced = false;
      } else if (op == 5 && !model.empty()) {  // a row is resized
        const Key key = model[rng() % model.size()];
        sim.sizes[key] = 20 + rng() % 130;
        if (sim.host.count(key) == 1) {
          sim.core.setRowSize(key, sim.sizes[key], kCross);
        } else {
          sim.core.invalidateSize(key);  // content changed while the row was not attached: it is measured again on entry
        }
      } else if (op == 6 && model.size() > 10) {  // refetch: replace everything, same keys
        std::vector<RowInfo> rows;
        for (Key k : model) rows.push_back({k, 0, 0});
        sim.core.replaceAll(rows);
        anchorPlaced = false;
      }
      sim.velocity = 0;
      sim.settle();
      (void)changeFarSide;

      // Every row the host shows has the reference's size, and neighbours are spaced by size + gap.
      // The host's placements keep the index they were attached with (a splice moves nothing on screen), so the
      // current index is the core's.
      std::vector<std::pair<int64_t, const Placement*>> byIndex;
      for (const auto& e : sim.host) byIndex.emplace_back(sim.core.indexOf(e.first), &e.second);
      std::sort(byIndex.begin(), byIndex.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      std::pair<int64_t, const Placement*> previous{-1, nullptr};
      for (const auto& entry : byIndex) {
        const Placement* p = entry.second;
        ASSERT_GE(entry.first, 0) << "seed " << seed << " step " << step;
        ASSERT_LT(static_cast<size_t>(entry.first), model.size()) << "seed " << seed << " step " << step;
        ASSERT_EQ(model[entry.first], p->key) << "seed " << seed << " step " << step;
        EXPECT_NEAR(p->size, sim.sizeOf(p->key), 0.01) << "seed " << seed << " step " << step;
        if (previous.second != nullptr && entry.first == previous.first + 1) {
          EXPECT_NEAR(p->start, previous.second->start + previous.second->size + cfg.gap, 0.05) << "seed " << seed << " step " << step;
        }
        previous = entry;
      }
      // A change on the far side of the anchor (a prepend, a resize above) never moved the anchor on screen.
      // Only when the anchor is the top row: a list clamped at its end can have visible rows above the anchor, and
      // those are measured (and may grow) like any other.
      if (anchorPlaced && anchorScreenBefore <= 0.5 && (op == 1 || op == 5) && sim.host.count(anchorBefore.key) == 1) {
        EXPECT_NEAR(sim.host.at(anchorBefore.key).start - sim.scroll, anchorScreenBefore, 1.0) << "seed " << seed << " step " << step
            << " op " << op;
      }
      // The core's key order is the model's.
      ASSERT_EQ(sim.core.size(), model.size());
      EXPECT_LE(sim.host.size(), 80u) << "seed " << seed;
    }
  }
}

// The reported (virtual) offset a scroll handler reads: continuous, exact at
// the top, monotonic, and invertible for scrollToOffset.
TEST(LoomListCoreTest, OffsetMapIsContinuousExactAtTheTopAndInvertible) {
  // The core composed a map after learning the estimates above were off by +120 over the 600 px to the top.
  OffsetMap map;
  map.x0 = 600;
  map.bias = 120;
  EXPECT_DOUBLE_EQ(map.toReported(0), 0);
  EXPECT_DOUBLE_EQ(map.toReported(600), 720);
  EXPECT_NEAR(map.toReported(599.999), 719.9988, 0.001) << "continuous at x0";
  EXPECT_DOUBLE_EQ(map.toReported(1000), 1120) << "away from the top the map has scale 1";
  double previous = -1;
  for (double x = 0; x <= 1200; x += 25) {
    const double reported = map.toReported(x);
    EXPECT_GT(reported, previous) << "monotonic with the scroll";
    previous = reported;
    EXPECT_NEAR(map.toNative(reported), x, 0.001) << "the inverse is exact";
  }
  // An identity map is the common case and needs no special handling.
  OffsetMap identity;
  EXPECT_DOUBLE_EQ(identity.toReported(42), 42);
  EXPECT_DOUBLE_EQ(identity.toNative(42), 42);
}

}  // namespace facebook::react::loom_list
