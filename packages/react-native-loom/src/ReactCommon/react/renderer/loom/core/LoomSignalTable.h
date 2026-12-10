/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// Only the Loom renderer build (LOOM_RENDERER) compiles this header; without it Fabric is untouched.
#if LOOM_RENDERER

#include <react/renderer/loom/props/LoomProps.h>
#include <react/renderer/core/ReactPrimitives.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace facebook::react {

/**
 * The native signal table: host prop paths that a JS signal owns. `bind` names the (tag, key)
 * paths of one signal, `set` stores its current value and marks those paths pending, and
 * `takePending` turns the pending values into one props patch per tag - the same shape
 * `tryCommitPaintOnlyProps` takes, so an update needs no JS to native commit.
 *
 * Owned by one LoomRenderer and touched only where the renderer is (the worker's job or the UI
 * thread when JS is there). With no bindings every call is a hash lookup that finds nothing.
 */
class LoomSignalTable {
 public:
  using Patch = std::pair<Tag, LoomProps>;

  /** Binds `key` of `tag` to `signalId`; idempotent. Rebinding a key replaces its signal. */
  void bind(Tag tag, std::string key, uint32_t signalId);
  /** Drops every binding of `tag` (its node was deleted). */
  void unbindTag(Tag tag);
  /** Stores the value and marks every path bound to `signalId` pending. */
  void set(uint32_t signalId, LoomValue value);
  /**
   * One `{key: value}` patch per bound tag, last write wins per (tag, key); empties the pending
   * set. Empty when nothing changed.
   */
  std::vector<Patch> takePending();
  /**
   * The keys of the paint-only lane (`isConservativePaintOnlyPatch`), also handed to JS as
   * `nativeFabricUIManager.loomSignalKeys`. A signal may own any prop: a paint key takes the
   * paint-only lane, every other key a native props patch and commit.
   */
  static const std::unordered_set<std::string>& paintKeys();

 private:
  struct Binding {
    Tag tag{0};
    LoomPropKey key{0};
  };

  /** Where a tag's binding sits in its signal's list, so neither side needs a scan of the other. */
  struct Ref {
    uint32_t signal{0};
    LoomPropKey key{0};
    uint32_t index{0};
  };

  /** The tag's reference to (tag, key), or nullptr. */
  const Ref* refOf(Tag tag, LoomPropKey key) const;
  /** Removes bindings of `signalId` at `index` (swap with the last), keeping the moved one's reference right. */
  void removeAt(uint32_t signalId, uint32_t index);

  std::unordered_map<uint32_t, std::vector<Binding>> bySignal_;
  std::unordered_map<Tag, std::vector<Ref>> byTag_;
  std::unordered_map<uint32_t, LoomValue> values_;
  /** Signals awaiting `takePending`, in first-write order and without duplicates. */
  std::vector<uint32_t> pending_;
  std::unordered_set<uint32_t> pendingSet_;
};

} // namespace facebook::react

#endif // LOOM_RENDERER
