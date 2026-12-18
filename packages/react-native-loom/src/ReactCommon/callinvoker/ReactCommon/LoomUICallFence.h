/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <atomic>
#include <functional>

namespace facebook::react {

/**
 * Loom: called on the JavaScript thread right before a native module call is dispatched. The
 * renderer queues the mount of every commit JavaScript made before the call ahead of it, so the call never runs
 * before those commits are mounted, as under Fabric, which mounts in the commit itself (an effect that sets up the
 * keyboard on the main queue ran ahead of the first screen's mount). Null until a Loom renderer installs it.
 *
 * With \p dispatch (an asynchronous call's hand-off to its method queue), a call made while those commits still
 * compute is not waited for: the fence keeps \p dispatch and runs it, in call order, once their mount is queued, and
 * returns true. It returns false when the caller dispatches now. Without \p dispatch it blocks until then.
 */
inline std::atomic<bool (*)(std::function<void()>* dispatch)>& loomUICallFence() noexcept {
  static std::atomic<bool (*)(std::function<void()>*)> fence{nullptr};
  return fence;
}

} // namespace facebook::react
