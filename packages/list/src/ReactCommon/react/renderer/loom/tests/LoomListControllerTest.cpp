/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 * Licensed under the MIT license in the LICENSE file in the root directory.
 */
// LoomList v2 controller tests (.local/loom-list-v2-plan.md 9): a real LoomRenderer and the real commit apply path.
// Cells are React-made views (created here the way a JS commit creates them); the controller binds items into them by
// evaluating their programs over the fields, lays each one out as the core places it, recycles them, and asks JS for
// more cells. Also the binding evaluator itself, with JavaScript's number formatting.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <folly/dynamic.h>
#include <folly/json.h>
#include <react/renderer/loom/core/LoomLibraries.h>
#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/list/LoomListBind.h>
#include <react/renderer/loom/list/LoomListController.h>

namespace facebook::react {
namespace {

using loom_list::compileProgram;
using loom_list::EvalContext;
using loom_list::evaluate;

/** `["p", src, "name"]` nodes become slots: a name's slot is its position in `names` (added when missing). */
void slotFields(folly::dynamic& program, std::vector<std::string>& names) {
  if (!program.isArray() || program.empty()) {
    return;
  }
  if (program[0] == "p" && program.size() >= 3 && program[2].isString()) {
    const auto name = program[2].getString();
    auto found = std::find(names.begin(), names.end(), name);
    if (found == names.end()) {
      names.push_back(name);
      found = names.end() - 1;
    }
    program[2] = static_cast<int64_t>(found - names.begin());
    return;
  }
  for (auto& part : program) {
    slotFields(part, names);
  }
}

/** Evaluates a program written with field names over `fields` (`{name: value}`). */
folly::dynamic run(const std::string& json, const folly::dynamic& fields = folly::dynamic::object(), const folly::dynamic* signals = nullptr) {
  std::vector<std::string> names;
  for (const auto& item : fields.items()) {
    names.push_back(item.first.getString());
  }
  auto program = folly::parseJson(json);
  slotFields(program, names);
  loom_list::FieldRow row(names.size());
  for (size_t i = 0; i < names.size(); ++i) {
    if (const auto* value = fields.get_ptr(names[i])) {
      row[i] = loom::PropValue::fromDynamic(*value);
    }
  }
  const loom::PropValue signalValues = signals != nullptr ? loom::PropValue::fromDynamic(*signals) : loom::PropValue();
  EvalContext context;
  context.fields[0] = &row;
  context.signals = signals != nullptr ? &signalValues : nullptr;
  return evaluate(compileProgram(program), context).toDynamic();
}

// ---------------------------------------------------------------------------------------------------------------
// The evaluator

TEST(LoomListBindTest, NumbersFormatExactlyAsJavaScriptDoes) {
  // `String(n)` in JavaScript (Hermes and V8 agree), for the values a row shows.
  const std::vector<std::pair<double, const char*>> table = {
      {0, "0"},
      {-0.0, "0"},
      {1, "1"},
      {-12, "-12"},
      {0.1, "0.1"},
      {0.1 + 0.2, "0.30000000000000004"},
      {1.5, "1.5"},
      {123456789, "123456789"},
      {1e21, "1e+21"},
      {1.5e21, "1.5e+21"},
      {123456789012345680000.0, "123456789012345680000"},
      {0.000001, "0.000001"},
      {0.0000001, "1e-7"},
      {1.2345e-7, "1.2345e-7"},
      {std::nan(""), "NaN"},
      {INFINITY, "Infinity"},
      {-INFINITY, "-Infinity"},
      {2.5, "2.5"},
      {1234.5678, "1234.5678"},
  };
  for (const auto& [value, expected] : table) {
    EXPECT_EQ(loom_list::jsNumberToString(value), expected) << value;
  }
  // `toFixed`, as a formatted count shows it.
  EXPECT_EQ(run(R"(["call","toFixed",["l",1234.56],["l",1]])").asString(), "1234.6");
  EXPECT_EQ(run(R"(["call","toFixed",["l",2.5],["l",0]])").asString(), "3");
  EXPECT_EQ(run(R"(["call","toFixed",["l",0.005],["l",2]])").asString(), "0.01");
  // A method the receiver does not have is undefined, not an error: one row of another type must not stop the list.
  EXPECT_TRUE(run(R"(["call","toFixed",["l","12"],["l",1]])").isNull());
  EXPECT_TRUE(run(R"(["call","trim",["l",12]])").isNull());
}

TEST(LoomListBindTest, OperatorsFollowJavaScript) {
  const folly::dynamic fields = folly::dynamic::object("likes", 1200)("name", "Ana")("empty", "")("n", nullptr)("kind", "photo");
  EXPECT_EQ(run(R"(["+",["p",0,"likes"],["l"," likes"]])", fields).asString(), "1200 likes");
  EXPECT_EQ(run(R"(["+",["p",0,"likes"],["l",1]])", fields).asDouble(), 1201);
  EXPECT_EQ(run(R"(["?",["===",["p",0,"kind"],["l","photo"]],["l","flex"],["l","none"]])", fields).asString(), "flex");
  EXPECT_EQ(run(R"(["??",["p",0,"n"],["l","x"]])", fields).asString(), "x");
  EXPECT_EQ(run(R"(["||",["p",0,"empty"],["l","x"]])", fields).asString(), "x");
  EXPECT_EQ(run(R"(["&&",["p",0,"empty"],["l","x"]])", fields).asString(), "");
  EXPECT_EQ(run(R"(["call","charAt",["p",0,"name"],["l",0]])", fields).asString(), "A");
  EXPECT_EQ(run(R"(["call","toUpperCase",["p",0,"name"]])", fields).asString(), "ANA");
#if defined(__APPLE__) || defined(__ANDROID__)
  EXPECT_EQ(run(R"(["call","toUpperCase",["l","\u00e9l\u00e8ve \u0436 stra\u00dfe"]])", fields).asString(), "ÉLÈVE Ж STRASSE");
  EXPECT_EQ(run(R"(["call","toLowerCase",["l","\u00c9COLE \u0416"]])", fields).asString(), "école ж");
#endif
  EXPECT_EQ(run(R"(["call","indexOf",["l","abcabc"],["l","b"],["l",2]])", fields).asDouble(), 4);
  EXPECT_FALSE(run(R"(["call","includes",["l","abc"],["l","a"],["l",1]])", fields).asBool());
  EXPECT_TRUE(run(R"(["call","startsWith",["l","abc"],["l","bc"],["l",1]])", fields).asBool());
  EXPECT_FALSE(run(R"(["call","startsWith",["l","abc"],["l","c"],["l",9]])", fields).asBool());
  EXPECT_TRUE(run(R"(["call","endsWith",["l","abc"],["l","b"],["l",2]])", fields).asBool());
  EXPECT_TRUE(run(R"(["call","includes",["l",["a","b"]],["l","b"]])", fields).asBool());
  EXPECT_FALSE(run(R"(["call","includes",["l",[1,2]],["l","2"]])", fields).asBool());
  EXPECT_EQ(run(R"(["call","indexOf",["l",[4,5,6]],["l",6]])", fields).asDouble(), 2);
  EXPECT_EQ(run(R"(["call","indexOf",["l",[4,5,4]],["l",4],["l",1]])", fields).asDouble(), 2);
  EXPECT_EQ(run(R"(["get",["call","slice",["l",[4,5,6]],["l",-2]],"length"])", fields).asDouble(), 2);
  EXPECT_EQ(run(R"(["get",["p",0,"name"],"length"])", fields).asDouble(), 3);
  EXPECT_EQ(run(R"(["tpl",["p",0,"n"],["l","!"]])", fields).asString(), "null!"); // a template literal's ToString
  EXPECT_EQ(run(R"(["cat",["p",0,"n"],["l","!"]])", fields).asString(), "!"); // a Text's children show nothing for null
  EXPECT_EQ(run(R"(["?",[">=",["p",0,"likes"],["l",1000]],["+",["call","toFixed",["/",["p",0,"likes"],["l",1000]],["l",1]],["l","k"]],["str",["p",0,"likes"]]])", fields).asString(), "1.2k");
  EXPECT_TRUE(run(R"(["==",["p",0,"missing"],["l",null]])", fields).asBool());
  // A field that is not sent reads as null, a method of null as null: every branch of a row renders for every item.
  EXPECT_TRUE(run(R"(["call","charAt",["p",0,"missing"],["l",0]])", fields).isNull());
  // Emoji count as two UTF-16 code units, as in JavaScript.
  EXPECT_EQ(run(R"(["get",["l","👍1"],"length"])").asDouble(), 3);
  EXPECT_EQ(run(R"(["call","slice",["l","👍ab"],["l",2]])").asString(), "ab");
}

TEST(LoomListBindTest, AnItemSignalReadsItsValueOrItsInitialProgram) {
  const folly::dynamic fields = folly::dynamic::object("liked", true);
  const std::string program = R"(["?",["s","Row.js:4:16",["p",0,"liked"]],["l","red"],["l","gray"]])";
  EXPECT_EQ(run(program, fields).asString(), "red"); // never written: the initial value from the item
  const folly::dynamic written = folly::dynamic::object("Row.js:4:16", false);
  EXPECT_EQ(run(program, fields, &written).asString(), "gray");
}

// ---------------------------------------------------------------------------------------------------------------
// The controller

constexpr Tag kRoot = 1;
constexpr Tag kList = 2;
constexpr float kCross = 360;
constexpr float kViewport = 600;

class LoomListControllerTest : public ::testing::Test {
 protected:
  struct Event {
    std::string type;
    folly::dynamic payload;
  };

  void SetUp() override {
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    operations.dispatchEvent = [this](SurfaceId, Tag, const std::string&, folly::dynamic payload, RawEvent::Category, bool) {
      const auto* type = payload.get_ptr("type");
      events_.push_back(Event{type != nullptr && type->isString() ? type->asString() : std::string(), std::move(payload)});
    };
    renderer_ = std::make_unique<LoomRenderer>(1, std::move(operations));
    renderer_->setConstraints(kCross, kViewport, kCross, kViewport);
    renderer_->createNode(kRoot, "Root", folly::dynamic::object());
    renderer_->createNode(
        kList,
        "RCTView",
        folly::dynamic::object("position", "absolute")("left", 0.0)("top", 0.0)("width", kCross)("height", kViewport)(
            "collapsable", false)("loomHold", true));
    renderer_->completeRoot(kRoot, {kList});
    libraries_ = std::make_shared<LoomLibrarySurface>();
    libraries_->surface = 1;
    libraries_->renderer = renderer_.get();
    lists_ = std::make_shared<loom_list::ListManager>();
    lists_->setSubmit([this](std::function<void(loom::NodeTree&)> work) {
      submit([this, work = std::move(work)] { LoomLibraries::withTree(*libraries_, *renderer_, work); });
    });
    renderer_->setLibraryAfterCommit([this] {
      LoomLibraries::withTree(*libraries_, *renderer_, [this](loom::NodeTree& tree) { lists_->resized(tree); });
    });
  }

  void TearDown() override {
    lists_->forget({kList});
    loom_list::ListInbox::get().remove(kList);
    lists_.reset();
    renderer_.reset();
  }

  void submit(std::function<void()> work) {
    if (++submits_ > 2000) {
      return; // a step that keeps queueing itself never settles: the test sees it in the counts
    }
    pending_.push_back(std::move(work));
    if (inside_) {
      return;
    }
    inside_ = true;
    while (!pending_.empty()) {
      auto next = std::move(pending_.front());
      pending_.erase(pending_.begin());
      next();
    }
    inside_ = false;
  }

  void process(std::vector<loom_list::ListOp> ops) {
    LoomLibraries::withTree(*libraries_, *renderer_, [&](loom::NodeTree& tree) {
      for (auto& op : ops) {
        lists_->applyOp(tree, std::move(op));
      }
      lists_->finish(tree);
    });
  }

  static loom_list::ListOp config(double estimated = 50) {
    loom_list::ListOp op;
    op.code = loom_list::OpKind::Config;
    op.tag = kList;
    op.words.assign(23, 0.0);
    op.words[1] = 1;
    op.words[8] = estimated;
    op.words[10] = 1;
    op.words[11] = 1;
    op.words[12] = 1;
    op.words[20] = -1;
    op.words[21] = 1;
    return op;
  }

  static loom_list::ListOp splice(uint32_t start, uint32_t deleteCount, std::vector<uint64_t> keys, uint32_t type = 1) {
    loom_list::ListOp op;
    op.code = loom_list::OpKind::Splice;
    op.tag = kList;
    op.start = start;
    op.deleteCount = deleteCount;
    for (const auto key : keys) {
      op.rows.push_back({key, type, 0});
    }
    return op;
  }

  /** Programs 0: the cell's height (field slot 0), 1: its text (slot 1), 2: its text from an item signal. */
  static loom_list::ListOp templates() {
    loom_list::ListOp op;
    op.code = loom_list::OpKind::Template;
    op.tag = kList;
    op.words = {0};
    op.payload = folly::parseJson(R"([["p",0,0],["p",0,1],["?",["s","like",["l",false]],["l","liked"],["l","no"]]])");
    return op;
  }

  static loom_list::ListOp fields(const std::vector<uint64_t>& keys, double height = 100) {
    loom_list::ListOp op;
    op.code = loom_list::OpKind::Fields;
    op.tag = kList;
    for (const auto key : keys) {
      std::vector<std::pair<uint32_t, loom::PropValue>> values;
      values.emplace_back(0, height);
      values.emplace_back(1, "item " + std::to_string(key));
      op.fields.emplace_back(key, std::move(values));
    }
    return op;
  }

  /**
   * One cell as a JS commit makes it: a View (height bound to program 0) holding a Text whose raw text is bound to
   * program 1, rendered with item `firstKey`.
   */
  loom_list::ListOp addCell(uint32_t slot, uint64_t firstKey, bool values = false, uint32_t type = 1) {
    const Tag root = 1000 + static_cast<Tag>(slot) * 10;
    renderer_->createNode(root, "RCTView", folly::dynamic::object("position", "absolute")("display", "none")("height", 100.0)("collapsable", false));
    renderer_->createNode(root + 4, "RCTText", folly::dynamic::object());
    renderer_->createRawTextNode(root + 6, "item " + std::to_string(firstKey));
    renderer_->insertChildTag(root + 4, root + 6, 0);
    renderer_->insertChildTag(root, root + 4, 0);
    renderer_->insertChildTag(kList, root, 0);
    loom_list::ListOp op;
    op.code = loom_list::OpKind::Cell;
    op.tag = kList;
    op.words = {static_cast<double>(slot), static_cast<double>(root), static_cast<double>(type), values ? 1.0 : 0.0};
    folly::dynamic bindings = folly::dynamic::array(
        folly::dynamic::array(root, 0, "height", 0), folly::dynamic::array(root + 6, 1, nullptr, 1));
    op.payload = folly::dynamic::object("k", static_cast<double>(firstKey))("b", values ? folly::dynamic::array() : bindings);
    return op;
  }

  static std::vector<uint64_t> keys(uint64_t from, uint64_t count) {
    std::vector<uint64_t> out;
    for (uint64_t k = from; k < from + count; ++k) {
      out.push_back(k);
    }
    return out;
  }

  loom_list::ListController& controller() {
    return *lists_->controller(kList);
  }

  /** The text a cell shows, and whether it is shown. */
  std::string textOf(int32_t slot) const {
    return renderer_->textContent(1000 + slot * 10 + 4);
  }

  bool shown(int32_t slot) const {
    float w = 0;
    float h = 0;
    return renderer_->layoutSizeOf(1000 + slot * 10, w, h) && h > 0;
  }

  int count(const char* type) const {
    int n = 0;
    for (const auto& event : events_) {
      n += event.type == type ? 1 : 0;
    }
    return n;
  }

  const Event* last(const char* type) const {
    for (auto it = events_.rbegin(); it != events_.rend(); ++it) {
      if (it->type == type) {
        return &*it;
      }
    }
    return nullptr;
  }

  std::unique_ptr<LoomRenderer> renderer_;
  std::shared_ptr<loom_list::ListManager> lists_;
  std::shared_ptr<LoomLibrarySurface> libraries_;
  std::vector<std::function<void()>> pending_;
  bool inside_{false};
  int submits_{0};
  std::vector<Event> events_;
};

TEST_F(LoomListControllerTest, BindsItemsIntoCellsAndMeasuresEachAsItIsPlaced) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 100)), templates(), fields(keys(1, 100))};
  for (uint32_t slot = 0; slot < 14; ++slot) {
    ops.push_back(addCell(slot, slot + 1));
  }
  process(std::move(ops));
  // The six visible rows (600 / 100) are bound to the cells that rendered them, each written once (native does not
  // trust what React wrote: it may predate the item's fields).
  for (uint64_t key = 1; key <= 6; ++key) {
    const int32_t slot = controller().cellOf(key);
    ASSERT_GE(slot, 0) << key;
    EXPECT_EQ(textOf(slot), "item " + std::to_string(key));
    EXPECT_EQ(loom_list::ListInbox::get().cellKey(kList, static_cast<uint32_t>(slot)), key); // the catch-up table
  }
  EXPECT_LE(controller().bindCount(), 14u);
  // The core placed them from their measured size, contiguous from the top.
  float w = 0;
  float h = 0;
  ASSERT_TRUE(renderer_->layoutSizeOf(1000 + controller().cellOf(3) * 10, w, h));
  EXPECT_FLOAT_EQ(h, 100);
  EXPECT_FLOAT_EQ(w, kCross);
}

TEST_F(LoomListControllerTest, ScrollingRecyclesCellsAndBindsNewItemsWithNoJs) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 200)), templates(), fields(keys(1, 200))};
  for (uint32_t slot = 0; slot < 20; ++slot) {
    ops.push_back(addCell(slot, slot + 1));
  }
  process(std::move(ops));
  events_.clear();
  // A fling down, one frame at a time: rows take recycled cells, bound natively from their fields.
  for (double offset = 150; offset <= 10000; offset += 150) {
    loom_list::ListInbox::get().publish(kList, offset, 9000, false);
  }
  loom_list::ListInbox::get().publish(kList, 10000, 0, false);
  const int32_t slot = controller().cellOf(101);
  ASSERT_GE(slot, 0);
  EXPECT_EQ(textOf(slot), "item 101");
  EXPECT_GT(controller().bindCount(), 90u);
  EXPECT_EQ(count("need"), 0); // every field was there
  // Every cell that shows a row shows the row's own item.
  for (uint64_t key = 95; key <= 110; ++key) {
    const int32_t cell = controller().cellOf(key);
    if (cell >= 0) {
      EXPECT_EQ(textOf(cell), "item " + std::to_string(key));
    }
  }
}

TEST_F(LoomListControllerTest, AnOffsetPublishedBeforeTheHostAppliedTheCoresOffsetIsIgnored) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 200)), templates(), fields(keys(1, 200))};
  for (uint32_t slot = 0; slot < 20; ++slot) {
    ops.push_back(addCell(slot, slot + 1));
  }
  process(std::move(ops));
  loom_list::ListInbox::get().publish(kList, 3000, 0, false);
  // The first frame sent the host an offset command (sequence 1 or later); a host that has not applied it yet
  // reports an offset from before it, which the core ignores.
  loom_list::ListInbox::get().publish(kList, 9000, 0, false, 0);
  EXPECT_LT(loom_list::ListInbox::get().offsetOf(kList).value_or(-1), 4000);
  loom_list::ListInbox::get().publish(kList, 9000, 0, false);
  EXPECT_EQ(loom_list::ListInbox::get().offsetOf(kList).value_or(-1), 9000);
}

TEST_F(LoomListControllerTest, ACellScrolledAwayStaysWhereItIsUntilItsPlaceCouldShowIt) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 200)), templates(), fields(keys(1, 200))};
  for (uint32_t slot = 0; slot < 20; ++slot) {
    ops.push_back(addCell(slot, slot + 1));
  }
  process(std::move(ops));
  for (double offset = 100; offset <= 3000; offset += 100) {
    loom_list::ListInbox::get().publish(kList, offset, 3000, false);
  }
  loom_list::ListInbox::get().publish(kList, 3000, 0, false);
  // Cells freed by the scroll are not hidden (no update when they leave, none when they are taken again): each still
  // shows its own item at its item's place, which is off screen.
  int lingering = 0;
  for (uint32_t slot = 0; slot < 20; ++slot) {
    const uint64_t key = loom_list::ListInbox::get().cellKey(kList, slot);
    if (key == 0 || controller().cellOf(key) == static_cast<int32_t>(slot) || !shown(static_cast<int32_t>(slot))) {
      continue;
    }
    ++lingering;
    EXPECT_EQ(textOf(static_cast<int32_t>(slot)), "item " + std::to_string(key));
    const double start = static_cast<double>(key - 1) * 100;
    EXPECT_TRUE(start + 100 <= 3000 || start >= 3000 + 600) << key;
  }
  EXPECT_GT(lingering, 0);
  // Rows inserted above move every place: a free cell left shown would sit where another item is now, so it hides.
  process({splice(0, 0, {1001}), fields({1001})});
  for (uint32_t slot = 0; slot < 20; ++slot) {
    const uint64_t key = loom_list::ListInbox::get().cellKey(kList, slot);
    if (key != 0 && controller().cellOf(key) != static_cast<int32_t>(slot)) {
      EXPECT_FALSE(shown(static_cast<int32_t>(slot))) << slot;
    }
  }
}

TEST_F(LoomListControllerTest, AFingerHeldStillOnTheListIsNotRestUntilItLifts) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 200)), templates(), fields(keys(1, 200))};
  for (uint32_t slot = 0; slot < 20; ++slot) {
    ops.push_back(addCell(slot, slot + 1));
  }
  process(std::move(ops));
  events_.clear();
  // A drag that brings new rows into view, then the finger stops: zero velocity, but still down.
  for (double offset = 100; offset <= 1500; offset += 100) {
    loom_list::ListInbox::get().publish(kList, offset, 3000, true);
  }
  loom_list::ListInbox::get().publish(kList, 1500, 0, true);
  EXPECT_GT(count("viewable"), 0);
  EXPECT_EQ(count("shown"), 0); // the catch-up render waits for rest
  // The finger lifts with no fling: now the list is at rest.
  loom_list::ListInbox::get().publish(kList, 1500, 0, false);
  EXPECT_EQ(count("shown"), 1);
}

TEST_F(LoomListControllerTest, AShortPoolAsksJsForCellsAndNeverLeavesAVisibleRowWithStaleContent) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 100)), templates(), fields(keys(1, 100))};
  for (uint32_t slot = 0; slot < 3; ++slot) {
    ops.push_back(addCell(slot, slot + 1));
  }
  process(std::move(ops));
  const Event* grow = last("grow");
  ASSERT_NE(grow, nullptr);
  EXPECT_GE(grow->payload["count"].asInt(), 3); // the visible rows without a cell, plus spares
  EXPECT_EQ(grow->payload["itemType"].asInt(), 1);
  // Registering the cells JS mounted fills the rest of the window.
  std::vector<loom_list::ListOp> more;
  for (uint32_t slot = 3; slot < 12; ++slot) {
    more.push_back(addCell(slot, 100));
  }
  process(std::move(more));
  for (uint64_t key = 1; key <= 6; ++key) {
    const int32_t slot = controller().cellOf(key);
    ASSERT_GE(slot, 0) << key;
    EXPECT_EQ(textOf(slot), "item " + std::to_string(key));
  }
}

TEST_F(LoomListControllerTest, AFieldChangeRebindsAndMeasuresTheRowAgain) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 50)), templates(), fields(keys(1, 50))};
  for (uint32_t slot = 0; slot < 12; ++slot) {
    ops.push_back(addCell(slot, slot + 1));
  }
  process(std::move(ops));
  auto change = fields({2}, 180);
  change.fields[0].second[1].second = "changed";
  process({change});
  const int32_t two = controller().cellOf(2);
  EXPECT_EQ(textOf(two), "changed");
  float w = 0;
  float h = 0;
  ASSERT_TRUE(renderer_->layoutSizeOf(1000 + two * 10, w, h));
  EXPECT_FLOAT_EQ(h, 180);
  // The row below moved down by the growth.
  const int32_t three = controller().cellOf(3);
  ASSERT_GE(three, 0);
  EXPECT_NEAR(renderer_->numericProp(1000 + three * 10, "top"), 280, 0.5);
}

TEST_F(LoomListControllerTest, AnItemSignalWritePatchesTheCellShowingTheItem) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 50)), templates(), fields(keys(1, 50))};
  for (uint32_t slot = 0; slot < 12; ++slot) {
    auto cell = addCell(slot, slot + 1);
    cell.payload["b"][1][3] = 2; // the text from the item signal, which JS rendered as its initial value
    renderer_->updateRawText(1000 + static_cast<Tag>(slot) * 10 + 6, "no");
    ops.push_back(cell);
  }
  process(std::move(ops));
  loom_list::ListOp write;
  write.code = loom_list::OpKind::Signal;
  write.tag = kList;
  write.words = {3};
  write.payload = folly::dynamic::array("like", true, false);
  process({write});
  EXPECT_EQ(textOf(controller().cellOf(3)), "liked");
  EXPECT_EQ(textOf(controller().cellOf(4)), "no"); // another item: its own signal
}

TEST_F(LoomListControllerTest, ACellSignalBelongsToTheCellAndStartsOverWhenItBindsAnotherItem) {
  loom_list::ListOp program;
  program.code = loom_list::OpKind::Template;
  program.tag = kList;
  program.words = {3};
  program.payload = folly::parseJson(R"([["?",["c","press",["l",false]],["l","down"],["l","up"]]])");
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 200)), templates(), program, fields(keys(1, 200))};
  for (uint32_t slot = 0; slot < 12; ++slot) {
    auto cell = addCell(slot, slot + 1);
    cell.payload["b"][1][3] = 3; // the text from the cell signal
    ops.push_back(cell);
  }
  process(std::move(ops));
  const int32_t slot = controller().cellOf(3);
  ASSERT_GE(slot, 0);
  EXPECT_EQ(textOf(slot), "up");
  const auto write = [&](uint64_t key, bool value) {
    loom_list::ListOp op;
    op.code = loom_list::OpKind::Signal;
    op.tag = kList;
    op.words = {static_cast<double>(key)};
    op.payload = folly::dynamic::array("press", value, false, slot);
    process({op});
  };
  write(3, true);
  EXPECT_EQ(textOf(slot), "down");
  EXPECT_EQ(textOf(controller().cellOf(4)), "up"); // another cell: its own
  // Scrolled far away: the cell shows other items, each from the start.
  for (double offset = 150; offset <= 9000; offset += 150) {
    loom_list::ListInbox::get().publish(kList, offset, 9000, false);
  }
  loom_list::ListInbox::get().publish(kList, 9000, 0, false);
  ASSERT_EQ(controller().cellOf(3), -1);
  for (int32_t cell = 0; cell < 12; ++cell) {
    EXPECT_EQ(textOf(cell), "up") << cell;
  }
  // A write for the item the cell no longer shows is dropped.
  write(3, true);
  EXPECT_EQ(textOf(slot), "up");
}

TEST_F(LoomListControllerTest, AValuesModeCellIsAssignedAndShownOnceJsRenderedIt) {
  std::vector<loom_list::ListOp> ops = {config(), splice(0, 0, keys(1, 50)), templates(), fields(keys(1, 50))};
  for (uint32_t slot = 0; slot < 12; ++slot) {
    ops.push_back(addCell(slot, 40 + slot, true));
  }
  process(std::move(ops));
  const Event* assign = last("assign");
  ASSERT_NE(assign, nullptr);
  const auto slotOfOne = static_cast<uint32_t>(controller().cellOf(1));
  EXPECT_EQ(loom_list::ListInbox::get().cellKey(kList, slotOfOne), 1u); // JS reads which item to render
  // JS renders the cell with key 1 (its props, then the cell again with the key it rendered).
  const Tag root = 1000 + static_cast<Tag>(slotOfOne) * 10;
  renderer_->updateRawText(root + 6, "item 1");
  loom_list::ListOp rendered;
  rendered.code = loom_list::OpKind::Cell;
  rendered.tag = kList;
  rendered.words = {static_cast<double>(slotOfOne), static_cast<double>(root), 1, 1};
  rendered.payload = folly::dynamic::object("k", 1)("b", folly::dynamic::array());
  process({rendered});
  EXPECT_EQ(textOf(static_cast<int32_t>(slotOfOne)), "item 1");
  float w = 0;
  float h = 0;
  ASSERT_TRUE(renderer_->layoutSizeOf(1000 + static_cast<Tag>(slotOfOne) * 10, w, h));
  EXPECT_GT(h, 0);
}

} // namespace
} // namespace facebook::react
