/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include <gtest/gtest.h>

#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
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

// Fabric's PointerEventsProcessor: capture only for an active pointer with a button down; events of the pointer go to the
// capturing node; gotpointercapture precedes the first retargeted event; the pointer's up or cancel is delivered to the
// capturing node, then lostpointercapture, and the capture ends.
TEST(LoomEventManager, PointerCaptureFollowsTheProcessorsRules) {
  Harness h(9103);
  h.add(10);
  h.add(11);

  h.manager->setPointerCapture(9103, 11, 1);
  h.send(10, "topPointerDown", 1);
  EXPECT_FALSE(LoomEventManager::hasPointerCapture(9103, 11, 1)) << "no capture for a pointer that was not down when asked";
  EXPECT_EQ(h.log(), "topPointerDown@10 ");

  h.seen.clear();
  LoomEventManager::setPointerCapture(9103, 11, 1);
  EXPECT_TRUE(LoomEventManager::hasPointerCapture(9103, 11, 1));
  h.send(10, "topPointerMove", 2);
  EXPECT_EQ(h.log(), "topGotPointerCapture@11 topPointerMove@11 ");
  h.send(10, "topPointerMove", 3);
  EXPECT_EQ(h.log(), "topGotPointerCapture@11 topPointerMove@11 topPointerMove@11 ");

  h.seen.clear();
  h.send(10, "topPointerUp", 4);
  EXPECT_EQ(h.log(), "topPointerUp@11 topLostPointerCapture@11 ");
  EXPECT_FALSE(LoomEventManager::hasPointerCapture(9103, 11, 1));
  h.seen.clear();
  h.send(10, "topPointerMove", 5);
  EXPECT_EQ(h.log(), "topPointerMove@10 ") << "the capture ended with the pointer";
}

TEST(LoomEventManager, PointerCaptureReleaseAndOtherPointers) {
  Harness h(9104);
  h.add(10);
  h.add(11);
  h.add(12);
  h.send(10, "topPointerDown", 1, 1);
  h.send(10, "topPointerDown", 2, 2);
  h.seen.clear();

  LoomEventManager::setPointerCapture(9104, 11, 1);
  LoomEventManager::releasePointerCapture(9104, 12, 1);
  EXPECT_TRUE(LoomEventManager::hasPointerCapture(9104, 11, 1)) << "only the capturing node releases";
  h.send(10, "topPointerMove", 3, 2);
  EXPECT_EQ(h.log(), "topPointerMove@10 ") << "another pointer is not retargeted";

  h.seen.clear();
  LoomEventManager::releasePointerCapture(9104, 11, 1);
  h.send(10, "topPointerMove", 4, 1);
  EXPECT_EQ(h.log(), "topPointerMove@10 ") << "released before any event: no got and no lost";

  h.seen.clear();
  LoomEventManager::setPointerCapture(9104, 11, 1);
  h.send(10, "topPointerMove", 5, 1);
  LoomEventManager::setPointerCapture(9104, 12, 1);
  h.send(10, "topPointerMove", 6, 1);
  EXPECT_EQ(h.log(), "topGotPointerCapture@11 topPointerMove@11 topLostPointerCapture@11 topGotPointerCapture@12 topPointerMove@12 ");
}

TEST(LoomEventManager, ATargetRemovedWhileCapturingEndsTheCapture) {
  Harness h(9105);
  h.add(10);
  h.add(11);
  h.send(10, "topPointerDown", 1);
  LoomEventManager::setPointerCapture(9105, 11, 1);
  h.send(10, "topPointerMove", 2);
  h.seen.clear();
  h.manager->unregisterTarget(9105, 11);
  EXPECT_FALSE(LoomEventManager::hasPointerCapture(9105, 11, 1));
  h.send(10, "topPointerMove", 3);
  EXPECT_EQ(h.log(), "topPointerMove@10 ");
}

// A replayed node (a tag from the snapshot) may report before JavaScript adopts it: its events are kept, the latest of each type
// in the order first seen, and delivered once, when the target registers; a node removed while waiting delivers nothing.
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

} // namespace facebook::react
