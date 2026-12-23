/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomObserverSignals.h"
#include <react/renderer/loom/core/LoomFunction.h>

#if LOOM_RENDERER
namespace facebook::react {

std::atomic<int> LoomObserverSignals::scrollUsers_{0};

namespace {

struct ScrollListeners {
  std::mutex mutex;
  std::unordered_map<const void*, LoomFunction<void(Tag)>> byOwner;
  static ScrollListeners& shared() {
    static auto* listeners = new ScrollListeners();
    return *listeners;
  }
};

} // namespace

void LoomObserverSignals::scrolled(Tag scrollTag) {
  auto& listeners = ScrollListeners::shared();
  std::lock_guard lock(listeners.mutex);
  for (const auto& [owner, listener] : listeners.byOwner) {
    listener(scrollTag);
  }
}

void LoomObserverSignals::addScrollListener(const void* owner, LoomFunction<void(Tag)> listener) {
  auto& listeners = ScrollListeners::shared();
  std::lock_guard lock(listeners.mutex);
  listeners.byOwner[owner] = std::move(listener);
  scrollUsers_.store(static_cast<int>(listeners.byOwner.size()), std::memory_order_relaxed);
}

void LoomObserverSignals::removeScrollListener(const void* owner) {
  auto& listeners = ScrollListeners::shared();
  std::lock_guard lock(listeners.mutex);
  listeners.byOwner.erase(owner);
  scrollUsers_.store(static_cast<int>(listeners.byOwner.size()), std::memory_order_relaxed);
}

} // namespace facebook::react
#endif // LOOM_RENDERER
