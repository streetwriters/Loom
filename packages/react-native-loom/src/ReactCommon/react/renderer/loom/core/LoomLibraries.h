/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// The registry behind react/loom/LoomApi.h: what libraries defined, and how a renderer runs it.

#include <react/renderer/loom/core/LoomFunction.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <react/loom/LoomApi.h>
#include <react/renderer/loom/props/LoomProps.h>

namespace facebook::react {

class LoomRenderer;

/** `LayoutAnimation`: React Native's own API, part of every build (transitions/LoomLayoutAnimationLibrary.cpp). */
void loomRegisterLayoutAnimation();

/** One surface's library state: what `NodeTree::surfaceState` holds, and the way back to its commit thread. */
struct LoomLibrarySurface : std::enable_shared_from_this<LoomLibrarySurface> {
  SurfaceId surface{0};
  LoomRenderer* renderer{nullptr};
  /** Queues work on the surface's commit thread, in order with its commits (the binding supplies it). */
  LoomFunction<void(LoomFunction<void()>)> submit;
  std::unordered_map<std::string, std::shared_ptr<void>> state;
  LoomRenderer* hookedRenderer{nullptr};
  bool started{false};
  /** Held while a library runs on this surface's tree, so a stop never tears the state down under it. */
  std::recursive_mutex mutex;
};

/** What the library props did to one node: the keys each prop emitted, and which emitted keys the node still owns. */
struct LoomNodeLibraries {
  struct Owner {
    LoomPropKey source;
    bool over;
  };
  std::unordered_map<LoomPropKey, Owner> owner;
  std::unordered_map<LoomPropKey, LoomProps> emitted;
};

/** What a commit changed, recorded by the renderer while a library asks for change sets. */
struct LoomCommitChanges {
  std::vector<Tag> created;
  std::vector<std::pair<Tag, std::vector<LoomPropKey>>> updated;
  std::vector<Tag> moved;
  /** Deleted nodes, with the component they were. */
  std::vector<std::pair<Tag, std::string>> deleted;
  bool empty() const {
    return created.empty() && updated.empty() && moved.empty() && deleted.empty();
  }
  void clear() {
    created.clear();
    updated.clear();
    moved.clear();
    deleted.clear();
  }
};

class LoomLibraries {
 public:
  /** One library prop, by key. */
  struct Prop {
    loom::internal::PropSpec spec;
    LoomPropKey key{0};
    bool appliesTo(const std::string& component, const std::string& host) const;
  };

  /** True once a library defined a prop: one relaxed load, so a renderer without libraries pays nothing more. */
  static bool active();
  static const Prop* find(LoomPropKey key);
  /** True when `props` has a key a library defines. */
  static bool touches(const LoomProps& props);

  static std::string define(loom::internal::Definitions&& definitions);
  /** Called when the first renderer starts: later definitions are refused, so every reader sees a settled table. */
  static void freeze();
  /** Runs the generated registration once (the binding calls it at install, before JavaScript runs). */
  static void registerInstalled();
  /** Forgets every definition (tests). */
  static void reset();

  /**
   * Applies `patch` to a node as a library sees it: runs the props' `onChange`, parses typed values, expands, and puts
   * what that produces (and the resets of what expansions stopped producing) in `add`, to be merged after the patch.
   */
  static bool extend(
      LoomNodeLibraries& state,
      SurfaceId surface,
      Tag tag,
      const std::string& component,
      const std::string& host,
      const LoomProps& nodeProps,
      const LoomProps& patch,
      const loom::Environment& env,
      LoomProps& add);
  /** Runs `onChange(value, null)` for each library prop a deleted node still carried. */
  static void nodeDeleted(SurfaceId surface, Tag tag, const std::string& component, const LoomProps& nodeProps);

  // ---- Channels and commits ----------------------------------------------------------------------------
  static int channelIndex(const std::string& name);
  static void deliver(int index, LoomLibrarySurface& surface, LoomRenderer& renderer, const loom::ChannelMessage& message);
  /** Delivers a commit's messages in order, then runs `MessagesDelivered`. */
  static void deliverAll(
      LoomLibrarySurface& surface,
      LoomRenderer& renderer,
      const std::vector<std::pair<int32_t, loom::ChannelMessage>>& messages);
  /** Records the renderer of a surface and hooks the phases libraries asked for. Cheap when there are none. */
  static void attach(LoomLibrarySurface& surface, LoomRenderer& renderer);
  /** The surface stopped: `SurfaceStopped`, then its state goes. */
  static void detach(LoomLibrarySurface& surface);
  static void withTree(LoomLibrarySurface& surface, LoomRenderer& renderer, const LoomFunction<void(loom::NodeTree&)>& work);
  /** True when a library asked for change sets (the renderer records them). */
  static bool wantsChanges();

  // ---- Components --------------------------------------------------------------------------------------
  static bool takesPropDiffs(const std::string& component);
  /** The persistence declared for `component`, or null. */
  static const loom::Persistence* persistence(const std::string& component);
  /** The custom layout of a node: by its component's traits, or by a `selectsLayout` key in its props. Null for none. */
  static const loom::LayoutFn* layoutOf(const std::string& component, const LoomProps& props);
  static bool anyLayouts();
  /** A key's value type, or null. */
  static const loom::ValueType* valueTypeOf(LoomPropKey key);
};

} // namespace facebook::react
