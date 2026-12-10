/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <react/renderer/core/ReactPrimitives.h>

#include <array>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace facebook::react {

/**
 * `<ViewTransition>`: React names the host views of a transition's boundaries before the commit (old) and after it
 * (new). The platform snapshots the old views right before the commit's batch mounts and animates once it has
 * mounted: a name on both sides moves from the old frame to the new one, a new name fades in, an old name fades out.
 */
class LoomViewTransitions {
 public:
  struct Entry {
    std::string name;
    Tag tag{0};
    std::string className;
    /** The class's timing (`registerViewTransitionClass`); 250 ms 'ease' without one. */
    double duration{0.25};
    double delay{0};
    std::array<double, 4> easing{0.25, 0.1, 0.25, 1.0};
  };

  struct Pending {
    std::vector<Entry> old;
    std::vector<Entry> next;
    bool ready{false};
    bool mounted{false};
    /** What the platform captured before the batch (snapshots, frames). */
    std::shared_ptr<void> captured;
  };

  struct Platform {
    /** UI thread, before the batch mounts. */
    std::function<std::shared_ptr<void>(const Pending&)> capture;
    /** Any thread: the platform hops to the UI thread when it must. */
    std::function<void(std::shared_ptr<Pending>)> animate;
  };

  static void setPlatform(Platform platform);
  /** True while a transition waits for its batch: otherwise a batch pays one relaxed load. */
  static bool armed();

  // JavaScript.
  static void begin(SurfaceId surface, std::vector<Entry> old);
  static void end(SurfaceId surface, std::vector<Entry> next);

  // UI thread, around a batch of `surface`. `touched` are the tags the batch creates, deletes or lays out.
  static std::shared_ptr<Pending> beforeBatch(SurfaceId surface, const std::vector<Tag>& touched);
  static void afterBatch(const std::shared_ptr<Pending>& pending);
};

} // namespace facebook::react
