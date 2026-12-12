/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomListController.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <glog/logging.h>
#include <react/renderer/loom/core/LoomSignalTable.h>

#include "LoomListOp.h"

#if LOOM_RENDERER
namespace facebook::react::loom_list {
namespace {


constexpr auto kOverlayTimeout = std::chrono::milliseconds(1000);
constexpr auto kViewableInterval = std::chrono::milliseconds(100);
/** Spare cells per type beyond what the window holds: the first rows of a fling never wait for JS. */
constexpr uint32_t kMinSpare = 3;

// What a list remembers between mounts, by `listId`: the average row size, so a second visit starts from a
// good estimate. Per-key sizes are not kept: keys are interned per mount.
std::mutex gRememberedMutex;
std::unordered_map<uint32_t, float> gRemembered;

bool isLayoutKey(const std::string& key) {
  return LoomSignalTable::paintKeys().count(key) == 0;
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Inbox

ListInbox& ListInbox::get() {
  static ListInbox inbox;
  return inbox;
}

std::shared_ptr<HostState> ListInbox::add(Tag tag) {
  std::lock_guard lock(mutex_);
  auto& state = states_[tag];
  if (state == nullptr) {
    state = std::make_shared<HostState>();
  }
  return state;
}

void ListInbox::remove(Tag tag) {
  std::lock_guard lock(mutex_);
  states_.erase(tag);
}

std::shared_ptr<HostState> ListInbox::find(Tag tag) {
  std::lock_guard lock(mutex_);
  const auto found = states_.find(tag);
  return found == states_.end() ? nullptr : found->second;
}

std::optional<double> ListInbox::offsetOf(Tag tag) {
  const auto state = find(tag);
  if (state == nullptr) {
    return std::nullopt;
  }
  return state->offset.load(std::memory_order_relaxed);
}

void ListInbox::publish(Tag tag, double offset, double velocity, bool touching, int64_t applied) {
  const auto state = find(tag);
  if (state == nullptr) {
    return;
  }
  // The host's offset from before it applied the core's newest command (a layout or viewport change it scrolled
  // for): the core already moved past it.
  if (applied >= state->required.load(std::memory_order_relaxed)) {
    state->offset.store(offset, std::memory_order_relaxed);
  }
  state->velocity.store(velocity, std::memory_order_relaxed);
  state->touching.store(touching, std::memory_order_relaxed);
  state->seq.fetch_add(1, std::memory_order_relaxed);
  if (!state->queued.exchange(true) && state->wake) {
    state->wake();
  }
}

void ListInbox::publishRefresh(Tag tag) {
  const auto state = find(tag);
  if (state == nullptr) {
    return;
  }
  state->refreshPending.store(1, std::memory_order_release);
  if (!state->queued.exchange(true) && state->wake) {
    state->wake();
  }
}

int ListInbox::dragGroup(Tag tag) {
  const auto state = find(tag);
  return state == nullptr ? 0 : state->group.load(std::memory_order_relaxed);
}

int ListInbox::instanceOf(Tag tag) {
  const auto state = find(tag);
  return state == nullptr ? 0 : state->instance.load(std::memory_order_relaxed);
}

uint64_t ListInbox::draggedKeyOf(Tag tag) {
  const auto state = find(tag);
  return state == nullptr ? 0 : state->draggedKey.load(std::memory_order_relaxed);
}

void ListInbox::publishForeign(Tag tag, int op, Tag sourceTag, double size, double center, double cross) {
  const auto state = find(tag);
  if (state == nullptr) {
    return;
  }
  {
    std::lock_guard lock(state->foreignMutex);
    state->foreignOp = {op, sourceTag, size, center, cross};
  }
  if (!state->queued.exchange(true) && state->wake) {
    state->wake();
  }
}

int ListInbox::dragStatus(Tag tag) {
  const auto state = find(tag);
  return state == nullptr ? 0 : state->dragStatus.load(std::memory_order_acquire);
}

void ListInbox::publishDrag(Tag tag, int phase, uint64_t key, double center, double cross) {
  const auto state = find(tag);
  if (state == nullptr) {
    return;
  }
  if (phase == 1) {
    state->dragStatus.store(0, std::memory_order_release);
  }
  state->dragKey.store(key, std::memory_order_relaxed);
  state->dragCenter.store(center, std::memory_order_relaxed);
  state->dragCross.store(cross, std::memory_order_relaxed);
  state->dragPhase.store(phase, std::memory_order_release);
  if (!state->queued.exchange(true) && state->wake) {
    state->wake();
  }
}

void ListInbox::publishBudget(Tag tag, uint32_t microseconds) {
  if (const auto state = find(tag)) {
    state->budgetUs.store(microseconds, std::memory_order_relaxed);
  }
}

void ListInbox::publishCosts(Tag tag, float create, float patch, float attach) {
  if (const auto state = find(tag)) {
    state->costCreate.store(create, std::memory_order_relaxed);
    state->costPatch.store(patch, std::memory_order_relaxed);
    state->costAttach.store(attach, std::memory_order_relaxed);
  }
}

uint64_t ListInbox::cellKey(Tag tag, uint32_t slot) {
  if (slot >= kMaxCells) {
    return 0;
  }
  const auto state = find(tag);
  return state == nullptr ? 0 : state->cellKeys[slot].load(std::memory_order_acquire);
}

namespace {

bool sizeOfNode(loom::NodeTree& tree, Tag tag, float& width, float& height) {
  const auto size = tree.layoutSizeOf(tag);
  if (!size) {
    return false;
  }
  width = size->width;
  height = size->height;
  return true;
}

bool sizeOfSubtree(loom::NodeTree& tree, Tag tag, float cross, bool horizontal, float& width, float& height) {
  const auto size = tree.measureSubtree(tag, cross, horizontal);
  if (!size) {
    return false;
  }
  width = size->width;
  height = size->height;
  return true;
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Controller: setup and ops

ListController::ListController(Tag tag, std::shared_ptr<HostState> host) : tag_(tag), host_(std::move(host)) {
  core_.setMeasurer([this](Key key, float width, bool mustFill, float& size) {
    return renderer_ != nullptr && measure(*renderer_, key, width, mustFill, size);
  });
}

ListController::~ListController() {
  rememberAverage();
}

void ListController::rememberAverage() {
  if (listId_ == 0) {
    return;
  }
  const float measured = core_.measuredAverage();
  if (measured <= 0) {
    return;
  }
  std::lock_guard lock(gRememberedMutex);
  gRemembered[listId_] = std::max(1.0f, measured);
}

namespace {
bool horizontal(const std::vector<double>& w) {
  return w.size() > 13 && w[13] != 0;
}
} // namespace

Config ListController::makeConfig(const std::vector<double>& w) const {
  const auto word = [&](size_t i, double fallback) { return i < w.size() ? w[i] : fallback; };
  Config cfg;
  const int kind = static_cast<int>(word(0, 0));
  cfg.kind = kind == 1 ? LayoutKind::Grid : kind == 2 ? LayoutKind::Masonry : LayoutKind::List;
  cfg.columns = std::max(1, static_cast<int>(word(1, 1)));
  cfg.columnGap = static_cast<float>(word(2, 0));
  cfg.gap = static_cast<float>(word(3, 0));
  cfg.padStart = static_cast<float>(word(4, 0));
  cfg.padEnd = static_cast<float>(word(5, 0));
  cfg.padCrossStart = static_cast<float>(word(6, 0));
  cfg.padCrossEnd = static_cast<float>(word(7, 0));
  cfg.padStartRtl = static_cast<float>(word(30, word(horizontal(w) ? 5 : 7, 0)));
  cfg.estimated = static_cast<float>(word(8, 64));
  cfg.alignAtEnd = word(9, 0) != 0;
  cfg.startThreshold = static_cast<float>(word(11, 1));
  cfg.endThreshold = static_cast<float>(word(12, 1));
  cfg.maintainThreshold = static_cast<float>(word(20, -1));
  cfg.viewabilityMode = static_cast<int>(word(26, 0));
  cfg.viewabilityThreshold = static_cast<float>(word(27, 0));
  return cfg;
}

// The words (LoomList.js `configWords`): 0-12 layout, 13 horizontal, 14 reserved, 15 lead binds per step,
// 16 reorderable, 17 reorder scope, 18 sticky headers, 19 list id, 20 maintain threshold, 21 hold, 22 test hooks,
// 23-25 row transition, 26-27 viewability mode and threshold, 28-29 reorder group and instance, 30 the x-axis start
// padding under right-to-left.
void ListController::configure(const std::vector<double>& words) {
  config_ = makeConfig(words);
  horizontal_ = words.size() > 13 && words[13] != 0;
  if (words.size() > 15 && words[15] > 0) {
    leadBudget_ = static_cast<uint32_t>(words[15]);
  }
  reorderable_ = words.size() > 16 && words[16] != 0;
  listId_ = words.size() > 19 ? static_cast<uint32_t>(words[19]) : 0;
  hold_ = words.size() > 21 && words[21] != 0;
  testHooks_ = words.size() > 22 && words[22] != 0;
  static constexpr const char* kEasings[] = {"ease", "linear", "ease-in", "ease-out", "ease-in-out"};
  itemDuration_ = words.size() > 25 ? std::max(0.0, words[23]) : 0;
  itemEasing_ = words.size() > 25 && words[24] >= 0 && words[24] < 5 ? kEasings[static_cast<int>(words[24])] : "ease";
  itemDelay_ = words.size() > 25 ? std::max(0.0, words[25]) : 0;
  host_->group.store(words.size() > 28 ? static_cast<int>(words[28]) : 0, std::memory_order_relaxed);
  host_->instance.store(words.size() > 29 ? static_cast<int>(words[29]) : 0, std::memory_order_relaxed);
  if (itemDuration_ == 0 && reorderable_) {
    itemDuration_ = 160; // a reorderable list moves the rows a drag displaces
  }
  if (listId_ != 0 && !configured_) {
    std::lock_guard lock(gRememberedMutex);
    const auto found = gRemembered.find(listId_);
    if (found != gRemembered.end()) {
      config_.estimated = found->second;
    }
  }
  configured_ = true;
  core_.setConfig(config_);
  dirty_ = true;
}

void ListController::splice(const ListOp& op) {
  Splice splice;
  splice.start = op.start;
  splice.deleteCount = op.deleteCount;
  splice.inserted.reserve(op.rows.size());
  for (const auto& row : op.rows) {
    splice.inserted.push_back(RowInfo{row.key, row.type, row.flags});
  }
  const uint32_t oldCount = core_.size();
  const uint32_t start = std::min(op.start, oldCount);
  const uint32_t del = std::min(op.deleteCount, oldCount - start);
  std::vector<Key> removed;
  removed.reserve(del);
  for (uint32_t i = start; i < start + del; ++i) {
    removed.push_back(core_.keyAt(i));
  }
  // A splice that replaces every row is a new data set: the anchor resets to the start (or the end for a chat) when
  // its key is gone.
  if (oldCount > 0 && start == 0 && del == oldCount && !splice.inserted.empty()) {
    core_.replaceAll(splice.inserted);
  } else {
    core_.splice(splice);
  }
  for (const Key key : removed) {
    if (core_.indexOf(key) >= 0) {
      continue; // moved, not deleted
    }
    fields_.erase(key);
    signals_.erase(key); // item signals are freed with their item
    changed_.erase(key);
    needFields_.erase(key);
    requestedFields_.erase(key);
    if (renderer_ != nullptr) {
      releaseRow(*renderer_, key);
    } else {
      rows_.erase(key);
    }
    // A free cell still showing the deleted item must not be taken for it again.
    for (auto& cell : cells_) {
      if (cell.live && cell.key == key && !cell.attached) {
        cell.key = kNoKey;
      }
    }
  }
  if (anyNeighbourReads_) {
    // Neighbours changed at the edges of the splice: rows reading `previous` / `next` are bound again.
    for (const auto& entry : rows_) {
      changed_.insert(entry.first);
    }
  }
  if (animated_.active && pendingOffset_.set && !animated_.hasFinal && animated_.key != kNoKey) {
    // A splice above the destination moved its index: the pending host animation follows the key.
    const int64_t index = core_.indexOf(animated_.key);
    double target = 0;
    if (index >= 0) {
      core_.ensurePlacedThrough(static_cast<uint32_t>(index));
      if (core_.offsetOfIndex(static_cast<uint32_t>(index), animated_.align, animated_.offset, lastViewport_, target)) {
        pendingOffset_.offset = target;
        animated_.index = static_cast<uint32_t>(index);
      }
    }
  }
  // Rows moved: a free cell left shown is no longer at its item's place.
  lingeringMoved_ = true;
  dirty_ = true;
}

void ListController::fields(ListOp& op) {
  for (auto& [key, values] : op.fields) {
    auto& stored = fields_[key];
    for (auto& [slot, value] : values) {
      if (slot >= stored.size()) {
        stored.resize(slot + 1);
      }
      stored[slot] = std::move(value);
    }
    needFields_.erase(key);
    requestedFields_.erase(key);
    changed_.insert(key);
    if (anyNeighbourReads_) {
      const int64_t index = core_.indexOf(key);
      if (index > 0) {
        changed_.insert(core_.keyAt(static_cast<uint32_t>(index - 1)));
      }
      if (index >= 0) {
        changed_.insert(core_.keyAt(static_cast<uint32_t>(index + 1)));
      }
    }
  }
  dirty_ = true;
}

void ListController::templates(const ListOp& op) {
  if (op.words.empty() || !op.payload.isArray()) {
    return;
  }
  const auto first = static_cast<size_t>(op.words[0]);
  if (programs_.size() < first + op.payload.size()) {
    programs_.resize(first + op.payload.size());
    programReadsNeighbour_.resize(programs_.size(), false);
  }
  for (size_t i = 0; i < op.payload.size(); ++i) {
    try {
      programs_[first + i] = compileProgram(op.payload[i]);
    } catch (const std::exception& error) {
      LOG(ERROR) << "LoomList: " << error.what();
      programs_[first + i] = Expr{};
    }
    programReadsNeighbour_[first + i] = programs_[first + i].readsNeighbour();
    anyNeighbourReads_ = anyNeighbourReads_ || programReadsNeighbour_[first + i];
  }
}

// `[slot, cellTag, type, mode]` and `{k: renderedKey, b: [[target, kind, key, program]...]}`; kind 0 is a prop, 1 a
// text. A cell sends this when it mounts and again when React renders it with other bindings (a catch-up render, a
// values-mode render).
void ListController::cell(const ListOp& op) {
  if (op.words.size() < 4) {
    return;
  }
  const auto slot = static_cast<uint32_t>(op.words[0]);
  if (slot >= kMaxCells) {
    return;
  }
  if (cells_.size() <= slot) {
    cells_.resize(slot + 1);
  }
  Cell& cell = cells_[slot];
  const bool fresh = !cell.live;
  const auto tag = static_cast<Tag>(op.words[1]);
  const auto type = static_cast<uint32_t>(op.words[2]);
  const bool values = op.words[3] != 0;
  const auto* rendered = op.payload.isObject() ? op.payload.get_ptr("k") : nullptr;
  const Key renderedKey = rendered != nullptr && rendered->isNumber() ? static_cast<Key>(rendered->asDouble()) : kNoKey;
  if (fresh) {
    cell = Cell{};
    cell.live = true;
    cell.tag = tag;
    cell.type = type;
    cell.key = renderedKey;
    unpreparedCells_ = true;
    auto& pending = requested_[type];
    pending = pending > 0 ? pending - 1 : 0;
  } else if (cell.tag != tag) {
    // React remounted the cell's root: the old views are gone.
    cell.tag = tag;
    cell.placed = {};
    unpreparedCells_ = true;
  }
  cell.values = values;
  cell.renderedKey = renderedKey;
  // The bindings, with the values JS rendered: React wrote them for `renderedKey`, so they are what the views show.
  std::vector<Binding> bindings;
  if (const auto* list = op.payload.isObject() ? op.payload.get_ptr("b") : nullptr; list != nullptr && list->isArray()) {
    bindings.reserve(list->size());
    for (const auto& entry : *list) {
      if (!entry.isArray() || entry.size() < 4) {
        continue;
      }
      Binding binding;
      binding.target = static_cast<Tag>(entry[0].asDouble());
      binding.text = entry[1].asDouble() == 1;
      binding.key = entry[2].isString() ? entry[2].getString() : std::string();
      binding.propKey = binding.text || binding.key.empty() ? LoomPropKey{0} : LoomPropKeys::idOf(binding.key);
      binding.program = static_cast<uint32_t>(entry[3].asDouble());
      binding.layout = binding.text || isLayoutKey(binding.key);
      bindings.push_back(std::move(binding));
    }
  }
  // What the views show is what React wrote, which native does not know exactly (React may have rendered before the
  // item's fields arrived, or another item than the one native bound since): the next bind writes every binding.
  cell.bindings = std::move(bindings);
  if (fresh) {
    publishCellKey(slot, cell.key);
    free_[type].push_back(slot);
  }
  if (values && cell.attached && renderedKey == cell.key) {
    // JS rendered the item this values-mode cell was assigned: it can be measured now.
    core_.invalidateSize(renderedKey);
  } else if (!values && cell.attached) {
    changed_.insert(cell.key); // React wrote its views: native writes the bound item's values again
  }
  dirty_ = true;
}

namespace {
/** `object` (an object value or null) with `id` set to `value`, or removed when there is none: a new object, since
 * values are shared. */
LoomValue withMember(const LoomValue& object, const std::string& id, std::optional<LoomValue> value) {
  auto* out = new LoomObject();
  if (const auto* before = object.object()) {
    out->items = before->items;
  }
  auto found = std::find_if(out->items.begin(), out->items.end(), [&](const auto& item) { return item.first == id; });
  if (!value) {
    if (found != out->items.end()) {
      out->items.erase(found);
    }
  } else if (found != out->items.end()) {
    found->second = std::move(*value);
  } else {
    out->items.emplace_back(id, std::move(*value));
  }
  return LoomValue::adopt(out);
}

/** A transform value held parsed, as the renderer's props hold it (`LoomProps::hoisted`); as it is when it has an op
 * the parsed form does not represent. */
LoomValue transformOf(const LoomValue& value) {
  const auto* array = value.array();
  auto* transform = array != nullptr ? LoomTransform::parse(*array) : nullptr;
  return transform != nullptr ? LoomValue::adopt(transform) : value;
}

/** A prop key resolved once. */
LoomPropKey keyOf(std::string_view name) {
  return LoomPropKeys::idOf(name);
}
} // namespace

// `[key]` and `[id, value, deleted]`.
void ListController::signal(const ListOp& op) {
  if (op.words.empty() || !op.payload.isArray() || op.payload.size() < 2) {
    return;
  }
  const auto key = static_cast<Key>(op.words[0]);
  const std::string id = op.payload[0].isString() ? op.payload[0].getString() : jsToString(LoomValue::fromDynamic(op.payload[0]));
  if (op.payload.size() > 3 && op.payload[3].isNumber()) {
    // A cell-scoped signal (`[id, value, deleted, slot]`): written only while the cell shows the item it was written
    // for; a cell that moved on started over.
    const auto slot = static_cast<size_t>(op.payload[3].asDouble());
    if (slot >= cells_.size() || !cells_[slot].live || cells_[slot].key != key) {
      return;
    }
    cells_[slot].signals = withMember(cells_[slot].signals, id, LoomValue::fromDynamic(op.payload[1]));
    changed_.insert(key);
    dirty_ = true;
    return;
  }
  auto& values = signals_[key];
  const bool deleted = op.payload.size() > 2 && op.payload[2].isBool() && op.payload[2].getBool();
  values = withMember(values, id, deleted ? std::optional<LoomValue>() : LoomValue::fromDynamic(op.payload[1]));
  changed_.insert(key);
  dirty_ = true;
}

void ListController::command(const std::vector<double>& w) {
  if (w.size() < 4) {
    return;
  }
  const int cmd = static_cast<int>(w[0]);
  const uint32_t n = core_.size();
  switch (cmd) {
    case 1: { // scrollToIndex(index, align | animated << 3, offset)
      const auto alignWord = static_cast<int>(w[2]);
      const auto align = static_cast<Align>(alignWord & 7);
      const auto index = static_cast<uint32_t>(std::max(0.0, w[1]));
      if ((alignWord & 8) != 0) {
        beginAnimatedScroll(index, align, static_cast<float>(w[3]), false, 0);
      } else {
        core_.jumpToIndex(index, align, static_cast<float>(w[3]));
      }
      break;
    }
    case 2: { // scrollToKey(key, align | animated << 3, offset)
      const auto alignWord = static_cast<int>(w[2]);
      const auto align = static_cast<Align>(alignWord & 7);
      const auto found = core_.indexOf(static_cast<Key>(w[1]));
      if (found < 0) {
        break;
      }
      if ((alignWord & 8) != 0) {
        beginAnimatedScroll(static_cast<uint32_t>(found), align, static_cast<float>(w[3]), false, 0);
      } else {
        core_.jumpToIndex(static_cast<uint32_t>(found), align, static_cast<float>(w[3]));
      }
      break;
    }
    case 3: { // scrollToOffset(reported, animated)
      const bool animated = w[2] != 0;
      // Clamped to the scrollable range, as a ScrollView clamps it (apps scroll to minus a header inset).
      const double native = std::clamp(
          core_.nativeOffsetFor(w[1]), 0.0, std::max(0.0, static_cast<double>(core_.contentSize()) - lastViewport_));
      const double distance = std::fabs(native - lastScroll_);
      if (distance < 2.0 * lastViewport_ || n == 0) {
        pendingOffset_ = {true, native, animated};
        animated_ = {};
      } else {
        const double fraction = std::clamp(w[1] / std::max(1.0, static_cast<double>(core_.contentSize())), 0.0, 1.0);
        const auto index = static_cast<uint32_t>(fraction * (n - 1));
        if (animated) {
          beginAnimatedScroll(index, Align::Start, 0, true, native);
        } else {
          core_.jumpToIndex(index, Align::Start, 0);
        }
      }
      break;
    }
    case 4: // scrollToEnd(animated)
      if (n > 0) {
        if (w[1] != 0) {
          beginAnimatedScroll(n - 1, Align::End, core_.config().padEnd, false, 0);
        } else {
          core_.jumpToEnd();
        }
      }
      break;
    case 5: // scrollToStart(animated)
      if (n > 0) {
        if (w[1] != 0) {
          beginAnimatedScroll(0, Align::Start, core_.config().padStart, false, 0);
        } else {
          core_.jumpToIndex(0, Align::Start, core_.config().padStart);
        }
      }
      break;
    case 6: // the app confirmed (1) or rejected (0) a reorder
      if (w[1] == 0) {
        core_.cancelOverlay();
        overlayWaiting_ = false;
      } else if (core_.overlayActive()) {
        // The data change that confirms it is on its way; if it never arrives the rows go back.
        overlayWaiting_ = true;
        overlayDeadline_ = std::chrono::steady_clock::now() + kOverlayTimeout;
      }
      break;
    default:
      break;
  }
  dirty_ = true;
}

void ListController::beginAnimatedScroll(uint32_t index, Align align, float offset, bool hasFinal, double final) {
  const uint32_t n = core_.size();
  if (n == 0) {
    return;
  }
  index = std::min(index, n - 1);
  animated_ = {};
  const auto anchor = core_.anchor();
  const double viewport = lastViewport_ > 0 ? lastViewport_ : 320.0;
  const double rowsPerViewport = std::max(1.0, viewport / std::max(1.0f, core_.averageAdvance()));
  const double distance = std::fabs(static_cast<double>(index) - static_cast<double>(anchor.index));
  if (distance <= 2.0 * rowsPerViewport) {
    // Close: one host animation to the exact offset. The rows it crosses are placed and measured now.
    measureAll_ = true;
    core_.ensurePlacedThrough(index);
    measureAll_ = false;
    double target = final;
    if (hasFinal || core_.offsetOfIndex(index, align, offset, static_cast<float>(viewport), target)) {
      pendingOffset_ = {true, target, true};
      return;
    }
    core_.jumpToIndex(index, align, offset);
    return;
  }
  // Far: jump to one viewport before the target, then the host animates the last viewport, so the animation never
  // meets an unmeasured row and JS never runs per frame.
  const auto rows = static_cast<uint32_t>(rowsPerViewport);
  uint32_t pre = index;
  if (index >= anchor.index) {
    pre = index > rows ? index - rows : 0;
  } else {
    pre = std::min<uint32_t>(n - 1, index + rows);
  }
  if (pre == index) {
    core_.jumpToIndex(index, align, offset);
    return;
  }
  animated_.active = true;
  animated_.index = index;
  animated_.key = core_.keyAt(index);
  animated_.align = align;
  animated_.offset = offset;
  animated_.hasFinal = hasFinal;
  animated_.final = final;
  core_.jumpToIndex(pre, Align::Start, 0);
}

bool ListController::tryFinishAnimatedScroll() {
  if (!animated_.active || !animated_.preJumped) {
    return false;
  }
  uint32_t index = animated_.index;
  if (animated_.key != kNoKey) {
    const int64_t current = core_.indexOf(animated_.key);
    if (current >= 0) {
      index = static_cast<uint32_t>(current);
    } else if (!animated_.hasFinal) {
      animated_ = {}; // the destination key is gone; the pre-jump stays where it is
      return false;
    }
  }
  measureAll_ = true;
  core_.ensurePlacedThrough(index);
  measureAll_ = false;
  double target = animated_.final;
  bool have = animated_.hasFinal || core_.offsetOfIndex(index, animated_.align, animated_.offset, lastViewport_, target);
  if (!have || core_.anyPendingInRange(target, target + lastViewport_)) {
    return false; // the destination still has rows without sizes; the next step measures them
  }
  pendingOffset_ = {true, target, true};
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Binding

int32_t ListController::cellOf(Key key) const {
  const auto found = rows_.find(key);
  return found == rows_.end() ? -1 : static_cast<int32_t>(found->second);
}

EvalContext ListController::contextFor(Key key, int64_t index, const Cell* cell) const {
  EvalContext context;
  const auto fieldsOf = [&](Key k) -> const FieldRow* {
    const auto found = fields_.find(k);
    return found == fields_.end() ? nullptr : &found->second;
  };
  context.fields[0] = fieldsOf(key);
  if (anyNeighbourReads_ && index >= 0) {
    if (index > 0) {
      context.fields[1] = fieldsOf(core_.keyAt(static_cast<uint32_t>(index - 1)));
    }
    if (static_cast<uint32_t>(index) + 1 < core_.size()) {
      context.fields[2] = fieldsOf(core_.keyAt(static_cast<uint32_t>(index + 1)));
    }
  }
  context.index = static_cast<double>(std::max<int64_t>(0, index));
  const auto signals = signals_.find(key);
  context.signals = signals == signals_.end() ? nullptr : &signals->second;
  context.cellSignals = cell != nullptr && cell->signals.isObject() ? &cell->signals : nullptr;
  return context;
}

void ListController::publishCellKey(uint32_t slot, Key key) {
  if (slot < kMaxCells) {
    host_->cellKeys[slot].store(key, std::memory_order_release);
  }
}

bool ListController::bindCell(loom::NodeTree& renderer, uint32_t slot, Key key) {
  Cell& cell = cells_[slot];
  bool layoutChanged = cell.key != key;
  if (layoutChanged) {
    cell.signals = LoomValue(); // cell-scoped state starts over for the new item
  }
  cell.key = key;
  publishCellKey(slot, key);
  if (cell.values) {
    return layoutChanged; // JS renders it (an `assign` event)
  }
  const auto context = contextFor(key, core_.indexOf(key), &cell);
  // One patch per view: the bindings of one node are written together.
  std::vector<std::pair<Tag, LoomProps>> patches;
  bool wrote = false;
  for (auto& binding : cell.bindings) {
    if (binding.program >= programs_.size()) {
      continue;
    }
    auto value = evaluate(programs_[binding.program], context);
    if (binding.text) {
      value = jsTextOf(value);
    }
    if (binding.hasLast && binding.last == value) {
      continue;
    }
    wrote = true;
    layoutChanged = layoutChanged || binding.layout;
    if (binding.text) {
      renderer.setText(binding.target, value.getString());
    } else {
      auto it = std::find_if(patches.begin(), patches.end(), [&](const auto& p) { return p.first == binding.target; });
      if (it == patches.end()) {
        patches.emplace_back(binding.target, LoomProps());
        it = patches.end() - 1;
      }
      it->second.set(
          binding.propKey,
          binding.propKey == LoomKey::Transform ? transformOf(value) : value);
    }
    binding.last = std::move(value);
    binding.hasLast = true;
  }
  for (const auto& [target, patch] : patches) {
    renderer.updateProps(target, patch);
  }
  if (wrote) {
    ++cell.contentVersion;
    ++bindCount_;
  }
  return layoutChanged;
}

void ListController::rebindRow(loom::NodeTree& renderer, Key key) {
  const auto found = rows_.find(key);
  if (found == rows_.end()) {
    // Not in a cell now: the size it was measured at may not hold for its new values. It is measured again when it is
    // placed next (a cheap mark; nothing is laid out for a row no cell shows). A free cell still showing it shows old
    // values: hidden until it is bound again.
    core_.invalidateSize(key);
    for (auto& cell : cells_) {
      if (cell.live && !cell.attached && cell.key == key) {
        hideCell(renderer, cell);
      }
    }
    return;
  }
  Cell& cell = cells_[found->second];
  if (cell.values) {
    // A values-mode row whose item changed: JS renders it again.
    assignments_.emplace_back(found->second, key);
    return;
  }
  if (bindCell(renderer, found->second, key)) {
    core_.invalidateSize(key); // the next plan places it again, measuring it as it goes
  }
}

int32_t ListController::takeFree(uint32_t type, Key key) {
  auto found = free_.find(type);
  if (found == free_.end() || found->second.empty()) {
    return -1;
  }
  auto& list = found->second;
  // A cell that still shows this item (scrolled away and back) binds with no patch at all.
  for (size_t i = list.size(); i-- > 0;) {
    if (cells_[list[i]].key == key) {
      const uint32_t slot = list[i];
      list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
      return static_cast<int32_t>(slot);
    }
  }
  const uint32_t slot = list.back();
  list.pop_back();
  return static_cast<int32_t>(slot);
}

int32_t ListController::stealCell(uint32_t type) {
  // The bound row of this type farthest from the viewport, if it is off screen: the core trims it in this plan, or
  // binds it again from the pool once the pool has grown.
  const double center = lastScroll_ + lastViewport_ * 0.5;
  int32_t best = -1;
  double bestDistance = lastViewport_ * 1.0;
  Key bestKey = kNoKey;
  for (const auto& [key, slot] : rows_) {
    const Cell& cell = cells_[slot];
    if (cell.type != type) {
      continue;
    }
    const Placement* placement = core_.attachedPlacement(key);
    if (placement == nullptr) {
      continue; // bound in this plan (not attached yet): it is one of the rows being placed now
    }
    const double distance = std::fabs(placement->start + placement->size * 0.5 - center) - placement->size * 0.5;
    if (distance > bestDistance) {
      bestDistance = distance;
      best = static_cast<int32_t>(slot);
      bestKey = key;
    }
  }
  if (best >= 0) {
    rows_.erase(bestKey);
    cells_[static_cast<size_t>(best)].attached = false;
    if (core_.attachedPlacement(bestKey) != nullptr) {
      orphans_.push_back(bestKey); // still placed: it takes a cell again once one is free (`applyFrame`)
    }
  }
  return best;
}

int32_t ListController::ensureCell(loom::NodeTree& renderer, Key key, bool mustFill) {
  const Record* record = core_.record(key);
  if (record == nullptr) {
    return -1;
  }
  const auto bound = rows_.find(key);
  if (bound != rows_.end()) {
    if (cells_[bound->second].type == record->type) {
      return static_cast<int32_t>(bound->second);
    }
    releaseRow(renderer, key); // the item's type changed: it moves to a cell of its new type
  }
  if (fields_.count(key) == 0) {
    if (requestedFields_.count(key) == 0) {
      needFields_.insert(key);
    }
    return -1;
  }
  int32_t slot = takeFree(record->type, key);
  if (slot < 0 && mustFill) {
    slot = stealCell(record->type);
  }
  if (slot < 0) {
    starved_[record->type].push_back(key);
    return -1;
  }
  Cell& cell = cells_[static_cast<size_t>(slot)];
  cell.attached = true;
  rows_[key] = static_cast<uint32_t>(slot);
  if (cell.values) {
    const bool already = cell.key == key && cell.renderedKey == key;
    cell.key = key;
    publishCellKey(static_cast<uint32_t>(slot), key);
    if (!already) {
      assignments_.emplace_back(static_cast<uint32_t>(slot), key);
    }
  } else {
    bindCell(renderer, static_cast<uint32_t>(slot), key);
  }
  return slot;
}

void ListController::hideCell(loom::NodeTree& renderer, Cell& cell) {
  if (cell.shown) {
    LoomProps patch;
    patch.set(LoomKey::Display, "none");
    renderer.updateProps(cell.tag, patch);
    if (cell.placed.positioned) {
      cell.placed.flex = false;
    }
    cell.shown = false;
  }
}

void ListController::releaseRow(loom::NodeTree& renderer, Key key, bool linger) {
  const auto found = rows_.find(key);
  if (found == rows_.end()) {
    return;
  }
  const uint32_t slot = found->second;
  rows_.erase(found);
  Cell& cell = cells_[slot];
  cell.attached = false;
  // Not rebound: it keeps showing this item until it takes another one (scrolling back costs nothing).
  if (!linger) {
    hideCell(renderer, cell);
  }
  free_[cell.type].push_back(slot);
  releasedRows_ = true;
}

void ListController::applyPlacement(loom::NodeTree& renderer, Cell& cell, const Placement& placement, bool animate) {
  auto& placed = cell.placed;
  // `itemTransition`: a row that stays bound to its cell moves to its new place natively (LoomTransitions) when the
  // data around it changes. Anything else (a cell bound to another row, a scroll correction, a jump) takes a new
  // transition id, which places it at once.
  LoomProps transition;
  if (itemDuration_ > 0) {
    const bool keep = animate && cell.placed.positioned && cell.transitionKey == placement.key && cell.transitionId >= 0;
    if (!keep) {
      static const LoomPropKey kTransition = LoomPropKeys::idOf("transition");
      auto* object = new LoomObject();
      object->items.emplace_back("duration", LoomValue(itemDuration_));
      object->items.emplace_back("delay", LoomValue(itemDelay_));
      object->items.emplace_back("easing", LoomValue(itemEasing_));
      auto* properties = new LoomArray();
      properties->items.emplace_back(LoomValue("layout"));
      object->items.emplace_back("properties", LoomValue::adopt(properties));
      cell.transitionId = ++nextTransitionId_;
      object->items.emplace_back("id", LoomValue(cell.transitionId));
      transition.set(kTransition, LoomValue::adopt(object));
    }
    cell.transitionKey = placement.key;
  } else if (cell.transitionId >= 0) {
    static const LoomPropKey kTransition = LoomPropKeys::idOf("transition");
    transition.set(kTransition, LoomValue());
    cell.transitionId = -1;
  }
  // Right-to-left (the list's resolved direction): a horizontal list places its rows from the content's right edge
  // (`left` counted from it, as the scroll content is laid out), a vertical grid anchors its columns at the right.
  const bool rtl = renderer.isRtl(tag_);
  const LoomPropKey startKey = horizontal_ ? LoomKey::Left : LoomKey::Top;
  const LoomPropKey crossKey = horizontal_ ? LoomKey::Top : rtl ? LoomKey::Right : LoomKey::Left;
  // Under right-to-left the x-axis start padding is the right one.
  const double xShift = rtl ? config_.padStartRtl - (horizontal_ ? config_.padStart : config_.padCrossStart) : 0;
  const double start = !horizontal_ ? placement.start
      : rtl ? rtlContent_ - (placement.start + xShift) - placement.size
            : placement.start;
  const double cross = horizontal_ ? placement.cross : placement.cross + xShift;
  const LoomPropKey widthKey = horizontal_ ? LoomKey::Height : LoomKey::Width;
  LoomProps patch;
  if (!placed.positioned) {
    patch.set(LoomKey::Position, "absolute");
  }
  if (placed.flex != true) {
    patch.set(LoomKey::Display, "flex");
  }
  if (placed.rtl != rtl && !horizontal_) {
    patch.set(rtl ? LoomKey::Left : LoomKey::Right, LoomValue());
    placed.cross.reset();
  }
  if (placed.start != start) {
    patch.set(startKey, start);
  }
  if (placed.cross != cross) {
    patch.set(crossKey, cross);
  }
  if (placed.width != static_cast<double>(placement.width)) {
    patch.set(widthKey, static_cast<double>(placement.width));
  }
  if (!transition.empty()) {
    patch.merge(transition);
  }
  if (!patch.empty()) {
    renderer.updateProps(cell.tag, patch);
  }
  placed = {true, true, start, cross, placement.width, rtl};
  cell.start = placement.start;
  cell.size = placement.size;
  cell.shown = true;
}

void ListController::applyCross(loom::NodeTree& renderer, Cell& cell, float width) {
  // Shown at the width it is measured at: the start is set once the core has placed it (`applyFrame`).
  auto& placed = cell.placed;
  LoomProps patch;
  if (!placed.positioned) {
    placed = {};
    placed.positioned = true;
    patch.set(LoomKey::Position, "absolute");
  }
  if (placed.flex != true) {
    patch.set(LoomKey::Display, "flex");
    placed.flex = true;
  }
  if (!placed.width || std::fabs(*placed.width - width) >= 0.01) {
    patch.set(horizontal_ ? LoomKey::Height : LoomKey::Width, static_cast<double>(width));
    placed.width = width;
  }
  if (!patch.empty()) {
    renderer.updateProps(cell.tag, patch);
  }
  cell.shown = true;
}

bool ListController::measure(loom::NodeTree& renderer, Key key, float width, bool mustFill, float& size) {
  if (!mustFill && !measureAll_ && rows_.count(key) == 0) {
    if (leadBinds_ >= leadBudget_) {
      return false; // the lead zone continues in the next step (the UI apply budget)
    }
  }
  const int32_t slot = ensureCell(renderer, key, mustFill || measureAll_);
  if (slot < 0) {
    return false;
  }
  if (!mustFill) {
    ++leadBinds_;
  }
  Cell& cell = cells_[static_cast<size_t>(slot)];
  if (cell.values && cell.renderedKey != key) {
    return false; // JS renders it first
  }
  applyCross(renderer, cell, width);
  float w = 0;
  float h = 0;
  if (!sizeOfSubtree(renderer, cell.tag, width, horizontal_, w, h)) {
    layoutRetry_ = true;
    return false;
  }
  size = horizontal_ ? w : h;
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// One step

void ListController::hideLingering(loom::NodeTree& renderer, bool all) {
  const double top = lastScroll_;
  const double bottom = lastScroll_ + lastViewport_;
  for (auto& cell : cells_) {
    if (!cell.live || cell.attached || !cell.shown) {
      continue;
    }
    if (all || (cell.start < bottom && cell.start + cell.size > top)) {
      hideCell(renderer, cell);
    }
  }
}

void ListController::applyFrame(loom::NodeTree& renderer, const Frame& frame) {
  if (horizontal_ && renderer.isRtl(tag_) && frame.contentSize != rtlContent_) {
    // Rows sit at their distance from the content's right edge: a new content length moves every placed row.
    rtlContent_ = frame.contentSize;
    for (auto& cell : cells_) {
      if (cell.live && cell.shown && cell.placed.start.has_value()) {
        if (const Placement* placement = core_.attachedPlacement(cell.key)) {
          applyPlacement(renderer, cell, *placement);
        }
      }
    }
  }
  // The cell of a row dragged out to another list stays with it: the host holds that view for the drag, and the row
  // takes it back if it returns. It is freed once the drag settles without the row in this list.
  const auto& drag = core_.dragState();
  const Key floating = drag.active && drag.floating ? drag.key : kNoKey;
  if (floatedKey_ != kNoKey && floatedKey_ != floating) {
    if (core_.indexOf(floatedKey_) < 0) {
      releaseRow(renderer, floatedKey_, false);
    }
    floatedKey_ = kNoKey;
  }
  for (const Key key : frame.detach) {
    if (floating != kNoKey && key == floating) {
      floatedKey_ = key;
      continue;
    }
    releaseRow(renderer, key, true);
  }
  const auto place = [&](const Placement& p) {
    if (p.key == kForeignKey) {
      return; // a gap for a row of another list: nothing to draw
    }
    if (p.pending) {
      // Not measured yet: nothing is drawn for it (its cell, if it has one, stays hidden until it is).
      const auto found = rows_.find(p.key);
      if (found != rows_.end()) {
        hideCell(renderer, cells_[found->second]);
      }
      return;
    }
    int32_t slot = cellOf(p.key);
    if (slot < 0) {
      // A row placed from its cached size (scrolled back to): it binds now, from the pool.
      slot = ensureCell(renderer, p.key, true);
    }
    if (slot < 0) {
      return;
    }
    Cell& cell = cells_[static_cast<size_t>(slot)];
    if (cell.values && cell.renderedKey != p.key) {
      hideCell(renderer, cell);
      if (std::find(awaitingRender_.begin(), awaitingRender_.end(), p.key) == awaitingRender_.end()) {
        awaitingRender_.push_back(p.key);
      }
      return;
    }
    applyPlacement(renderer, cell, p);
  };
  if (!awaitingRender_.empty()) {
    std::vector<Key> waiting;
    waiting.swap(awaitingRender_);
    for (const Key key : waiting) {
      const auto found = rows_.find(key);
      const Placement* placement = core_.attachedPlacement(key);
      if (found == rows_.end() || placement == nullptr) {
        continue; // released or detached: nothing to place
      }
      if (placement->pending || cells_[found->second].renderedKey != key) {
        awaitingRender_.push_back(key);
        continue;
      }
      applyPlacement(renderer, cells_[found->second], *placement);
    }
  }
  for (const auto& p : frame.attach) {
    place(p);
  }
  const bool settledMove = !frame.jump && !frame.hasOffset() && frame.shift == 0;
  for (const auto& p : frame.move) {
    // The lifted row follows the finger; its own slot changes are not animated.
    const bool lifted = core_.overlayActive() && core_.dragState().key == p.key;
    if (settledMove && itemDuration_ > 0 && !lifted) {
      const auto found = rows_.find(p.key);
      if (!p.pending && found != rows_.end() && cells_[found->second].renderedKey == p.key) {
        applyPlacement(renderer, cells_[found->second], p, true);
        continue;
      }
    }
    place(p);
  }
  if (!orphans_.empty()) {
    // Rows whose cell went to a visible row earlier in this step and that the core kept placed.
    std::vector<Key> orphans;
    orphans.swap(orphans_);
    for (const Key key : orphans) {
      const Placement* placement = core_.attachedPlacement(key);
      if (placement != nullptr && rows_.count(key) == 0) {
        place(*placement);
        if (rows_.count(key) == 0) {
          orphans_.push_back(key);
        }
      }
    }
  }
  // A cell made visible by measuring its row has no place yet: it takes the core's placement now, or stays hidden.
  for (auto& cell : cells_) {
    if (!cell.live || !cell.attached || !cell.shown || cell.placed.start.has_value()) {
      continue;
    }
    const Placement* placement = core_.attachedPlacement(cell.key);
    if (placement != nullptr && !placement->pending && (!cell.values || cell.renderedKey == cell.key)) {
      applyPlacement(renderer, cell, *placement);
    } else {
      hideCell(renderer, cell);
    }
  }
  // The places moved (a jump or a shift): a free cell left shown is at a place that is not its item's any more.
  hideLingering(renderer, lingeringMoved_ || frame.hasOffset() || frame.shift != 0);
  lingeringMoved_ = false;
}

void ListController::commitTree(loom::NodeTree& renderer) {
  const Tag root = renderer.rootTag();
  if (root != 0) {
    renderer.applyChanges();
  }
}

Tag ListController::rootTagOf(Key key) const {
  const auto found = rows_.find(key);
  return found == rows_.end() ? 0 : cells_[found->second].tag;
}

Key ListController::keyOfRowTag(Tag rowTag) const {
  for (const auto& [key, slot] : rows_) {
    if (cells_[slot].tag == rowTag) {
      return key;
    }
  }
  return kNoKey;
}

void ListController::publishHostProps(loom::NodeTree& renderer, const Frame& frame) {
  static const LoomPropKey kContentSize = keyOf("loomContentSize");
  static const LoomPropKey kMap = keyOf("loomMap");
  static const LoomPropKey kOffset = keyOf("loomOffset");
  static const LoomPropKey kAnimateTo = keyOf("loomAnimateTo");
  static const LoomPropKey kShift = keyOf("loomShift");
  static const LoomPropKey kSticky = keyOf("loomSticky");
  static const LoomPropKey kHold = keyOf("loomHold");
  static const LoomPropKey kRows = keyOf("loomRows");
  static const LoomPropKey kBlank = keyOf("loomBlank");
  const auto array = [](std::initializer_list<LoomValue> items) {
    auto* out = new LoomArray();
    out->items.assign(items);
    return LoomValue::adopt(out);
  };
  LoomProps patch;
  if (frame.contentSize != lastContentSize_) {
    lastContentSize_ = frame.contentSize;
    patch.set(kContentSize, static_cast<double>(frame.contentSize));
  }
  if (!mapSent_ || !(frame.map == lastMap_)) {
    mapSent_ = true;
    lastMap_ = frame.map;
    patch.set(kMap, array({static_cast<double>(frame.map.x0), static_cast<double>(frame.map.bias)}));
  }
  // `[value, seq]`: the sequence makes a repeated value a new prop, so a second jump to the same offset still applies.
  const bool releasing = !released_ && frame.pendingVisible == 0;
  if (!released_ && !releasing) {
    if (frame.hasOffset() || frame.shift != 0) {
      offsetHeld_ = true;
    }
  } else if (offsetHeld_ && !frame.hasOffset() && !pendingOffset_.set) {
    // Within the content this frame publishes: estimates settled while it was held, and no earlier content size
    // clamped it on the host as one does a sent offset.
    const double offset = std::min(lastScroll_, std::max(0.0, static_cast<double>(frame.contentSize) - lastViewport_));
    if (offset != lastScroll_) {
      lastScroll_ = offset;
      host_->offset.store(offset, std::memory_order_relaxed);
    }
    patch.set(kOffset, array({offset, static_cast<int64_t>(sentSeq())}));
  } else if (frame.hasOffset()) {
    patch.set(kOffset, array({static_cast<double>(frame.setOffset), static_cast<int64_t>(sentSeq())}));
  } else if (pendingOffset_.set) {
    patch.set(
        pendingOffset_.animated ? kAnimateTo : kOffset,
        array({static_cast<double>(pendingOffset_.offset), static_cast<int64_t>(sentSeq())}));
    pendingOffset_.set = false;
    animated_ = {};
  } else if (frame.shift != 0) {
    patch.set(kShift, array({static_cast<double>(frame.shift), static_cast<int64_t>(sentSeq())}));
  }
  if (releasing) {
    offsetHeld_ = false;
  }
  std::vector<double> sticky;
  if (frame.sticky.present) {
    const Tag root = rootTagOf(frame.sticky.key);
    const double next = std::isinf(frame.sticky.nextStart) ? -1.0 : frame.sticky.nextStart;
    sticky = {1.0, static_cast<double>(root), frame.sticky.flowStart, frame.sticky.size, next};
  } else {
    sticky = {0.0};
  }
  if (sticky != lastSticky_) {
    lastSticky_ = sticky;
    auto* out = new LoomArray();
    out->items.assign(sticky.begin(), sticky.end());
    patch.set(kSticky, LoomValue::adopt(out));
  }
  if (releasing) {
    // The first frame whose visible rows are all there: the host shows the list from here.
    released_ = true;
    patch.set(kHold, false);
    for (const Tag cell : renderer.takeRestoredChildren(tag_)) {
      renderer.removeChild(tag_, cell); // a replayed list's cells: its own show from this frame
    }
  }
  if (testHooks_) {
    // Bench-only: each bound row's placement and content version, so the host can verify at draw time that nothing
    // visible is drawn at a stale position or with content that changed while it was on screen.
    auto* rows = new LoomArray();
    for (const auto& [key, slot] : rows_) {
      const Placement* placement = core_.attachedPlacement(key);
      if (placement == nullptr || !cells_[slot].shown) {
        continue;
      }
      rows->items.push_back(array(
          {static_cast<double>(cells_[slot].tag),
           static_cast<double>(key),
           static_cast<double>(placement->start),
           static_cast<double>(placement->size),
           static_cast<double>(cells_[slot].contentVersion)}));
    }
    patch.set(kRows, LoomValue::adopt(rows));
    patch.set(kBlank, static_cast<double>(core_.visiblePendingPx(lastScroll_, lastViewport_)));
  }
  if (!patch.empty()) {
    renderer.updateProps(tag_, patch);
  }
}

void ListController::handleRefresh(loom::NodeTree& renderer) {
  if (host_->refreshPending.exchange(0, std::memory_order_acquire) == 0) {
    return;
  }
  renderer.sendEvent(tag_, "topLoomListEvent", folly::dynamic::object("type", "refresh"));
}

void ListController::handleForeign(loom::NodeTree& renderer, std::chrono::steady_clock::time_point now) {
  HostState::ForeignOp op;
  {
    std::lock_guard lock(host_->foreignMutex);
    op = host_->foreignOp;
    host_->foreignOp.op = 0;
  }
  if (op.op == 0) {
    return;
  }
  if (op.op == 1) {
    if (core_.foreignActive()) {
      core_.dragTo(op.center, op.cross);
    } else {
      core_.enterForeign(static_cast<float>(op.size), op.center, op.cross);
    }
  } else if (op.op == 2) {
    if (core_.foreignActive()) {
      core_.cancelOverlay();
    }
  } else if (op.op == 3 && core_.foreignActive()) {
    const auto state = core_.endDrag();
    overlayWaiting_ = true;
    overlayDeadline_ = now + kOverlayTimeout;
    ListInbox& inbox = ListInbox::get();
    renderer.sendEvent(
        tag_,
        "topLoomListEvent",
        folly::dynamic::object("type", "reorderIn")("source", inbox.instanceOf(op.sourceTag))(
            "key", static_cast<double>(inbox.draggedKeyOf(op.sourceTag)))("to", state.toIndex));
  }
}

void ListController::handleDrag(loom::NodeTree& renderer) {
  const int phase = host_->dragPhase.exchange(0, std::memory_order_acquire);
  const auto now = std::chrono::steady_clock::now();
  if (overlayWaiting_ && core_.overlayActive() && now > overlayDeadline_) {
    // The app never confirmed or applied the move: rows go back to the store order.
    overlayWaiting_ = false;
    core_.cancelOverlay();
  } else if (!core_.overlayActive()) {
    overlayWaiting_ = false;
  }
  if (phase == 1) {
    const bool lifted = core_.beginDrag(keyOfRowTag(static_cast<Tag>(host_->dragKey.load(std::memory_order_relaxed))));
    if (lifted) {
      host_->draggedKey.store(core_.dragState().key, std::memory_order_relaxed);
    }
    host_->dragStatus.store(!lifted ? 2 : core_.freeDrag() ? 3 : 1, std::memory_order_release);
  } else if (phase == 2) {
    core_.dragTo(host_->dragCenter.load(std::memory_order_relaxed), host_->dragCross.load(std::memory_order_relaxed));
  } else if (phase == 3) {
    const auto state = core_.endDrag();
    if (state.active && state.fromIndex == state.toIndex) {
      core_.cancelOverlay();
    } else if (state.active) {
      overlayWaiting_ = true;
      overlayDeadline_ = now + kOverlayTimeout;
      renderer.sendEvent(
          tag_,
          "topLoomListEvent",
          folly::dynamic::object("type", "reorder")("key", static_cast<double>(state.key))("from", state.fromIndex)(
              "to", state.toIndex));
    }
  } else if (phase == 4) {
    core_.endDrag();
    core_.cancelOverlay();
  } else if (phase == 5) {
    core_.floatDrag();
  } else if (phase == 6) {
    // A move of a row whose list has a group: it takes its slot back first when it had left for another list.
    const double center = host_->dragCenter.load(std::memory_order_relaxed);
    const double cross = host_->dragCross.load(std::memory_order_relaxed);
    if (core_.dragState().floating) {
      core_.unfloatDrag(center, cross);
    } else {
      core_.dragTo(center, cross);
    }
  } else if (phase == 8) {
    // Dropped on another list: this one closes the row's slot and waits for the app to remove it.
    core_.floatDrag();
    const auto state = core_.endDrag();
    if (state.active) {
      overlayWaiting_ = true;
      overlayDeadline_ = now + kOverlayTimeout;
    }
  }
  handleForeign(renderer, now);
}

void ListController::requestCells(loom::NodeTree& renderer) {
  // Per type: the rows that found no cell, plus spares so the next rows of a fling find one (v2 plan 7.2: grow before
  // running out). JS mounts the cells hidden, each rendered with one of the keys, in one commit.
  std::unordered_map<uint32_t, uint32_t> bound;
  for (const auto& entry : rows_) {
    bound[cells_[entry.second].type]++;
  }
  std::unordered_set<uint32_t> types;
  for (const auto& entry : starved_) {
    types.insert(entry.first);
  }
  for (const auto& entry : bound) {
    types.insert(entry.first);
  }
  size_t liveCells = 0;
  for (const auto& cell : cells_) {
    liveCells += cell.live ? 1 : 0;
  }
  for (const uint32_t type : types) {
    const auto starvedIt = starved_.find(type);
    const uint32_t starved = starvedIt == starved_.end() ? 0 : static_cast<uint32_t>(starvedIt->second.size());
    const uint32_t spare = std::max(kMinSpare, bound[type] / 4);
    const auto freeIt = free_.find(type);
    const uint32_t freeCount = freeIt == free_.end() ? 0 : static_cast<uint32_t>(freeIt->second.size());
    const uint32_t want = starved + (freeCount < spare ? spare - freeCount : 0);
    const uint32_t asked = requested_[type];
    if (want <= asked) {
      continue;
    }
    const uint32_t count = std::min<uint32_t>(want - asked, static_cast<uint32_t>(kMaxCells - liveCells - asked));
    if (count == 0) {
      continue;
    }
    requested_[type] = asked + count;
    folly::dynamic keys = folly::dynamic::array();
    if (starvedIt != starved_.end()) {
      for (const Key key : starvedIt->second) {
        keys.push_back(static_cast<double>(key));
      }
    }
    renderer.sendEvent(
        tag_,
        "topLoomListEvent",
        folly::dynamic::object("type", "grow")("itemType", type)("count", count)("keys", std::move(keys)));
  }
  starved_.clear();
}

void ListController::emitEvents(loom::NodeTree& renderer, const Frame& frame, double scroll) {
  const auto now = std::chrono::steady_clock::now();
  const auto emit = [&](folly::dynamic payload) { renderer.sendEvent(tag_, "topLoomListEvent", std::move(payload)); };

  requestCells(renderer);
  if (!assignments_.empty()) {
    folly::dynamic slots = folly::dynamic::array();
    folly::dynamic keys = folly::dynamic::array();
    for (const auto& [slot, key] : assignments_) {
      slots.push_back(slot);
      keys.push_back(static_cast<double>(key));
    }
    assignments_.clear();
    emit(folly::dynamic::object("type", "assign")("slots", std::move(slots))("keys", std::move(keys)));
  }
  if (!needFields_.empty()) {
    folly::dynamic keys = folly::dynamic::array();
    for (const Key key : needFields_) {
      keys.push_back(static_cast<double>(key));
      requestedFields_.insert(key);
    }
    needFields_.clear();
    emit(folly::dynamic::object("type", "need")("keys", std::move(keys)));
  }

  const auto anchor = core_.anchor();
  if (anchor.index != lastAnchorIndex_) {
    lastAnchorIndex_ = anchor.index;
    emit(folly::dynamic::object("type", "anchor")("key", static_cast<double>(anchor.key))("index", anchor.index)(
        "offset", anchor.offset));
  }
  if (frame.startReached) {
    emit(folly::dynamic::object("type", "startReached")("distance", scroll));
  }
  if (frame.endReached) {
    emit(folly::dynamic::object("type", "endReached")(
        "distance", std::max(0.0, static_cast<double>(frame.contentSize) - scroll - lastViewport_)));
  }
  if (!frame.viewable.entered.empty() || !frame.viewable.left.empty()) {
    folly::dynamic entered = folly::dynamic::array();
    folly::dynamic left = folly::dynamic::array();
    for (const Key key : frame.viewable.entered) {
      if (key == kForeignKey) {
        continue;
      }
      entered.push_back(static_cast<double>(key));
      shownPending_.push_back(key);
    }
    for (const Key key : frame.viewable.left) {
      if (key == kForeignKey) {
        continue;
      }
      left.push_back(static_cast<double>(key));
    }
    emit(folly::dynamic::object("type", "viewable")("entered", std::move(entered))("left", std::move(left)));
  }
  if (!shownPending_.empty() && !host_->touching.load(std::memory_order_relaxed) &&
      std::fabs(host_->velocity.load(std::memory_order_relaxed)) < 1.0) {
    // `onItemsShown`: batched once the scroll settles (no finger on the list, no momentum), for the app's async work
    // per item. A finger held still mid-drag reads as zero velocity, so velocity alone is not rest.
    folly::dynamic keys = folly::dynamic::array();
    for (const Key key : shownPending_) {
      if (core_.indexOf(key) >= 0) {
        keys.push_back(static_cast<double>(key));
      }
    }
    shownPending_.clear();
    if (!keys.empty()) {
      emit(folly::dynamic::object("type", "shown")("keys", std::move(keys)));
    }
  }
  if (viewableComputed_) {
    lastViewableAt_ = now;
  }
}

void ListController::step(loom::NodeTree& renderer) {
  host_->queued.store(false);
  dirty_ = false;
  if (!configured_) {
    return;
  }
  float width = 0;
  float height = 0;
  if (unpreparedCells_ || !sizeOfNode(renderer, tag_, width, height) || width <= 0 || height <= 0) {
    // Cells mounted in this commit (or a list without a box yet): one layout so their nodes exist in Yoga.
    commitTree(renderer);
    unpreparedCells_ = false;
    if (!sizeOfNode(renderer, tag_, width, height) || width <= 0 || height <= 0) {
      return;
    }
  }
  const float main = horizontal_ ? width : height;
  const float cross = horizontal_ ? height : width;
  lastViewport_ = main;
  lastCross_ = cross;
  leadBinds_ = 0;
  layoutRetry_ = false;
  releasedRows_ = false;

  handleDrag(renderer);
  handleRefresh(renderer);

  // Rows whose fields or signals changed: bound again in place (and measured again when their size can change).
  if (!changed_.empty()) {
    std::vector<Key> changed(changed_.begin(), changed_.end());
    changed_.clear();
    for (const Key key : changed) {
      rebindRow(renderer, key);
    }
  }

  PlanInput input;
  input.scroll = host_->offset.load(std::memory_order_relaxed);
  input.velocity = host_->velocity.load(std::memory_order_relaxed);
  input.viewport = main;
  input.cross = cross;
  // Viewability: on settle, and at most every 100 ms while scrolling.
  input.wantViewable =
      std::chrono::steady_clock::now() - lastViewableAt_ >= kViewableInterval || std::fabs(input.velocity) < 1.0;
  viewableComputed_ = input.wantViewable;
  lastScroll_ = input.scroll;

  // One plan: every row it places is bound and measured as it is placed (the measurer), so the frame is final.
  Frame frame = core_.plan(input);
  if (frame.hasOffset() && animated_.active && !animated_.preJumped) {
    animated_.preJumped = true; // the pre-jump is in this batch; the animation follows once the host applied it
  } else if (animated_.active && animated_.preJumped) {
    tryFinishAnimatedScroll();
  }

  // What the core moved the offset to is the host's offset from here on, so a step that runs before the host
  // republishes does not plan around the old one.
  if (frame.hasOffset()) {
    host_->offset.store(frame.setOffset, std::memory_order_relaxed);
    host_->velocity.store(0, std::memory_order_relaxed);
    lastScroll_ = frame.setOffset;
  } else if (frame.shift != 0) {
    host_->offset.store(host_->offset.load(std::memory_order_relaxed) + frame.shift, std::memory_order_relaxed);
    lastScroll_ += frame.shift;
  } else if (pendingOffset_.set && !pendingOffset_.animated) {
    host_->offset.store(pendingOffset_.offset, std::memory_order_relaxed);
  }

  const bool offsetCommanded = pendingOffset_.set && !pendingOffset_.animated;
  applyFrame(renderer, frame);
  rememberAverage();
  publishHostProps(renderer, frame);
  commitTree(renderer);
  // Layout parity: a row's size is cached from the layout it was measured in. Whatever changed the layout
  // since (the host's scale or fonts settling, an image's size, text measured in another context), the committed
  // layout is the truth: a shown row whose committed size differs is placed again from it in the next step.
  bool corrected = false;
  for (const auto& [key, slot] : rows_) {
    const Record* record = core_.record(key);
    float w = 0;
    float h = 0;
    if (record == nullptr || !record->measured || !cells_[slot].shown || !sizeOfNode(renderer, cells_[slot].tag, w, h)) {
      continue;
    }
    const float main = horizontal_ ? w : h;
    const float crossSize = horizontal_ ? h : w;
    if (std::fabs(main - record->size) > 0.5f && std::fabs(crossSize - record->sizeWidth) < 0.5f) {
      core_.setRowSize(key, main, crossSize);
      corrected = true;
    }
  }
  emitEvents(renderer, frame, frame.hasOffset() ? frame.setOffset : input.scroll);

  // More to do without JS: lead rows left for the next step (the budget), rows a released cell can take now, or a
  // layout that needed this commit first.
  const bool canProgress = corrected || layoutRetry_ || (frame.pendingRows > 0 && (leadBinds_ >= leadBudget_ || releasedRows_)) ||
      !changed_.empty() || (animated_.active && animated_.preJumped) || offsetCommanded;
  if (canProgress && host_->wake) {
    dirty_ = true;
    host_->wake();
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Manager

ListController& ListManager::controllerFor(Tag tag) {
  auto& slot = controllers_[tag];
  if (slot == nullptr) {
    auto host = ListInbox::get().add(tag);
    std::weak_ptr<ListManager> weak = weak_from_this();
    host->wake = [weak, tag] {
      if (auto self = weak.lock()) {
        self->wake(tag);
      }
    };
    slot = std::make_unique<ListController>(tag, std::move(host));
    slot->attach(current_);
  }
  return *slot;
}

ListController* ListManager::controller(Tag tag) {
  const auto found = controllers_.find(tag);
  return found == controllers_.end() ? nullptr : found->second.get();
}

void ListManager::wake(Tag tag) {
  if (!submit_) {
    return;
  }
  std::weak_ptr<ListManager> weak = weak_from_this();
  submit_([weak, tag](loom::NodeTree& tree) {
    if (auto self = weak.lock()) {
      self->stepFromHost(tree, tag);
    }
  });
}

namespace {

/** The tree the controllers work with, for the length of one callback. */
class TreeScope {
 public:
  TreeScope(std::unordered_map<Tag, std::unique_ptr<ListController>>& controllers, loom::NodeTree*& current, loom::NodeTree& tree)
      : controllers_(controllers), current_(current), previous_(current) {
    current_ = &tree;
    attachAll(&tree);
  }
  ~TreeScope() {
    current_ = previous_;
    attachAll(previous_);
  }

 private:
  void attachAll(loom::NodeTree* tree) {
    for (auto& entry : controllers_) {
      entry.second->attach(tree);
    }
  }

  std::unordered_map<Tag, std::unique_ptr<ListController>>& controllers_;
  loom::NodeTree*& current_;
  loom::NodeTree* previous_;
};

} // namespace

void ListManager::stepFromHost(loom::NodeTree& tree, Tag tag) {
  TreeScope scope(controllers_, current_, tree);
  const auto found = controllers_.find(tag);
  if (found != controllers_.end()) {
    found->second->step(tree);
  }
}

ListOp ListManager::decode(const loom::ChannelMessage& message) {
  const auto kind = static_cast<OpKind>(static_cast<int>(message.words[0]));
  const auto word = [&](size_t index) { return index < message.words.size() ? message.words[index] : 0.0; };
  ListOp op;
  op.code = kind;
  op.tag = message.tag;
  switch (kind) {
    case OpKind::Config:
    case OpKind::Command:
      op.words.assign(message.words.begin() + 1, message.words.end());
      break;
    case OpKind::Splice: {
      op.start = static_cast<uint32_t>(word(1));
      op.deleteCount = static_cast<uint32_t>(word(2));
      const auto count = static_cast<size_t>(word(3));
      op.rows.reserve(count);
      for (size_t i = 0; i < count; i++) {
        const size_t at = 4 + i * 3;
        op.rows.push_back({static_cast<uint64_t>(word(at)), static_cast<uint32_t>(word(at + 1)), static_cast<uint8_t>(word(at + 2))});
      }
      break;
    }
    case OpKind::Fields: {
      const auto count = static_cast<size_t>(word(1));
      size_t at = 2;
      op.fields.reserve(count);
      for (size_t i = 0; i < count; i++) {
        const auto key = static_cast<uint64_t>(word(at++));
        const auto n = static_cast<size_t>(word(at++));
        auto& values = op.fields.emplace_back(key, std::vector<std::pair<uint32_t, LoomValue>>{}).second;
        values.reserve(n);
        for (size_t j = 0; j < n; j++) {
          const auto slot = static_cast<uint32_t>(word(at++));
          const auto fieldKind = static_cast<FieldKind>(static_cast<int>(word(at++)));
          const double value = word(at++);
          switch (fieldKind) {
            case FieldKind::Number:
              values.emplace_back(slot, value);
              break;
            case FieldKind::Boolean:
              values.emplace_back(slot, value != 0);
              break;
            case FieldKind::Side: {
              const auto index = static_cast<size_t>(value);
              values.emplace_back(slot, index < message.values.size() ? message.values[index] : LoomValue());
              break;
            }
            default:
              values.emplace_back(slot, nullptr);
              break;
          }
        }
      }
      break;
    }
    case OpKind::Template:
    case OpKind::Cell:
    case OpKind::Signal:
      op.words.assign(message.words.begin() + 1, message.words.end());
      if (!message.values.empty()) {
        op.payload = message.values[0].toDynamic();
      }
      break;
  }
  return op;
}

void ListManager::apply(loom::NodeTree& tree, const loom::ChannelMessage& message) {
  if (!message.words.empty()) {
    applyOp(tree, decode(message));
  }
}

void ListManager::applyOp(loom::NodeTree& tree, ListOp op) {
  if (current_ == nullptr) {
    // The tree stays attached until `finish`: the messages of a commit and the steps after them share it.
    current_ = &tree;
    for (auto& entry : controllers_) {
      entry.second->attach(&tree);
    }
  }
  auto& controller = controllerFor(op.tag);
  switch (op.code) {
    case OpKind::Config:
      controller.configure(op.words);
      break;
    case OpKind::Splice:
      controller.splice(op);
      break;
    case OpKind::Fields:
      controller.fields(op);
      break;
    case OpKind::Command:
      controller.command(op.words);
      break;
    case OpKind::Template:
      controller.templates(op);
      break;
    case OpKind::Cell:
      controller.cell(op);
      break;
    case OpKind::Signal:
      controller.signal(op);
      break;
  }
  if (std::find(touched_.begin(), touched_.end(), op.tag) == touched_.end()) {
    touched_.push_back(op.tag);
  }
}

void ListManager::finish(loom::NodeTree& tree) {
  const auto touched = std::move(touched_);
  touched_.clear();
  {
    TreeScope scope(controllers_, current_, tree);
    for (const Tag tag : touched) {
      const auto found = controllers_.find(tag);
      if (found != controllers_.end()) {
        found->second->step(tree);
      }
    }
  }
  // The tree belongs to this delivery: the next one attaches its own.
  current_ = nullptr;
  for (auto& entry : controllers_) {
    entry.second->attach(nullptr);
  }
}

bool ListController::sizeChanged(loom::NodeTree& renderer) const {
  float width = 0;
  float height = 0;
  if (!configured_ || lastViewport_ <= 0 || !sizeOfNode(renderer, tag_, width, height) || width <= 0 || height <= 0) {
    return false;
  }
  const float main = horizontal_ ? width : height;
  const float cross = horizontal_ ? height : width;
  return main != lastViewport_ || cross != lastCross_;
}

void ListManager::resized(loom::NodeTree& renderer) {
  TreeScope scope(controllers_, current_, renderer);
  for (auto& [tag, controller] : controllers_) {
    if (controller->sizeChanged(renderer)) {
      controller->step(renderer);
    }
  }
}

void ListManager::forget(const std::vector<Tag>& tags) {
  if (controllers_.empty()) {
    return;
  }
  for (const Tag tag : tags) {
    const auto found = controllers_.find(tag);
    if (found != controllers_.end()) {
      controllers_.erase(found);
      ListInbox::get().remove(tag);
    }
  }
}

} // namespace facebook::react::loom_list
#endif // LOOM_RENDERER
