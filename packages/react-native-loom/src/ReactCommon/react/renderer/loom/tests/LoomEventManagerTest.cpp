/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include <gtest/gtest.h>

#include <array>
#include <deque>
#include <map>
#include <set>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include <folly/dynamic.h>
#include <jsi/jsi.h>

// A test target needs a handle that carries only a tag; the real one is made from a JavaScript object.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wkeyword-macro"
#define private public
#include <react/renderer/core/InstanceHandle.h>
#undef private
#pragma clang diagnostic pop
#include <react/renderer/core/EventBeat.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/core/EventListener.h>
#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/binding/LoomEventManager.h>
#include <react/renderer/loom/binding/LoomPointerEvents.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>

namespace facebook::react {

namespace {

class SilentBeat final : public EventBeat {
 public:
  using EventBeat::EventBeat;
};

struct Seen {
  std::string type;
  Tag tag;
  RawEvent::Category category;
  bool unique;
  double number;
};

/** A manager whose dispatcher hands every event to a recorder instead of a queue, and targets that never need a runtime. */
struct Harness {
  RuntimeScheduler scheduler{[](std::function<void(jsi::Runtime&)>&&) {}};
  std::vector<Seen> seen;
  EventDispatcher::Shared dispatcher;
  std::unique_ptr<LoomEventManager> manager;
  SurfaceId surface;

  explicit Harness(SurfaceId surfaceId) : surface(surfaceId) {
    EventQueueProcessor processor(
        [](jsi::Runtime&, EventTarget*, const std::string&, ReactEventPriority, const EventPayload&, HighResTimeStamp) {},
        [](jsi::Runtime&) {},
        [](const StateUpdate&) {},
        std::weak_ptr<EventLogger>{});
    dispatcher = std::make_shared<EventDispatcher>(
        processor,
        std::make_unique<SilentBeat>(std::make_shared<EventBeat::OwnerBox>(), scheduler),
        [](const StateUpdate&) {},
        std::weak_ptr<EventLogger>{});
    dispatcher->addListener(std::make_shared<const EventListener>([this](const RawEvent& event) {
      const auto number = event.eventPayload != nullptr ? event.eventPayload->extractValue({"n"}) : std::nullopt;
      seen.push_back({event.type, event.eventTarget != nullptr ? event.eventTarget->getTag() : -1, event.category, event.isUnique, number.value_or(-1)});
      return true;
    }));
    manager = std::make_unique<LoomEventManager>(dispatcher);
  }

  void add(Tag tag) {
    // Raw memory stands in for the handle: it is read for its tag and never destroyed or called.
    auto& storage = handles.emplace_back();
    auto* handle = reinterpret_cast<InstanceHandle*>(storage.data());
    const_cast<Tag&>(handle->tag_) = tag;
    manager->registerTarget(surface, tag, InstanceHandle::Shared(std::shared_ptr<void>{}, handle));
  }
  std::deque<std::array<unsigned char, sizeof(InstanceHandle)>> handles;

  void send(
      Tag tag,
      const std::string& type,
      double n,
      int pointerId = 1,
      int buttons = 1,
      RawEvent::Category category = RawEvent::Category::Continuous,
      bool unique = false) {
    manager->dispatch(
        surface, tag, type, folly::dynamic::object("n", n)("pointerId", pointerId)("buttons", buttons), category, unique);
  }

  std::string log() const {
    std::string out;
    for (const auto& event : seen) out += event.type + "@" + std::to_string(event.tag) + " ";
    return out;
  }
};

} // namespace

TEST(LoomEventManager, PassesUniqueAndCategoryThroughInOrder) {
  Harness h(9101);
  h.add(10);
  h.send(10, "topScroll", 1, 0, 0, RawEvent::Category::Continuous, true);
  h.send(10, "topPress", 2, 0, 0, RawEvent::Category::Discrete, false);
  h.send(10, "topCustom", 3, 0, 0, RawEvent::Category::Unspecified, false);
  ASSERT_EQ(h.seen.size(), 3u);
  EXPECT_TRUE(h.seen[0].unique);
  EXPECT_EQ(h.seen[0].category, RawEvent::Category::Continuous);
  EXPECT_FALSE(h.seen[1].unique);
  EXPECT_EQ(h.seen[1].category, RawEvent::Category::Discrete);
  EXPECT_EQ(h.seen[2].category, RawEvent::Category::Unspecified);
  EXPECT_EQ(h.seen[0].number + h.seen[1].number * 10 + h.seen[2].number * 100, 321);
}

TEST(LoomEventManager, DropsEventsForTargetsThatAreNotRegistered) {
  Harness h(9102);
  h.send(10, "topScroll", 1);
  h.add(10);
  h.manager->unregisterTarget(9102, 10);
  h.send(10, "topScroll", 2);
  EXPECT_TRUE(h.seen.empty());
}

TEST(LoomEventManager, ParksAndReplaysEventsOfReplayedNodes) {
  const Tag replay = LoomRenderer::kReplayTagOffset + 7;
  Harness h(9106);
  h.send(replay, "topLayoutA", 1, 0, 0);
  h.send(replay, "topLayoutB", 2, 0, 0);
  h.send(replay, "topLayoutA", 3, 0, 0);
  h.send(replay, "topPointerDown", 4);
  EXPECT_TRUE(h.seen.empty());
  EXPECT_EQ(LoomEventManager::deferredEventCount(9106, replay), 2u);
  h.add(replay);
  ASSERT_EQ(h.seen.size(), 2u);
  EXPECT_EQ(h.seen[0].type, "topLayoutA");
  EXPECT_EQ(h.seen[0].number, 3);
  EXPECT_EQ(h.seen[1].type, "topLayoutB");
  h.manager->unregisterTarget(9106, replay);
  h.add(replay);
  EXPECT_EQ(h.seen.size(), 2u) << "nothing replays twice";

  const Tag removed = LoomRenderer::kReplayTagOffset + 8;
  h.send(removed, "topLayoutA", 5, 0, 0);
  h.manager->unregisterTarget(9106, removed);
  h.add(removed);
  EXPECT_EQ(h.seen.size(), 2u);
  EXPECT_EQ(LoomEventManager::deferredEventCount(9106, removed), 0u);
}

TEST(LoomEventManager, ReplaysOnlyATapMadeOnAReplayedNode) {
  const Tag tapped = LoomRenderer::kReplayTagOffset + 9;
  const Tag dragged = LoomRenderer::kReplayTagOffset + 10;
  Harness h(9107);
  h.send(tapped, "topTouchStart", 1);
  h.send(tapped, "topTouchEnd", 2);
  EXPECT_TRUE(LoomEventManager::hasPendingTap(9107, tapped));
  h.send(dragged, "topTouchStart", 3);
  for (int i = 0; i < 5; ++i) h.send(dragged, "topTouchMove", 4 + i);
  h.send(dragged, "topTouchEnd", 9);
  EXPECT_FALSE(LoomEventManager::hasPendingTap(9107, dragged));
  EXPECT_TRUE(h.seen.empty());
  h.add(tapped);
  h.add(dragged);
  EXPECT_EQ(h.log(), "topTouchStart@" + std::to_string(tapped) + " topTouchEnd@" + std::to_string(tapped) + " ");
}


namespace {

using Offset = ViewEvents::Offset;

/**
 * The tree of upstream's PointerEventsProcessorTest: root 1, A 2 with AA 3, B 4 with BB 5. A and B are 150 wide and sit
 * side by side at x 50 and 200; AA and BB are inset in them. Every node listens to every pointer event unless a test says
 * otherwise.
 */
struct FakeTree final : LoomPointerTree {
  struct Node {
    Tag parent{0};
    std::set<Offset> listening;
    Point origin{0, 0};
  };
  std::map<Tag, Node> nodes;

  FakeTree() {
    const std::set<Offset> all{
        Offset::PointerDown, Offset::PointerMove, Offset::PointerUp, Offset::PointerEnter, Offset::PointerLeave,
        Offset::PointerOver, Offset::PointerOut};
    nodes[1] = {0, all, {0, 0}};
    nodes[2] = {1, all, {50, 50}};
    nodes[3] = {2, all, {100, 100}};
    nodes[4] = {1, all, {200, 50}};
    nodes[5] = {4, all, {200, 100}};
  }
  bool exists(Tag tag) const override { return nodes.count(tag) != 0; }
  Tag parentOf(Tag tag) const override { return nodes.at(tag).parent; }
  bool listens(Tag tag, Offset offset) const override {
    const auto it = nodes.find(tag);
    return it != nodes.end() && it->second.listening.count(offset) != 0;
  }
  bool origin(Tag tag, Point& out) const override {
    const auto it = nodes.find(tag);
    if (it == nodes.end()) return false;
    out = it->second.origin;
    return true;
  }
};

struct PointerRun {
  static inline SurfaceId nextSurface = 9300;
  SurfaceId surface = nextSurface++;
  FakeTree tree;
  void capture(int id, Tag tag) { LoomPointerEvents::setPointerCapture(surface, tag, id); }
  Tag activeCapture(int id) const { return LoomPointerEvents::hasPointerCapture(surface, 0, id) ? 1 : 0; }
  LoomPointerEvents events;
  std::vector<std::pair<Tag, std::string>> log;
  std::vector<PointerEvent> payloads;

  PointerEvent make(float x = 0, float y = 0, int buttons = 0) {
    PointerEvent event{};
    event.pointerId = 1;
    event.buttons = buttons;
    event.clientPoint = {x, y};
    event.offsetPoint = {x, y};
    return event;
  }
  void send(Tag target, const std::string& type, const PointerEvent& event) {
    log.clear();
    payloads.clear();
    events.intercept(
        surface, target, type, ReactEventPriority::Default, event,
        [this](Tag tag, const std::string& eventType, ReactEventPriority, const PointerEvent& payload) {
          log.emplace_back(tag, eventType);
          payloads.push_back(payload);
        },
        tree);
  }
  std::string text() const {
    std::string out;
    for (const auto& [tag, type] : log) out += type.substr(3) + "@" + std::to_string(tag) + " ";
    return out;
  }
};

} // namespace

TEST(LoomPointerEvents, MoveAcross) {
  PointerRun run;
  run.send(3, "topPointerMove", run.make());
  EXPECT_EQ(run.text(), "PointerOver@3 PointerEnter@1 PointerEnter@2 PointerEnter@3 PointerMove@3 ");
  run.send(5, "topPointerMove", run.make());
  EXPECT_EQ(
      run.text(),
      "PointerOut@3 PointerLeave@3 PointerLeave@2 PointerOver@5 PointerEnter@4 PointerEnter@5 PointerMove@5 ");
  run.send(5, "topPointerMove", run.make());
  EXPECT_EQ(run.text(), "PointerMove@5 ");
  run.send(1, "topPointerLeave", run.make());
  EXPECT_EQ(run.text(), "PointerOut@5 PointerLeave@5 PointerLeave@4 PointerLeave@1 ");
}

TEST(LoomPointerEvents, DirectPress) {
  PointerRun run;
  run.send(2, "topPointerDown", run.make(0, 0, 1));
  EXPECT_EQ(run.text(), "PointerOver@2 PointerEnter@1 PointerEnter@2 PointerDown@2 ");
  run.send(2, "topPointerUp", run.make());
  EXPECT_EQ(run.text(), "PointerUp@2 PointerOut@2 PointerLeave@2 PointerLeave@1 ");
}

TEST(LoomPointerEvents, IndirectPress) {
  PointerRun run;
  run.send(2, "topPointerMove", run.make());
  EXPECT_EQ(run.text(), "PointerOver@2 PointerEnter@1 PointerEnter@2 PointerMove@2 ");
  run.send(2, "topPointerDown", run.make(0, 0, 1));
  EXPECT_EQ(run.text(), "PointerDown@2 ");
  run.send(2, "topPointerUp", run.make());
  EXPECT_EQ(run.text(), "PointerUp@2 ");
}

TEST(LoomPointerEvents, ACapturedEventGoesToTheCapturingNodeWithItsOwnOffsets) {
  PointerRun run;
  run.send(3, "topPointerDown", run.make(120, 130, 1));
  run.capture(1, 4);
  run.send(3, "topPointerMove", run.make(260, 90, 1));
  // The capture starts before the event: got first, then the retargeted event and the hover change it causes.
  EXPECT_EQ(
      run.text(),
      "GotPointerCapture@4 PointerOut@3 PointerLeave@3 PointerLeave@2 PointerOver@4 PointerEnter@4 PointerMove@4 ");
  for (const auto& payload : run.payloads) {
    EXPECT_EQ(payload.offsetPoint.x, 260 - 200);
    EXPECT_EQ(payload.offsetPoint.y, 90 - 50);
  }
  // Another target of the same pointer still goes to the capturing node, and an event for it needs no hover change.
  run.send(5, "topPointerMove", run.make(10, 10, 1));
  EXPECT_EQ(run.text(), "PointerMove@4 ");
  EXPECT_EQ(run.payloads[0].offsetPoint.x, 10 - 200);
}

TEST(LoomPointerEvents, ReleasingTheCaptureEndsItWithLostAndHoverLeaves) {
  PointerRun run;
  run.send(3, "topPointerDown", run.make(120, 130, 1));
  run.capture(1, 4);
  run.send(3, "topPointerMove", run.make(260, 90, 1));
  run.send(3, "topPointerUp", run.make(260, 90, 0));
  // Up reaches the capturing node, the pointer leaves the screen, and the release is reported to it.
  EXPECT_EQ(run.text(), "PointerUp@4 PointerOut@4 PointerLeave@4 PointerLeave@1 LostPointerCapture@4 ");
  EXPECT_FALSE(LoomPointerEvents::hasPointerCapture(run.surface, 4, 1));
}

TEST(LoomPointerEvents, CaptureChangesReportLostThenGot) {
  PointerRun run;
  run.send(3, "topPointerDown", run.make(0, 0, 1));
  run.capture(1, 2);
  run.send(3, "topPointerMove", run.make(60, 60, 1));
  run.capture(1, 4);
  run.send(3, "topPointerMove", run.make(70, 70, 1));
  EXPECT_EQ(run.text().rfind("LostPointerCapture@2 GotPointerCapture@4 ", 0), 0u) << run.text();
}

TEST(LoomPointerEvents, ACaptureNeedsAPointerThatIsDown) {
  PointerRun run;
  run.send(3, "topPointerMove", run.make(0, 0, 0));
  run.capture(1, 4);
  run.send(3, "topPointerMove", run.make(0, 0, 0));
  EXPECT_EQ(run.text(), "PointerMove@3 ");
}

TEST(LoomPointerEvents, ARemovedNodeIsSkippedWhenThePointerLeavesItsPath) {
  PointerRun run;
  run.send(3, "topPointerMove", run.make());
  run.tree.nodes.erase(3);
  run.send(5, "topPointerMove", run.make());
  // No out or leave for the node that is gone; its parent leaves.
  EXPECT_EQ(run.text(), "PointerLeave@2 PointerOver@5 PointerEnter@4 PointerEnter@5 PointerMove@5 ");
}

TEST(LoomPointerEvents, ACapturingNodeThatIsRemovedEndsTheCapture) {
  PointerRun run;
  run.send(3, "topPointerDown", run.make(0, 0, 1));
  run.capture(1, 4);
  run.send(3, "topPointerMove", run.make(0, 0, 1));
  run.tree.nodes.erase(5);
  run.tree.nodes.erase(4);
  run.send(3, "topPointerMove", run.make(0, 0, 1));
  EXPECT_FALSE(LoomPointerEvents::hasPointerCapture(run.surface, 4, 1));
  EXPECT_EQ(run.log.back(), std::make_pair(Tag{3}, std::string("topPointerMove")));
}

TEST(LoomPointerEvents, AndroidAppliesNoCaptureAsFabricDoesNot) {
  PointerRun run;
  LoomPointerEvents::setAppliesPointerCapture(false);
  run.send(3, "topPointerDown", run.make(0, 0, 1));
  run.capture(1, 4);
  EXPECT_FALSE(LoomPointerEvents::hasPointerCapture(run.surface, 4, 1));
  run.send(3, "topPointerMove", run.make(260, 90, 1));
  EXPECT_EQ(run.text().find("GotPointerCapture"), std::string::npos);
  LoomPointerEvents::setAppliesPointerCapture(true);
}

TEST(LoomPointerEvents, CaptureRequestsAreHeldPerNodeAndReleasedByTheirNode) {
  PointerRun run;
  run.capture(1, 4);
  EXPECT_FALSE(LoomPointerEvents::hasPointerCapture(run.surface, 4, 1));
  run.send(3, "topPointerDown", run.make(0, 0, 1));
  run.capture(1, 4);
  EXPECT_TRUE(LoomPointerEvents::hasPointerCapture(run.surface, 4, 1));
  LoomPointerEvents::releasePointerCapture(run.surface, 2, 1);
  EXPECT_TRUE(LoomPointerEvents::hasPointerCapture(run.surface, 4, 1)) << "only the capturing node releases";
  LoomPointerEvents::releasePointerCapture(run.surface, 4, 1);
  EXPECT_FALSE(LoomPointerEvents::hasPointerCapture(run.surface, 4, 1));
}

TEST(LoomPointerEvents, EnterAndLeaveReachWhatListensInTheCapturingPhase) {
  PointerRun run;
  for (auto& [tag, node] : run.tree.nodes) node.listening.clear();
  run.tree.nodes[2].listening = {Offset::PointerEnterCapture, Offset::PointerLeaveCapture};
  run.send(3, "topPointerMove", run.make());
  // Neither the root nor AA listens, but A listens in the capturing phase, so it and everything below it get the event.
  EXPECT_EQ(run.text(), "PointerEnter@2 PointerEnter@3 ");
  run.send(5, "topPointerMove", run.make());
  EXPECT_EQ(run.text(), "PointerLeave@3 PointerLeave@2 ");
}

TEST(LoomPointerEvents, EventsNobodyListensToAreNotEmitted) {
  PointerRun run;
  for (auto& [tag, node] : run.tree.nodes) node.listening.clear();
  run.tree.nodes[1].listening = {Offset::PointerMove};
  run.send(3, "topPointerMove", run.make());
  EXPECT_EQ(run.text(), "PointerMove@3 ");
  run.send(3, "topPointerDown", run.make(0, 0, 1));
  EXPECT_EQ(run.text(), "");
}

// The members the platform hosts call. Taking their addresses makes a declaration without a definition fail here, at link
// time, instead of in a device build.
TEST(LoomEventManagerLinkTest, EveryEntryPointTheHostsCallIsDefined) {
  auto entryPoints = std::make_tuple(
      &LoomEventManager::registerTarget,
      &LoomEventManager::unregisterTarget,
      &LoomEventManager::touchEmitter,
      &LoomEventManager::takeSurfaceTargets,
      &LoomEventManager::clearSurface,
      &LoomEventManager::targetOf,
      &LoomEventManager::replayDispatcher,
      &LoomEventManager::parkReplayEmitted,
      &LoomEventManager::dispatch,
      &LoomEventManager::dispatchPayload,
      &LoomPointerEvents::setPointerCapture,
      &LoomPointerEvents::releasePointerCapture,
      &LoomPointerEvents::hasPointerCapture,
      &LoomPointerEvents::setAppliesPointerCapture,
      &LoomPointerEvents::forgetTargets,
      &LoomPointerEvents::clearSurface);
  // Keeps the optimiser from dropping the references.
  asm volatile("" : : "r"(&entryPoints) : "memory");
  EXPECT_EQ(std::tuple_size_v<decltype(entryPoints)>, 16);
}

} // namespace facebook::react
