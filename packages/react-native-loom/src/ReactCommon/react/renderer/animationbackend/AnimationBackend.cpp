/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "AnimationBackend.h"
#include "AnimatedPropsRegistry.h"
#include "AnimationBackendCommitHook.h"
#include "LoomAnimatedProps.h"

#include <react/debug/react_native_assert.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/renderer/animationbackend/AnimatedPropsSerializer.h>
#include <react/renderer/graphics/Color.h>
#if LOOM_RENDERER
#include <react/renderer/loom/core/LoomSources.h>
#endif
#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace facebook::react {

#if LOOM_RENDERER
/** Loom's renderer (LoomFabricBridge.cpp): records one view's animated props. */
void loomRecordAnimationProps(Tag tag, LoomProps props, bool viewApplied);
/** Loom's renderer: writes one view's animated text to its first raw text child (a job: it is measured), or `prop` as its `text`. */
void loomRecordAnimatedText(Tag tag, std::string text, LoomValue prop);
/** Loom's renderer: writes a frame's paint to the views in one host call, and records it. */
void loomApplyPaintFrame(std::vector<std::pair<Tag, LoomProps>> frame);
/** Loom's renderer: folds the animation frame collected so far. */
void loomFlushAnimationFrames();

static LoomProps loomPropsOf(AnimatedProps& animatedProps) {
  return loomPropsFromAnimatedProps(animatedProps);
}

/**
 * Reanimated writes `<Animated.Text>{sharedValue}</Animated.Text>` as a `children` string, and a TextInput's animated
 * content as `text`. Fabric's clone puts it in the first raw text child; here it is the view's animated text. Returns
 * the value of `text`, which is an ordinary prop of a component that draws no text; null for `children`.
 */
static LoomValue loomTakeChildrenText(LoomProps& props, std::optional<std::string>& text) {
  for (const auto key : {LoomPropKeys::idOf("children"), LoomPropKeys::idOf("text")}) {
    const auto* value = props.get(key);
    if (value != nullptr && (value->isString() || value->isNumber())) {
      text = value->isString() ? value->getString() : value->toDynamic().asString();
      LoomValue prop = key == LoomPropKeys::idOf("text") ? *value : LoomValue();
      props.erase(key);
      return prop;
    }
  }
  return {};
}
#endif

static inline Props::Shared cloneProps(
    AnimatedProps& animatedProps,
    const ShadowNode& shadowNode) {
  if (!animatedProps.rawProps && animatedProps.props.empty()) {
    return ShadowNodeFragment::propsPlaceholder();
  }

  PropsParserContext propsParserContext{
      shadowNode.getSurfaceId(), *shadowNode.getContextContainer()};
  Props::Shared newProps;
  if (animatedProps.rawProps) {
    if (ReactNativeFeatureFlags::enableFabricCommitBranching()) {
      newProps = shadowNode.getComponentDescriptor().cloneProps(
          propsParserContext,
          shadowNode.getProps(),
          std::move(*animatedProps.rawProps));
    } else {
      newProps = shadowNode.getComponentDescriptor().cloneProps(
          propsParserContext,
          shadowNode.getProps(),
          RawProps(*animatedProps.rawProps));
    }
  } else {
    newProps = shadowNode.getComponentDescriptor().cloneProps(
        propsParserContext, shadowNode.getProps(), {});
  }

  auto viewProps = std::const_pointer_cast<BaseViewProps>(
      std::static_pointer_cast<const BaseViewProps>(newProps));
  for (auto& animatedProp : animatedProps.props) {
    cloneProp(*viewProps, *animatedProp);
  }
  return newProps;
}

// Combines two mutations of the same view from one frame.
static void mergeMutation(
    AnimationMutation& existing,
    AnimationMutation&& incoming) {
#if LOOM_RENDERER
  // Typed on both sides: no `folly::dynamic` round trip for the raw props.
  auto merged = loomPropsOf(existing.props);
  merged.merge(loomPropsOf(incoming.props));
  existing.props.loomProps = std::move(merged);
  if (incoming.props.text) {
    existing.props.text = std::move(incoming.props.text);
  }
  existing.hasLayoutUpdates |= incoming.hasLayoutUpdates;
#else
  auto& props = existing.props;
  for (auto& animatedProp : incoming.props.props) {
    props.props.push_back(std::move(animatedProp));
  }
  if (incoming.props.rawProps) {
    if (props.rawProps) {
      auto merged = props.rawProps->toDynamic();
      mergeAnimatedRawProps(merged, incoming.props.rawProps->toDynamic());
      props.rawProps = std::make_unique<RawProps>(std::move(merged));
    } else {
      props.rawProps = std::move(incoming.props.rawProps);
    }
  }
  props.loomProps.merge(incoming.props.loomProps);
  if (incoming.props.text) {
    props.text = std::move(incoming.props.text);
  }
  existing.hasLayoutUpdates |= incoming.hasLayoutUpdates;
#endif
}

AnimationBackend::AnimationBackend(
    std::shared_ptr<AnimationChoreographer> animationChoreographer,
    std::shared_ptr<UIManager> uiManager)
    : animatedPropsRegistry_(std::make_shared<AnimatedPropsRegistry>()),
      animationChoreographer_(std::move(animationChoreographer)),
      commitHook_(
          std::make_unique<AnimationBackendCommitHook>(
              *uiManager,
              animatedPropsRegistry_)),
      uiManager_(std::move(uiManager)) {
  react_native_assert(uiManager_.expired() == false);

  auto weakAnimatedPropsRegistry =
      std::weak_ptr<AnimatedPropsRegistry>(animatedPropsRegistry_);
  auto initializeSurfaceContext =
      [weakAnimatedPropsRegistry](const ShadowTree& shadowTree) {
        if (auto animatedPropsRegistry = weakAnimatedPropsRegistry.lock()) {
          animatedPropsRegistry->initializeSurface(shadowTree.getSurfaceId());
        }
      };

  if (auto lockedUIManager = uiManager_.lock()) {
    lockedUIManager->addOnSurfaceStartCallback(initializeSurfaceContext);
    lockedUIManager->getShadowTreeRegistry().enumerate(
        [&](const ShadowTree& shadowTree, bool& /*stop*/) {
          animatedPropsRegistry_->initializeSurface(shadowTree.getSurfaceId());
        });
  }
}

AnimationBackend::~AnimationBackend() = default;

void AnimationBackend::unpackMutations(
    AnimationMutations& mutations,
    std::unordered_map<SurfaceId, SurfaceUpdates>& surfaceUpdates,
    std::set<SurfaceId>& asyncFlushSurfaces) {
  for (auto& mutation : mutations.batch) {
#if LOOM_RENDERER
    // Loom applies by tag (tags are unique across surfaces) and has no shadow
    // tree, so a library driving Loom has no family to give: one group.
    auto& updates = surfaceUpdates[0];
#else
    auto& updates = surfaceUpdates[mutation.family->getSurfaceId()];
#endif
    const auto tag = mutation.tag;
    if (auto it = updates.find(tag); it != updates.end()) {
      mergeMutation(it->second, std::move(mutation));
    } else {
      updates.emplace(tag, std::move(mutation));
    }
  }

  asyncFlushSurfaces.merge(mutations.asyncFlushSurfaces);
}

void AnimationBackend::applySurfaceUpdates(
    std::unordered_map<SurfaceId, SurfaceUpdates>& surfaceUpdates,
    const std::set<SurfaceId>& asyncFlushSurfaces) {
#if LOOM_RENDERER
  // Loom has no shadow tree to commit layout props to. A view whose update is
  // paint only (opacity, transform, colours) is written by the platform in one
  // batched call for the whole frame (typed values, no per-view round trip),
  // and Loom's animation lane only records it. A view with layout props goes
  // to the lane, which lays it out and writes its paint keys to the view.
  // Animated text is measured: it goes to a job for the view's surface.
  {
    std::vector<std::pair<Tag, LoomProps>> paintFrame;
    for (auto& [surfaceId, updates] : surfaceUpdates) {
      for (auto& [tag, mutation] : updates) {
        auto props = loomPropsOf(mutation.props);
        auto textProp = loomTakeChildrenText(props, mutation.props.text);
        if (mutation.props.text) {
          loomRecordAnimatedText(tag, std::move(*mutation.props.text), std::move(textProp));
        }
        if (props.empty()) {
          continue;
        }
        if (mutation.hasLayoutUpdates) {
          loomRecordAnimationProps(tag, std::move(props), /*viewApplied=*/false);
        } else {
          // Written to the views in one host call, then kept in the paint ledger (no per-frame fold).
          paintFrame.emplace_back(tag, std::move(props));
        }
      }
    }
    if (!paintFrame.empty()) {
      loomApplyPaintFrame(std::move(paintFrame));
    }
  }
#if LOOM_RENDERER
  loomFlushAnimationFrames();
#endif
  (void)asyncFlushSurfaces;
  return;
#endif
  for (auto& [surfaceId, updates] : surfaceUpdates) {
    SurfaceUpdates layoutUpdates;
    std::unordered_map<Tag, AnimatedProps> directProps;
    for (auto& [tag, mutation] : updates) {
      if (mutation.hasLayoutUpdates || mutation.props.text) {
        layoutUpdates.emplace(tag, std::move(mutation));
      } else {
        directProps.emplace(tag, std::move(mutation.props));
      }
    }
    if (!layoutUpdates.empty()) {
      // A platform may re-apply a view's earlier direct writes when mounting
      // it, so committed views are written directly too. A mutation that only
      // carries text has nothing to write directly.
      if (auto uiManager = uiManager_.lock()) {
        for (const auto& [tag, mutation] : layoutUpdates) {
          auto props = animationbackend::packAnimatedProps(mutation.props);
          if (!props.empty()) {
            uiManager->synchronouslyUpdateViewOnUIThread(tag, props);
          }
        }
      }
      commitUpdates(surfaceId, layoutUpdates);
    }
    if (!directProps.empty()) {
      synchronouslyUpdateProps(directProps);
    }
  }

  requestAsyncFlushForSurfaces(asyncFlushSurfaces);
}

void AnimationBackend::applyMutations(std::vector<AnimationMutations> batches) {
#if !LOOM_RENDERER
  // The registry only feeds the commit hook, which re-applies animated props to
  // React's shadow-tree commits. Loom has none: its renderer keeps the values.
  animatedPropsRegistry_->update(batches);
#endif
#if LOOM_RENDERER
  // One producer this frame (the common case: C++ Animated, or Reanimated): its mutations name each
  // view once, so they go to the lane as they are, with no per-frame maps.
  size_t producers = 0;
  for (const auto& mutations : batches) {
    producers += mutations.batch.empty() ? 0 : 1;
  }
  if (producers <= 1) {
    std::vector<std::pair<Tag, LoomProps>> paintFrame;
    for (auto& mutations : batches) {
      paintFrame.reserve(mutations.batch.size());
      for (auto& mutation : mutations.batch) {
        auto props = loomPropsOf(mutation.props);
        auto textProp = loomTakeChildrenText(props, mutation.props.text);
        if (mutation.props.text) {
          loomRecordAnimatedText(mutation.tag, std::move(*mutation.props.text), std::move(textProp));
        }
        if (props.empty()) {
          continue;
        }
        if (mutation.hasLayoutUpdates) {
          loomRecordAnimationProps(mutation.tag, std::move(props), /*viewApplied=*/false);
        } else {
          paintFrame.emplace_back(mutation.tag, std::move(props));
        }
      }
    }
    if (!paintFrame.empty()) {
      loomApplyPaintFrame(std::move(paintFrame));
    }
    loomFlushAnimationFrames();
    return;
  }
#endif
  std::unordered_map<SurfaceId, SurfaceUpdates> surfaceUpdates;
  std::set<SurfaceId> asyncFlushSurfaces;
  for (auto& mutations : batches) {
    unpackMutations(mutations, surfaceUpdates, asyncFlushSurfaces);
  }
  applySurfaceUpdates(surfaceUpdates, asyncFlushSurfaces);
}

void AnimationBackend::onAnimationFrame(AnimationTimestamp timestamp) {
  // One scratch vector per thread keeps its capacity across frames; a nested frame copies its own.
  thread_local std::vector<CallbackWithId> scratch;
  thread_local bool inFrame = false;
  std::vector<CallbackWithId> nested;
  const bool reuse = !inFrame;
  auto& callbacksCopy = reuse ? scratch : nested;
  {
    std::lock_guard lock(mutex_);
    callbacksCopy.assign(callbacks.begin(), callbacks.end());
  }
  inFrame = true;
  struct FrameEnd {
    std::vector<CallbackWithId>& callbacks;
    bool reuse;
    ~FrameEnd() {
      callbacks.clear();
      if (reuse) {
        inFrame = false;
      }
    }
  } frameEnd{callbacksCopy, reuse};

#if LOOM_RENDERER
  // Shared values that Loom's native values follow: written once each frame, after the animated styles.
  const LoomSources::Batch sources;
#endif
  // Sized up front rather than grown: MSVC's std::set move isn't noexcept, so
  // growing a vector of AnimationMutations would try to copy move-only props.
  std::vector<AnimationMutations> batches(callbacksCopy.size());
  std::transform(
      callbacksCopy.begin(),
      callbacksCopy.end(),
      batches.begin(),
      [timestamp](const CallbackWithId& callbackWithId) {
        return callbackWithId.callback(timestamp);
      });
  applyMutations(std::move(batches));
}

CallbackId AnimationBackend::start(const Callback& callback) {
  std::lock_guard lock(mutex_);

  auto callbackId = nextCallbackId_++;
  callbacks.push_back({.callbackId = callbackId, .callback = callback});
  if (!isRenderCallbackStarted_) {
    animationChoreographer_->resume();
    isRenderCallbackStarted_ = true;
  }

  return callbackId;
}

void AnimationBackend::stop(CallbackId callbackId) {
  std::lock_guard lock(mutex_);

  auto it = std::find_if(callbacks.begin(), callbacks.end(), [&](auto& c) {
    return c.callbackId == callbackId;
  });
  if (it == callbacks.end()) {
    return;
  }

  callbacks.erase(it);
  if (isRenderCallbackStarted_ && callbacks.empty()) {
    animationChoreographer_->pause();
    isRenderCallbackStarted_ = false;
  }
}

void AnimationBackend::trigger() {
  onAnimationFrame(std::chrono::steady_clock::now().time_since_epoch());
}

void AnimationBackend::pushAnimationMutations(const Callback& callback) {
  auto timestamp = animationChoreographer_->now();
  std::vector<AnimationMutations> batches(1);
  batches[0] = callback(timestamp);
  applyMutations(std::move(batches));
}

void AnimationBackend::commitUpdates(
    SurfaceId surfaceId,
    SurfaceUpdates& surfaceUpdates) {
  auto uiManager = uiManager_.lock();
  if (!uiManager) {
    return;
  }

  std::unordered_set<std::shared_ptr<const ShadowNodeFamily>> surfaceFamilies;
  for (const auto& [tag, mutation] : surfaceUpdates) {
    surfaceFamilies.insert(mutation.family);
  }

  uiManager->getShadowTreeRegistry().visit(
      surfaceId,
      [&surfaceFamilies, &surfaceUpdates](const ShadowTree& shadowTree) {
        shadowTree.commit(
            [&surfaceFamilies,
             &surfaceUpdates](const RootShadowNode& oldRootShadowNode) {
              return std::static_pointer_cast<RootShadowNode>(
                  oldRootShadowNode.cloneMultiple(
                      surfaceFamilies,
                      [&surfaceFamilies, &surfaceUpdates](
                          const ShadowNode& shadowNode,
                          const ShadowNodeFragment& fragment) {
                        auto newProps = ShadowNodeFragment::propsPlaceholder();
                        auto children = fragment.children;
                        if (surfaceFamilies.contains(
                                shadowNode.getFamilyShared())) {
                          auto& animatedProps =
                              surfaceUpdates.at(shadowNode.getTag()).props;
                          newProps = cloneProps(animatedProps, shadowNode);
                          if (animatedProps.text) {
                            children = childrenWithText(
                                shadowNode, fragment, *animatedProps.text);
                          }
                        }
                        return shadowNode.clone(
                            {.props = newProps,
                             .children = children,
                             .state = shadowNode.getState()});
                      }));
            },
            {.mountSynchronously = true});
      });
}

void AnimationBackend::synchronouslyUpdateProps(
    const std::unordered_map<Tag, AnimatedProps>& updates) {
  if (ReactNativeFeatureFlags::optimizedAnimatedPropUpdates()) {
    if (auto uiManager = uiManager_.lock()) {
      uiManager->synchronouslyUpdateAnimatedProps(updates);
    }
    return;
  }
  for (auto& [tag, animatedProps] : updates) {
    // TODO: We shouldn't repack it into dynamic, but for that a rewrite
    // of synchronouslyUpdateViewOnUIThread is needed
    auto dyn = animationbackend::packAnimatedProps(animatedProps);
    if (auto uiManager = uiManager_.lock()) {
      uiManager->synchronouslyUpdateViewOnUIThread(tag, dyn);
    }
  }
}

void AnimationBackend::requestAsyncFlushForSurfaces(
    const std::set<SurfaceId>& surfaces) {
  react_native_assert(
      jsInvoker_ != nullptr ||
      surfaces.empty() && "jsInvoker_ was not provided");
  std::weak_ptr<AnimatedPropsRegistry> weakAnimatedPropsRegistry =
      animatedPropsRegistry_;
  for (const auto& surfaceId : surfaces) {
    // perform an empty commit on the js thread, to force the commit hook to
    // push updated shadow nodes to react through RSNRU
    jsInvoker_->invokeAsync(
        [weakUIManager = uiManager_, surfaceId, weakAnimatedPropsRegistry]() {
          auto uiManager = weakUIManager.lock();
          if (!uiManager) {
            return;
          }
          uiManager->getShadowTreeRegistry().visit(
              surfaceId,
              [weakAnimatedPropsRegistry](const ShadowTree& shadowTree) {
                auto result = shadowTree.commit(
                    [weakAnimatedPropsRegistry](
                        const RootShadowNode& oldRootShadowNode) {
                      return std::static_pointer_cast<RootShadowNode>(
                          oldRootShadowNode.ShadowNode::clone({}));
                    },
                    {.source = ShadowTreeCommitSource::AnimationEndSync});
                // To clear the registry, the updates neeed to be propagated to
                // React with RSNRU. Without
                // updateRuntimeShadowNodeReferencesOnCommitThread this won't
                // happen if we do any commits on the main thread, since the
                // runtimeShadowNodeReference_ is not propagated to nodes cloned
                // outside of the JS thread. So when the flag is disabled we
                // keep the updates in the registry and we will reapply them in
                // a commit hook triggered by a rerender.
                if (result == ShadowTree::CommitStatus::Succeeded &&
                    ReactNativeFeatureFlags::
                        updateRuntimeShadowNodeReferencesOnCommitThread()) {
                  if (auto animatedPropsRegistry =
                          weakAnimatedPropsRegistry.lock()) {
                    animatedPropsRegistry->clear(shadowTree.getSurfaceId());
                  }
                }
              });
        });
  }
}

void AnimationBackend::clearRegistry(SurfaceId surfaceId) {
  animatedPropsRegistry_->clear(surfaceId);
}

void AnimationBackend::clearRegistryOnSurfaceStop(SurfaceId surfaceId) {
  animatedPropsRegistry_->clearOnSurfaceStop(surfaceId);
}

void AnimationBackend::registerJSInvoker(
    std::shared_ptr<CallInvoker> jsInvoker) {
  if (!jsInvoker_) {
    jsInvoker_ = jsInvoker;
  }
}

} // namespace facebook::react
