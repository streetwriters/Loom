/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <unordered_map>
#include <utility>
#include <vector>

#include "../core/LoomRenderer.h"
#include "../core/LoomExtensions.h"
#include "LoomCommitFormat.h"

#if LOOM_RENDERER
namespace facebook::react::loom_commit {

/**
 * What the apply step keeps for one surface between commits. Touched only by
 * the thread that applies commits (the worker, or the JS thread for an inline
 * commit), one commit at a time.
 */
struct SurfaceState {
  /**
   * The flattened style React last committed to each node, never changed by
   * `setNativeProps`, Native Animated or Reanimated. A commit's style is
   * compared against this, so a re-render with an equal style applies nothing
   * and leaves an imperative or animated value in place. Entries hold the
   * converted raw value (before any native processing).
   */
  std::unordered_map<Tag, std::vector<Entry>> styleBaseline;
  // Scratch for the style merge: per key ID, the position in the merged list.
  std::vector<uint32_t> mergedSlot;
  std::vector<uint32_t> mergedStamp;
  std::vector<uint32_t> baselineSlot;
  std::vector<uint32_t> baselineStamp;
  uint32_t stamp{0};
  /** The surface's extension state and its way back to the commit thread (created by the binding). */
  std::shared_ptr<LoomExtensionSurface> extensions;
};

struct ApplyResult {
  /** The tags this commit created, with the identity each was given. */
  std::vector<std::pair<Tag, uint64_t>> created;
  /** An op was skipped or the commit failed; the first reason, for the log. */
  std::string firstProblem;
  uint32_t skippedOps{0};
};

/** Applies one decoded commit to the renderer: creates, props, child edits, hide, text, then the commit. */
void applyCommit(
    LoomRenderer& renderer,
    SurfaceState& state,
    Commit& commit,
    ApplyResult& result,
    Stats* stats);

/** Forgets the style baselines of nodes the renderer dropped. */
void forgetNodes(SurfaceState& state, const std::vector<Tag>& tags);

} // namespace facebook::react::loom_commit
#endif // LOOM_RENDERER
