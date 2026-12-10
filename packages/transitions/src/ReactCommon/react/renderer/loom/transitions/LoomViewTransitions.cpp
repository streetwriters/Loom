/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomViewTransitions.h"

#include <algorithm>
#include <atomic>

namespace facebook::react {

namespace {

std::mutex& lock() {
  static std::mutex mutex;
  return mutex;
}

LoomViewTransitions::Platform& platform() {
  static LoomViewTransitions::Platform value;
  return value;
}

/** Transitions begun and not yet ended, by surface. */
std::unordered_map<SurfaceId, std::shared_ptr<LoomViewTransitions::Pending>>& open() {
  static std::unordered_map<SurfaceId, std::shared_ptr<LoomViewTransitions::Pending>> value;
  return value;
}

/** Ended transitions whose batch has not mounted yet. */
std::unordered_map<SurfaceId, std::shared_ptr<LoomViewTransitions::Pending>>& waiting() {
  static std::unordered_map<SurfaceId, std::shared_ptr<LoomViewTransitions::Pending>> value;
  return value;
}

std::atomic<int> armedCount{0};

bool touches(const std::vector<LoomViewTransitions::Entry>& entries, const std::vector<Tag>& touched) {
  return std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
    return std::find(touched.begin(), touched.end(), entry.tag) != touched.end();
  });
}

} // namespace

void LoomViewTransitions::setPlatform(Platform value) {
  std::lock_guard guard(lock());
  platform() = std::move(value);
}

bool LoomViewTransitions::armed() {
  return armedCount.load(std::memory_order_relaxed) > 0;
}

void LoomViewTransitions::begin(SurfaceId surface, std::vector<Entry> old) {
  std::lock_guard guard(lock());
  if (!platform().capture) {
    return;
  }
  auto pending = std::make_shared<Pending>();
  pending->old = std::move(old);
  open()[surface] = pending;
  waiting().erase(surface);
  armedCount.store(1, std::memory_order_relaxed);
}

void LoomViewTransitions::end(SurfaceId surface, std::vector<Entry> next) {
  std::shared_ptr<Pending> run;
  Platform hooks;
  {
    std::lock_guard guard(lock());
    const auto found = open().find(surface);
    if (found == open().end()) {
      return;
    }
    auto pending = found->second;
    open().erase(found);
    pending->next = std::move(next);
    pending->ready = true;
    if (pending->mounted) {
      run = pending; // the batch mounted before the new names arrived: animate now
      hooks = platform();
    } else {
      waiting()[surface] = pending;
    }
    armedCount.store(open().empty() && waiting().empty() ? 0 : 1, std::memory_order_relaxed);
  }
  if (run != nullptr && hooks.animate) {
    hooks.animate(run);
  }
}

std::shared_ptr<LoomViewTransitions::Pending> LoomViewTransitions::beforeBatch(
    SurfaceId surface,
    const std::vector<Tag>& touched) {
  std::shared_ptr<Pending> pending;
  Platform hooks;
  {
    std::lock_guard guard(lock());
    auto& map = waiting().count(surface) != 0 ? waiting() : open();
    const auto found = map.find(surface);
    if (found == map.end() || found->second->captured != nullptr) {
      return nullptr;
    }
    // The transition's own batch touches one of its views; an earlier batch still in flight is left alone.
    const auto& candidate = found->second;
    const bool ours = (candidate->old.empty() && (!candidate->ready || candidate->next.empty())) ||
        touches(candidate->old, touched) || (candidate->ready && touches(candidate->next, touched));
    if (!ours) {
      return nullptr;
    }
    pending = candidate;
    hooks = platform();
  }
  pending->captured = hooks.capture ? hooks.capture(*pending) : nullptr;
  if (pending->captured == nullptr) {
    pending->captured = std::make_shared<int>(0);
  }
  return pending;
}

void LoomViewTransitions::afterBatch(const std::shared_ptr<Pending>& pending) {
  Platform hooks;
  {
    std::lock_guard guard(lock());
    if (!pending->ready) {
      pending->mounted = true; // `end` animates once the new names arrive
      return;
    }
    for (auto it = waiting().begin(); it != waiting().end(); ++it) {
      if (it->second == pending) {
        waiting().erase(it);
        break;
      }
    }
    armedCount.store(open().empty() && waiting().empty() ? 0 : 1, std::memory_order_relaxed);
    hooks = platform();
  }
  if (hooks.animate) {
    hooks.animate(pending);
  }
}

} // namespace facebook::react
