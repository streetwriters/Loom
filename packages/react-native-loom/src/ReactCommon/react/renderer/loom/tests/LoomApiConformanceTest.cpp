/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// A library written only against react/loom/Loom.h, the way a third party would: it never includes a Loom core header.
// The harness at the bottom stands in for the platform (its frame loop and the view's props writes); nothing else does.

#include "../../../loom/Loom.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

// The platform's side of the contract, for the tests only.
#include <react/renderer/loom/binding/LoomApiInternal.h>
#include "../core/LoomSources.h"
#include "TestUIManagerDelegate.h"

namespace facebook::react {
namespace {

using namespace std::chrono_literals;

// One React instance as a library sees it: the `Renderer` from its ContextContainer. `end()` is the renderer going away.
struct ApiInstance {
  std::shared_ptr<ContextContainer> container{[] {
    auto made = std::make_shared<ContextContainer>();
    LoomHost::registerIn(*made, std::make_shared<TestLoomHost>());
    return made;
  }()};
  loom::Renderer runtime{*loom::Renderer::from(*container)};
  void end() const {
    loom::internal::Instance::in(*container)->end();
  }
};

// A microphone meter library: a sensor that runs only while something reads the level, a view kind that carries its
// own level, and a binding of a view of its own.
class MeterLibrary {
 public:
  explicit MeterLibrary(const loom::Renderer& runtime) : runtime_(runtime), level_(loom::Source::create(runtime, "meter.level", 2).value()) {
    wanted_ = level_.onDemand([this](bool wanted) { wanted ? startSensor() : stopSensor(); });
    loom::KindHooks hooks;
    hooks.thread = loom::Thread::UI;
    hooks.attach = [this](Tag tag, loom::Source source) {
      std::lock_guard lock(mutex_);
      views_[tag] = source.id();
    };
    hooks.detach = [this](Tag tag) {
      std::lock_guard lock(mutex_);
      views_.erase(tag);
    };
    kind_ = loom::SourceKind::define(runtime, "meter.view", 1, std::move(hooks));
  }

  ~MeterLibrary() {
    stopSensor();
  }

  bool sensorRunning() const {
    return running_;
  }
  int starts() const {
    return starts_;
  }
  int stops() const {
    return stops_;
  }
  size_t views() {
    std::lock_guard lock(mutex_);
    return views_.size();
  }
  loom::Source level() const {
    return level_;
  }

 private:
  void startSensor() {
    stopSensor();
    starts_++;
    running_ = true;
    sensor_ = std::thread([this] {
      double rms = 0;
      while (running_) {
        rms += 0.05;
        level_.set({rms, rms * 2});
        std::this_thread::sleep_for(1ms);
      }
    });
  }
  void stopSensor() {
    if (running_.exchange(false)) {
      stops_++;
    }
    if (sensor_.joinable()) {
      sensor_.join();
    }
  }

  loom::Renderer runtime_;
  loom::Source level_;
  loom::Subscription wanted_;
  loom::Subscription kind_;
  std::thread sensor_;
  std::atomic<bool> running_{false};
  std::atomic<int> starts_{0};
  std::atomic<int> stops_{0};
  std::mutex mutex_;
  std::unordered_map<Tag, uint32_t> views_;
};

template <typename Predicate>
bool eventually(Predicate predicate) {
  for (int i = 0; i < 1000; i++) {
    if (predicate()) {
      return true;
    }
    std::this_thread::sleep_for(2ms);
  }
  return false;
}

TEST(LoomApiConformance, ASensorRunsOnlyWhileSomethingReadsItAndViewsFollowIt) {
  ApiInstance api;
  LoomSources::setSpringDriver([] {});
  std::mutex shownMutex;
  double shown = -1;
  LoomSources::setApplier([&](LoomSources::Frame frame, bool) {
    for (const auto& [tag, props] : frame) {
      if (tag == 77001) {
        std::lock_guard lock(shownMutex);
        shown = props.get(LoomKey::Opacity) != nullptr ? props.get(LoomKey::Opacity)->asDouble() : shown;
      }
    }
  });
  {
    MeterLibrary meter(api.runtime);
    EXPECT_FALSE(meter.sensorRunning()); // nothing reads the level yet
    EXPECT_EQ(meter.level().get(0), 0);

    // The library binds a view of its own to the level, read through a spec JavaScript could have sent.
    const auto expression = loom::Expression::compile(
        api.runtime, folly::dynamic::object("v", 1)("e", folly::dynamic::array("clamp", folly::dynamic::array("source", meter.level().id(), 0), 0, 1)));
    ASSERT_TRUE(expression.has_value());
    EXPECT_EQ(expression->inputs().size(), 1u);
    {
      auto binding = loom::Binding::bind(api.runtime, 77001, {{"opacity", *expression}});
      ASSERT_TRUE(binding.has_value());
      ASSERT_TRUE(eventually([&] { return meter.sensorRunning(); }));
      ASSERT_TRUE(eventually([&] {
        std::lock_guard lock(shownMutex);
        return shown > 0;
      }));
    }
    // The binding ended, but the expression is still alive: the sensor keeps running until it goes too.
    EXPECT_TRUE(meter.sensorRunning());
  }
  // Destroying the library stopped its sensor; a second one starts afresh.
  {
    MeterLibrary meter(api.runtime);
    EXPECT_FALSE(meter.sensorRunning());
    EXPECT_GE(meter.level().get(0), 0);
  }
  LoomSources::setApplier(nullptr);
  LoomSources::setSpringDriver(nullptr);
}

TEST(LoomApiConformance, UICallbacksAndKindHooksRunWhenThePlatformsFrameDoes) {
  ApiInstance api;
  MeterLibrary meter(api.runtime);
  auto& platform = LoomSources::shared();
  LoomSources::setSpringDriver([] {});
  auto gauge = loom::Source::create(api.runtime, "conformance.gauge", 1).value();
  std::vector<double> onUI;
  auto subscription = gauge.observe(0, [&onUI](double value) { onUI.push_back(value); }, loom::Thread::UI);
  gauge.set(0, 0.25);
  gauge.set(0, 0.5);
  EXPECT_TRUE(onUI.empty()); // queued for the UI thread
  platform.stepSprings(1.0 / 60);
  EXPECT_EQ(onUI, (std::vector<double>{0.25, 0.5}));

  // JavaScript made a view produce the library's kind (`defineSourceKind('meter.view', ...)` and a source in a prop).
  const auto kind = platform.registerKind("meter.view", 1);
  platform.attach(77010, 78010, kind);
  EXPECT_EQ(meter.views(), 0u);
  platform.stepSprings(1.0 / 60);
  EXPECT_EQ(meter.views(), 1u);
  platform.dropTag(77010);
  platform.stepSprings(1.0 / 60);
  EXPECT_EQ(meter.views(), 0u);
  LoomSources::setSpringDriver(nullptr);
}

TEST(LoomApiConformance, ASettledChannelEndsWhereItWasSent) {
  ApiInstance api;
  auto motor = loom::Source::create(api.runtime, "conformance.motor", 1).value();
  motor.set(0, 10);
  loom::Settle settle;
  settle.snap = {0, 50, 100};
  settle.velocity = 200;
  motor.settle(0, settle);
  auto& platform = LoomSources::shared();
  bool running = true;
  for (int frame = 0; frame < 600 && running; frame++) {
    running = platform.stepSprings(1.0 / 60);
  }
  EXPECT_FALSE(running);
  EXPECT_EQ(motor.get(0), 50);
  motor.halt(0);
}

TEST(LoomApiConformance, TwoLibrariesBindTheSameViewAndTheNewestWinsUntilItLeaves) {
  ApiInstance api;
  std::mutex shownMutex;
  double opacity = -1;
  LoomSources::setApplier([&](LoomSources::Frame frame, bool) {
    for (const auto& [tag, props] : frame) {
      if (tag == 77020 && props.get(LoomKey::Opacity) != nullptr) {
        std::lock_guard lock(shownMutex);
        opacity = props.get(LoomKey::Opacity)->asDouble();
      }
    }
  });
  auto fade = loom::Source::create(api.runtime, "conformance.fade", 1).value();
  auto boost = loom::Source::create(api.runtime, "conformance.boost", 1).value();
  const auto fadeExpression = *loom::Expression::compile(api.runtime, folly::dynamic::array("source", fade.id(), 0));
  const auto boostExpression = *loom::Expression::compile(api.runtime, folly::dynamic::array("source", boost.id(), 0));
  auto base = loom::Binding::bind(api.runtime, 77020, {{"opacity", fadeExpression}});
  ASSERT_TRUE(base.has_value());
  fade.set(0, 0.3);
  boost.set(0, 0.9);
  {
    auto over = loom::Binding::bind(api.runtime, 77020, {{"opacity", boostExpression}});
    ASSERT_TRUE(over.has_value());
    boost.set(0, 0.8);
    {
      std::lock_guard lock(shownMutex);
      EXPECT_EQ(opacity, 0.8);
    }
    fade.set(0, 0.35); // the older binding follows its source, but the newer one still wins
    {
      std::lock_guard lock(shownMutex);
      EXPECT_EQ(opacity, 0.8);
    }
  }
  // The newer binding ended: the older one's current value shows at once.
  {
    std::lock_guard lock(shownMutex);
    EXPECT_EQ(opacity, 0.35);
  }
  base.reset();
  LoomSources::shared().dropTag(77020);
  LoomSources::setApplier(nullptr);
}

} // namespace
} // namespace facebook::react
