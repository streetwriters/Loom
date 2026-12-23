/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <react/renderer/loom/mounting/LoomLayoutAnimations.h>
#include <react/renderer/loom/mounting/LoomMountBatch.h>

#include <react/renderer/loom/core/LoomFunction.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace facebook::react {

/** What a hook can do to the views of the app instance it runs for. Valid for as long as the instance lives. */
struct LoomMountHost {
  /** Mounts `batch` on the UI thread, as a batch of the renderer's own. */
  LoomFunction<void(SurfaceId, LoomMountBatch)> applyBatch;
  /** Writes props straight to views, bypassing the renderer's commit. */
  LoomFunction<void(const std::vector<std::pair<Tag, LoomProps>>&)> applyViewProps;
  /** Writes a text node's props natively (a relayout of its text); false when the node is gone. */
  LoomFunction<bool(SurfaceId, Tag, LoomProps)> applyTextProps;
  LoomFunction<bool(SurfaceId)> isSurfaceActive;

  /** One object a hook keeps for this instance, made by `make` on first use. */
  template <typename T>
  std::shared_ptr<T> slot(const std::string& name, const LoomFunction<std::shared_ptr<T>()>& make) {
    std::lock_guard lock(slotsMutex_);
    auto& entry = slots_[name];
    if (entry == nullptr) {
      entry = make();
    }
    return std::static_pointer_cast<T>(entry);
  }

 private:
  std::mutex slotsMutex_;
  std::unordered_map<std::string, std::shared_ptr<void>> slots_;
};

/**
 * Hooks into the mounting of a batch, for the feature packages that animate or rewrite it. Registered once from a
 * package's `loomRegister...` before the first instance starts. With none registered a batch pays one relaxed load.
 */
class LoomMountHooks {
 public:
  struct Hooks {
    /**
     * Sees each batch before the platform applies it (where the renderer commits) and may rewrite it. The value it
     * returns is passed to `after` once the batch has mounted. `geometry` is null when the surface has no renderer.
     */
    LoomFunction<std::shared_ptr<void>(LoomMountHost&, SurfaceId, LoomMountBatch&, const LoomLayoutAnimationGeometry*)>
        before;
    LoomFunction<void(const std::shared_ptr<void>&)> after;
    /**
     * Sees a paragraph's props patch before it commits: returns the patch to commit instead (a color that animates
     * commits the color on screen), or nothing to commit it as is.
     */
    LoomFunction<std::optional<LoomProps>(LoomMountHost&, SurfaceId, Tag, const LoomProps& current, const LoomProps& patch)>
        rewriteTextProps;
  };

  static void add(Hooks hooks);
  static bool active();
  static bool rewritesText();
  static const std::vector<Hooks>& all();
  /** Forgets every hook (tests). */
  static void reset();

  /** Makes the next commit of every instance synchronous. Any thread. */
  static void syncNextCommit();
};

} // namespace facebook::react
