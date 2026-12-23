/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <atomic>
#include <react/renderer/loom/core/LoomFunction.h>
#include <shared_mutex>

namespace facebook::react {

/**
 * What a worker computes under: exclusive while a job computes, shared by readers. A thread that must not wait
 * for it (the UI thread) calls `wantRetry` before its attempt; the release that made the attempt fail, by a
 * compute or a reader, then calls the retry hook.
 */
class LoomComputeGate final {
 public:
  /** Set before the gate is used. Called on the releasing thread. */
  void setRetry(LoomFunction<void()> retry) {
    retry_ = std::move(retry);
  }

  void lock() {
    mutex_.lock();
  }
  bool try_lock() {
    return mutex_.try_lock();
  }
  void unlock() {
    mutex_.unlock();
    retryIfWanted();
  }
  void lock_shared() {
    mutex_.lock_shared();
  }
  bool try_lock_shared() {
    return mutex_.try_lock_shared();
  }
  void unlock_shared() {
    mutex_.unlock_shared();
    retryIfWanted();
  }

  /** Before an attempt that must not wait: if it fails, the next release calls the retry hook. */
  void wantRetry() {
    retryWanted_.store(true);
  }
  /** After that attempt succeeded. */
  void cancelRetry() {
    retryWanted_.store(false);
  }

 private:
  void retryIfWanted() {
    if (retryWanted_.load(std::memory_order_acquire) && retryWanted_.exchange(false) && retry_) {
      retry_();
    }
  }

  std::shared_mutex mutex_;
  std::atomic<bool> retryWanted_{false};
  LoomFunction<void()> retry_;
};

using LoomComputeGateLock = std::shared_lock<LoomComputeGate>;

} // namespace facebook::react
