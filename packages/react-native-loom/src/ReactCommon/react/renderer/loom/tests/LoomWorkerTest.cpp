/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 * Licensed under the MIT license in the LICENSE file in the root directory.
 */
#include <gtest/gtest.h>
#include <react/renderer/loom/worker/LoomWorker.h>
#include <react/renderer/runtimescheduler/LoomJavaScriptThread.h>
#include "LoomTestTraits.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <condition_variable>
#include <future>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <stdexcept>

namespace facebook::react {

// Sets a Loom setting for one test, then restores it.
namespace {
struct ScopedSetting {
  ScopedSetting(LoomSettingId id, int value) : id_(id), previous_(LoomSettings::get(id)) {
    LoomSettings::set(id, value);
  }
  ~ScopedSetting() {
    LoomSettings::set(id_, previous_);
  }
  LoomSettingId id_;
  int previous_;
};

// Puts JavaScript on the UI thread (main) or on its own thread (background) for one test, then restores it.
struct ScopedJavaScriptThread {
  explicit ScopedJavaScriptThread(bool onUIThread) : previous_(loomJavaScriptOnUIThread()) {
    LoomJavaScriptThread::resetForTesting(onUIThread);
  }
  ~ScopedJavaScriptThread() {
    LoomJavaScriptThread::resetForTesting(previous_);
  }
  bool previous_;
};
} // namespace

// ---- Library code that needs the UI thread --------------------------------------------------------------
//
// A Fabric component's measure that uses UIKit dispatches to the main thread and waits (`dispatch_sync`).
// `needsUIThread` stands in for it: on the UI thread it runs the work, anywhere else it hands the work to
// `uiQueue` and blocks until the UI thread runs it from there. Nothing in these tests drains `uiQueue`, so a
// library call made off the UI thread while the UI thread waits for the compute would never return.
namespace {
struct UIQueue {
  std::mutex mutex;
  std::deque<LoomFunction<void()>> work;
};

void needsUIThread(UIQueue& queue, const LoomFunction<void()>& work) {
  if (LoomWorker::isPlatformUIThread()) {
    work();
    return;
  }
  std::promise<void> done;
  {
    std::lock_guard lock(queue.mutex);
    queue.work.push_back([&] {
      work();
      done.set_value();
    });
  }
  done.get_future().wait();
}

// Runs the work `needsUIThread` handed to the UI thread, as the main run loop would.
void runUIQueue(UIQueue& queue) {
  for (;;) {
    LoomFunction<void()> work;
    {
      std::lock_guard lock(queue.mutex);
      if (queue.work.empty()) {
        return;
      }
      work = std::move(queue.work.front());
      queue.work.pop_front();
    }
    work();
  }
}

std::unique_ptr<LoomWorker::Job> jobComputing(LoomFunction<void()> compute) {
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = std::move(compute);
  return job;
}
} // namespace

TEST(LoomWorkerTest, TransfersPacketAndResultInFIFOOrder) {
  LoomWorker worker([] { return true; });
  const auto ui = std::this_thread::get_id();
  std::vector<int> mounted;
  auto effect = worker.defer(LoomFunction<void(int)>([&](int index) {
    EXPECT_EQ(std::this_thread::get_id(), ui);
    mounted.push_back(index);
  }));
  struct Packet {
    int value;
  };
  for (int index = 0; index != 100; ++index) {
    auto packet = std::make_unique<const Packet>(Packet{index});
    const auto* address = packet.get();
    auto job = std::make_unique<LoomWorker::Job>();
    job->compute = [packet = std::move(packet), address, effect, ui] {
      EXPECT_NE(std::this_thread::get_id(), ui);
      EXPECT_EQ(packet.get(), address);
      effect(packet->value);
    };
    worker.submit(std::move(job));
  }
  worker.synchronize();
  ASSERT_EQ(mounted.size(), 100);
  for (int index = 0; index != 100; ++index)
    EXPECT_EQ(mounted[index], index);
}

TEST(LoomWorkerTest, ResultsWaitingForOneApplyNotifyOnce) {
  std::atomic<int> notified{0};
  std::atomic<int> computed{0};
  std::promise<void> last;
  LoomWorker worker([&] {
    ++notified;
    return true;
  });
  for (int index = 0; index != 3; ++index) {
    worker.submit(jobComputing([&] {
      if (++computed == 3)
        last.set_value();
    }));
  }
  ASSERT_EQ(last.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);
  worker.shutdown();
  EXPECT_EQ(notified.load(), 1);
}

TEST(LoomWorkerTest, AResultArrivingWhileAnApplyDrainsIsNotifiedAgain) {
  std::mutex mutex;
  std::condition_variable changed;
  int notified = 0;
  LoomWorker worker([&] {
    std::lock_guard lock(mutex);
    ++notified;
    changed.notify_all();
    return true;
  });
  const auto awaitNotified = [&](int count) {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, std::chrono::seconds(10), [&] { return notified >= count; });
  };
  bool secondApplied = false;
  auto second = worker.defer(LoomFunction<void()>([&] { secondApplied = true; }));
  auto first = worker.defer(LoomFunction<void()>([&] {
    worker.submit(jobComputing([&] { second(); }));
    EXPECT_TRUE(awaitNotified(2));
  }));
  worker.submit(jobComputing([&] { first(); }));
  ASSERT_TRUE(awaitNotified(1));
  worker.applyReady();
  EXPECT_TRUE(secondApplied);
}

TEST(LoomWorkerTest, ANotificationThatQueuedNothingIsRepeated) {
  std::atomic<int> notified{0};
  std::promise<void> first;
  std::promise<void> second;
  LoomWorker worker([&] {
    if (++notified == 1) {
      first.set_value();
      return false;
    }
    second.set_value();
    return true;
  });
  worker.submit(jobComputing([] {}));
  first.get_future().wait();
  worker.submit(jobComputing([] {}));
  EXPECT_EQ(second.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);
}

TEST(LoomWorkerTest, DoesNotAdvanceUntilMountIsAcknowledged) {
  // Acknowledgment gating is the mode without computeAhead (which is on by default and computes the
  // next job without waiting for the apply).
  ScopedSetting setting(LoomSettingId::ComputeAhead, 0);
  std::promise<void> prepared;
  auto ready = prepared.get_future();
  LoomWorker worker([&] {
    prepared.set_value();
    return true;
  });
  std::atomic<int> commits{0};
  auto first = std::make_unique<LoomWorker::Job>();
  first->compute = [&] { ++commits; };
  worker.submit(std::move(first));
  ready.wait();
  auto second = std::make_unique<LoomWorker::Job>();
  second->compute = [&] { ++commits; };
  worker.submit(std::move(second));
  EXPECT_EQ(commits.load(), 1);
  // Stop rather than acknowledge: queued computation must not execute.
  worker.shutdown();
  EXPECT_EQ(commits.load(), 1);
}

TEST(LoomWorkerTest, DiscardsInflightStaleGenerationAndQueuedWork) {
  LoomWorker worker([] { return true; });
  auto active = std::make_shared<std::atomic<bool>>(true);
  std::promise<void> started;
  auto ready = started.get_future();
  std::promise<void> resume;
  auto continuation = resume.get_future();
  int mounted = 0;
  auto effect = worker.defer(LoomFunction<void()>([&] { ++mounted; }));
  auto job = std::make_unique<LoomWorker::Job>();
  job->active = [active] { return active->load(); };
  job->compute = [&] {
    started.set_value();
    continuation.wait();
    effect();
  };
  worker.submit(std::move(job));
  ready.wait();
  active->store(false);
  resume.set_value();
  worker.synchronize();
  EXPECT_EQ(mounted, 0);
  auto stale = std::make_unique<LoomWorker::Job>();
  stale->active = [active] { return active->load(); };
  stale->compute = [] { FAIL() << "stale queued generation computed"; };
  worker.submit(std::move(stale));
  worker.synchronize();
}

TEST(
    LoomWorkerTest,
    SynchronousCommitBorrowsSameOwnerAfterPriorMount) {
  LoomWorker worker([] { return true; });
  auto ui = std::this_thread::get_id();
  std::vector<int> steps;
  auto effect = worker.defer(
      LoomFunction<void(int)>([&](int step) { steps.push_back(step); }));
  auto prior = std::make_unique<LoomWorker::Job>();
  prior->compute = [effect] { effect(1); };
  worker.submit(std::move(prior));
  auto sync = std::make_unique<LoomWorker::Job>();
  sync->synchronous = true;
  sync->compute = [&] {
    EXPECT_EQ(std::this_thread::get_id(), ui);
    EXPECT_EQ(steps, (std::vector<int>{1}));
    effect(2);
  };
  worker.submit(std::move(sync));
  worker.synchronize();
  EXPECT_EQ(steps, (std::vector<int>{1, 2}));
}

TEST(LoomWorkerTest, ReentrantUIReadsAndSubmissionsCannotDeadlock) {
  LoomWorker worker([] { return true; });
  std::vector<int> steps;
  auto effect = worker.defer(LoomFunction<void()>([&] {
    steps.push_back(1);
    worker.synchronize();
    auto nested = std::make_unique<LoomWorker::Job>();
    nested->synchronous = true;
    nested->compute = [&] { steps.push_back(2); };
    worker.submit(std::move(nested));
    worker.synchronize();
    EXPECT_EQ(steps, (std::vector<int>{1}));
  }));
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [effect] { effect(); };
  worker.submit(std::move(job));
  worker.synchronize();
  EXPECT_EQ(steps, (std::vector<int>{1, 2}));
}

TEST(LoomWorkerTest, MountFailureInvalidatesBeforeNextJobRuns) {
  // Without computeAhead the worker waits for each apply, so the next job never even computes.
  ScopedSetting setting(LoomSettingId::ComputeAhead, 0);
  LoomWorker worker([] { return true; });
  std::atomic<bool> active{true};
  bool computedNext = false;
  auto effect = worker.defer(
      LoomFunction<void()>([] { throw std::runtime_error("partial mount"); }));
  auto job = std::make_unique<LoomWorker::Job>();
  job->active = [&] { return active.load(); };
  job->failed = [&](std::exception_ptr) { active = false; };
  job->compute = [effect] { effect(); };
  worker.submit(std::move(job));
  auto next = std::make_unique<LoomWorker::Job>();
  next->active = [&] { return active.load(); };
  next->compute = [&] { computedNext = true; };
  worker.submit(std::move(next));
  // A failed application stops the surface and consumes the error: `failed`
  // invalidates the token, and rethrowing here would escape the platform
  // dispatch block that called `synchronize()`. The observable contract is the
  // invalidation plus the fact that the queued job never computes, asserted
  // below, not an exception.
  EXPECT_NO_THROW(worker.synchronize());
  EXPECT_FALSE(active.load());
  EXPECT_FALSE(computedNext);
}

// With computeAhead (the default) the next job may compute before the failing apply, but a job
// of a surface that failed is never applied: no `applied` callback, no effects.
TEST(LoomWorkerTest, MountFailureKeepsAJobComputedAheadFromBeingApplied) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  std::atomic<bool> active{true};
  std::atomic<bool> appliedNext{false};
  std::atomic<bool> effectOfNext{false};
  auto failing = worker.defer(
      LoomFunction<void()>([] { throw std::runtime_error("partial mount"); }));
  auto job = std::make_unique<LoomWorker::Job>();
  job->active = [&] { return active.load(); };
  job->failed = [&](std::exception_ptr) { active = false; };
  job->compute = [failing] { failing(); };
  worker.submit(std::move(job));
  auto next = std::make_unique<LoomWorker::Job>();
  next->active = [&] { return active.load(); };
  next->applied = [&] { appliedNext = true; };
  next->compute = [&] {
    worker.defer(LoomFunction<void()>([&] { effectOfNext = true; }))();
  };
  worker.submit(std::move(next));
  EXPECT_NO_THROW(worker.synchronize());
  EXPECT_FALSE(active.load());
  EXPECT_FALSE(appliedNext.load());
  EXPECT_FALSE(effectOfNext.load());
}

TEST(LoomWorkerTest, IdleSynchronousJobRunsOnTheCallingThread) {
  // A forced-sync commit computes on the UI thread either way. On an idle worker
  // it must do so directly, without the worker publishing an empty result and
  // waking this thread to compute it: that round trip is the whole cost P4
  // removes.
  LoomWorker worker([] { return true; });
  const auto caller = std::this_thread::get_id();
  auto computedOn = std::thread::id{};
  bool applied = false;
  auto job = std::make_unique<LoomWorker::Job>();
  job->synchronous = true;
  job->applied = [&] { applied = true; };
  job->compute = [&] { computedOn = std::this_thread::get_id(); };

  EXPECT_TRUE(worker.runIfIdle(job));
  EXPECT_EQ(job, nullptr);
  EXPECT_EQ(computedOn, caller);
  EXPECT_TRUE(applied);
}

TEST(LoomWorkerTest, SynchronousJobQueuesBehindOwnedWork) {
  // Ordering is the worker's job: while it still owns a job, a synchronous job
  // must be refused so the caller queues it behind that work instead of running
  // it out of order.
  std::promise<void> started;
  auto running = started.get_future();
  std::promise<void> release;
  auto released = release.get_future();
  LoomWorker worker([] { return true; });
  auto blocking = std::make_unique<LoomWorker::Job>();
  blocking->compute = [&] {
    started.set_value();
    released.wait();
  };
  worker.submit(std::move(blocking));
  running.wait();

  auto job = std::make_unique<LoomWorker::Job>();
  job->synchronous = true;
  job->compute = [] {};
  EXPECT_FALSE(worker.runIfIdle(job));
  // A refused job stays with the caller, which queues it behind the owned work.
  ASSERT_NE(job, nullptr);
  worker.submit(std::move(job));

  release.set_value();
  worker.synchronize();
}

TEST(LoomWorkerTest, PublicationBookkeepingIsOrderedAndRunsOnUI) {
  // `submitOrderedUIEffect` submits a job whose compute does nothing and whose
  // `applied` callback carries the work. That is only equivalent to blocking in
  // `synchronize()` if the callback runs on the UI thread *after* the effects of
  // every job submitted before it, which this pins down.
  LoomWorker worker([] { return true; });
  const auto ui = std::this_thread::get_id();
  std::vector<std::string> order;

  auto effect = worker.defer(
      LoomFunction<void()>([&] { order.push_back("commit-effect"); }));
  auto commit = std::make_unique<LoomWorker::Job>();
  commit->compute = [effect] { effect(); };
  worker.submit(std::move(commit));

  auto ordered = std::make_unique<LoomWorker::Job>();
  ordered->compute = [] {};
  ordered->applied = [&] {
    EXPECT_EQ(std::this_thread::get_id(), ui);
    order.push_back("ordered-effect");
  };
  worker.submit(std::move(ordered));

  worker.synchronize();
  EXPECT_EQ(order, (std::vector<std::string>{"commit-effect", "ordered-effect"}));
}

// A measure answers once the commits submitted before it are applied, however many commits follow it: an ordered
// effect never waits for later work, so a screen that commits in every frame still gets its measure callbacks.
TEST(LoomWorkerTest, AnOrderedEffectIsAppliedWhileCommitsKeepArriving) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  int applied = 0;
  std::vector<int> measured;
  for (int frame = 0; frame < 200; ++frame) {
    const auto task = worker.beginTask();
    auto commit = std::make_unique<LoomWorker::Job>();
    commit->task = task;
    commit->compute = [] {};
    commit->applied = [&applied] { ++applied; };
    worker.submit(std::move(commit));
    if (frame % 10 == 0) {
      auto measure = std::make_unique<LoomWorker::Job>();
      measure->task = task;
      measure->compute = [] {};
      measure->applied = [&measured, frame] { measured.push_back(frame); };
      worker.submit(std::move(measure));
    }
    worker.endTask(task);
    worker.synchronizeFor(std::chrono::milliseconds(5));
    EXPECT_EQ(measured.size(), static_cast<size_t>(frame / 10 + 1)) << "frame " << frame << " left a measure pending";
  }
}

TEST(LoomWorkerTest, ShutdownJoinsAndNeverAppliesPendingEffects) {
  int mounted = 0;
  std::weak_ptr<int> lifetime;
  {
    LoomWorker worker([] { return true; });
    auto packet = std::make_shared<int>(42);
    lifetime = packet;
    auto effect = worker.defer(LoomFunction<void()>([&] { ++mounted; }));
    auto job = std::make_unique<LoomWorker::Job>();
    job->compute = [packet = std::move(packet), effect] { effect(); };
    worker.submit(std::move(job));
  }
  EXPECT_TRUE(lifetime.expired());
  EXPECT_EQ(mounted, 0);
}
namespace {

/**
 * A stand-in for the platform UI thread when JavaScript runs elsewhere: the
 * test body plays the JS thread, this thread owns result application and is the
 * only one the worker considers "UI".
 */
class FakeUIThread {
 public:
  FakeUIThread() : thread_([this] { loop(); }) {
    uiId_ = thread_.get_id();
    std::unique_lock lock(mutex_);
    ready_.wait(lock, [this] { return started_; });
  }
  ~FakeUIThread() {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    ready_.notify_all();
    thread_.join();
  }
  bool isUIThread() const {
    return std::this_thread::get_id() == uiId_;
  }
  void post(LoomFunction<void()> task) {
    {
      std::lock_guard lock(mutex_);
      tasks_.push_back(std::move(task));
    }
    ready_.notify_all();
  }

 private:
  void loop() {
    {
      std::lock_guard lock(mutex_);
      started_ = true;
    }
    ready_.notify_all();
    std::unique_lock lock(mutex_);
    for (;;) {
      ready_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
      if (stopping_ && tasks_.empty())
        return;
      auto task = std::move(tasks_.front());
      tasks_.pop_front();
      lock.unlock();
      task();
      lock.lock();
    }
  }

  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<LoomFunction<void()>> tasks_;
  bool started_{false};
  bool stopping_{false};
  std::thread::id uiId_;
  std::thread thread_;
};

} // namespace

TEST(LoomWorkerTest, OffUIBarrierWaitsForTheUIThreadToApply) {
  FakeUIThread ui;
  LoomWorker* workerPointer = nullptr;
  std::atomic<int> applied{0};
  std::atomic<int> appliedOffUI{0};
  LoomWorker worker(
      [&] {
        ui.post([&] { workerPointer->applyReady(); });
        return true;
      },
      [&] { return ui.isUIThread(); });
  workerPointer = &worker;
  for (int index = 0; index != 20; ++index) {
    auto job = std::make_unique<LoomWorker::Job>();
    job->compute = [] {};
    job->applied = [&] {
      if (!ui.isUIThread())
        ++appliedOffUI;
      ++applied;
    };
    worker.submit(std::move(job));
  }
  // This thread is "JS": synchronize() must wait instead of applying itself.
  worker.synchronize();
  EXPECT_EQ(applied.load(), 20);
  EXPECT_EQ(appliedOffUI.load(), 0);
}

TEST(LoomWorkerTest, OffUISynchronousJobComputesOnTheUIThread) {
  FakeUIThread ui;
  LoomWorker* workerPointer = nullptr;
  LoomWorker worker(
      [&] {
        ui.post([&] { workerPointer->applyReady(); });
        return true;
      },
      [&] { return ui.isUIThread(); });
  workerPointer = &worker;
  std::atomic<bool> computedOnUI{false};
  std::atomic<bool> appliedOnUI{false};
  auto job = std::make_unique<LoomWorker::Job>();
  job->synchronous = true;
  job->compute = [&] { computedOnUI = ui.isUIThread(); };
  job->applied = [&] { appliedOnUI = ui.isUIThread(); };
  // The worker is idle, but this is not the UI thread, so it must not borrow it.
  EXPECT_FALSE(worker.runIfIdle(job));
  ASSERT_NE(job, nullptr);
  worker.submit(std::move(job));
  worker.awaitApplied();
  EXPECT_TRUE(computedOnUI.load());
  EXPECT_TRUE(appliedOnUI.load());
}

TEST(LoomWorkerTest, RunIfIdleStillBorrowsTheUIThread) {
  FakeUIThread ui;
  LoomWorker worker([] { return true; }, [&] { return ui.isUIThread(); });
  std::promise<bool> ranOnUI;
  ui.post([&] {
    auto job = std::make_unique<LoomWorker::Job>();
    job->synchronous = true;
    bool computed = false;
    job->compute = [&] { computed = true; };
    const bool taken = worker.runIfIdle(job);
    ranOnUI.set_value(taken && computed);
  });
  EXPECT_TRUE(ranOnUI.get_future().get());
}

TEST(LoomWorkerTest, RunIfIdleInsideAnApplyDoesNotReportTheJobAsRun) {
  LoomWorker worker([] { return true; });
  bool ran = true;
  bool computedInside = false;
  bool computed = false;
  auto outer = std::make_unique<LoomWorker::Job>();
  outer->synchronous = true;
  outer->compute = [&] {
    auto job = std::make_unique<LoomWorker::Job>();
    job->synchronous = true;
    job->compute = [&] { computed = true; };
    if (!worker.runIfIdle(job, &ran)) {
      ran = false;
      worker.submit(std::move(job));
    }
    computedInside = computed;
  };
  bool outerRan = false;
  ASSERT_TRUE(worker.runIfIdle(outer, &outerRan));
  EXPECT_TRUE(outerRan);
  EXPECT_EQ(ran, computedInside);
  worker.synchronize();
  EXPECT_TRUE(computed);
}

TEST(LoomWorkerTest, AwaitComputedWaitsForASynchronousJobsCompute) {
  FakeUIThread ui;
  LoomWorker worker([] { return true; }, [&] { return ui.isUIThread(); });
  if (!worker.computesAhead()) {
    GTEST_SKIP();
  }
  std::atomic<bool> computed{false};
  auto job = std::make_unique<LoomWorker::Job>();
  job->synchronous = true;
  job->compute = [&] { computed = true; };
  worker.submit(std::move(job));
  ui.post([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    worker.synchronize();
  });
  EXPECT_TRUE(worker.awaitComputed());
  EXPECT_TRUE(computed.load());
}

TEST(LoomWorkerTest, ApplyReadyIgnoresNonUICallers) {
  FakeUIThread ui;
  LoomWorker worker([] { return true; }, [&] { return ui.isUIThread(); });
  std::atomic<int> applied{0};
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [] {};
  job->applied = [&] { ++applied; };
  worker.submit(std::move(job));
  // Give the worker time to publish its result, then try to apply it here.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  worker.applyReady();
  EXPECT_EQ(applied.load(), 0);
  std::promise<void> done;
  ui.post([&] {
    worker.applyReady();
    done.set_value();
  });
  done.get_future().wait();
  EXPECT_EQ(applied.load(), 1);
}

TEST(LoomWorkerTest, LatestReadNeverWaitsForACompute) {
  LoomWorker worker([] { return true; });
  std::promise<void> entered;
  std::promise<void> release;
  auto releaseFuture = release.get_future().share();
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [&, releaseFuture] {
    // Inside the compute, this thread's own reads answer at once.
    EXPECT_TRUE(worker.readLatest([] {}));
    entered.set_value();
    releaseFuture.wait();
  };
  worker.submit(std::move(job));
  entered.get_future().wait();
  // The compute holds the gate: a latest read on this (UI) thread returns without running.
  bool ran = false;
  EXPECT_FALSE(worker.readLatest([&] { ran = true; }));
  EXPECT_FALSE(ran);
  // With JavaScript off the UI thread, a synced read never waits on the UI thread. (With JavaScript
  // on it, the UI thread is the JS thread and would drain this blocked compute: not testable here.)
  if (!LoomWorker::javaScriptOnUIThread()) {
    EXPECT_FALSE(worker.readSynced([&] { ran = true; }));
    EXPECT_FALSE(ran);
  }
  release.set_value();
  worker.synchronize();
  EXPECT_TRUE(worker.readLatest([&] { ran = true; }));
  EXPECT_TRUE(ran);
}

TEST(LoomWorkerTest, SyncedReadOffTheUIThreadSeesSubmittedWork) {
  LoomWorker worker([] { return true; });
  std::atomic<int> value{0};
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [&] { value = 1; };
  worker.submit(std::move(job));
  // Another thread waits for the UI to apply the job, then reads.
  auto reader = std::async(std::launch::async, [&] {
    int seen = -1;
    EXPECT_TRUE(worker.readSynced([&] { seen = value.load(); }));
    return seen;
  });
  while (reader.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
    worker.synchronize();
  }
  EXPECT_EQ(reader.get(), 1);
}


// Commit and forget (`computeAhead`): the worker does not wait for the UI thread to apply a result
// before it computes the next job, and the UI thread applies everything that is ready in one pass.

TEST(LoomWorkerTest, CommitAndForgetComputesAheadAndAppliesInOrderInOnePass) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  const auto ui = std::this_thread::get_id();
  std::vector<int> mounted;
  std::atomic<int> computed{0};
  auto effect = worker.defer(LoomFunction<void(int)>([&](int index) {
    EXPECT_EQ(std::this_thread::get_id(), ui);
    mounted.push_back(index);
  }));
  for (int index = 0; index != 3; ++index) {
    auto job = std::make_unique<LoomWorker::Job>();
    job->compute = [&computed, effect, index] {
      effect(index);
      ++computed;
    };
    worker.submit(std::move(job));
  }
  // Nothing has been applied (the UI thread, this one, has not pumped), yet all three jobs
  // computed: the worker did not wait for an acknowledgement between them.
  for (int attempt = 0; attempt != 400 && computed.load() != 3; ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_EQ(computed.load(), 3);
  EXPECT_TRUE(mounted.empty());
  worker.synchronize();
  ASSERT_EQ(mounted.size(), 3u);
  for (int index = 0; index != 3; ++index)
    EXPECT_EQ(mounted[index], index);
}

TEST(LoomWorkerTest, CommitAndForgetHandsAnEarlyEffectToTheUIThreadWhileTheFirstJobStillComputes) {
  // Nothing earlier is waiting for the UI thread, so an early effect (a first screen's view
  // creates) may run while the job is still computing instead of travelling with its result.
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  const auto ui = std::this_thread::get_id();
  std::vector<int> mounted;
  std::atomic<bool> posted{false};
  std::atomic<bool> release{false};
  auto early = worker.early(LoomFunction<void(int)>([&](int value) {
    EXPECT_EQ(std::this_thread::get_id(), ui);
    EXPECT_TRUE(worker.applyingEarly()) << "an early effect must know it must not wait for the compute gate";
    mounted.push_back(value);
  }));
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [&] {
    early(1);
    posted = true;
    for (int attempt = 0; attempt != 400 && !release.load(); ++attempt)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  };
  worker.submit(std::move(job));
  for (int attempt = 0; attempt != 400 && !posted.load(); ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_TRUE(posted.load());
  worker.drainEarly();
  EXPECT_FALSE(worker.applyingEarly());
  EXPECT_EQ(mounted, std::vector<int>{1}) << "the early effect did not reach the UI thread while the job computed";
  release = true;
  worker.synchronize();
  EXPECT_EQ(mounted, std::vector<int>{1}) << "the effect ran twice";
}

TEST(LoomWorkerTest, AnApplyThatReadsTheRendererWaitsForAComputeWhoseLibraryCodeNeedsTheUIThread) {
  ScopedJavaScriptThread javaScript(true);
  // The apply waits for the compute; meanwhile it runs that compute's library call, so the compute ends.
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  std::vector<int> order;
  int rendererValue = 0;
  // As a batch apply reads the renderer: parks when the gate is busy. With JavaScript on the UI thread
  // `synchronize` waits for that compute and resumes, so it returns with everything applied.
  LoomFunction<void(int)> apply = [&](int value) {
    if (!worker.tryReadBetweenComputes([&] { order.push_back(value * 10 + rendererValue); })) {
      worker.park([&, value] { apply(value); });
    }
  };
  auto effect = worker.defer(apply);
  auto plain = worker.defer(LoomFunction<void(int)>([&](int value) { order.push_back(value * 10); }));

  worker.submit(jobComputing([&] {
    rendererValue = 0;
    effect(1);
    plain(2);
  }));
  std::atomic<bool> computing{false};
  std::thread::id libraryThread;
  worker.submit(jobComputing([&] {
    computing = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    LoomWorker::library([&] { libraryThread = std::this_thread::get_id(); });
    rendererValue = 5;
    plain(3);
  }));
  while (!computing) {
    std::this_thread::yield();
  }
  worker.synchronize();
  EXPECT_FALSE(worker.applyParked());
  EXPECT_EQ(libraryThread, std::this_thread::get_id());
  // The first job's effect read the renderer after the second compute ended.
  EXPECT_EQ(order, (std::vector<int>{15, 20, 30}));
}

TEST(LoomWorkerTest, CommitAndForgetKeepsAnEarlyEffectBehindAnEarlierResultThatIsStillWaiting) {
  // An earlier job's result has not been applied, so a later job's early effect must not overtake it.
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  std::vector<int> mounted;
  std::atomic<int> computed{0};
  auto effect = worker.defer(LoomFunction<void(int)>([&](int value) { mounted.push_back(value); }));
  auto early = worker.early(LoomFunction<void(int)>([&](int value) { mounted.push_back(value); }));
  auto first = std::make_unique<LoomWorker::Job>();
  first->compute = [&computed, effect] {
    effect(1);
    ++computed;
  };
  worker.submit(std::move(first));
  for (int attempt = 0; attempt != 400 && computed.load() != 1; ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ(computed.load(), 1);
  auto second = std::make_unique<LoomWorker::Job>();
  second->compute = [&computed, early] {
    early(2);
    ++computed;
  };
  worker.submit(std::move(second));
  for (int attempt = 0; attempt != 400 && computed.load() != 2; ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ(computed.load(), 2);
  worker.drainEarly();
  EXPECT_TRUE(mounted.empty()) << "an early effect overtook an earlier job's result";
  worker.synchronize();
  ASSERT_EQ(mounted.size(), 2u);
  EXPECT_EQ(mounted[0], 1);
  EXPECT_EQ(mounted[1], 2);
}

TEST(LoomWorkerTest, CommitAndForgetRunsAnInlineJobOnTheCallingThreadWhileResultsAreUnapplied) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  const auto caller = std::this_thread::get_id();
  std::vector<int> mounted;
  std::atomic<int> computedOnWorker{0};
  std::thread::id inlineThread;
  auto effect = worker.defer(LoomFunction<void(int)>([&](int index) { mounted.push_back(index); }));

  // The first job computes on the worker; nothing applies it (this thread does not pump).
  auto first = std::make_unique<LoomWorker::Job>();
  first->compute = [&computedOnWorker, effect] {
    effect(1);
    ++computedOnWorker;
  };
  worker.submit(std::move(first));
  for (int attempt = 0; attempt != 400 && computedOnWorker.load() != 1; ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ(computedOnWorker.load(), 1);
  EXPECT_TRUE(mounted.empty());

  // The second is computed right here although the first result is still waiting for the UI.
  auto second = std::make_unique<LoomWorker::Job>();
  second->inlineEligible = true;
  second->compute = [&inlineThread, effect] {
    inlineThread = std::this_thread::get_id();
    effect(2);
  };
  EXPECT_TRUE(worker.tryRunInline(second));
  EXPECT_EQ(inlineThread, caller);
  worker.synchronize();
  ASSERT_EQ(mounted.size(), 2u);
  EXPECT_EQ(mounted[0], 1);
  EXPECT_EQ(mounted[1], 2);
}

TEST(LoomWorkerTest, CommitAndForgetAcknowledgesEveryJobForOffUIWaiters) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  for (int index = 0; index != 5; ++index) {
    auto job = std::make_unique<LoomWorker::Job>();
    job->compute = [] {};
    worker.submit(std::move(job));
  }
  worker.synchronize();
  // Every job is acknowledged, so a waiting JS thread returns at once.
  auto waited = std::async(std::launch::async, [&worker] { worker.awaitApplied(); });
  EXPECT_EQ(waited.wait_for(std::chrono::seconds(2)), std::future_status::ready);
}

TEST(LoomWorkerTest, ALibraryCallInAComputeRunsOnTheUIThreadInsideTheCompute) {
  ScopedJavaScriptThread javaScript(true);
  LoomWorker worker([] { return true; });
  UIQueue queue;
  std::thread::id libraryThread;
  bool computingInLibrary = false;
  std::atomic<int> steps{0};
  worker.submit(jobComputing([&] {
    steps = 1;
    LoomWorker::library([&] {
      needsUIThread(queue, [&] {
        libraryThread = std::this_thread::get_id();
        computingInLibrary = worker.onComputingThread();
      });
    });
    steps = 2;
  }));
  worker.synchronize();
  EXPECT_EQ(steps.load(), 2);
  EXPECT_EQ(libraryThread, std::this_thread::get_id());
  EXPECT_TRUE(computingInLibrary);
  EXPECT_TRUE(queue.work.empty());
}

TEST(LoomWorkerTest, AUIThreadReadWaitsForAComputeWhoseLibraryCodeNeedsTheUIThread) {
  ScopedJavaScriptThread javaScript(true);
  LoomWorker worker([] { return true; });
  UIQueue queue;
  std::atomic<bool> inCompute{false};
  int value = 0;
  worker.submit(jobComputing([&] {
    inCompute = true;
    value = 1;
    // Give the UI thread time to start waiting for the gate before the library call.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    LoomWorker::library([&] { needsUIThread(queue, [&] { value = 2; }); });
    value = 3;
  }));
  while (!inCompute) {
    std::this_thread::yield();
  }
  int read = 0;
  worker.readBetweenComputes([&] { read = value; });
  EXPECT_EQ(read, 3) << "the read sees the finished compute";
  worker.synchronize();
}

TEST(LoomWorkerTest, SynchronizingOnTheUIThreadFinishesAComputeWhoseLibraryCodeNeedsTheUIThread) {
  ScopedJavaScriptThread javaScript(true);
  // JavaScript on the UI thread waits for its own commit (a `measure` in a layout effect).
  LoomWorker worker([] { return true; });
  UIQueue queue;
  bool applied = false;
  auto effect = worker.defer(LoomFunction<void()>([&] { applied = true; }));
  worker.submit(jobComputing([&] {
    LoomWorker::library([&] { needsUIThread(queue, [] {}); });
    effect();
  }));
  worker.synchronize();
  EXPECT_TRUE(applied);
}

TEST(LoomWorkerTest, AFrameBoundedWaitRunsTheLibraryCallsOfTheComputeItWaitsFor) {
  ScopedJavaScriptThread javaScript(true);
  LoomWorker worker([] { return true; });
  UIQueue queue;
  bool applied = false;
  auto effect = worker.defer(LoomFunction<void()>([&] { applied = true; }));
  std::atomic<bool> inCompute{false};
  worker.submit(jobComputing([&] {
    inCompute = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    LoomWorker::library([&] { needsUIThread(queue, [] {}); });
    effect();
  }));
  while (!inCompute) {
    std::this_thread::yield();
  }
  worker.synchronizeFor(std::chrono::seconds(2));
  EXPECT_TRUE(applied);
}

TEST(LoomWorkerTest, AnIdleUIThreadRunsALibraryCallFromItsNextApply) {
  ScopedJavaScriptThread javaScript(true);
  std::mutex mutex;
  std::condition_variable posted;
  int notifications = 0;
  LoomWorker worker([&] {
    {
      std::lock_guard lock(mutex);
      ++notifications;
    }
    posted.notify_all();
    return true;
  });
  std::atomic<bool> done{false};
  worker.submit(jobComputing([&] {
    LoomWorker::library([] {});
    done = true;
  }));
  // The UI thread's run loop: it applies whenever the worker posts to it, and never waits for a compute.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  int seen = 0;
  while (!done && std::chrono::steady_clock::now() < deadline) {
    std::unique_lock lock(mutex);
    posted.wait_until(lock, deadline, [&] { return notifications != seen; });
    seen = notifications;
    lock.unlock();
    worker.applyReady();
  }
  EXPECT_TRUE(done.load());
  worker.synchronize();
}

TEST(LoomWorkerTest, LibraryCodeOnTheUIThreadReadsTheRendererOfItsComputeWithoutWaiting) {
  ScopedJavaScriptThread javaScript(true);
  LoomWorker worker([] { return true; });
  int value = 0;
  int readInLibrary = -1;
  worker.submit(jobComputing([&] {
    value = 7;
    LoomWorker::library([&] {
      // Library code calling back into Loom (a measure reading a child's layout).
      worker.readBetweenComputes([&] { readInLibrary = value; });
      worker.synchronize();
      LoomComputeGateLock gate;
      worker.lockGateOnUI(gate);
    });
  }));
  worker.synchronize();
  EXPECT_EQ(readInLibrary, 7);
}

TEST(LoomWorkerTest, AnEffectDeferredByLibraryCodeOnTheUIThreadAppliesWithItsCompute) {
  ScopedJavaScriptThread javaScript(true);
  LoomWorker worker([] { return true; });
  std::vector<int> order;
  auto effect = worker.defer(LoomFunction<void(int)>([&](int step) { order.push_back(step); }));
  worker.submit(jobComputing([&] {
    LoomWorker::library([&] {
      effect(1);
      order.push_back(0);
    });
    effect(2);
  }));
  worker.synchronize();
  EXPECT_EQ(order, (std::vector<int>{0, 1, 2}));
}

TEST(LoomWorkerTest, AnExceptionInALibraryCallReachesTheCompute) {
  ScopedJavaScriptThread javaScript(true);
  LoomWorker worker([] { return true; });
  bool caught = false;
  worker.submit(jobComputing([&] {
    try {
      LoomWorker::library([] { throw std::runtime_error("measure failed"); });
    } catch (const std::runtime_error&) {
      caught = true;
    }
  }));
  worker.synchronize();
  EXPECT_TRUE(caught);
}

TEST(LoomWorkerTest, ALibraryCallOutsideAComputeRunsOnTheCallingThread) {
  std::thread::id ranOn;
  std::thread([&] { LoomWorker::library([&] { ranOn = std::this_thread::get_id(); }); }).join();
  EXPECT_NE(ranOn, std::this_thread::get_id());
  EXPECT_NE(ranOn, std::thread::id{});
}

TEST(LoomWorkerTest, ALibraryCallInAComputeOnTheUIThreadRunsInline) {
  ScopedJavaScriptThread javaScript(true);
  LoomWorker worker([] { return true; });
  std::thread::id ranOn;
  auto job = jobComputing([&] { LoomWorker::library([&] { ranOn = std::this_thread::get_id(); }); });
  job->synchronous = true;
  ASSERT_TRUE(worker.runIfIdle(job));
  EXPECT_EQ(ranOn, std::this_thread::get_id());
}

TEST(LoomWorkerTest, ShutdownOnTheUIThreadRunsALibraryCallTheStoppingComputeWaitsFor) {
  ScopedJavaScriptThread javaScript(true);
  auto worker = std::make_unique<LoomWorker>([] { return true; });
  UIQueue queue;
  std::atomic<bool> inCompute{false};
  std::atomic<bool> ran{false};
  worker->submit(jobComputing([&] {
    inCompute = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    LoomWorker::library([&] { needsUIThread(queue, [&] { ran = true; }); });
  }));
  while (!inCompute) {
    std::this_thread::yield();
  }
  worker->shutdown();
  EXPECT_TRUE(ran.load());
}

TEST(LoomWorkerTest, ShutdownOffTheUIThreadRunsTheStoppingComputesLibraryCallItself) {
  // Nothing schedules the UI thread (this one, which does not serve) for the call.
  ScopedJavaScriptThread javaScript(true);
  auto worker = std::make_unique<LoomWorker>([] { return true; });
  std::atomic<bool> inCompute{false};
  std::atomic<bool> ran{false};
  worker->submit(jobComputing([&] {
    inCompute = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    LoomWorker::library([&] { ran = true; });
  }));
  while (!inCompute) {
    std::this_thread::yield();
  }
  std::thread([&] { worker->shutdown(); }).join();
  EXPECT_TRUE(ran.load());
}

TEST(LoomWorkerTest, AComputeOnTheUIThreadWaitsForAnotherThreadsComputeWhoseLibraryCodeNeedsTheUIThread) {
  ScopedJavaScriptThread javaScript(true);
  // A library thread commits a state update (it holds the gate and its ShadowNode code needs the UI thread)
  // while the UI thread starts a compute of its own.
  LoomWorker worker([] { return true; });
  UIQueue queue;
  std::atomic<bool> holding{false};
  bool libraryRan = false;
  std::thread library([&] {
    LoomWorker::ComputeScope scope(worker);
    holding = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    LoomWorker::library([&] { needsUIThread(queue, [&] { libraryRan = true; }); });
  });
  while (!holding) {
    std::this_thread::yield();
  }
  {
    LoomWorker::ComputeScope scope(worker);
  }
  library.join();
  EXPECT_TRUE(libraryRan);
}

TEST(LoomWorkerTest, AnApplyThatNeedsTheRendererParksWhileAComputeRunsAndResumesInOrder) {
  // The UI thread never waits for a compute: that compute may be waiting for the UI thread.
  ScopedJavaScriptThread javaScript(false);
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  std::atomic<int> notified{0};
  LoomWorker worker([&] {
    ++notified;
    return true;
  });
  std::vector<int> order;
  LoomFunction<void(int)> apply = [&](int value) {
    if (!worker.tryReadBetweenComputes([&] { order.push_back(value); })) {
      worker.park([&, value] { apply(value); });
    }
  };
  auto effect = worker.defer(apply);
  auto plain = worker.defer(LoomFunction<void(int)>([&](int value) { order.push_back(value); }));
  std::atomic<int> computed{0};
  auto job = [&](LoomFunction<void()> compute) {
    auto made = std::make_unique<LoomWorker::Job>();
    made->compute = [&computed, compute = std::move(compute)] {
      compute();
      ++computed;
    };
    return made;
  };
  worker.submit(job([&] {
    effect(1);
    plain(2);
  }));
  for (int attempt = 0; attempt != 400 && computed.load() != 1; ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ(computed.load(), 1);

  // A compute the worker does not run (a library's commit), so only its end can ask for the retry.
  std::atomic<bool> holding{false};
  std::atomic<bool> release{false};
  std::thread other([&] {
    LoomWorker::ComputeScope scope(worker);
    holding = true;
    while (!release.load()) {
      std::this_thread::yield();
    }
  });
  while (!holding) {
    std::this_thread::yield();
  }
  worker.synchronize();
  EXPECT_TRUE(order.empty()) << "an apply that needs the renderer ran while a compute held it";
  EXPECT_TRUE(worker.applyParked());
  worker.submit(job([&] { plain(3); }));

  const int before = notified.load();
  release = true;
  other.join();
  EXPECT_GT(notified.load(), before) << "the end of the compute did not ask for a retry";
  // The worker may start the next compute first, which parks the apply again until that compute ends.
  for (int attempt = 0; attempt != 400; ++attempt) {
    worker.synchronize();
    if (!worker.applyParked() && order.size() == 3)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_FALSE(worker.applyParked());
  EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
}

TEST(LoomWorkerTest, ASynchronousComputeParkedOnAReaderResumesWhenTheReaderReleases) {
  ScopedJavaScriptThread javaScript(false);
  std::atomic<int> notified{0};
  LoomWorker worker([&] {
    ++notified;
    return true;
  });
  std::atomic<bool> reading{false};
  std::atomic<bool> release{false};
  std::thread reader([&] {
    auto lock = worker.readLock();
    reading = true;
    while (!release.load()) {
      std::this_thread::yield();
    }
  });
  while (!reading) {
    std::this_thread::yield();
  }
  bool computed = false;
  auto job = std::make_unique<LoomWorker::Job>();
  job->synchronous = true;
  job->compute = [&] { computed = true; };
  ASSERT_TRUE(worker.runIfIdle(job));
  EXPECT_FALSE(computed);
  EXPECT_TRUE(worker.applyParked());

  // Nothing may overtake the parked job.
  auto later = std::make_unique<LoomWorker::Job>();
  later->synchronous = true;
  later->compute = [] {};
  EXPECT_FALSE(worker.runIfIdle(later));

  const int before = notified.load();
  release = true;
  reader.join();
  EXPECT_GT(notified.load(), before) << "the reader's release did not ask for a retry";
  worker.applyReady();
  EXPECT_TRUE(computed);
  EXPECT_FALSE(worker.applyParked());
}

TEST(LoomWorkerTest, ParkedWorkOfAJobNoLongerActiveNeverRuns) {
  ScopedJavaScriptThread javaScript(false);
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  std::vector<int> order;
  LoomFunction<void(int)> apply = [&](int value) {
    if (!worker.tryReadBetweenComputes([&] { order.push_back(value); })) {
      worker.park([&, value] { apply(value); });
    }
  };
  auto effect = worker.defer(apply);
  auto plain = worker.defer(LoomFunction<void(int)>([&](int value) { order.push_back(value); }));
  std::atomic<bool> active{true};
  std::atomic<int> computed{0};
  auto stopped = std::make_unique<LoomWorker::Job>();
  stopped->active = [&] { return active.load(); };
  stopped->compute = [&] {
    effect(1);
    ++computed;
  };
  worker.submit(std::move(stopped));
  for (int attempt = 0; attempt != 400 && computed.load() != 1; ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ(computed.load(), 1);
  std::atomic<bool> holding{false};
  std::atomic<bool> release{false};
  std::thread other([&] {
    LoomWorker::ComputeScope scope(worker);
    holding = true;
    while (!release.load()) {
      std::this_thread::yield();
    }
  });
  while (!holding) {
    std::this_thread::yield();
  }
  worker.synchronize();
  EXPECT_TRUE(worker.applyParked());
  active = false;
  release = true;
  other.join();
  worker.synchronize();
  EXPECT_FALSE(worker.applyParked());
  worker.submit(jobComputing([&] { plain(2); }));
  worker.synchronize();
  EXPECT_EQ(order, (std::vector<int>{2})) << "a stopped job's parked work ran with a later job";
}

TEST(LoomWorkerTest, WithJavaScriptOffTheUIThreadALibraryCallRunsOnTheComputingThread) {
  // Fabric runs a component's ShadowNode code on the thread that commits, and so does Loom.
  ScopedJavaScriptThread javaScript(false);
  LoomWorker worker([] { return true; });
  std::thread::id computeThread;
  std::thread::id libraryThread;
  worker.submit(jobComputing([&] {
    computeThread = std::this_thread::get_id();
    LoomWorker::library([&] { libraryThread = std::this_thread::get_id(); });
  }));
  worker.synchronize();
  EXPECT_EQ(libraryThread, computeThread);
  EXPECT_NE(libraryThread, std::this_thread::get_id());
}

TEST(LoomWorkerTest, ASynchronousComputeOnTheUIThreadParksWhileAnotherThreadsLibraryCodeNeedsTheUIThread) {
  // A library thread commits a state update (it holds the gate, and its ShadowNode code waits for the main
  // thread) while the UI thread is due to compute a synchronous job: the UI thread does not wait for it.
  ScopedJavaScriptThread javaScript(false);
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  std::atomic<int> notified{0};
  LoomWorker worker([&] {
    ++notified;
    return true;
  });
  UIQueue queue;
  std::atomic<bool> holding{false};
  std::thread library([&] {
    LoomWorker::ComputeScope scope(worker);
    holding = true;
    LoomWorker::library([&] { needsUIThread(queue, [] {}); });
  });
  while (!holding) {
    std::this_thread::yield();
  }
  bool applied = false;
  bool computed = false;
  auto job = std::make_unique<LoomWorker::Job>();
  job->synchronous = true;
  job->applied = [&] { applied = true; };
  job->compute = [&] { computed = true; };
  ASSERT_TRUE(worker.runIfIdle(job));
  EXPECT_TRUE(applied);
  EXPECT_FALSE(computed) << "the UI thread computed while another thread held the renderer";
  EXPECT_TRUE(worker.applyParked());

  const int before = notified.load();
  for (int attempt = 0; attempt != 400 && notified.load() == before; ++attempt) {
    runUIQueue(queue);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  library.join();
  EXPECT_GT(notified.load(), before) << "the end of the compute did not ask for a retry";
  worker.applyReady();
  EXPECT_TRUE(computed);
  EXPECT_FALSE(worker.applyParked());
}

TEST(LoomWorkerTest, AMainThreadWaitOnAnotherThreadRunsTheCallsHandedToIt) {
  // The runtime scheduler's synchronous call into JavaScript, from the UI thread, while JavaScript waits
  // for a thread that hands work to the UI thread.
  std::atomic<bool> handedOff{false};
  std::atomic<bool> other{false};
  std::thread javaScript([&] {
    LoomMainThreadCalls::run([&] { handedOff = LoomWorker::isPlatformUIThread(); }, [] { return false; });
    other = true;
  });
  LoomMainThreadCalls::waitServing([&] { return other.load(); });
  javaScript.join();
  EXPECT_TRUE(handedOff.load());
}

// Computing ahead, results of a JavaScript task are applied once it ends, together; a job of no task is never held,
// except behind an earlier held one, and `synchronize` applies everything.
TEST(LoomWorkerTest, AResultWaitsForTheEndOfItsTask) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  std::vector<int> applied;
  const auto submit = [&](uint64_t task, int n) {
    auto job = std::make_unique<LoomWorker::Job>();
    job->task = task;
    job->applied = [&applied, n] { applied.push_back(n); };
    job->compute = [] {};
    worker.submit(std::move(job));
  };
  const auto task = worker.beginTask(true);
  submit(task, 1);
  submit(task, 2);
  submit(0, 3);
  worker.synchronizeFor(std::chrono::milliseconds(50));
  EXPECT_TRUE(applied.empty());
  worker.endTask(task);
  worker.synchronizeFor(std::chrono::milliseconds(50));
  EXPECT_EQ(applied, (std::vector<int>{1, 2, 3}));
  submit(worker.beginTask(), 4);
  worker.synchronize();
  EXPECT_EQ(applied.size(), 4u);
}

// A task that goes on for longer than a frame does not keep its results off the screen.
TEST(LoomWorkerTest, AResultWaitsForItsTaskAFrameAtMost) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  std::vector<int> applied;
  const auto submit = [&](uint64_t task, int n) {
    auto job = std::make_unique<LoomWorker::Job>();
    job->task = task;
    job->applied = [&applied, n] { applied.push_back(n); };
    job->compute = [] {};
    worker.submit(std::move(job));
  };
  const auto waitFor = [&](size_t count) {
    for (int i = 0; i < 1000 && applied.size() < count; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      worker.synchronizeFor(std::chrono::milliseconds(1));
    }
  };
  const auto task = worker.beginTask();
  submit(task, 1);
  worker.synchronizeFor(std::chrono::milliseconds(1));
  EXPECT_TRUE(applied.empty());
  waitFor(1);
  EXPECT_EQ(applied, (std::vector<int>{1}));
  submit(task, 2);
  waitFor(2);
  EXPECT_EQ(applied, (std::vector<int>{1, 2}));
}

// Layout events go to JavaScript from the computing thread: once the result is queued for the UI thread, so that work
// JavaScript sends there in answer comes after it, and without waiting for the UI thread to apply it.
TEST(LoomWorkerTest, AfterQueuedRunsWhenTheResultIsQueuedAndBeforeItIsApplied) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  std::atomic<int> queued{0};
  LoomWorker worker([&queued] {
    ++queued;
    return true;
  });
  std::atomic<int> queuedBefore{-1};
  std::atomic<bool> applied{false};
  bool appliedBefore = true;
  auto job = std::make_unique<LoomWorker::Job>();
  job->applied = [&] { applied = true; };
  job->compute = [&] {
    worker.afterQueued([&] {
      appliedBefore = applied;
      queuedBefore = queued.load();
    });
  };
  worker.submit(std::move(job));
  for (int i = 0; i < 1000 && queuedBefore < 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_EQ(queuedBefore, 1);
  EXPECT_FALSE(appliedBefore);
  worker.synchronizeFor(std::chrono::milliseconds(50));
  EXPECT_TRUE(applied);
}

// A JavaScript that commits in every task for as long as it runs (a looping animation, a timer) must still have each
// task's result applied once the task ends: held results never wait for a later task to finish.
TEST(LoomWorkerTest, ContinuousTasksEachApplyWhenTheyEnd) {
  ScopedSetting setting(LoomSettingId::ComputeAhead, 1);
  LoomWorker worker([] { return true; });
  std::vector<int> applied;
  for (int frame = 0; frame < 300; ++frame) {
    const auto task = worker.beginTask();
    auto job = std::make_unique<LoomWorker::Job>();
    job->task = task;
    job->applied = [&applied, frame] { applied.push_back(frame); };
    job->compute = [] {};
    worker.submit(std::move(job));
    // The next task begins before the previous one's result was necessarily applied.
    if (frame > 0) {
      worker.endTask(task - 1);
    }
    worker.synchronizeFor(std::chrono::milliseconds(5));
    EXPECT_GE(static_cast<int>(applied.size()), frame) << "frame " << frame << " left more than one task unapplied";
  }
  worker.endTask(worker.beginTask());
  worker.synchronizeFor(std::chrono::milliseconds(50));
  EXPECT_EQ(applied.size(), 300u);
}

} // namespace facebook::react
