/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 * Licensed under the MIT license in the LICENSE file.
 */
#pragma once
#include "../host/LoomPlatformTraits.h"
#include "LoomWorkerProfile.h"
#include "LoomComputeGate.h"
#include "../binding/LoomCommitProfile.h"
#include <react/renderer/runtimescheduler/LoomMainThreadCalls.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <deque>
#include <exception>
#include <react/renderer/loom/core/LoomFunction.h>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#if __has_include(<pthread.h>)
#include <shared_mutex>
#if defined(__APPLE__)
#include <pthread/qos.h>
#endif
#include <cstdlib>

#include <pthread.h>
#define LOOM_WORKER_HAS_PTHREAD 1
#else
#define LOOM_WORKER_HAS_PTHREAD 0
#endif

namespace facebook::react {


/** One computation owner. It waits for each UI result to be acknowledged
 * before starting the next commit. */
class LoomWorker final {
 public:
  class Task {
    struct Callable {
      virtual ~Callable() = default;
      virtual void invoke() = 0;
    };
    template <typename F>
    struct Holder final : Callable {
      F function;
      explicit Holder(F value) : function(std::move(value)) {}
      void invoke() override {
        function();
      }
    };
    std::unique_ptr<Callable> callable_;

   public:
    Task() = default;
    template <
        typename F,
        typename = std::enable_if_t<!std::is_same_v<std::decay_t<F>, Task>>>
    Task(F function)
        : callable_(std::make_unique<Holder<F>>(std::move(function))) {}
    Task(Task&&) = default;
    Task& operator=(Task&&) = default;
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    void operator()() {
      callable_->invoke();
    }
    explicit operator bool() const {
      return callable_ != nullptr;
    }
  };

  /**
   * A move-only `void()` callable that stores its target inline.
   *
   * Every effect a job records (a state update, a mount batch, an event target)
   * used to be a `std::function` wrapping a lambda that held a tuple of the
   * call's arguments, which is one heap block per effect on top of the copies in
   * the arguments themselves. The inline buffer is sized from the largest common
   * capture (a shared operation pointer plus `LoomMountBatch` or
   * `LoomTextStateUpdate`, about 250 bytes); anything larger falls back to the
   * heap, so correctness never depends on the size.
   */
  class Effect {
   public:
    static constexpr size_t kInlineBytes = 256;

    Effect() noexcept = default;
    template <
        typename F,
        typename = std::enable_if_t<!std::is_same_v<std::decay_t<F>, Effect>>>
    explicit Effect(F function) {
      if constexpr (
          sizeof(F) <= kInlineBytes &&
          alignof(F) <= alignof(std::max_align_t) &&
          std::is_nothrow_move_constructible_v<F>) {
        new (storage_) F(std::move(function));
        ops_ = &inlineOps<F>;
      } else {
        auto* heap = new F(std::move(function));
        std::memcpy(storage_, &heap, sizeof(heap));
        ops_ = &heapOps<F>;
      }
    }
    Effect(Effect&& other) noexcept {
      moveFrom(other);
    }
    Effect& operator=(Effect&& other) noexcept {
      if (this != &other) {
        reset();
        moveFrom(other);
      }
      return *this;
    }
    Effect(const Effect&) = delete;
    Effect& operator=(const Effect&) = delete;
    ~Effect() {
      reset();
    }
    void operator()() {
      ops_->invoke(storage_);
    }
    explicit operator bool() const {
      return ops_ != nullptr;
    }

   private:
    struct Ops {
      void (*invoke)(void*);
      void (*relocate)(void* from, void* to) noexcept;
      void (*destroy)(void*) noexcept;
    };
    template <typename F>
    static inline constexpr Ops inlineOps{
        [](void* p) { (*static_cast<F*>(p))(); },
        [](void* from, void* to) noexcept {
          new (to) F(std::move(*static_cast<F*>(from)));
          static_cast<F*>(from)->~F();
        },
        [](void* p) noexcept { static_cast<F*>(p)->~F(); }};
    template <typename F>
    static inline constexpr Ops heapOps{
        [](void* p) { (**static_cast<F**>(p))(); },
        [](void* from, void* to) noexcept {
          std::memcpy(to, from, sizeof(void*));
        },
        [](void* p) noexcept { delete *static_cast<F**>(p); }};

    void moveFrom(Effect& other) noexcept {
      ops_ = other.ops_;
      if (ops_ != nullptr) {
        ops_->relocate(other.storage_, storage_);
        other.ops_ = nullptr;
      }
    }
    void reset() noexcept {
      if (ops_ != nullptr) {
        ops_->destroy(storage_);
        ops_ = nullptr;
      }
    }

    alignas(std::max_align_t) unsigned char storage_[kInlineBytes];
    const Ops* ops_{nullptr};
  };

  struct Result {
    std::vector<Effect> effects;
    // Run by the computing thread once the result is queued for the UI thread (`afterQueued`).
    std::vector<LoomFunction<void()>> afterQueued;
    std::exception_ptr error;
    LoomWorkerProfile::Metrics profile;
    LoomWorkerProfile::Clock::time_point computeStart{},
        computeEnd{};
    bool computedOnMain{false};
    // UI only: an apply that was parked resumes here, with `applied` and a synchronous compute already done.
    size_t next{0};
    bool started{false};
    bool computed{false};
    // UI only: the parked work (`park`), dropped with the result when its job is no longer active.
    Effect parked;
  };

  /** A computed job waiting for the UI thread (commit-and-forget mode). */
  struct Ready;

  struct Job {
    Task compute;
    LoomFunction<bool()> active;
    LoomFunction<void()> applied;
    LoomFunction<void(std::exception_ptr)> failed;
    bool synchronous{false};
    // A synchronous job that may run inside an apply in progress (`runInsideApply`).
    bool insideApply{false};
    bool profileCommit{false};
    // Loom: the producer estimates this commit as cheaper than a
    // worker hand-off. `tryRunInline` then computes it on the calling thread
    // when the worker is idle.
    bool inlineEligible{false};
    /**
     * The run of JavaScript that made it (`beginTask`), or 0. Computing ahead, its result is applied once that run
     * has returned (`endTask`), as Fabric mounts a commit at the end of its task: a commit and the one its layout
     * effects make reach the screen together.
     */
    uint64_t task{0};
    unsigned profileId{0};
    LoomWorkerProfile::Clock::time_point submitted{};
  };

  struct Ready {
    std::unique_ptr<Job> job;
    std::unique_ptr<Result> result;
  };

  /**
   * Whether the JavaScript runtime is hosted by the UI thread (the startup
   * setting `LoomJavaScriptThread`). When it is not, JS-thread callers may wait
   * for the UI thread but the UI thread must never wait for JS, and result
   * application is confined to the UI thread.
   */
  static bool javaScriptOnUIThread() noexcept {
    return loomJavaScriptOnUIThread();
  }

  /** The platform's notion of the thread that applies results. */
  static bool isPlatformUIThread() {
    return LoomPlatformTraits::current().onUIThread();
  }

  /**
   * `notify` asks the UI thread to call `applyReady` and returns whether it queued that; when it did not, the next
   * result notifies again.
   */
  explicit LoomWorker(LoomFunction<bool()> notify, LoomFunction<bool()> isUIThread = {})
      : isUIThread_(isUIThread ? std::move(isUIThread) : isPlatformUIThread),
        notify_(std::move(notify)) {
    // A UI-thread apply parked on the gate retries once it is released.
    computeGate_.setRetry([this] {
      if (notify_) {
        post();
      }
    });
    registerWorker();
    startThread();
  }
  ~LoomWorker() {
    shutdown();
  }
  LoomWorker(const LoomWorker&) = delete;
  LoomWorker& operator=(const LoomWorker&) = delete;

  /** True on the thread that owns result application. */
  bool onUIThread() const {
    return isUIThread_();
  }

  /**
   * Holds the compute gate for one job's compute: readers on other threads see the renderer
   * between computes, never in the middle of one. Reentrant on the computing thread.
   */
  class ComputeScope {
   public:
    /** The caller already holds the gate when this is the outermost scope on this thread. */
    ComputeScope(LoomWorker& worker, std::adopt_lock_t)
        : worker_(worker), previous_(computingWorker_), owns_(previous_ != &worker) {
      if (owns_) {
        computingWorker_ = &worker_;
      }
    }
    explicit ComputeScope(LoomWorker& worker)
        : worker_(worker), previous_(computingWorker_), owns_(previous_ != &worker) {
      if (owns_) {
        if (!worker_.computeGate_.try_lock()) {
          if (worker_.onUIThread()) {
            worker_.waitForGateOnUI([this] { return worker_.computeGate_.try_lock(); });
          } else {
            worker_.computeGate_.lock();
          }
        }
        computingWorker_ = &worker_;
      }
    }
    ~ComputeScope() {
      if (owns_) {
        if (worker_.computeEnd_) {
          // A destructor: an exception here would terminate with the gate held.
          try {
            worker_.computeEnd_();
          } catch (...) {
          }
        }
        computingWorker_ = previous_;
        worker_.computeGate_.unlock();
        LoomMainThreadCalls::wakeWaiters();
        if (worker_.uiGateWaiter_.load()) {
          {
            std::lock_guard lock(worker_.mutex_);
            ++worker_.gateReleases_;
          }
          worker_.wake_.notify_all();
        }
      }
    }
    ComputeScope(const ComputeScope&) = delete;
    ComputeScope& operator=(const ComputeScope&) = delete;

   private:
    LoomWorker& worker_;
    LoomWorker* previous_;
    bool owns_;
  };

  /**
   * Runs a Fabric component's measure, the library code that may need the main thread (a measure that uses
   * UIKit dispatches to it and waits). Fabric runs it on the JavaScript thread, and so does this, on whichever
   * thread computes. With JavaScript on the UI thread, a compute off it runs the measure on the UI thread
   * instead: that is Fabric's JavaScript thread there, and it waits for computes (JavaScript asks for its own
   * commits), so the measure must not wait for it. The UI thread runs it from every wait of its own
   * (`serveMainCalls`), from JavaScript's calls into the renderer and when idle, inside the compute
   * (`onComputingThread`). Props parsing, `adopt` and state run where the compute runs, as Fabric runs them
   * off the main thread. On Android a measure runs where the compute runs in every mode: Fabric always measures
   * off the main thread there, so no Android measure waits for it.
   */
  template <typename F>
  static void library(F&& call) {
#ifdef __ANDROID__
    call();
#else
    auto* const worker = computingWorker_;
    if (!javaScriptOnUIThread() || worker == nullptr || worker->onUIThread() ||
        worker->libraryInline_.load(std::memory_order_acquire)) {
      call();
      return;
    }
    worker->callOnMain(call);
#endif
  }

  /**
   * UI only. Takes the compute gate shared, waiting for a compute in progress; meanwhile it runs the library
   * calls that compute hands to this thread, so the compute can finish.
   */
  void lockGateOnUI(LoomComputeGateLock& lock) {
    if (onComputingThread()) {
      // Library code of a compute, run here: that compute holds the gate and waits for this call.
      return;
    }
    lock = LoomComputeGateLock(computeGate_, std::try_to_lock);
    if (!lock.owns_lock()) {
      waitForGateOnUI([&lock] { return lock.try_lock(); });
    }
  }

  /**
   * UI only. Waits until \p tryLock takes the compute gate, running meanwhile the library calls the compute
   * holding it hands to this thread, so that compute can finish.
   */
  template <typename TryLock>
  void waitForGateOnUI(TryLock&& tryLock) {
    using namespace std::chrono_literals;
    LOOM_TRACE("loomWait.gateOnUI");
    uiGateWaiter_.store(true);
    for (;;) {
      const auto calls = mainCallGeneration();
      uint64_t releases;
      {
        std::lock_guard guard(mutex_);
        releases = gateReleases_;
      }
      serveMainCalls();
      if (tryLock()) {
        break;
      }
      std::unique_lock guard(mutex_);
      wake_.wait_for(guard, 2ms, [&] {
        return gateReleases_ != releases || mainCallGeneration() != calls;
      });
    }
    uiGateWaiter_.store(false);
  }

  /** UI only: runs the library calls computes have handed to the main thread (`library`). */
  void serveMainCalls() {
    if (onUIThread()) {
      LoomMainThreadCalls::serve();
    }
  }

  /** True while this thread computes a job of this worker (e.g. inside an `onLayoutCommitted` listener). */
  bool onComputingThread() const {
    return computingWorker_ == this;
  }

  /**
   * Runs at the end of every compute, on its thread, before readers can see the renderer. Set before the
   * worker is used.
   */
  void setComputeEnd(LoomFunction<void()> computeEnd) {
    computeEnd_ = std::move(computeEnd);
  }

  /**
   * Runs `read` against the renderer as of the latest computed commit, without waiting: false (and
   * `read` not called) when a commit is being computed right now. On the computing thread itself it
   * always reads. Any thread.
   */
  template <typename Read>
  bool readLatest(Read&& read) {
    if (onComputingThread()) {
      read();
      return true;
    }
    std::shared_lock lock(computeGate_, std::try_to_lock);
    if (!lock.owns_lock()) {
      return false;
    }
    read();
    return true;
  }

  /**
   * Runs `read` against the renderer between computes: waits only for a compute in progress (one
   * commit's compute, not the UI's apply), never for queued jobs. For writes that must resolve a node
   * now; reads use `readLatest`/`readSynced`. Any thread.
   */
  template <typename Read>
  void readBetweenComputes(Read&& read) {
    if (onComputingThread()) {
      read();
      return;
    }
    LoomComputeGateLock lock;
    if (onUIThread()) {
      lockGateOnUI(lock);
    } else {
      lock = LoomComputeGateLock(computeGate_);
    }
    read();
  }

  /**
   * `readLatest`, except that when a compute holds the gate the notify hook runs once it is released, so the caller
   * can try again then. Any thread.
   */
  template <typename Read>
  bool readLatestOrNotify(Read&& read) {
    if (onComputingThread()) {
      read();
      return true;
    }
    computeGate_.wantRetry();
    LoomComputeGateLock lock(computeGate_, std::try_to_lock);
    if (!lock.owns_lock()) {
      return false;
    }
    computeGate_.cancelRetry();
    read();
    return true;
  }

  /**
   * UI only, from an effect. Like `readBetweenComputes`, but the UI thread never waits for a compute: a
   * compute may itself be waiting for this thread (a library measuring on the main thread). When one is in
   * progress, `read` is not called and false is returned; the effect must then hand its work to `park` and
   * return without side effects. The apply resumes with the parked work as soon as that compute ends.
   */
  template <typename Read>
  bool tryReadBetweenComputes(Read&& read) {
    if (onComputingThread()) {
      read();
      return true;
    }
    computeGate_.wantRetry();
    LoomComputeGateLock lock(computeGate_, std::try_to_lock);
    if (!lock.owns_lock()) {
      return false;
    }
    computeGate_.cancelRetry();
    read();
    return true;
  }

  /**
   * UI only, from an effect that could not run (`tryReadBetweenComputes` returned false): \p retry runs in
   * its place, ahead of the rest of the result and of every later one, when the apply resumes.
   */
  template <typename F>
  void park(F&& retry) {
    parked_ = Effect(std::forward<F>(retry));
  }

  /** UI only. True while an apply waits for a compute to end; waiting for the worker then could wait for this thread. */
  bool applyParked() const {
    return stalled_ != nullptr;
  }

  /**
   * Runs `read` after every job submitted before the call has been applied. On the computing thread
   * it reads at once: that thread is the one producing the state. On the UI thread it depends on where
   * JavaScript runs: with JavaScript on the UI thread (loom.js=main) the caller IS the JS thread, so it
   * applies the pending results itself (`synchronize`) and reads, which is what JS asking for its own
   * writes means there; otherwise the UI thread must never wait for the worker, and nothing is read
   * (false).
   */
  template <typename Read>
  bool readSynced(Read&& read) {
    if (onComputingThread()) {
      read();
      return true;
    }
    if (onUIThread()) {
      if (!javaScriptOnUIThread()) {
        return false;
      }
      synchronize();
      LoomComputeGateLock lock;
      lockGateOnUI(lock);
      read();
      return true;
    }
    awaitApplied();
    std::shared_lock lock(computeGate_);
    read();
    return true;
  }

  void submit(std::unique_ptr<Job> job) {
    if (job->profileCommit && LoomWorkerProfile::enabled()) {
      job->submitted = LoomWorkerProfile::Clock::now();
      job->profileId = ++profileSequence_;
    }
    {
      std::lock_guard lock(mutex_);
      if (stopping_)
        return;
      const bool synchronous = job->synchronous && !onUIThread();
      jobs_.push_back(std::move(job));
      ++submitted_;
      if (synchronous) {
        lastSynchronous_ = submitted_;
      }
    }
    wake_.notify_all();
  }

  /**
   * UI only. Runs a synchronous job on the calling thread when this worker is
   * quiescent, so a forced-sync commit does not pay a worker round trip (the
   * worker would otherwise publish an empty result, wake the UI thread, and the
   * UI thread would compute it anyway).
   *
   * Returns false when the worker still owns work, in which case the caller must
   * submit the job as usual: ordering against an in-flight or queued job is the
   * worker's job, not the caller's. The job is taken only when this returns
   * true; otherwise the caller still owns it. \p ran: whether the job ran before this returned; called inside an
   * apply it runs when that apply is done.
   */
  bool runIfIdle(std::unique_ptr<Job>& job, bool* ran = nullptr) {
    // A job borrowed off the UI thread would apply its effects there. Queueing
    // it instead lets the worker hand it to the UI thread like any other result.
    if (!job || !job->synchronous || !onUIThread())
      return false;
    {
      std::lock_guard lock(mutex_);
      if (stopping_ || running_ || result_ || completed_ || !ready_.empty() || !jobs_.empty() || stalled_)
        return false;
      // Publish exactly the state `run()` leaves behind for a synchronous job:
      // it skips `compute` and hands the job to the UI thread. From here on this
      // is the ordinary apply path, including the acknowledgment, so the worker
      // stays paused until the result has been applied.
      if (job->profileCommit && LoomWorkerProfile::enabled()) {
        job->submitted = LoomWorkerProfile::Clock::now();
        job->profileId = ++profileSequence_;
      }
      ++submitted_;
      if (forget()) {
        ++computed_;
        ready_.push_back({std::move(job), std::make_unique<Result>()});
      } else {
        running_ = true;
        completed_ = std::move(job);
        result_ = std::make_unique<Result>();
      }
    }
    applyReady();
    if (ran != nullptr) {
      *ran = !applying_ && !stalled_;
    }
    runHandedOffCalls();
    return true;
  }

  /**
   * UI only. Applies `applyBatch_` from the front, in order. False when it stops at
   * a result that is held or parked on a compute: the rest go back to the front of `ready_`.
   */
  bool applyBatchInOrder() {
    while (!applyBatch_.empty()) {
      if (held(*applyBatch_.front().job)) {
        requeueApplyBatch();
        return false;
      }
      Ready next = std::move(applyBatch_.front());
      applyBatch_.pop_front();
      if (!applyOne(std::move(next.job), std::move(next.result))) {
        requeueApplyBatch();
        return false;
      }
    }
    return true;
  }

  void requeueApplyBatch() {
    std::lock_guard lock(mutex_);
    while (!applyBatch_.empty()) {
      ready_.push_front(std::move(applyBatch_.back()));
      applyBatch_.pop_back();
    }
  }

  /**
   * UI only. Runs a synchronous job before the apply in progress returns: an effect of that apply (a
   * view command) made the job inside a platform animation that ends before the apply does. The
   * results computed before it are applied first, in order. False when the job must queue instead:
   * earlier work is still computing, held or parked.
   */
  bool runInsideApply(std::unique_ptr<Job>& job) {
    if (!job || !job->synchronous || !job->insideApply || !onUIThread() || !applying_ || applyingEarly_ ||
        onComputingThread())
      return false;
    {
      std::lock_guard lock(mutex_);
      if (stopping_ || stalled_ || !jobs_.empty() || (forget() ? running_ : result_ != nullptr))
        return false;
      for (auto& ready : ready_) {
        applyBatch_.push_back(std::move(ready));
      }
      ready_.clear();
    }
    if (!applyBatchInOrder() || !lockGateToCompute())
      return false;
    auto owned = std::move(job);
    try {
      ComputeScope scope(*this, std::adopt_lock);
      if (!owned->active || owned->active()) {
        if (owned->applied)
          owned->applied();
        if (owned->compute)
          owned->compute();
      }
    } catch (...) {
      const auto error = std::current_exception();
      try {
        if (owned->failed)
          owned->failed(error);
      } catch (...) {
      }
    }
    return true;
  }

  /**
   * Loom: computes an asynchronous job on the calling thread instead
   * of waking the worker, for commits small enough that the cross-thread
   * hand-off (two wakeups plus cache-cold data) costs more than the work.
   *
   * Only taken when the worker is completely quiescent, the same condition
   * `runIfIdle` requires, so a job can never overtake queued or unapplied work
   * and results still apply in submission order. The worker stays marked
   * running until the result is acknowledged, so later submissions queue
   * behind this one exactly as they would behind a worker-computed job.
   *
   * On the UI thread the result is applied before this returns, which is what
   * lets a requestAnimationFrame commit reach the frame it was made in. Off the
   * UI thread (JS-thread mode) only the apply is posted to it. Returns false
   * without touching the job when the worker is busy.
   */
  bool tryRunInline(std::unique_ptr<Job>& job) {
    if (!job || job->synchronous || !job->inlineEligible)
      return false;
    {
      std::lock_guard lock(mutex_);
      // Computing ahead, results waiting for the UI thread are in order in `ready_`; this job's
      // result joins the end of that queue, so they do not make the worker busy. The worker is busy
      // while this job computes, as it is while it computes one itself.
      if (stopping_ || running_ || result_ || completed_ || (!forget() && !ready_.empty()) ||
          !jobs_.empty())
        return false;
      if (job->profileCommit && LoomWorkerProfile::enabled()) {
        job->submitted = LoomWorkerProfile::Clock::now();
        job->profileId = ++profileSequence_;
      }
      running_ = true;
      ++submitted_;
    }
    auto owned = std::move(job);
    auto result = newResult();
    if (owned->profileId) {
      LoomWorkerProfile::metrics() = {};
      result->computeStart = LoomWorkerProfile::Clock::now();
      result->computedOnMain = onUIThread();
    }
    // Effects recorded by `defer` belong to this result, as on the worker.
    // Restored afterwards because a re-entrant UI apply may itself compute.
    auto* const previousBuilding = building_;
    building_ = result.get();
    try {
      LOOM_TRACE("loom.worker.compute");
      if (owned->compute && (!owned->active || owned->active())) {
        ComputeScope scope(*this);
        owned->compute();
      }
    } catch (...) {
      result->error = std::current_exception();
    }
    building_ = previousBuilding;
    const auto afterQueued = std::move(result->afterQueued);
    if (owned->profileId) {
      result->computeEnd = LoomWorkerProfile::Clock::now();
      result->profile = LoomWorkerProfile::metrics();
    }
    {
      std::lock_guard lock(mutex_);
      if (stopping_)
        return true;
      if (forget()) {
        running_ = false;
        ++computed_;
        ready_.push_back({std::move(owned), std::move(result)});
      } else {
        completed_ = std::move(owned);
        result_ = std::move(result);
      }
    }
    wake_.notify_all();
    if (onUIThread() && !applying_)
      applyReady();
    else
      postResult();
    for (const auto& work : afterQueued) {
      work();
    }
    runHandedOffCalls();
    return true;
  }

  /**
   * JS thread. A task id for the jobs it submits until `endTask`. Its results wait for that, but a frame at most
   * (`kLongestHold`): a list that renders rows, measures them and renders again would otherwise keep rows that are
   * ready off the screen for as long as JavaScript works. `whole`: they wait for the end however long it takes.
   */
  uint64_t beginTask(bool whole = false) {
    const auto task = latestTask_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (whole) {
      wholeTask_.store(task, std::memory_order_relaxed);
    }
    return task;
  }

  /** Any thread. The results of `task` and the tasks before it may be applied. */
  void endTask(uint64_t task) {
    auto ended = endedTask_.load(std::memory_order_relaxed);
    while (ended < task && !endedTask_.compare_exchange_weak(ended, task, std::memory_order_release)) {
    }
    {
      std::lock_guard lock(mutex_);
      if (ready_.empty()) {
        return;
      }
    }
    wake_.notify_all();
    post();
  }

  /** UI only. Acknowledge only after every result effect has finished. */
  void applyReady() {
    // Applying runs view effects, so it is the UI thread's alone.
    if (!onUIThread())
      return;
    // Before anything is read: whatever is pushed from here on is posted again.
    posted_.exchange(false);
    // Library calls a compute handed to this thread come first: that compute waits for them.
    serveMainCalls();
    if (applying_)
      return;
    // An apply parked on a compute finishes before anything else, early effects included.
    if (stalled_ && !resumeStalled())
      return;
    // Early effects belong to a job that is still computing or to the result
    // below; either way they come first.
    drainEarly();
    if (forget()) {
      // Commit and forget: the worker never waited for these, so by now several may be ready.
      // They are all applied here, in one pass and in order, before the UI thread returns to
      // its run loop; results that finish meanwhile are picked up by the next round.
      for (;;) {
        {
          std::lock_guard lock(mutex_);
          if (ready_.empty())
            return;
          for (auto& ready : ready_) {
            applyBatch_.push_back(std::move(ready));
          }
          ready_.clear();
        }
        if (!applyBatchInOrder())
          return;
      }
    }
    std::unique_ptr<Result> result;
    std::unique_ptr<Job> job;
    {
      std::lock_guard lock(mutex_);
      if (!result_)
        return;
      result = std::move(result_);
      job = std::move(completed_);
    }
    applyOne(std::move(job), std::move(result));
  }

  /** UI only. Applies one computed job: its `applied` callback, then its effects, in order. */
  /**
   * UI only. Applies one computed job: its `applied` callback, then its effects, in order. Returns false when the
   * apply parked on a compute in progress (an effect's `park`, or a synchronous job whose compute needs the gate
   * another thread holds): the job then waits in `stalled_` and `applyReady` resumes it when that compute ends.
   */
  bool applyOne(std::unique_ptr<Job> job, std::unique_ptr<Result> result) {
    const auto applyStart = std::chrono::steady_clock::now();
#if LOOM_PROFILE_WORKER
    lastApplyNs_.store(applyStart.time_since_epoch().count(), std::memory_order_relaxed);
#endif
    const bool wasApplying = applying_;
    const auto uiStart = job->profileId
        ? LoomWorkerProfile::Clock::now()
        : LoomWorkerProfile::Clock::time_point{};
    applying_ = true;
    try {
      if (!job->active || job->active()) {
        if (result->error)
          std::rethrow_exception(result->error);
        if (!result->started && job->applied)
          job->applied();
        result->started = true;
        if (job->synchronous && !result->computed && job->compute) {
          if (!lockGateToCompute()) {
            applying_ = wasApplying;
            stalled_ = std::make_unique<Ready>(Ready{std::move(job), std::move(result)});
            return false;
          }
          if (job->profileId) {
            LoomWorkerProfile::metrics() = {};
            result->computeStart = LoomWorkerProfile::Clock::now();
            result->computedOnMain = true;
          }
          {
            LOOM_TRACE("loom.worker.computeSync");
            ComputeScope scope(*this, std::adopt_lock);
            result->computed = true;
            job->compute();
          }
          if (job->profileId) {
            result->computeEnd = LoomWorkerProfile::Clock::now();
            result->profile = LoomWorkerProfile::metrics();
          }
        }
        if (result->parked) {
          auto retry = std::move(result->parked);
          result->parked = Effect();
          retry();
        }
        while (!parked_ && result->next < result->effects.size()) {
          if (job->active && !job->active())
            break;
          result->effects[result->next++]();
        }
        if (parked_) {
          result->parked = std::move(parked_);
          parked_ = Effect();
          applying_ = wasApplying;
          stalled_ = std::make_unique<Ready>(Ready{std::move(job), std::move(result)});
          return false;
        }
      }
    } catch (...) {
      // The failure path is the only error contract: `failed` stops the surface.
      // Rethrowing here would escape the platform dispatch block (a
      // dispatch_async block on iOS, a JNativeRunnable on Android) and terminate
      // the process, so the error is consumed instead.
      const auto error = std::current_exception();
      try {
        if (job->failed)
          job->failed(error);
      } catch (...) {
      }
      applying_ = wasApplying;
      recycleEffects(*result);
      acknowledge();
      return true;
    }
    applying_ = wasApplying;
    recycleEffects(*result);
    // A moving average (a quarter of each sample) of what applying a result costs, for
    // `synchronizeUntil`: sampled on every apply, so one large mount fades within a few.
    applyCost_ += (std::chrono::steady_clock::now() - applyStart - applyCost_) / 4;

    const auto uiEnd = job->profileId
        ? LoomWorkerProfile::Clock::now()
        : LoomWorkerProfile::Clock::time_point{};
    if (job->profileId) {
      using P = LoomWorkerProfile;
      loomLog(
          LoomLogLevel::Profile,
          "LoomWorkerProfile",
          "id=%u sync=%d computeMain=%d uiMain=%d queue=%.3fms compute=%.3fms delivery=%.3fms ui=%.3fms prepare=%.3fms layout=%.3fms diff=%.3fms effects=%.3fms text=%.3fms textCalls=%u",
          job->profileId,
          job->synchronous,
          result->computedOnMain,
          onUIThread(),
          P::ms(job->submitted, result->computeStart),
          P::ms(result->computeStart, result->computeEnd),
          job->synchronous ? 0.0 : P::ms(result->computeEnd, uiStart),
          P::ms(uiStart, uiEnd),
          result->profile.prepare,
          result->profile.layout,
          result->profile.diff,
          result->profile.effects,
          result->profile.text,
          result->profile.textCalls);
    }
    acknowledge();
    return true;
  }

  /** UI only. Resumes the parked apply; false when it parked again, so nothing behind it may run. */
  bool resumeStalled() {
    auto entry = std::move(stalled_);
    return applyOne(std::move(entry->job), std::move(entry->result));
  }

  /**
   * UI only. Takes the compute gate for a synchronous job's compute. With JavaScript on the UI thread this thread
   * waits for a compute in progress, running the library calls it hands here. Otherwise the UI thread never waits
   * for a compute, which may itself be waiting for this thread: false, and the compute's end asks for a retry.
   */
  bool lockGateToCompute() {
    if (onComputingThread() || computeGate_.try_lock()) {
      return true;
    }
    if (javaScriptOnUIThread()) {
      waitForGateOnUI([this] { return computeGate_.try_lock(); });
      return true;
    }
    // Before the second attempt: whatever makes it fail (a compute or a reader) releases the gate after this.
    computeGate_.wantRetry();
    if (computeGate_.try_lock()) {
      computeGate_.cancelRetry();
      return true;
    }
    return false;
  }

  /**
   * UI only. Like `synchronize`, but gives up after \p budget instead of
   * waiting for a slow worker commit. Used right before a frame's traversal:
   * a large commit that is not ready then lands in the next frame (the worker
   * posts its result to the UI thread when it finishes) instead of holding
   * this frame hostage. Results that are ready are applied either way.
   */
  void synchronizeFor(std::chrono::microseconds budget) {
    if (!onUIThread()) {
      return;
    }
    LOOM_MODE_COUNT(frameDrains);
    if (applying_ || onComputingThread())
      return;
    if (stalled_) {
      applyReady();
      if (stalled_)
        return;
    }
    const auto deadline = std::chrono::steady_clock::now() + budget;
    for (;;) {
      const auto calls = mainCallGeneration();
      serveMainCalls();
      {
        std::unique_lock lock(mutex_);
        const bool ready = wake_.wait_until(lock, deadline, [&] {
          return stopping_ || result_ || readyToApply() || (!running_ && jobs_.empty()) ||
              mainCallGeneration() != calls;
        });
        if (ready && !stopping_ && mainCallGeneration() != calls && !result_ && !readyToApply())
          continue;
        if (!ready || stopping_ || (!result_ && !readyToApply()))
          return;
      }
      applyReady();
      if (stalled_)
        return;
    }
  }

  /**
   * UI only (input frame sync). Applies results as they arrive until \p done holds and the worker has
   * nothing left to compute or apply, or until \p deadline. A result is only taken while there is time
   * left to apply it: the wait ends early by what an apply has been costing (`applyCost_`, at most half
   * of the time left), and a
   * result that arrives later is left to the next frame's normal apply. Returns whether it finished
   * in time. `notifyWaiters` wakes it when \p done may have changed.
   */
  template <typename Done>
  bool synchronizeUntil(std::chrono::steady_clock::time_point deadline, Done&& done) {
    if (!onUIThread() || applying_ || onComputingThread()) {
      return false;
    }
    if (stalled_) {
      applyReady();
      if (stalled_) {
        return false;
      }
    }
    for (;;) {
      const auto calls = mainCallGeneration();
      serveMainCalls();
      {
        std::unique_lock lock(mutex_);
        // Never more than half of the time left: one slow apply (a large mount) must not stop the waits.
        const auto left = deadline - std::chrono::steady_clock::now();
        const auto reserve = std::min<std::chrono::steady_clock::duration>(applyCost_, left / 2);
        const bool woke = wake_.wait_until(lock, deadline - reserve, [&] {
          return stopping_ || result_ || readyToApply() || (done() && !running_ && jobs_.empty()) ||
              mainCallGeneration() != calls;
        });
        if (!woke || stopping_) {
          return false;
        }
        if (mainCallGeneration() != calls && !result_ && !readyToApply() && !(done() && !running_ && jobs_.empty())) {
          continue;
        }
        if (!result_ && !readyToApply()) {
          return ready_.empty();
        }
      }
      applyReady();
      if (stalled_) {
        return false;
      }
    }
  }

  /** Any thread: wakes a `synchronizeUntil` waiter so it re-checks its condition. */
  void notifyWaiters() {
    { std::lock_guard lock(mutex_); }
    wake_.notify_all();
  }

  /** Drain worker results on the UI thread until prior work is acknowledged. */
  void synchronize() {
    if (!onUIThread()) {
      // Another thread cannot apply results; it waits for the UI thread to.
      awaitApplied();
      return;
    }
    LOOM_TRACE("loomWait.synchronizeOnUI");
    if (applying_ || onComputingThread())
      return;
    // Everything submitted is wanted on screen now, held tasks included.
    endTask(latestTask_.load(std::memory_order_relaxed));
    if (!resumeParked())
      return;
    for (;;) {
      const auto calls = mainCallGeneration();
      serveMainCalls();
      {
        std::unique_lock lock(mutex_);
        wake_.wait(lock, [&] {
          return stopping_ || result_ || !ready_.empty() || (!running_ && jobs_.empty()) ||
              mainCallGeneration() != calls || !earlyEffects_.empty();
        });
        if (stopping_ || (!result_ && ready_.empty() && !running_ && jobs_.empty() && earlyEffects_.empty()))
          return;
        if (!result_ && ready_.empty()) {
          // The compute is still running: its early effects (view creates) run now, alongside it.
          const bool early = !earlyEffects_.empty();
          lock.unlock();
          if (early) {
            // Library calls first, as in `applyReady`: their compute waits for them.
            serveMainCalls();
            drainEarly();
          }
          continue;
        }
      }
      applyReady();
      if (!resumeParked())
        return;
    }
  }

  /**
   * UI only. Resumes a parked apply; false while it stays parked. With JavaScript on the UI thread, `synchronize` is
   * JavaScript asking for its own commits: it waits for the compute the apply parked on, running that compute's
   * library calls, and resumes. Otherwise the UI thread never waits for a compute.
   */
  bool resumeParked() {
    if (!stalled_)
      return true;
    applyReady();
    while (stalled_ && javaScriptOnUIThread()) {
      waitForGateOnUI([this] {
        if (!computeGate_.try_lock_shared())
          return false;
        computeGate_.unlock_shared();
        return true;
      });
      applyReady();
    }
    return !stalled_;
  }

  /** Whether computing does not wait for results to be applied (`computeAhead`). */
  bool computesAhead() const {
    return forget();
  }

  /**
   * Any thread except the UI thread, and only when `computesAhead()`. Blocks until every job
   * submitted before this call has finished computing; none of them need to have been applied, except a synchronous
   * one from another thread than the UI thread, which computes in its apply. A
   * reader that only needs layout (the renderer's own state) can then read it under `readLock()`
   * without waiting for the UI thread to mount anything. Returns false, having waited for nothing,
   * when it cannot be used.
   */
  bool awaitComputed() {
    if (!forget() || onUIThread()) {
      return false;
    }
    uint64_t synchronous;
    {
      std::lock_guard lock(mutex_);
      synchronous = acknowledged_ < lastSynchronous_ ? lastSynchronous_ : 0;
    }
    if (synchronous != 0) {
      // Its apply cannot wait for this thread's task to end.
      endTask(latestTask_.load(std::memory_order_relaxed));
    }
    return awaitCounted(synchronous);
  }

  /** `awaitComputed`, counting a synchronous job as computed once it is queued for its apply, up to job \p applied. */
  bool awaitCounted(uint64_t applied) {
    using namespace std::chrono_literals;
    LOOM_TRACE("loomWait.awaitComputed");
    std::unique_lock lock(mutex_);
    const auto target = submitted_;
    // Bounded like `awaitApplied`: a stuck worker is reported by the watchdog there, not here.
    return wake_.wait_for(lock, 6000ms, [this, target, applied] {
      return stopping_ || (computed_ >= target && acknowledged_ >= applied);
    });
  }

  struct State {
    bool running;
    size_t queued;
    size_t ready;
    bool hasResult;
    bool stalled;
    uint64_t submitted;
    uint64_t computed;
  };

  /** What the worker holds right now, for diagnostics. */
  State state() const {
    std::lock_guard lock(mutex_);
    return {running_, jobs_.size(), ready_.size(), result_ != nullptr, stalled_ != nullptr, submitted_, computed_};
  }

#if LOOM_PROFILE_WORKER
  /** Profiling builds: where the work behind a long-pending ordered effect stands, for one log line. */
  std::string diagnose() const {
    std::lock_guard lock(mutex_);
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto lastApply = lastApplyNs_.load(std::memory_order_relaxed);
    const auto frontTask = ready_.empty() ? uint64_t{0} : ready_.front().job->task;
    char text[320];
    std::snprintf(
        text,
        sizeof(text),
        "queued=%zu ready=%zu running=%d stalled=%d applying=%d result=%d frontReadyTask=%llu endedTask=%llu "
        "latestTask=%llu submitted=%llu computed=%llu lastApplyMsAgo=%lld",
        jobs_.size(),
        ready_.size(),
        running_ ? 1 : 0,
        stalled_ ? 1 : 0,
        applying_ ? 1 : 0,
        result_ ? 1 : 0,
        static_cast<unsigned long long>(frontTask),
        static_cast<unsigned long long>(endedTask_.load()),
        static_cast<unsigned long long>(latestTask_.load()),
        static_cast<unsigned long long>(submitted_),
        static_cast<unsigned long long>(computed_),
        lastApply == 0 ? -1LL : static_cast<long long>((now - lastApply) / 1000000));
    return text;
  }
#endif

  /** True while the worker has a running job, queued jobs, or unapplied results. */
  bool hasPendingWork() const {
    std::lock_guard lock(mutex_);
    return running_ || !jobs_.empty() || !ready_.empty() || result_ != nullptr;
  }

  /**
   * JavaScript thread, before work it sends to the UI thread's queue: every job submitted before this call is
   * computed and its result queued for the UI thread ahead of that work. Without a job in flight it returns at once.
   */
  void handOffBeforeUIWork() {
    if (!forget() || onUIThread()) {
      return;
    }
    bool pending;
    {
      std::lock_guard lock(mutex_);
      pending = submitted_ != computed_ || !ready_.empty();
    }
    if (pending && awaitCounted(0)) {
      bool ready;
      {
        std::lock_guard lock(mutex_);
        ready = !ready_.empty();
      }
      // The worker queues the apply right after it counts the job computed; queueing it here as well puts it ahead
      // of the caller's work whichever comes first. An apply with nothing ready does nothing.
      if (ready) {
        notify_();
      }
    }
    // Calls kept by `handOffLater` before this one go first.
    runHandedOffCalls();
  }

  /**
   * JavaScript thread, before an asynchronous call that may send work to the UI thread's queue: `handOffBeforeUIWork`
   * without the wait. While a job submitted before the call still computes, keeps \p dispatch and runs it, after
   * every call kept before it, once the job's result is queued for the UI thread, and returns true. Returns false
   * when the caller dispatches now.
   */
  bool handOffLater(std::function<void()>& dispatch) {
    if (!forget() || onUIThread()) {
      return false;
    }
    std::lock_guard order(handedOffMutex_);
    bool ready;
    {
      std::lock_guard lock(mutex_);
      if (stopping_) {
        return false;
      }
      if (!handedOff_.empty() || submitted_ != computed_) {
        handedOff_.emplace_back(submitted_, std::move(dispatch));
        hasHandedOff_.store(true, std::memory_order_release);
        return true;
      }
      ready = !ready_.empty();
    }
    if (ready) {
      notify_();
    }
    return false;
  }

  /** Shared access to what the worker computes into; no job computes while it is held. */
  LoomComputeGateLock readLock() {
    return LoomComputeGateLock(computeGate_);
  }
  /** JavaScript's thread: `synchronize`, then `readLock`, so a job another thread submits meanwhile is not computed under the read. */
  LoomComputeGateLock synchronizedReadLock() {
    synchronize();
    LoomComputeGateLock lock;
    if (onComputingThread()) {
      return lock;
    }
    if (!onUIThread()) {
      lock = readLock();
    } else if (javaScriptOnUIThread()) {
      lockGateOnUI(lock);
    }
    return lock;
  }
  /** `readLock` when no compute is in progress; an unlocked lock otherwise. */
  LoomComputeGateLock tryReadLock() {
    return LoomComputeGateLock(computeGate_, std::try_to_lock);
  }

  /**
   * Any thread except the UI thread. Blocks until the UI thread has applied
   * every job submitted before this call, so a reader sees a renderer that
   * includes all of them. Only JS-to-UI waits are allowed: the UI thread never
   * waits on the caller, which is why this must not be used with a lock the UI
   * thread needs held. A watchdog logs and gives up rather than deadlocking.
   */
  void awaitApplied() {
    LOOM_TRACE("loomWait.awaitApplied");
    // A wait for what this thread submitted cannot wait for its task to end.
    endTask(latestTask_.load(std::memory_order_relaxed));
    using namespace std::chrono_literals;
    constexpr auto kSlice = 2000ms;
    constexpr int kMaxSlices = 3;
    LOOM_MODE_COUNT(jsToUIWaits);
    std::unique_lock lock(mutex_);
    const auto target = submitted_;
    for (int slice = 0; slice < kMaxSlices; ++slice) {
      if (wake_.wait_for(lock, kSlice, [this, target] {
            return stopping_ || acknowledged_ >= target;
          }))
        return;
      logStall(slice + 1);
    }
  }

  bool isApplying() const {
    return applying_;
  }

  /**
   * Before a stop off the UI thread: library calls of a compute run where it runs from now on, and ones it handed
   * the UI thread that have not started come back to it. Nothing may schedule the UI thread for them any more.
   */
  void runLibraryCallsInline() {
    libraryInline_.store(true, std::memory_order_release);
    LoomMainThreadCalls::wakePosters();
  }

  void shutdown() {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
      jobs_.clear();
    }
    wake_.notify_all();
    runHandedOffCalls();
    if (!onUIThread()) {
      runLibraryCallsInline();
    }
    // A compute that is stopping may still wait for a library call it handed to this thread.
    if (onUIThread()) {
      using namespace std::chrono_literals;
      for (;;) {
        const auto calls = mainCallGeneration();
        serveMainCalls();
        std::unique_lock lock(mutex_);
        if (threadExited_ || !threadStarted_) {
          break;
        }
        wake_.wait_for(lock, 2ms, [&] { return threadExited_ || mainCallGeneration() != calls; });
      }
    }
#if LOOM_WORKER_HAS_PTHREAD
    if (workerThread_ != 0) {
      pthread_join(workerThread_, nullptr);
      workerThread_ = 0;
    }
#endif
    if (thread_.joinable())
      thread_.join();
    unregisterWorker();
    result_.reset();
    completed_.reset();
    ready_.clear();
    stalled_.reset();
    parked_ = Effect();
  }

  /**
   * Like `defer`, but while a job computes on the worker the effect is handed to
   * the UI thread at once instead of with the job's result, so the UI thread can
   * work on it while the worker finishes the job. Early effects are applied in
   * order and always before the result of the job that produced them (and of
   * every later job): `applyReady` drains them first. Computed anywhere else
   * (inline on the UI thread, or outside a job) this is exactly `defer`.
   */
  template <typename... Args>
  LoomFunction<void(Args...)> early(LoomFunction<void(Args...)> operation) {
    if (!operation)
      return {};
    // One shared copy of the operation serves the deferred path, every early
    // effect and the wrapper itself; effects hold a pointer, never a copy.
    auto shared = std::make_shared<LoomFunction<void(Args...)>>(
        std::move(operation));
    auto deferred = deferShared(shared);
    return [this, shared, deferred = std::move(deferred)](Args... args) {
      // Early effects jump ahead of the results before them. In commit-and-forget mode several
      // results can be waiting, so everything keeps to the order the jobs were computed in:
      // an early effect is handed over at once only when every earlier job's result has already
      // been applied (nothing waits for the UI thread), which is the case for a first screen and
      // after any idle moment; otherwise it travels with its job's result as before.
      if (!building_ || onUIThread() || (forget() && !earlyMayOvertakeResults())) {
        deferred(std::forward<Args>(args)...);
        return;
      }
      Effect effect(
          [shared, values = std::make_tuple(std::forward<Args>(args)...)]() mutable {
            std::apply(*shared, std::move(values));
          });
      {
        std::lock_guard lock(mutex_);
        if (stopping_)
          return;
        earlyEffects_.emplace_back(std::move(effect));
      }
      // A UI thread waiting in `synchronize` runs it from there.
      wake_.notify_all();
      post();
    };
  }

  /**
   * Commit and forget only: true when every job that finished computing before the running one has
   * been applied, so an effect of the running job can reach the UI thread ahead of its result without
   * overtaking an earlier result. Without commit and forget the worker waits for each apply, so
   * nothing earlier is ever pending.
   */
  bool earlyMayOvertakeResults() {
    std::lock_guard lock(mutex_);
    return acknowledged_ == computed_;
  }

  /** UI only. Runs the early effects posted so far, in order. */
  void drainEarly() {
    if (!onUIThread())
      return;
    for (;;) {
      std::vector<Effect> effects;
      {
        std::lock_guard lock(mutex_);
        if (earlyEffects_.empty())
          return;
        effects.swap(earlyEffects_);
      }
      for (auto& effect : effects) {
        const bool wasApplying = applying_;
        const bool wasEarly = applyingEarly_;
        applying_ = true;
        applyingEarly_ = true;
        try {
          effect();
        } catch (...) {
          // As for result effects, a failure must not escape the platform's
          // dispatch block; the job's own result reports the surface failure.
        }
        applying_ = wasApplying;
        applyingEarly_ = wasEarly;
        // The compute that posted these may be waiting for a library call on this thread.
        serveMainCalls();
      }
    }
  }

  /**
   * UI only. True while an early effect runs: the job that produced it is still computing and holds the
   * compute gate, so the effect must not wait for the gate (that compute may be waiting for the UI thread).
   */
  bool applyingEarly() const {
    return applyingEarly_;
  }

  /**
   * Runs `work` on the computing thread as soon as the result being computed is queued for the UI thread, without
   * waiting for the UI thread to apply it. Outside a computation it runs now.
   */
  void afterQueued(LoomFunction<void()> work) {
    if (building_) {
      building_->afterQueued.push_back(std::move(work));
    } else {
      work();
    }
  }

  /**
   * Capture native effects during worker computation for ordered UI replay.
   * Arguments the caller passes as temporaries are moved into the effect.
   */
  template <typename... Args>
  LoomFunction<void(Args...)> defer(LoomFunction<void(Args...)> operation) {
    if (!operation)
      return {};
    return deferShared(std::make_shared<LoomFunction<void(Args...)>>(
        std::move(operation)));
  }

 private:
  template <typename... Args>
  LoomFunction<void(Args...)> deferShared(
      std::shared_ptr<LoomFunction<void(Args...)>> shared) {
    return [shared = std::move(shared)](Args... args) {
      if (!building_) {
        (*shared)(std::forward<Args>(args)...);
        return;
      }
      building_->effects.emplace_back(Effect(
          [shared, values = std::make_tuple(std::forward<Args>(args)...)]() mutable {
            std::apply(*shared, std::move(values));
          }));
    };
  }

  /** A result whose effects vector reuses the capacity of an earlier one. */
  std::unique_ptr<Result> newResult() {
    auto result = std::make_unique<Result>();
    std::lock_guard lock(mutex_);
    result->effects = std::move(spareEffects_);
    return result;
  }

  /**
   * Destroys an applied result's effects and keeps the vector for the next job,
   * unless it is both large (each `Effect` carries 256 bytes of inline storage)
   * and far larger than this job needed (the same idea as
   * `LoomRenderer::trimScratch`): a large mount's effects must not stay
   * allocated through the small commits after it, an unmount included.
   */
  void recycleEffects(Result& result) {
    auto effects = std::move(result.effects);
    const size_t used = effects.size();
    effects.clear();
    constexpr size_t kSpareEffects = (64 * 1024) / sizeof(Effect);
    std::lock_guard lock(mutex_);
    if (effects.capacity() <= std::max(kSpareEffects, 4 * used)) {
      spareEffects_ = std::move(effects);
    } else {
      spareEffects_ = std::vector<Effect>();
    }
  }

  /**
   * The worker runs Yoga plus several recursive `std::function` tree walks, so a
   * platform whose default thread stack is small sets
   * `LoomPlatformTraits::workerStackSize`; the thread is then created explicitly.
   * Otherwise, and when the explicit stack cannot be created, the platform
   * default stack is used.
   */
  template <typename F>
  void callOnMain(F& call) {
    auto* const building = building_;
    std::exception_ptr error;
    const std::function<void()> work = [this, building, &call, &error] {
      auto* const previousWorker = computingWorker_;
      auto* const previousBuilding = building_;
      computingWorker_ = this;
      building_ = building;
      try {
        call();
      } catch (...) {
        error = std::current_exception();
      }
      computingWorker_ = previousWorker;
      building_ = previousBuilding;
    };
    LOOM_TRACE("loomWait.libraryOnMain");
    if (!LoomMainThreadCalls::run(work, [this] { return libraryInline_.load(std::memory_order_acquire); })) {
      work();
    }
    if (error) {
      std::rethrow_exception(error);
    }
  }

  static uint64_t mainCallGeneration() {
    return mainCallGeneration_.load(std::memory_order_acquire);
  }

  /** On the thread that posted a main-thread call: wakes the UI thread's waits, and an idle UI thread. */
  static void wakeMainThreadWaiters() {
    mainCallGeneration_.fetch_add(1, std::memory_order_acq_rel);
    {
      std::lock_guard registry(workersMutex());
      for (auto* worker : workers()) {
        { std::lock_guard lock(worker->mutex_); }
        worker->wake_.notify_all();
      }
    }
    // An idle UI thread runs the call from the apply this schedules.
    if (auto* worker = computingWorker_; worker != nullptr && worker->notify_) {
      worker->post();
    }
  }

  void registerWorker() {
    static std::once_flag hooks;
    std::call_once(hooks, [] {
      LoomMainThreadCalls::setWakeHook(&LoomWorker::wakeMainThreadWaiters);
      LoomMainThreadCalls::setIsMainThread(&LoomWorker::isPlatformUIThread);
    });
    std::lock_guard registry(workersMutex());
    workers().push_back(this);
  }

  void unregisterWorker() {
    std::lock_guard registry(workersMutex());
    auto& all = workers();
    all.erase(std::remove(all.begin(), all.end(), this), all.end());
  }

  static std::mutex& workersMutex() {
    static std::mutex mutex;
    return mutex;
  }
  static std::vector<LoomWorker*>& workers() {
    static std::vector<LoomWorker*> all;
    return all;
  }
  static inline std::atomic<uint64_t> mainCallGeneration_{0};

  void startThread() {
    threadStarted_ = true;
#if LOOM_WORKER_HAS_PTHREAD
    const auto& traits = LoomPlatformTraits::current();
    if (traits.workerStackSize != 0) {
      pthread_attr_t attributes;
      pthread_attr_init(&attributes);
      pthread_attr_setstacksize(&attributes, traits.workerStackSize);
#if defined(__APPLE__)
      // The worker computes the layout that JavaScript waits for (`measure`, the first frame), so it
      // runs at the priority of the JavaScript thread (React Native sets that one to user-interactive).
      // Without it the system is free to keep the thread on the efficiency cores: the same layout
      // took about 2.5 times longer on an iPhone XS Max, text measurement included.
      pthread_attr_set_qos_class_np(&attributes, QOS_CLASS_USER_INTERACTIVE, 0);
#endif
      const auto created = pthread_create(
          &workerThread_,
          &attributes,
          [](void* context) -> void* {
            const auto& active = LoomPlatformTraits::current();
            if (active.setCurrentThreadName != nullptr &&
                active.workerThreadName != nullptr) {
              active.setCurrentThreadName(active.workerThreadName);
            }
            static_cast<LoomWorker*>(context)->runThread();
            return nullptr;
          },
          this);
      pthread_attr_destroy(&attributes);
      if (created == 0) {
        return;
      }
      workerThread_ = 0;
    }
#endif
    thread_ = std::thread([this] {
#if defined(__APPLE__)
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
      runThread();
    });
  }

  void logStall(int slice) {
    loomLog(
        LoomLogLevel::Warn,
        "LoomWorker",
        "off-UI barrier waited %d ms for the UI thread to apply worker results",
        slice * 2000);
  }

  void acknowledge() {
    {
      std::lock_guard lock(mutex_);
      // Commit and forget: the worker was already free when the job finished computing.
      if (!forget())
        running_ = false;
      ++acknowledged_;
    }
    wake_.notify_all();
  }

  /** The whole thread runs in the host's scope: attaching to its runtime costs as much as a small job. */
  void runThread() {
    if (const auto scope = LoomPlatformTraits::current().withWorkerScope; scope != nullptr) {
      scope([this] { run(); });
    } else {
      run();
    }
  }

  void run() {
    struct Exit {
      LoomWorker& worker;
      ~Exit() {
        {
          std::lock_guard lock(worker.mutex_);
          worker.threadExited_ = true;
        }
        worker.wake_.notify_all();
      }
    } exit{*this};
    for (;;) {
      std::unique_ptr<Job> job;
      {
        std::unique_lock lock(mutex_);
        for (;;) {
          const bool holding = heldTask_ > endedTask_.load(std::memory_order_acquire);
          if (holding && std::chrono::steady_clock::now() >= heldUntil_) {
            const auto task = heldTask_;
            lock.unlock();
            endTask(task);
            lock.lock();
            continue;
          }
          if (stopping_ || (!running_ && !jobs_.empty()))
            break;
          if (holding) {
            wake_.wait_until(lock, heldUntil_);
          } else {
            wake_.wait(lock);
          }
        }
        if (stopping_)
          return;
        job = std::move(jobs_.front());
        jobs_.pop_front();
        running_ = true;
      }

      auto result = newResult();
      if (job->profileId) {
        LoomWorkerProfile::metrics() = {};
        result->computeStart = LoomWorkerProfile::Clock::now();
        result->computedOnMain = onUIThread();
      }
      building_ = result.get();
      try {
        // A synchronous job computes in its apply; a job without a compute only orders its `applied`.
        if (!job->synchronous && job->compute && (!job->active || job->active())) {
          ComputeScope scope(*this);
          job->compute();
        }
      } catch (...) {
        result->error = std::current_exception();
      }
      building_ = nullptr;
      const auto afterQueued = std::move(result->afterQueued);
      if (job->profileId) {
        result->computeEnd = LoomWorkerProfile::Clock::now();
        result->profile = LoomWorkerProfile::metrics();
      }

      {
        std::lock_guard lock(mutex_);
        if (stopping_)
          return;
        if (forget()) {
          running_ = false;
          ++computed_;
          if (held(*job) && job->task != heldTask_ && job->task != wholeTask_.load(std::memory_order_relaxed)) {
            heldTask_ = job->task;
            heldUntil_ = std::chrono::steady_clock::now() + kLongestHold;
          }
          ready_.push_back({std::move(job), std::move(result)});
        } else {
          completed_ = std::move(job);
          result_ = std::move(result);
        }
      }
      wake_.notify_all();
      postResult();
      for (const auto& work : afterQueued) {
        work();
      }
      runHandedOffCalls();
    }
  }

  /** Runs, in order, the calls `handOffLater` kept whose jobs are computed (all of them once stopping). */
  void runHandedOffCalls() {
    if (!hasHandedOff_.load(std::memory_order_acquire)) {
      return;
    }
    std::lock_guard order(handedOffMutex_);
    for (;;) {
      LoomFunction<void()> next;
      {
        std::lock_guard lock(mutex_);
        if (handedOff_.empty()) {
          hasHandedOff_.store(false, std::memory_order_release);
          return;
        }
        if (handedOff_.front().first > computed_ && !stopping_) {
          return;
        }
        next = std::move(handedOff_.front().second);
        handedOff_.pop_front();
      }
      next();
    }
  }

  mutable std::mutex mutex_;
  // Taken before `mutex_`: keeps the calls `handOffLater` kept in call order while they are run.
  std::mutex handedOffMutex_;
  std::deque<std::pair<uint64_t, LoomFunction<void()>>> handedOff_; // (jobs submitted before it, dispatch)
  std::atomic<bool> hasHandedOff_{false};
  std::condition_variable wake_;
  std::deque<std::unique_ptr<Job>> jobs_;
  std::unique_ptr<Job> completed_;
  std::unique_ptr<Result> result_;
  std::vector<Effect> earlyEffects_;
  std::vector<Effect> spareEffects_; // guarded by mutex_
  static inline thread_local Result* building_{nullptr};
  // Exclusive while a job computes (the renderer is being written); shared by readers.
  LoomComputeGate computeGate_;
  static inline thread_local LoomWorker* computingWorker_{nullptr};
  bool running_{false};
  bool stopping_{false};
  bool applying_{false}; // UI only: every access is behind `onUIThread()`.
  std::atomic<uint64_t> latestTask_{0};
#if LOOM_PROFILE_WORKER
  std::atomic<int64_t> lastApplyNs_{0};
#endif
  std::atomic<uint64_t> endedTask_{0};
  std::atomic<uint64_t> wholeTask_{0};
  static constexpr std::chrono::milliseconds kLongestHold{16};
  // Guarded by mutex_: the latest task that a result waits for, and until when.
  uint64_t heldTask_{0};
  std::chrono::steady_clock::time_point heldUntil_{};

  bool held(const Job& job) const {
    return job.task > endedTask_.load(std::memory_order_acquire);
  }

  /** Under `mutex_`: a ready result whose task has ended. */
  bool readyToApply() const {
    return !ready_.empty() && !held(*ready_.front().job);
  }
  bool applyingEarly_{false}; // UI only, as `applying_`.
  // UI only: results taken from `ready_` that are being applied, in order. A member so an apply
  // nested in one of them (`runInsideApply`) continues the same batch.
  std::deque<Ready> applyBatch_;
  // UI only: the apply that parked on a compute in progress, and the work it parked.
  std::unique_ptr<Ready> stalled_;
  Effect parked_;
  std::atomic<bool> uiGateWaiter_{false};
  std::atomic<bool> libraryInline_{false};
  uint64_t gateReleases_{0}; // guarded by mutex_: computes ended while the UI thread waited for the gate
  bool threadStarted_{false};
  bool threadExited_{false}; // guarded by mutex_
  std::chrono::steady_clock::duration applyCost_{}; // UI only: what applying a result costs (`applyOne`).
  // Jobs accepted and jobs fully applied. Results are applied in submission
  // order, so `acknowledged_ >= n` means the first n jobs are on screen.
  uint64_t submitted_{0};
  uint64_t acknowledged_{0};
  uint64_t lastSynchronous_{0}; // the latest synchronous job another thread than the UI thread submitted, as a count of `submitted_`
  LoomFunction<bool()> isUIThread_;
  unsigned profileSequence_{0};
  LoomFunction<bool()> notify_;
  // A notification is on its way and no `applyReady` has started since.
  std::atomic<bool> posted_{false};

  /** Any thread. Asks the UI thread to apply, unless it was already asked and has not started to. */
  void post() {
    if (!posted_.exchange(true) && !notify_()) {
      posted_.store(false);
    }
  }

  /**
   * `post` for a finished result. Calls kept by `handOffLater` are dispatched right after and must find the apply
   * queued, which a notification another thread is still sending does not promise.
   */
  void postResult() {
    if (hasHandedOff_.load(std::memory_order_acquire)) {
      posted_.exchange(true);
      if (!notify_()) {
        posted_.store(false);
      }
    } else {
      post();
    }
  }
  LoomFunction<void()> computeEnd_;
  // `computeAhead`: the worker never waits for the UI thread to apply a result before it computes
  // the next job, and the UI thread applies everything ready in one pass. Decided on first use, not
  // at construction: on Android the host reads its settings after the JavaScript thread has created
  // this worker, so a value cached in the constructor would always be the default.
  bool forget() const {
    std::call_once(forgetOnce_, [this] {
      forgetValue_ = LoomSettings::enabled(LoomSettingId::ComputeAhead);
      if (LoomWorkerProfile::enabled()) {
        loomLog(LoomLogLevel::Profile, "LoomWorker", "computeAhead=%d", forgetValue_ ? 1 : 0);
      }
    });
    return forgetValue_;
  }
  mutable std::once_flag forgetOnce_;
  mutable bool forgetValue_{false};
  std::deque<Ready> ready_;
  uint64_t computed_{0}; // jobs that finished computing (commit and forget only)
  std::thread thread_;
#if LOOM_WORKER_HAS_PTHREAD
  pthread_t workerThread_{0};
#endif
};
} // namespace facebook::react
