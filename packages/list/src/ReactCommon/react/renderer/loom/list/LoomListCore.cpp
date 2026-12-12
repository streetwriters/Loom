/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomListCore.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace facebook::react::loom_list {
namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr uint32_t kMaxUnitsPerPlan = 2048;
constexpr float kSizeEpsilon = 0.01f;
// A row that ends within this of the viewport's start is not visible, so it is not the anchor (a row whose size is
// still an estimate would otherwise push the visible rows when it is measured).
constexpr double kAnchorEpsilon = 0.5;
constexpr float kWidthEpsilon = 0.5f;

uint32_t clampIndex(uint32_t index, size_t size) {
  return size == 0 ? 0 : std::min<uint32_t>(index, static_cast<uint32_t>(size - 1));
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Construction and configuration

ListCore::ListCore(Config config) : cfg_(config) {
  if (cfg_.kind == LayoutKind::List || cfg_.columns < 1) {
    cfg_.columns = 1;
  }
  cfg_.columns = std::min(cfg_.columns, kMaxLanes);
}

void ListCore::setConfig(const Config& config) {
  cfg_ = config;
  if (cfg_.kind == LayoutKind::List || cfg_.columns < 1) {
    cfg_.columns = 1;
  }
  cfg_.columns = std::min(cfg_.columns, kMaxLanes);
  recomputeSums();
  for (auto& entry : records_) {
    entry.second.lane = -1;
  }
  clearPlaced();
}

float ListCore::scale() const {
  return cfg_.kind == LayoutKind::List ? 1.0f : 1.0f / static_cast<float>(cfg_.columns);
}

float ListCore::crossAvailable() const {
  return std::max(0.0f, lastCross_ - cfg_.padCrossStart - cfg_.padCrossEnd);
}

float ListCore::columnWidth() const {
  const float available = crossAvailable();
  if (cfg_.columns <= 1) {
    return available;
  }
  return std::max(0.0f, (available - cfg_.columnGap * static_cast<float>(cfg_.columns - 1)) / static_cast<float>(cfg_.columns));
}

bool ListCore::hasFlag(uint32_t index, uint8_t flag) const {
  if (index >= keys_.size()) {
    return false;
  }
  const auto found = records_.find(keys_[index]);
  return found != records_.end() && (found->second.flags & flag) != 0;
}

bool ListCore::isFull(uint32_t index) const {
  return std::binary_search(fullIdx_.begin(), fullIdx_.end(), index);
}

float ListCore::widthFor(uint32_t index) const {
  if (cfg_.kind == LayoutKind::List || isFull(index)) {
    return crossAvailable();
  }
  return columnWidth();
}

float ListCore::crossStartFor(uint32_t index, int lane) const {
  if (cfg_.kind == LayoutKind::List || isFull(index) || lane < 0) {
    return cfg_.padCrossStart;
  }
  return cfg_.padCrossStart + static_cast<float>(lane) * (columnWidth() + cfg_.columnGap);
}

float ListCore::typeEstimate(uint32_t type) const {
  if (type < typeCount_.size() && typeCount_[type] > 0) {
    return static_cast<float>(typeSum_[type] / typeCount_[type]);
  }
  if (totCount_ > 0) {
    return static_cast<float>(totSum_ / totCount_);
  }
  return cfg_.estimated;
}

float ListCore::estimateOf(const Record& record) const {
  return record.measured ? record.size : typeEstimate(record.type);
}

float ListCore::advanceOf(const Record& record) const {
  const float lineScale = (record.flags & FullSpan) != 0 ? 1.0f : scale();
  return (estimateOf(record) + cfg_.gap) * lineScale;
}

float ListCore::rowSize(uint32_t index, float width, bool mustFill, bool& pending) {
  const auto found = records_.find(keys_[index]);
  if (found == records_.end()) {
    pending = true;
    return cfg_.estimated;
  }
  Record& record = found->second;
  if (record.measured && std::fabs(record.sizeWidth - width) < kWidthEpsilon) {
    pending = false;
    return record.size;
  }
  float measured = 0;
  if (measurer_ && measurer_(keys_[index], width, mustFill, measured)) {
    applyMeasured(index, record, measured, width);
    pending = false;
    return measured;
  }
  pending = true;
  return estimateOf(record);
}

bool ListCore::inViewport(float start, bool forward) const {
  if (planViewport_ <= 0) {
    return true; // nothing known about the viewport yet (a test plan without one): everything is visible
  }
  return forward ? start < planScroll_ + planViewport_ : start > planScroll_;
}

void ListCore::applyMeasured(uint32_t index, Record& rec, float size, float width) {
  if (rec.measured) {
    noteMeasured(rec, false);
  }
  rec.measured = true;
  rec.size = size;
  rec.sizeWidth = width;
  noteMeasured(rec, true);
  const float counted = advanceOf(rec);
  const float delta = counted - rec.counted;
  rec.counted = counted;
  if (index < anchorIndex_) {
    above_ += delta;
    pendingShift_ += delta; // the rows above grew away from the anchor: one shift keeps the top edge at the origin
  } else {
    below_ += delta;
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Units: the walk places one unit at a time (a row, or a grid line)

uint32_t ListCore::nextFullAfter(uint32_t index) const {
  const auto it = std::upper_bound(fullIdx_.begin(), fullIdx_.end(), index);
  return it == fullIdx_.end() ? static_cast<uint32_t>(keys_.size()) : *it;
}

uint32_t ListCore::unitFirstOf(uint32_t index) const {
  if (cfg_.kind != LayoutKind::Grid || cfg_.columns <= 1 || isFull(index)) {
    return index;
  }
  const auto it = std::lower_bound(fullIdx_.begin(), fullIdx_.end(), index);
  const uint32_t segmentStart = it == fullIdx_.begin() ? 0 : *(it - 1) + 1;
  return segmentStart + ((index - segmentStart) / static_cast<uint32_t>(cfg_.columns)) * static_cast<uint32_t>(cfg_.columns);
}

uint32_t ListCore::unitLastOf(uint32_t first) const {
  if (cfg_.kind != LayoutKind::Grid || cfg_.columns <= 1 || isFull(first)) {
    return first;
  }
  const uint32_t n = static_cast<uint32_t>(keys_.size());
  const uint32_t byColumns = first + static_cast<uint32_t>(cfg_.columns) - 1;
  const uint32_t byFull = nextFullAfter(first) - 1;
  return std::min({byColumns, byFull, n - 1});
}

// ---------------------------------------------------------------------------------------------------------------
// Sums and averages

void ListCore::noteMeasured(const Record& record, bool add) {
  if (record.type >= typeSum_.size()) {
    typeSum_.resize(record.type + 1, 0.0);
    typeCount_.resize(record.type + 1, 0);
  }
  const double sign = add ? 1.0 : -1.0;
  typeSum_[record.type] += sign * record.size;
  totSum_ += sign * record.size;
  if (add) {
    ++typeCount_[record.type];
    ++totCount_;
  } else if (typeCount_[record.type] > 0 && totCount_ > 0) {
    --typeCount_[record.type];
    --totCount_;
  }
}

void ListCore::recomputeSums() {
  above_ = 0;
  below_ = 0;
  for (uint32_t i = 0; i < keys_.size(); ++i) {
    auto& record = records_[keys_[i]];
    record.counted = advanceOf(record);
    if (i < anchorIndex_) {
      above_ += record.counted;
    } else {
      below_ += record.counted;
    }
  }
}

bool ListCore::anyPendingInRange(double start, double end) const {
  for (const auto& row : placed_) {
    if (!row.p.pending) {
      continue;
    }
    const double rowStart = row.p.start + insetStart_;
    if (rowStart + row.p.size > start && rowStart < end) {
      return true;
    }
  }
  return false;
}

float ListCore::visiblePendingPx(double scroll, float viewport) const {
  float blank = 0;
  for (const auto& row : placed_) {
    if (row.p.pending && row.p.start + row.p.size > scroll && row.p.start < scroll + viewport) {
      blank += row.p.size;
    }
  }
  return blank;
}

float ListCore::contentSize() const {
  if (keys_.empty()) {
    return cfg_.padStart + cfg_.padEnd;
  }
  return static_cast<float>(std::max(0.0, cAnchor_ + below_ - cfg_.gap + cfg_.padEnd));
}

// ---------------------------------------------------------------------------------------------------------------
// Store

int64_t ListCore::indexOf(Key key) const {
  if (indexDirty_) {
    rebuildIndexMap();
  }
  const auto found = indexMap_.find(key);
  return found == indexMap_.end() ? -1 : static_cast<int64_t>(found->second);
}

void ListCore::rebuildIndexMap() const {
  indexMap_.clear();
  indexMap_.reserve(keys_.size() * 2);
  for (uint32_t i = 0; i < keys_.size(); ++i) {
    indexMap_[keys_[i]] = i;
  }
  indexDirty_ = false;
}

const Record* ListCore::record(Key key) const {
  const auto found = records_.find(key);
  return found == records_.end() ? nullptr : &found->second;
}

Record* ListCore::mutableRecord(Key key) {
  const auto found = records_.find(key);
  return found == records_.end() ? nullptr : &found->second;
}

void ListCore::rebuildFlagIndexes() {
  fullIdx_.clear();
  stickyIdx_.clear();
  for (uint32_t i = 0; i < keys_.size(); ++i) {
    const auto found = records_.find(keys_[i]);
    if (found == records_.end()) {
      continue;
    }
    if ((found->second.flags & FullSpan) != 0) {
      fullIdx_.push_back(i);
    }
    if ((found->second.flags & Sticky) != 0) {
      stickyIdx_.push_back(i);
    }
  }
}

void ListCore::setRowInfo(const RowInfo& info) {
  auto* rec = mutableRecord(info.key);
  if (rec == nullptr) {
    return;
  }
  const bool flagsChanged = rec->flags != info.flags;
  if (rec->type != info.type && rec->measured) {
    noteMeasured(*rec, false);
    rec->type = info.type;
    noteMeasured(*rec, true);
  } else {
    rec->type = info.type;
  }
  rec->flags = info.flags;
  if (flagsChanged) {
    rebuildFlagIndexes();
    clearPlaced();
  }
}

void ListCore::splice(const Splice& s) {
  if (drag_.active) {
    // A splice during a drag or while the overlay waits for its data: the JS order is the truth.
    cancelOverlay();
  }
  const uint32_t oldCount = static_cast<uint32_t>(keys_.size());
  const uint32_t start = std::min(s.start, oldCount);
  const uint32_t del = std::min(s.deleteCount, oldCount - start);
  const uint32_t ins = static_cast<uint32_t>(s.inserted.size());
  if (del == 0 && ins == 0) {
    return;
  }
  if (ins > 0 && start + del >= oldCount) {
    appendedAtEnd_ = true;
  }
  const uint32_t oldAnchor = anchorIndex_;
  const bool hadAnchor = anchorValid_ && oldCount > 0;

  std::unordered_set<Key> insertedKeys;
  if (del > 0 && ins > 0) {
    insertedKeys.reserve(ins * 2);
    for (const auto& info : s.inserted) {
      insertedKeys.insert(info.key);
    }
  }

  // The removed rows leave the sums; a key that comes back in this splice (a move) keeps its record and size.
  std::unordered_map<Key, Record> moved;
  for (uint32_t j = start; j < start + del; ++j) {
    const Key key = keys_[j];
    auto found = records_.find(key);
    if (found == records_.end()) {
      continue;
    }
    Record& rec = found->second;
    if (hadAnchor) {
      if (j < oldAnchor) {
        above_ -= rec.counted;
        pendingShift_ -= rec.counted;
      } else {
        below_ -= rec.counted;
      }
    }
    if (rec.measured) {
      noteMeasured(rec, false);
    }
    if (!insertedKeys.empty() && insertedKeys.count(key) != 0) {
      moved.emplace(key, std::move(rec));
    }
    records_.erase(found);
  }

  // The new anchor index, decided before the keys change.
  uint32_t newAnchor = oldAnchor;
  bool anchorRemoved = false;
  if (!hadAnchor) {
    newAnchor = 0;
  } else if (oldAnchor >= start + del) {
    newAnchor = oldAnchor + ins - del;
  } else if (oldAnchor >= start) {
    anchorRemoved = true;
    // The anchor key survives when the splice moved it.
    uint32_t position = ins;
    for (uint32_t t = 0; t < ins; ++t) {
      if (s.inserted[t].key == anchorKey_) {
        position = t;
        break;
      }
    }
    // The rows that replaced the anchor start where it was; with none inserted, the next surviving row is at `start`.
    newAnchor = position < ins ? start + position : start;
  }

  keys_.erase(keys_.begin() + start, keys_.begin() + start + del);
  std::vector<Key> insertedKeyList;
  insertedKeyList.reserve(ins);
  for (const auto& info : s.inserted) {
    insertedKeyList.push_back(info.key);
  }
  keys_.insert(keys_.begin() + start, insertedKeyList.begin(), insertedKeyList.end());
  const uint32_t newCount = static_cast<uint32_t>(keys_.size());

  // The new rows join the sums, above or below the anchor.
  const uint32_t resolvedAnchor = newCount == 0 ? 0 : std::min(newAnchor, newCount - 1);
  for (uint32_t t = 0; t < ins; ++t) {
    const auto& info = s.inserted[t];
    Record rec;
    auto reuse = moved.find(info.key);
    if (reuse != moved.end()) {
      rec = std::move(reuse->second);
    }
    rec.type = info.type;
    rec.flags = info.flags;
    if (rec.measured) {
      noteMeasured(rec, true);
    }
    rec.counted = advanceOf(rec);
    const uint32_t index = start + t;
    if (!hadAnchor || index < resolvedAnchor) {
      above_ += rec.counted;
      pendingShift_ += rec.counted;
    } else {
      below_ += rec.counted;
    }
    records_[info.key] = std::move(rec);
  }
  if (!hadAnchor) {
    // Nothing was placed yet: the sums are over rows that are all "from the anchor on".
    above_ = 0;
    below_ = 0;
    for (const Key key : keys_) {
      below_ += records_[key].counted;
    }
  }

  if (newCount == 0) {
    anchorValid_ = false;
    anchorIndex_ = 0;
    anchorKey_ = kNoKey;
    above_ = below_ = 0;
    cAnchor_ = cfg_.padStart;
    placed_.clear();
    indexDirty_ = true;
    rebuildFlagIndexes();
    return;
  }

  // A kept row that becomes the anchor because the old one was removed at the end of the list.
  if (anchorRemoved && resolvedAnchor < start) {
    const Record& prev = records_[keys_[resolvedAnchor]];
    above_ -= prev.counted;
    below_ += prev.counted;
    cAnchor_ -= prev.counted;
  }

  anchorIndex_ = resolvedAnchor;
  anchorKey_ = keys_[anchorIndex_];
  if (!hadAnchor) {
    anchorValid_ = false;
  }
  indexDirty_ = true;
  rebuildFlagIndexes();

  // The placed rows: those between the anchor and the splice keep their positions, the rest are placed again
  // from the cut.
  if (anchorRemoved || !hadAnchor) {
    placed_.clear();
  } else if (start + del <= oldAnchor) {
    while (!placed_.empty() && placed_.front().p.index < start + del) {
      placed_.pop_front();
    }
    const int64_t delta = static_cast<int64_t>(ins) - static_cast<int64_t>(del);
    for (auto& row : placed_) {
      row.p.index = static_cast<uint32_t>(static_cast<int64_t>(row.p.index) + delta);
      row.unitFirst = static_cast<uint32_t>(static_cast<int64_t>(row.unitFirst) + delta);
    }
  } else {
    while (!placed_.empty() && placed_.back().p.index >= start) {
      placed_.pop_back();
    }
  }
  // A grid line that straddles the cut is not whole any more; so is the anchor unit if it changed shape.
  if (!placed_.empty() && cfg_.kind == LayoutKind::Grid) {
    const uint32_t first = placed_.front().p.index;
    if (unitFirstOf(first) != first || unitFirstOf(placed_.back().p.index) != placed_.back().unitFirst) {
      placed_.clear();
    }
  }
  if (placed_.empty()) {
    // Keep `cAnchor_`: the anchor unit takes the place the old one had.
    anchorIndex_ = unitFirstOf(anchorIndex_);
    anchorKey_ = keys_[anchorIndex_];
  } else {
    recomputeFrontiers();
  }
  if (start == 0) {
    startFired_ = false;
  }
  if (start + del >= oldCount) {
    endFired_ = false;
  }
}

void ListCore::replaceAll(const std::vector<RowInfo>& rows) {
  const Key previousAnchor = anchorKey_;
  const bool hadAnchor = anchorValid_ && !keys_.empty();
  Splice all;
  all.start = 0;
  all.deleteCount = static_cast<uint32_t>(keys_.size());
  all.inserted = rows;
  splice(all);
  if (keys_.empty()) {
    return;
  }
  const bool survived = hadAnchor && anchorKey_ == previousAnchor;
  if (!survived) {
    // A new data set: back to the start, or the end for a chat. One jump, so the old rows are never drawn
    // at the new position.
    if (cfg_.alignAtEnd) {
      jumpToEnd();
    } else {
      jumpToIndex(0, Align::Start, cfg_.padStart); // the list's start: its leading padding shows
    }
  }
}

bool ListCore::setRowSize(Key key, float size, float width) {
  auto found = records_.find(key);
  if (found == records_.end()) {
    return false;
  }
  Record& rec = found->second;
  const bool same = rec.measured && std::fabs(rec.size - size) < kSizeEpsilon && std::fabs(rec.sizeWidth - width) < kWidthEpsilon;
  if (same) {
    return false;
  }
  if (rec.measured) {
    noteMeasured(rec, false);
  }
  rec.measured = true;
  rec.size = size;
  rec.sizeWidth = width;
  noteMeasured(rec, true);

  // The row's side of the anchor decides which running sum its size change belongs to. A row that was placed a moment
  // ago and dropped again (a farther row measured first drops the rows beyond it) still counts, or the sums drift.
  const int64_t found_ = indexOf(key);
  if (found_ < 0) {
    return false;
  }
  const uint32_t index = static_cast<uint32_t>(found_);
  Placed* placedRow = nullptr;
  if (!placed_.empty() && index >= placed_.front().p.index && index <= placed_.back().p.index) {
    placedRow = &placed_[index - placed_.front().p.index];
  }
  const float counted = advanceOf(rec);
  const float delta = counted - rec.counted;
  rec.counted = counted;
  if (index < anchorIndex_) {
    above_ += delta;
    // The rows above grow away from the anchor. Moving the anchor (and the offset) by the same amount keeps the top
    // edge at the origin, so the native scroll position always has the content above it that the core has placed.
    pendingShift_ += delta;
  } else {
    below_ += delta;
  }
  if (placedRow == nullptr) {
    return true;
  }
  placedRow->p.size = size;
  placedRow->p.pending = false;
  dropBeyond(index);
  return true;
}

void ListCore::invalidateSize(Key key) {
  auto found = records_.find(key);
  if (found == records_.end() || !found->second.measured) {
    return;
  }
  noteMeasured(found->second, false);
  found->second.measured = false;
  for (auto& row : placed_) {
    if (row.p.key == key) {
      row.p.pending = true;
      dropBeyond(row.p.index);
      break;
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Placement

ListCore::Placed* ListCore::placedAt(uint32_t index) {
  if (placed_.empty()) {
    return nullptr;
  }
  const uint32_t lo = placed_.front().p.index;
  if (index < lo || index > placed_.back().p.index) {
    return nullptr;
  }
  return &placed_[index - lo];
}

void ListCore::clearPlaced() {
  placed_.clear();
  pendingShift_ = 0;
}

float ListCore::forwardFrontier() const {
  if (cfg_.kind != LayoutKind::Masonry) {
    return fwdEdge_;
  }
  float edge = kInf;
  for (int lane = 0; lane < cfg_.columns; ++lane) {
    edge = std::min(edge, fwdLane_[lane]);
  }
  return edge;
}

float ListCore::backwardFrontier() const {
  if (cfg_.kind != LayoutKind::Masonry) {
    return bwdEdge_;
  }
  float edge = -kInf;
  for (int lane = 0; lane < cfg_.columns; ++lane) {
    edge = std::max(edge, bwdLane_[lane]);
  }
  return edge;
}

void ListCore::recomputeFrontiers() {
  if (placed_.empty()) {
    return;
  }
  if (cfg_.kind != LayoutKind::Masonry) {
    fwdEdge_ = placed_.back().p.start + placed_.back().extent;
    bwdEdge_ = placed_.front().p.start;
    return;
  }
  float minStart = kInf;
  fwdLane_.fill(-kInf);
  bwdLane_.fill(kInf);
  for (const auto& row : placed_) {
    const int lane = std::min(row.lane, kMaxLanes - 1);
    fwdLane_[lane] = std::max(fwdLane_[lane], row.p.start + row.extent);
    bwdLane_[lane] = std::min(bwdLane_[lane], row.p.start);
    minStart = std::min(minStart, row.p.start);
  }
  for (int lane = 0; lane < cfg_.columns; ++lane) {
    if (fwdLane_[lane] == -kInf) {
      // A lane with nothing placed starts level with the window's top.
      fwdLane_[lane] = minStart - cfg_.gap;
    }
    if (bwdLane_[lane] == kInf) {
      bwdLane_[lane] = minStart;
    }
  }
}

void ListCore::layoutUnit(uint32_t first, uint32_t last, bool forward, bool isAnchor, std::vector<Placed>& out) {
  out.clear();
  const float gap = cfg_.gap;

  if (cfg_.kind == LayoutKind::List) {
    const uint32_t index = first;
    Placed row;
    const float width = widthFor(index);
    bool pending = false;
    const bool mustFill = isAnchor || (forward ? inViewport(fwdEdge_ + gap, true) : inViewport(bwdEdge_ - gap, false));
    const float size = rowSize(index, width, mustFill, pending);
    row.p.key = keys_[index];
    row.p.index = index;
    row.p.width = width;
    row.p.size = size;
    row.p.cross = cfg_.padCrossStart;
    row.p.pending = pending;
    row.p.flags = records_[row.p.key].flags;
    row.extent = size;
    row.unitFirst = index;
    if (isAnchor) {
      row.p.start = static_cast<float>(cAnchor_);
      fwdEdge_ = row.p.start + size;
      bwdEdge_ = row.p.start;
    } else if (forward) {
      row.p.start = fwdEdge_ + gap;
      fwdEdge_ = row.p.start + size;
    } else {
      row.p.start = bwdEdge_ - gap - size;
      bwdEdge_ = row.p.start;
    }
    out.push_back(row);
    return;
  }

  if (cfg_.kind == LayoutKind::Grid) {
    float extent = 0;
    out.reserve(last - first + 1);
    const bool lineMustFill = isAnchor || (forward ? inViewport(fwdEdge_ + gap, true) : inViewport(bwdEdge_ - gap, false));
    for (uint32_t index = first; index <= last; ++index) {
      Placed row;
      const bool full = isFull(index);
      const float width = widthFor(index);
      bool pending = false;
      const float size = rowSize(index, width, lineMustFill, pending);
      row.p.key = keys_[index];
      row.p.index = index;
      row.p.width = width;
      row.p.size = size;
      row.p.pending = pending;
      row.p.flags = records_[row.p.key].flags;
      row.unitFirst = first;
      row.lane = full ? 0 : static_cast<int>(index - first);
      row.p.cross = crossStartFor(index, full ? -1 : row.lane);
      extent = std::max(extent, size);
      out.push_back(row);
    }
    float lineStart;
    if (isAnchor) {
      lineStart = static_cast<float>(cAnchor_);
      bwdEdge_ = lineStart;
      fwdEdge_ = lineStart + extent;
    } else if (forward) {
      lineStart = fwdEdge_ + gap;
      fwdEdge_ = lineStart + extent;
    } else {
      lineStart = bwdEdge_ - gap - extent;
      bwdEdge_ = lineStart;
    }
    for (auto& row : out) {
      row.p.start = lineStart;
      row.extent = extent;
    }
    return;
  }

  // Masonry: one row per unit, placed into a lane.
  const uint32_t index = first;
  Placed row;
  const bool full = isFull(index);
  const float width = widthFor(index);
  bool pending = false;
  const bool laneMustFill =
      isAnchor || (forward ? inViewport(forwardFrontier() + gap, true) : inViewport(backwardFrontier() - gap, false));
  const float size = rowSize(index, width, laneMustFill, pending);
  Record& rec = records_[keys_[index]];
  row.p.key = keys_[index];
  row.p.index = index;
  row.p.width = width;
  row.p.size = size;
  row.p.pending = pending;
  row.p.flags = rec.flags;
  row.extent = size;
  row.unitFirst = index;
  const int columns = cfg_.columns;
  if (isAnchor) {
    const int lane = full ? 0 : (rec.lane >= 0 && rec.lane < columns ? rec.lane : 0);
    row.lane = lane;
    row.p.start = static_cast<float>(cAnchor_);
    row.p.cross = crossStartFor(index, full ? -1 : lane);
    if (!full) {
      rec.lane = static_cast<int16_t>(lane);
    }
    for (int l = 0; l < columns; ++l) {
      fwdLane_[l] = row.p.start - gap;
      bwdLane_[l] = row.p.start;
    }
    if (full) {
      for (int l = 0; l < columns; ++l) {
        fwdLane_[l] = row.p.start + size;
      }
    } else {
      fwdLane_[lane] = row.p.start + size;
    }
  } else if (forward) {
    if (full) {
      float level = -kInf;
      for (int l = 0; l < columns; ++l) {
        level = std::max(level, fwdLane_[l]);
      }
      row.p.start = level + gap;
      row.lane = 0;
      row.p.cross = cfg_.padCrossStart;
      for (int l = 0; l < columns; ++l) {
        fwdLane_[l] = row.p.start + size;
      }
    } else {
      int lane = rec.lane;
      if (lane < 0 || lane >= columns) {
        lane = 0;
        for (int l = 1; l < columns; ++l) {
          if (fwdLane_[l] < fwdLane_[lane]) {
            lane = l;
          }
        }
        // A lane chosen from estimates is not kept: it would stay wrong once the sizes are known.
        if (!pending) {
          rec.lane = static_cast<int16_t>(lane);
        }
      }
      row.lane = lane;
      row.p.start = fwdLane_[lane] + gap;
      row.p.cross = crossStartFor(index, lane);
      fwdLane_[lane] = row.p.start + size;
    }
  } else {
    if (full) {
      float level = kInf;
      for (int l = 0; l < columns; ++l) {
        level = std::min(level, bwdLane_[l]);
      }
      row.p.start = level - gap - size;
      row.lane = 0;
      row.p.cross = cfg_.padCrossStart;
      for (int l = 0; l < columns; ++l) {
        bwdLane_[l] = row.p.start;
      }
    } else {
      int lane = rec.lane;
      if (lane < 0 || lane >= columns) {
        lane = 0;
        for (int l = 1; l < columns; ++l) {
          if (bwdLane_[l] > bwdLane_[lane]) {
            lane = l;
          }
        }
        // A lane chosen from estimates is not kept: it would stay wrong once the sizes are known.
        if (!pending) {
          rec.lane = static_cast<int16_t>(lane);
        }
      }
      row.lane = lane;
      row.p.start = bwdLane_[lane] - gap - size;
      row.p.cross = crossStartFor(index, lane);
      bwdLane_[lane] = row.p.start;
    }
  }
  out.push_back(row);
}

void ListCore::placeAnchorUnit() {
  placed_.clear();
  if (keys_.empty()) {
    return;
  }
  anchorIndex_ = unitFirstOf(clampIndex(anchorIndex_, keys_.size()));
  anchorKey_ = keys_[anchorIndex_];
  const uint32_t last = unitLastOf(anchorIndex_);
  layoutUnit(anchorIndex_, last, true, true, unitScratch_);
  for (const auto& row : unitScratch_) {
    placed_.push_back(row);
  }
  anchorValid_ = true;
  ++workUnits_;
}

bool ListCore::placeForwardUnit() {
  if (placed_.empty()) {
    return false;
  }
  const uint32_t next = placed_.back().p.index + 1;
  if (next >= keys_.size()) {
    return false;
  }
  layoutUnit(next, unitLastOf(next), true, false, unitScratch_);
  for (const auto& row : unitScratch_) {
    placed_.push_back(row);
  }
  ++workUnits_;
  return true;
}

bool ListCore::placeBackwardUnit() {
  if (placed_.empty() || placed_.front().p.index == 0) {
    return false;
  }
  const uint32_t last = placed_.front().p.index - 1;
  const uint32_t first = unitFirstOf(last);
  layoutUnit(first, last, false, false, unitScratch_);
  for (auto it = unitScratch_.rbegin(); it != unitScratch_.rend(); ++it) {
    placed_.push_front(*it);
  }
  ++workUnits_;
  return true;
}

void ListCore::popBackUnit() {
  if (placed_.empty()) {
    return;
  }
  const uint32_t first = placed_.back().unitFirst;
  while (!placed_.empty() && placed_.back().unitFirst == first) {
    placed_.pop_back();
  }
}

void ListCore::popFrontUnit() {
  if (placed_.empty()) {
    return;
  }
  const uint32_t first = placed_.front().unitFirst;
  while (!placed_.empty() && placed_.front().unitFirst == first) {
    placed_.pop_front();
  }
}

// A row's size changed: everything on the far side of its unit is placed again, from the unit itself outward.
void ListCore::dropBeyond(uint32_t index) {
  if (placed_.empty()) {
    return;
  }
  const uint32_t unit = unitFirstOf(index);
  const uint32_t anchorUnit = unitFirstOf(anchorIndex_);
  if (unit >= anchorUnit) {
    // Below the anchor: the unit and everything after it, except when the unit is the anchor's own (kept in place).
    const uint32_t keepThrough = unit == anchorUnit ? unitLastOf(anchorUnit) : unit - 1;
    while (!placed_.empty() && placed_.back().p.index > keepThrough) {
      popBackUnit();
    }
    if (unit == anchorUnit) {
      // The anchor unit's own geometry: place it again at the anchor's start.
      placeAnchorUnit();
      return;
    }
  } else {
    while (!placed_.empty() && placed_.front().p.index <= unitLastOf(unit)) {
      popFrontUnit();
    }
  }
  if (placed_.empty()) {
    placeAnchorUnit();
    return;
  }
  recomputeFrontiers();
}

void ListCore::shiftPlaced(double delta) {
  const float d = static_cast<float>(delta);
  for (auto& row : placed_) {
    row.p.start += d;
  }
  cAnchor_ += delta;
  fwdEdge_ += d;
  bwdEdge_ += d;
  for (auto& lane : fwdLane_) {
    lane += d;
  }
  for (auto& lane : bwdLane_) {
    lane += d;
  }
  stickyHomeStart_ += d;
}

void ListCore::moveAnchorForward() {
  const uint32_t first = anchorIndex_;
  const uint32_t last = unitLastOf(first);
  for (uint32_t i = first; i <= last; ++i) {
    const Record& rec = records_[keys_[i]];
    above_ += rec.counted;
    below_ -= rec.counted;
  }
  anchorIndex_ = last + 1;
  anchorKey_ = keys_[anchorIndex_];
  if (const Placed* row = placedAt(anchorIndex_)) {
    cAnchor_ = row->p.start;
  }
}

void ListCore::moveAnchorBackward() {
  const uint32_t prevLast = anchorIndex_ - 1;
  const uint32_t first = unitFirstOf(prevLast);
  for (uint32_t i = first; i <= prevLast; ++i) {
    const Record& rec = records_[keys_[i]];
    above_ -= rec.counted;
    below_ += rec.counted;
  }
  anchorIndex_ = first;
  anchorKey_ = keys_[anchorIndex_];
  if (const Placed* row = placedAt(anchorIndex_)) {
    cAnchor_ = row->p.start;
  }
}

// The anchor is the first row whose trailing edge is past the viewport start. Scrolling moves it a row at a
// time: O(rows crossed).
void ListCore::advanceAnchor(double scroll) {
  uint32_t guard = 0;
  while (guard++ < kMaxUnitsPerPlan) {
    const Placed* a = placedAt(anchorIndex_);
    if (a == nullptr) {
      break;
    }
    if (a->p.start + a->extent > scroll + kAnchorEpsilon) {
      break;
    }
    const uint32_t nextFirst = unitLastOf(unitFirstOf(anchorIndex_)) + 1;
    if (nextFirst >= keys_.size()) {
      break;
    }
    if (placed_.back().p.index < nextFirst && !placeForwardUnit()) {
      break;
    }
    moveAnchorForward();
    ++workUnits_;
  }
  guard = 0;
  while (guard++ < kMaxUnitsPerPlan && anchorIndex_ > 0) {
    const uint32_t prevLast = anchorIndex_ - 1;
    if (placed_.front().p.index > prevLast && !placeBackwardUnit()) {
      break;
    }
    const Placed* prev = placedAt(prevLast);
    if (prev == nullptr || prev->p.start + prev->extent <= scroll + kAnchorEpsilon) {
      break;
    }
    moveAnchorBackward();
    ++workUnits_;
  }
}

void ListCore::extendTo(double wantStart, double wantEnd, uint32_t& budget) {
  while (budget > 0 && !placed_.empty() && placed_.back().p.index + 1 < keys_.size() && forwardFrontier() < wantEnd) {
    if (!placeForwardUnit()) {
      break;
    }
    --budget;
  }
  while (budget > 0 && !placed_.empty() && placed_.front().p.index > 0 && backwardFrontier() > wantStart) {
    if (!placeBackwardUnit()) {
      break;
    }
    --budget;
  }
}

void ListCore::trimTo(double keepStart, double keepEnd, Frame& frame) {
  const uint32_t anchorUnit = unitFirstOf(anchorIndex_);
  const uint32_t anchorLast = unitLastOf(anchorUnit);
  bool trimmed = false;
  while (!placed_.empty() && placed_.back().p.index > anchorLast && placed_.back().p.start > keepEnd) {
    popBackUnit();
    ++frame.rowsTrimmed;
    trimmed = true;
  }
  while (!placed_.empty() && placed_.front().p.index < anchorUnit && placed_.front().p.start + placed_.front().extent < keepStart) {
    popFrontUnit();
    ++frame.rowsTrimmed;
    trimmed = true;
  }
  if (trimmed) {
    recomputeFrontiers();
  }
}

void ListCore::composeMap(double reportedBefore, double scrollAfter) {
  if (scrollAfter <= 0) {
    map_.x0 = 0;
    map_.bias = 0;
    return;
  }
  map_.x0 = scrollAfter;
  map_.bias = reportedBefore - scrollAfter;
}

double ListCore::maxScrollFor(float viewport) const {
  return std::max(0.0, static_cast<double>(contentSize()) - viewport);
}

// Row 0 inside the window with its start off the origin: the estimate above it was wrong. One shift moves the offset and
// every placed row by the same delta in the same batch, so nothing visible moves.
void ListCore::fixEdges(Frame& frame, double& scroll) {
  if (placed_.empty() || keys_.empty()) {
    return;
  }
  if (placed_.front().p.index == 0) {
    float minStart = kInf;
    for (const auto& row : placed_) {
      minStart = std::min(minStart, row.p.start);
    }
    const double shift = static_cast<double>(cfg_.padStart) - minStart;
    if (std::fabs(shift) > kSizeEpsilon) {
      const double reportedBefore = map_.toReported(scroll);
      shiftPlaced(shift);
      scroll += shift;
      frame.shift += shift;
      composeMap(reportedBefore, scroll);
    }
    above_ = std::max(0.0, cAnchor_ - cfg_.padStart);
  }
  if (placed_.back().p.index + 1 == keys_.size()) {
    float maxEnd = -kInf;
    for (const auto& row : placed_) {
      maxEnd = std::max(maxEnd, row.p.start + row.p.size);
      if (cfg_.kind == LayoutKind::Grid) {
        maxEnd = std::max(maxEnd, row.p.start + row.extent);
      }
    }
    below_ = std::max(0.0, static_cast<double>(maxEnd) + cfg_.gap - cAnchor_);
  }
}

void ListCore::applyEndInset(float viewport) {
  insetStart_ = 0;
  if (!cfg_.alignAtEnd || placed_.empty() || keys_.empty()) {
    return;
  }
  if (placed_.front().p.index != 0 || placed_.back().p.index + 1 != keys_.size()) {
    return;
  }
  float maxEnd = -kInf;
  for (const auto& row : placed_) {
    maxEnd = std::max(maxEnd, row.p.start + row.extent);
  }
  const float content = maxEnd + cfg_.padEnd;
  if (content < viewport) {
    insetStart_ = viewport - content;
  }
}

Placement ListCore::output(const Placed& placed) const {
  Placement out = placed.p;
  out.start += insetStart_;
  return out;
}

// ---------------------------------------------------------------------------------------------------------------
// Frame pieces

void ListCore::countPending(double scroll, float viewport, Frame& frame) const {
  for (const auto& row : placed_) {
    if (!row.p.pending) {
      continue;
    }
    ++frame.pendingRows;
    const double start = row.p.start + insetStart_;
    if (start + row.p.size > scroll && start < scroll + viewport) {
      ++frame.pendingVisible;
    }
  }
}

// Rows that were placed while they could not be measured go back: placing them again asks the measurer again. Only the
// nearest pending row on each side of the anchor matters, everything beyond it is placed again with it.
void ListCore::retryPending() {
  if (!measurer_ || placed_.empty()) {
    return;
  }
  const uint32_t anchorUnit = unitFirstOf(anchorIndex_);
  bool below = false;
  uint32_t belowIndex = 0;
  bool above = false;
  uint32_t aboveIndex = 0;
  for (const auto& row : placed_) {
    if (!row.p.pending) {
      continue;
    }
    if (row.unitFirst >= anchorUnit) {
      if (!below) {
        below = true;
        belowIndex = row.p.index;
      }
    } else {
      above = true;
      aboveIndex = row.p.index; // the last one above is the nearest
    }
  }
  if (below) {
    dropBeyond(belowIndex);
  }
  if (above && !placed_.empty() && aboveIndex >= placed_.front().p.index) {
    dropBeyond(aboveIndex);
  }
}

void ListCore::applyPendingShift(Frame& frame, double& scroll) {
  if (pendingShift_ == 0) {
    return;
  }
  const double d = pendingShift_;
  pendingShift_ = 0;
  if (placed_.empty()) {
    return;
  }
  const double reportedBefore = map_.toReported(scroll);
  shiftPlaced(d);
  scroll += d;
  frame.shift += d;
  composeMap(reportedBefore, scroll);
}

void ListCore::computeSticky(double scroll, Frame& frame) {
  if (stickyIdx_.empty() || keys_.empty()) {
    stickyHomeKey_ = kNoKey;
    return;
  }
  auto it = std::upper_bound(stickyIdx_.begin(), stickyIdx_.end(), anchorIndex_);
  // The anchor itself can be the sticky row: it is the first visible one, so it is the pinned candidate.
  if (it == stickyIdx_.begin()) {
    stickyHomeKey_ = kNoKey;
    return;
  }
  const uint32_t index = *(it - 1);
  bool pending = false;
  const float width = widthFor(index);
  const float size = rowSize(index, width, true, pending);
  const Key key = keys_[index];
  StickyInfo info;
  info.present = true;
  info.key = key;
  info.index = index;
  info.size = size;
  if (const Placed* row = placedAt(index)) {
    info.flowStart = row->p.start + insetStart_;
    stickyHomeKey_ = kNoKey;
  } else {
    if (stickyHomeKey_ != key) {
      stickyHomeKey_ = key;
      stickyHomeStart_ = static_cast<float>(scroll);
    }
    info.flowStart = stickyHomeStart_;
  }
  if (it != stickyIdx_.end()) {
    if (const Placed* next = placedAt(*it)) {
      info.nextStart = next->p.start + insetStart_;
    }
  }
  frame.sticky = info;
}

void ListCore::computeViewable(double scroll, float viewport, Frame& frame) {
  std::unordered_set<Key> now;
  for (const auto& row : placed_) {
    const double start = row.p.start + insetStart_;
    const double end = start + row.p.size;
    if (end <= scroll || start >= scroll + viewport) {
      continue;
    }
    // FlatList's rule: a fully visible item is viewable; otherwise its visible part must reach the threshold.
    if (cfg_.viewabilityMode != 0 && !(start >= scroll && end <= scroll + viewport)) {
      const double shown = std::min(end, scroll + viewport) - std::max(start, scroll);
      const double whole = cfg_.viewabilityMode == 2 ? static_cast<double>(viewport) : static_cast<double>(row.p.size);
      if (whole <= 0 || 100.0 * shown / whole < cfg_.viewabilityThreshold) {
        continue;
      }
    }
    now.insert(row.p.key);
  }
  for (const Key key : now) {
    if (visible_.count(key) == 0) {
      frame.viewable.entered.push_back(key);
    }
  }
  for (const Key key : visible_) {
    if (now.count(key) == 0) {
      frame.viewable.left.push_back(key);
    }
  }
  visible_ = std::move(now);
}

void ListCore::computeEdgeEvents(double scroll, float viewport, Frame& frame) {
  if (keys_.empty() || viewport <= 0) {
    return;
  }
  const double topEdge = !placed_.empty() && placed_.front().p.index == 0 ? cfg_.padStart : cAnchor_ - above_;
  const double toStart = scroll - topEdge;
  if (toStart <= cfg_.startThreshold * viewport) {
    if (!startFired_) {
      startFired_ = true;
      frame.startReached = true;
    }
  } else {
    startFired_ = false;
  }
  const double toEnd = static_cast<double>(contentSize()) - (scroll + viewport);
  if (toEnd <= cfg_.endThreshold * viewport) {
    if (!endFired_) {
      endFired_ = true;
      frame.endReached = true;
    }
  } else {
    endFired_ = false;
  }
}

const std::unordered_map<Key, Placement>& ListCore::attachedRows() const {
  // A plain view for tests: built on demand from the attached state.
  static thread_local std::unordered_map<Key, Placement> view;
  view.clear();
  for (const auto& entry : attached_) {
    view.emplace(entry.first, entry.second.p);
  }
  return view;
}

const Placement* ListCore::attachedPlacement(Key key) const {
  const auto found = attached_.find(key);
  return found == attached_.end() ? nullptr : &found->second.p;
}

void ListCore::diffAttached(Frame& frame, const std::vector<Placement>& extra) {
  ++stamp_;
  const auto visit = [&](const Placement& placement) {
    auto found = attached_.find(placement.key);
    if (found == attached_.end()) {
      attached_[placement.key] = Attached{placement, stamp_};
      frame.attach.push_back(placement);
    } else {
      if (!found->second.p.sameGeometry(placement) || found->second.p.pending != placement.pending) {
        frame.move.push_back(placement);
      }
      found->second.p = placement;
      found->second.stamp = stamp_;
    }
  };
  for (const auto& row : placed_) {
    visit(output(row));
  }
  for (const auto& placement : extra) {
    visit(placement);
  }
  for (auto it = attached_.begin(); it != attached_.end();) {
    if (it->second.stamp != stamp_) {
      frame.detach.push_back(it->first);
      it = attached_.erase(it);
    } else {
      ++it;
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Jumps

void ListCore::beginJumpAt(uint32_t index) {
  const uint32_t n = static_cast<uint32_t>(keys_.size());
  index = clampIndex(index, n);
  const uint32_t first = unitFirstOf(index);
  // O(1): the destination is placed at its estimated position, from the average row.
  Record averageRow;
  averageRow.type = ~0u;
  const double advance = advanceOf(averageRow);
  above_ = advance * first;
  below_ = advance * (n - first);
  cAnchor_ = cfg_.padStart + above_;
  anchorIndex_ = first;
  anchorKey_ = keys_[first];
  anchorValid_ = true;
  pendingShift_ = 0;
  placed_.clear();
  map_ = OffsetMap{};
  startFired_ = endFired_ = false;
}

float ListCore::measuredAverage() const {
  return totCount_ > 0 ? static_cast<float>(totSum_ / totCount_) : 0;
}

float ListCore::averageAdvance() const {
  Record averageRow;
  averageRow.type = ~0u;
  return advanceOf(averageRow);
}

void ListCore::ensurePlacedThrough(uint32_t index) {
  if (keys_.empty()) {
    return;
  }
  index = clampIndex(index, keys_.size());
  if (placed_.empty()) {
    placeAnchorUnit();
  }
  uint32_t guard = 0;
  while (!placed_.empty() && (index < placed_.front().p.index || index > placed_.back().p.index) && guard++ < 4096) {
    const bool forward = index > placed_.back().p.index;
    const size_t before = placed_.size();
    if (!(forward ? placeForwardUnit() : placeBackwardUnit()) || placed_.size() == before) {
      break;
    }
  }
}

bool ListCore::offsetOfIndex(uint32_t index, Align align, float offset, float viewport, double& out) {
  const auto* row = placedAt(index);
  if (row == nullptr) {
    return false;
  }
  const float size = row->p.size;
  float y = offset;
  if (align == Align::Center) {
    y = (viewport - size) * 0.5f + offset;
  } else if (align == Align::End) {
    y = viewport - size - offset;
  }
  out = static_cast<double>(row->p.start + insetStart_) - static_cast<double>(y);
  return true;
}

void ListCore::jumpToIndex(uint32_t index, Align align, float offset) {
  if (keys_.empty()) {
    return;
  }
  jump_.active = true;
  jump_.align = align;
  jump_.offset = offset;
  beginJumpAt(index);
}

void ListCore::jumpToEnd() {
  if (!keys_.empty()) {
    jumpToIndex(static_cast<uint32_t>(keys_.size() - 1), Align::End, cfg_.padEnd);
  }
}

void ListCore::jumpToKey(Key key, Align align, float offset) {
  const int64_t index = indexOf(key);
  if (index >= 0) {
    jumpToIndex(static_cast<uint32_t>(index), align, offset);
  }
}

void ListCore::setInitialAnchor(uint32_t index, Align align, float offset) {
  jumpToIndex(index, align, offset);
}

// The destination of a jump: its anchor unit is placed (and measured) first, which gives the offset that shows it at
// its alignment; the window around that offset is filled by the plan like any other.
double ListCore::placeJump(const PlanInput& input) {
  planViewport_ = 0; // the anchor is always measured; where the viewport is follows from its size
  if (placed_.empty()) {
    placeAnchorUnit();
  }
  const Placed* anchorRow = placedAt(anchorIndex_);
  const float size = anchorRow != nullptr ? anchorRow->p.size : cfg_.estimated;
  float y = jump_.offset;
  if (jump_.align == Align::Center) {
    y = (input.viewport - size) * 0.5f + jump_.offset;
  } else if (jump_.align == Align::End) {
    y = input.viewport - size - jump_.offset;
  }
  jump_.active = false;
  return cAnchor_ - y;
}

// ---------------------------------------------------------------------------------------------------------------
// Plan

Frame ListCore::plan(const PlanInput& input) {
  workUnits_ = 0;
  Frame frame;
  lastViewport_ = input.viewport;
  if (input.cross != lastCross_) {
    // A width change makes every measured size an estimate again, and the anchor keeps its offset.
    const bool first = lastCross_ < 0;
    lastCross_ = input.cross;
    if (!first) {
      for (auto& entry : records_) {
        entry.second.lane = -1;
      }
    }
    clearPlaced();
  }

  if (keys_.empty()) {
    frame.contentSize = contentSize();
    frame.map = map_;
    frame.reportedOffset = map_.toReported(input.scroll);
    diffAttached(frame, {});
    placed_.clear();
    lastPlannedSize_ = frame.contentSize;
    return frame;
  }
  if (!anchorValid_) {
    if (cfg_.alignAtEnd) {
      jumpToEnd();
    } else {
      jumpToIndex(0, Align::Start, cfg_.padStart); // the list's start: its leading padding shows
    }
  }
  // `maintainScrollAtEnd`: rows appended at the end while the view was within the threshold of it are followed, as a
  // jump to the new end. A user scrolled further up keeps their position.
  if (appendedAtEnd_) {
    appendedAtEnd_ = false;
    if (cfg_.maintainThreshold >= 0 && !jump_.active && lastPlannedSize_ > 0) {
      const double oldMax = std::max(0.0, lastPlannedSize_ - static_cast<double>(input.viewport));
      const double threshold = static_cast<double>(cfg_.maintainThreshold) * static_cast<double>(input.viewport);
      if (input.scroll >= oldMax - threshold) {
        jumpToEnd();
      }
    }
  }
  // A list resting at its end stays there when its viewport changes (a keyboard or composer pushing it up), in the
  // same frame as the resize.
  if (cfg_.maintainThreshold >= 0 && !jump_.active && planViewport_ > 0 && input.viewport != planViewport_ &&
      lastPlannedSize_ > 0) {
    const double oldMax = std::max(0.0, lastPlannedSize_ - static_cast<double>(planViewport_));
    if (planScroll_ >= oldMax - 1) {
      jumpToEnd();
    }
  }

  double scroll = input.scroll;
  const bool released = jump_.active;
  if (released) {
    // The destination is placed and measured here, and shown in this frame with the old rows detached.
    scroll = placeJump(input);
  } else {
    applyPendingShift(frame, scroll);
    retryPending();
  }
  planScroll_ = scroll;
  planViewport_ = input.viewport;

  if (placed_.empty()) {
    placeAnchorUnit();
  }
  if (!released) {
    advanceAnchor(scroll);
  }

  // The prepare zone: ahead in the direction of travel by the lead, a quarter viewport behind.
  const double speed = std::fabs(input.velocity);
  const double leadPx = std::clamp(
      speed * (3.0 * input.frameSeconds + 0.02),
      static_cast<double>(cfg_.minLead) * input.viewport,
      static_cast<double>(cfg_.maxLead) * input.viewport);
  const double back = cfg_.backZone * input.viewport;
  double ahead = leadPx;
  double behind = back;
  if (input.velocity < 0) {
    std::swap(ahead, behind);
  } else if (input.velocity == 0) {
    ahead = std::max<double>(back, cfg_.minLead * input.viewport);
  }
  uint32_t budget = kMaxUnitsPerPlan;
  extendTo(scroll - behind, scroll + input.viewport + ahead, budget);
  // Rows above the anchor measured while placing: the placed rows and the offset move together, in this frame.
  applyPendingShift(frame, scroll);
  fixEdges(frame, scroll);
  if (released && (placed_.front().p.index == 0 || placed_.back().p.index + 1 == keys_.size())) {
    // A jump near an edge: the reachable range is exact on that side now, and the window follows the clamped offset.
    const double clamped = std::clamp(scroll, 0.0, maxScrollFor(input.viewport));
    if (clamped != scroll) {
      scroll = clamped;
      planScroll_ = scroll;
      extendTo(scroll - behind, scroll + input.viewport + ahead, budget);
      applyPendingShift(frame, scroll);
      fixEdges(frame, scroll);
    }
  }
  const double wantStart = scroll - behind;
  const double wantEnd = scroll + input.viewport + ahead;
  const double hysteresis = cfg_.hysteresis * input.viewport;
  trimTo(wantStart - hysteresis, wantEnd + hysteresis, frame);
  applyEndInset(input.viewport);

  if (released) {
    frame.jump = true;
    frame.setOffset = scroll;
    frame.shift = 0;
    map_.x0 = 0;
    map_.bias = 0;
  }

  frame.contentSize = contentSize();
  frame.map = map_;
  frame.reportedOffset = map_.toReported(released ? scroll : input.scroll + frame.shift);
  lastPlannedSize_ = frame.contentSize;
  computeSticky(scroll, frame);

  std::vector<Placement> extra;
  if (frame.sticky.present && placedAt(frame.sticky.index) == nullptr) {
    Placement placement;
    placement.key = frame.sticky.key;
    placement.index = frame.sticky.index;
    placement.start = frame.sticky.flowStart;
    placement.size = frame.sticky.size;
    placement.width = widthFor(frame.sticky.index);
    placement.cross = cfg_.padCrossStart;
    placement.flags = Sticky | FullSpan;
    extra.push_back(placement);
  }
  diffAttached(frame, extra);
  countPending(scroll, input.viewport, frame);
  frame.rowsPlaced = workUnits_;
  if (input.wantViewable) {
    computeViewable(scroll, input.viewport, frame);
  }
  computeEdgeEvents(scroll, input.viewport, frame);
  lastScroll_ = scroll;
  return frame;
}

ListCore::AnchorInfo ListCore::anchor() const {
  AnchorInfo info;
  info.key = anchorKey_;
  info.index = anchorIndex_;
  info.offset = static_cast<float>(cAnchor_ - lastScroll_);
  return info;
}

// ---------------------------------------------------------------------------------------------------------------
// Drag overlay

bool ListCore::beginDrag(Key key) {
  const int64_t index = indexOf(key);
  if (index < 0 || isFull(static_cast<uint32_t>(index)) || hasFlag(static_cast<uint32_t>(index), NoDrag) || drag_.active) {
    return false;
  }
  base_ = keys_;
  drag_.key = key;
  drag_.fromIndex = static_cast<uint32_t>(index);
  drag_.toIndex = static_cast<uint32_t>(index);
  drag_.active = true;
  dragLive_ = true;
  return true;
}

void ListCore::moveOverlay(uint32_t from, uint32_t to) {
  std::swap(keys_[from], keys_[to]);
  indexDirty_ = true;
  const uint32_t lo = std::min(from, to);
  if (anchorIndex_ == lo || anchorIndex_ == lo + 1) {
    anchorKey_ = keys_[anchorIndex_];
  }
  // Rows from the swap point on are placed again; the anchor's side keeps its positions.
  placed_.clear();
}

bool ListCore::dragToPoint(double center, double cross) {
  bool changed = false;
  uint32_t current = drag_.toIndex;
  for (uint32_t guard = 0; guard < 64; ++guard) {
    if (placed_.empty()) {
      placeAnchorUnit();
      uint32_t budget = kMaxUnitsPerPlan;
      extendTo(lastScroll_ - lastViewport_, lastScroll_ + 2 * lastViewport_, budget);
    }
    // The placed row nearest the lifted row's centre (0 when it is over it): the lifted row goes to its slot.
    uint32_t target = current;
    double best = std::numeric_limits<double>::max();
    for (const Placed& row : placed_) {
      const double dMain = center < row.p.start ? row.p.start - center : center > row.p.start + row.p.size ? center - (row.p.start + row.p.size) : 0;
      const double dCross = cross < row.p.cross ? row.p.cross - cross : cross > row.p.cross + row.p.width ? cross - (row.p.cross + row.p.width) : 0;
      const double distance = dMain * dMain + dCross * dCross;
      if (distance < best || (distance == best && row.p.index == current)) {
        best = distance;
        target = row.p.index;
      }
    }
    if (target == current) {
      break;
    }
    const uint32_t next = target > current ? current + 1 : current - 1;
    if (isFull(next) || hasFlag(next, NoDrop)) {
      break;
    }
    moveOverlay(current, next);
    current = next;
    changed = true;
  }
  drag_.toIndex = current;
  if (placed_.empty()) {
    placeAnchorUnit();
    uint32_t budget = kMaxUnitsPerPlan;
    extendTo(lastScroll_ - lastViewport_, lastScroll_ + 2 * lastViewport_, budget);
  }
  return changed;
}

bool ListCore::dragTo(double center, double cross) {
  if (!dragLive_ || drag_.floating) {
    return false;
  }
  if (cfg_.kind != LayoutKind::List) {
    return dragToPoint(center, cross);
  }
  bool changed = false;
  uint32_t current = drag_.toIndex;
  // Placed rows are cleared by a move, so the neighbours' geometry is read before each decision.
  for (uint32_t guard = 0; guard < 64; ++guard) {
    if (placed_.empty()) {
      placeAnchorUnit();
      uint32_t budget = kMaxUnitsPerPlan;
      extendTo(lastScroll_ - lastViewport_, lastScroll_ + 2 * lastViewport_, budget);
    }
    bool moved = false;
    if (current + 1 < keys_.size()) {
      const Placed* next = placedAt(current + 1);
      if (next != nullptr && !isFull(current + 1) && !hasFlag(current + 1, NoDrop) && center > next->p.start + next->extent * 0.5) {
        moveOverlay(current, current + 1);
        ++current;
        moved = true;
      }
    }
    if (!moved && current > 0) {
      const Placed* prev = placedAt(current - 1);
      if (prev != nullptr && !isFull(current - 1) && !hasFlag(current - 1, NoDrop) && center < prev->p.start + prev->extent * 0.5) {
        moveOverlay(current, current - 1);
        --current;
        moved = true;
      }
    }
    if (!moved) {
      break;
    }
    changed = true;
  }
  drag_.toIndex = current;
  if (placed_.empty()) {
    placeAnchorUnit();
    uint32_t budget = kMaxUnitsPerPlan;
    extendTo(lastScroll_ - lastViewport_, lastScroll_ + 2 * lastViewport_, budget);
  }
  return changed;
}

ListCore::DragState ListCore::endDrag() {
  dragLive_ = false;
  return drag_;
}

bool ListCore::floatDrag() {
  if (!drag_.active || drag_.foreign) {
    return false;
  }
  if (drag_.floating) {
    return true;
  }
  const uint32_t at = drag_.toIndex;
  if (at >= keys_.size() || keys_[at] != drag_.key) {
    return false;
  }
  keys_.erase(keys_.begin() + at);
  if (anchorIndex_ > at) {
    --anchorIndex_;
  }
  anchorIndex_ = clampIndex(anchorIndex_, keys_.size());
  if (!keys_.empty()) {
    anchorKey_ = keys_[anchorIndex_];
  }
  drag_.floating = true;
  indexDirty_ = true;
  rebuildFlagIndexes();
  recomputeSums();
  placed_.clear();
  return true;
}

bool ListCore::unfloatDrag(double center, double cross) {
  if (!drag_.active || !drag_.floating) {
    return false;
  }
  const uint32_t at = std::min<uint32_t>(drag_.toIndex, static_cast<uint32_t>(keys_.size()));
  keys_.insert(keys_.begin() + at, drag_.key);
  if (anchorIndex_ >= at && keys_.size() > 1) {
    ++anchorIndex_;
  }
  anchorIndex_ = clampIndex(anchorIndex_, keys_.size());
  anchorKey_ = keys_[anchorIndex_];
  drag_.floating = false;
  drag_.toIndex = at;
  indexDirty_ = true;
  rebuildFlagIndexes();
  recomputeSums();
  placed_.clear();
  return dragTo(center, cross);
}

bool ListCore::enterForeign(float size, double center, double cross) {
  if (drag_.active) {
    return false;
  }
  base_ = keys_;
  Record record;
  record.measured = true;
  record.size = size;
  record.sizeWidth = cfg_.kind == LayoutKind::List ? crossAvailable() : columnWidth();
  records_[kForeignKey] = record;
  if (placed_.empty()) {
    placeAnchorUnit();
    uint32_t budget = kMaxUnitsPerPlan;
    extendTo(lastScroll_ - lastViewport_, lastScroll_ + 2 * lastViewport_, budget);
  }
  // The slot nearest the finger: before the row it is over when above its middle, else after it.
  uint32_t at = static_cast<uint32_t>(keys_.size());
  double best = std::numeric_limits<double>::max();
  for (const Placed& row : placed_) {
    const double mid = row.p.start + row.p.size * 0.5;
    const double distance = std::fabs(center - mid);
    if (distance < best) {
      best = distance;
      at = center < mid ? row.p.index : row.p.index + 1;
    }
  }
  at = std::min<uint32_t>(at, static_cast<uint32_t>(keys_.size()));
  keys_.insert(keys_.begin() + at, kForeignKey);
  if (anchorIndex_ >= at && keys_.size() > 1) {
    ++anchorIndex_;
  }
  drag_ = DragState{};
  drag_.key = kForeignKey;
  drag_.fromIndex = at;
  drag_.toIndex = at;
  drag_.active = true;
  drag_.foreign = true;
  dragLive_ = true;
  indexDirty_ = true;
  rebuildFlagIndexes();
  recomputeSums();
  placed_.clear();
  dragTo(center, cross);
  return true;
}

void ListCore::cancelOverlay() {
  if (!drag_.active) {
    return;
  }
  records_.erase(kForeignKey);
  keys_ = base_;
  base_.clear();
  drag_ = DragState{};
  dragLive_ = false;
  indexDirty_ = true;
  rebuildFlagIndexes();
  const int64_t index = indexOf(anchorKey_);
  anchorIndex_ = index >= 0 ? static_cast<uint32_t>(index) : clampIndex(anchorIndex_, keys_.size());
  if (!keys_.empty()) {
    anchorKey_ = keys_[anchorIndex_];
  }
  recomputeSums();
  placed_.clear();
}

}  // namespace facebook::react::loom_list
