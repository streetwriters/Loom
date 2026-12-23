/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <jsi/jsi.h>
#include <react/renderer/core/ReactPrimitives.h>

#include <atomic>
#include <react/renderer/loom/core/LoomFunction.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#if LOOM_RENDERER
namespace facebook::react {

/**
 * What a binding tells the observer modules (IntersectionObserver, ResizeObserver, MutationObserver). A signal nobody
 * listens to costs one relaxed load.
 */
class LoomObserverSignals {
 public:
  using SurfaceListener = LoomFunction<void(SurfaceId)>;

  /** A batch of the surface has mounted, or one of its scroll views moved. UI thread. */
  void setMounted(SurfaceListener listener) {
    set(mounted_, mountedUsed_, std::move(listener));
  }
  void mounted(SurfaceId surface) {
    notify(mounted_, mountedUsed_, surface);
  }

  /** The surface was laid out again. The thread that computed the commit. */
  void setComputed(SurfaceListener listener) {
    set(computed_, computedUsed_, std::move(listener));
  }
  void computed(SurfaceId surface) {
    notify(computed_, computedUsed_, surface);
  }

  /** Around the submission of a React commit; `parents` are the nodes whose children it edits. JavaScript thread. */
  struct CommitListener {
    LoomFunction<void(SurfaceId, const std::vector<Tag>& parents)> before;
    LoomFunction<void(jsi::Runtime&, SurfaceId)> after;
  };
  CommitListener commit;

  /** A scroll view of any instance moved. UI thread. */
  static bool scrollUsed() {
    return scrollUsers_.load(std::memory_order_relaxed) != 0;
  }
  static void scrolled(Tag scrollTag);
  static void addScrollListener(const void* owner, LoomFunction<void(Tag)> listener);
  static void removeScrollListener(const void* owner);

 private:
  void set(SurfaceListener& slot, std::atomic<bool>& used, SurfaceListener listener) {
    std::lock_guard lock(mutex_);
    slot = std::move(listener);
    used.store(slot != nullptr, std::memory_order_relaxed);
  }
  void notify(SurfaceListener& slot, std::atomic<bool>& used, SurfaceId surface) {
    if (!used.load(std::memory_order_relaxed)) {
      return;
    }
    SurfaceListener listener;
    {
      std::lock_guard lock(mutex_);
      listener = slot;
    }
    if (listener) {
      listener(surface);
    }
  }

  std::mutex mutex_;
  SurfaceListener mounted_;
  SurfaceListener computed_;
  std::atomic<bool> mountedUsed_{false};
  std::atomic<bool> computedUsed_{false};
  static std::atomic<int> scrollUsers_;
};

} // namespace facebook::react
#endif // LOOM_RENDERER
