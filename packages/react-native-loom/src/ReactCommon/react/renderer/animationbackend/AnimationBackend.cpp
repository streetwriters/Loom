/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "AnimationBackend.h"
#include "AnimatedPropsRegistry.h"
#include "LoomAnimatedProps.h"

#include <react/debug/react_native_assert.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/renderer/animationbackend/AnimatedPropsSerializer.h>
#include <react/renderer/graphics/Color.h>
#if LOOM_RENDERER
#include <react/renderer/loom/core/LoomSources.h>
#endif
#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace facebook::react {

#if LOOM_RENDERER
/** Loom's renderer (LoomFabricBridge.cpp): records one view's animated props. */
void loomRecordAnimationProps(Tag tag, LoomProps props, bool viewApplied);
/** Loom's renderer: writes a frame's paint to the views in one host call, and records it. */
void loomApplyPaintFrame(std::vector<std::pair<Tag, LoomProps>> frame);
/** Loom's renderer: folds the animation frame collected so far. */
void loomFlushAnimationFrames();
/** Loom's renderer: writes one view's animated text to its first raw text child (a job: it is measured), or `prop` as its `text`. */
void loomRecordAnimatedText(Tag tag, std::string text, LoomValue prop);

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

static LoomProps loomPropsOf(AnimatedProps& animatedProps) {
  return loomPropsFromAnimatedProps(animatedProps);
}
#endif

static inline Props::Shared cloneProps(
    AnimatedProps& animatedProps,
    const ShadowNode& shadowNode) {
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

AnimationBackend::AnimationBackend(
    std::shared_ptr<AnimationChoreographer> animationChoreographer,
    std::shared_ptr<UIManager> uiManager)
    : animatedPropsRegistry_(std::make_shared<AnimatedPropsRegistry>()),
      animationChoreographer_(std::move(animationChoreographer)),
      commitHook_(*uiManager, animatedPropsRegistry_),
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

void AnimationBackend::unpackMutations(
    AnimationMutations& mutations,
    std::unordered_map<SurfaceId, SurfaceUpdates>& surfaceUpdates,
    std::set<SurfaceId>& asyncFlushSurfaces) {
  for (auto& mutation : mutations.batch) {
    const auto family = mutation.family;
#if LOOM_RENDERER
    // Loom applies by tag and has no shadow tree, so a library driving Loom may have no family to give: it goes to
    // surface 0. Mutations of one view in one frame merge, typed on both sides.
    auto& [families, updates, hasLayoutUpdates] =
        surfaceUpdates[family != nullptr ? family->getSurfaceId() : 0];
    hasLayoutUpdates |= mutation.hasLayoutUpdates;
    if (family != nullptr) {
      families.insert(family);
    }
    if (auto it = updates.find(mutation.tag); it != updates.end()) {
      auto merged = loomPropsOf(it->second);
      merged.merge(loomPropsOf(mutation.props));
      it->second.loomProps = std::move(merged);
      if (mutation.props.text) {
        it->second.text = std::move(mutation.props.text);
      }
    } else {
      updates.emplace(mutation.tag, std::move(mutation.props));
    }
#else
    react_native_assert(family != nullptr);

    auto& [families, updates, hasLayoutUpdates] =
        surfaceUpdates[family->getSurfaceId()];
    hasLayoutUpdates |= mutation.hasLayoutUpdates;
    families.insert(family);
    updates[mutation.tag] = std::move(mutation.props);
#endif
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
  // React Native 0.88 tracks layout updates per surface, not per view, so a
  // surface with any layout update sends all of its views to the lane.
  // Loom skips the props registry: it only feeds the commit hook, which
  // re-applies animated props to React's shadow-tree commits, and Loom's
  // renderer keeps the values itself.
  {
    std::vector<std::pair<Tag, LoomProps>> paintFrame;
    for (auto& [surfaceId, updates] : surfaceUpdates) {
      for (auto& [tag, animatedProps] : updates.propsMap) {
        auto props = loomPropsOf(animatedProps);
        auto textProp = loomTakeChildrenText(props, animatedProps.text);
        if (animatedProps.text) {
          loomRecordAnimatedText(tag, std::move(*animatedProps.text), std::move(textProp));
        }
        if (props.empty()) {
          continue;
        }
        if (updates.hasLayoutUpdates) {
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
  loomFlushAnimationFrames();
  (void)asyncFlushSurfaces;
  return;
#endif
  animatedPropsRegistry_->update(surfaceUpdates);

  for (auto& [surfaceId, updates] : surfaceUpdates) {
    if (updates.hasLayoutUpdates) {
      commitUpdates(surfaceId, updates);
    } else {
      synchronouslyUpdateProps(updates.propsMap);
    }
  }

  requestAsyncFlushForSurfaces(asyncFlushSurfaces);
}

void AnimationBackend::applyMutations(AnimationMutations mutations) {
#if LOOM_RENDERER
  // One producer (C++ Animated, or Reanimated): its mutations name each view once, so they go to
  // the lane as they are, with no per-frame maps.
  {
    std::vector<std::pair<Tag, LoomProps>> paintFrame;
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
    if (!paintFrame.empty()) {
      loomApplyPaintFrame(std::move(paintFrame));
    }
    loomFlushAnimationFrames();
    return;
  }
#endif
  std::unordered_map<SurfaceId, SurfaceUpdates> surfaceUpdates;
  std::set<SurfaceId> asyncFlushSurfaces;
  unpackMutations(mutations, surfaceUpdates, asyncFlushSurfaces);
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
  // The common case, one producer: straight to the lane (applyMutations), with no per-frame maps.
  if (callbacksCopy.size() == 1) {
    applyMutations(callbacksCopy.front().callback(timestamp));
    return;
  }
#endif

  std::unordered_map<SurfaceId, SurfaceUpdates> surfaceUpdates;
  std::set<SurfaceId> asyncFlushSurfaces;
  for (auto& callbackWithId : callbacksCopy) {
    auto mutations = callbackWithId.callback(timestamp);
    unpackMutations(mutations, surfaceUpdates, asyncFlushSurfaces);
  }
  applySurfaceUpdates(surfaceUpdates, asyncFlushSurfaces);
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
  auto mutations = callback(timestamp);
  applyMutations(std::move(mutations));
}

void AnimationBackend::commitUpdates(
    SurfaceId surfaceId,
    SurfaceUpdates& surfaceUpdates) {
  auto uiManager = uiManager_.lock();
  if (!uiManager) {
    return;
  }

  auto& surfaceFamilies = surfaceUpdates.families;
  auto& updates = surfaceUpdates.propsMap;

  uiManager->getShadowTreeRegistry().visit(
      surfaceId, [&surfaceFamilies, &updates](const ShadowTree& shadowTree) {
        shadowTree.commit(
            [&surfaceFamilies,
             &updates](const RootShadowNode& oldRootShadowNode) {
              return std::static_pointer_cast<RootShadowNode>(
                  oldRootShadowNode.cloneMultiple(
                      surfaceFamilies,
                      [&surfaceFamilies, &updates](
                          const ShadowNode& shadowNode,
                          const ShadowNodeFragment& fragment) {
                        auto newProps = ShadowNodeFragment::propsPlaceholder();
                        if (surfaceFamilies.contains(
                                shadowNode.getFamilyShared())) {
                          auto& animatedProps = updates.at(shadowNode.getTag());
                          newProps = cloneProps(animatedProps, shadowNode);
                        }
                        return shadowNode.clone(
                            {.props = newProps,
                             .children = fragment.children,
                             .state = shadowNode.getState()});
                      }));
            },
            {.mountSynchronously = true});
      });
}

void AnimationBackend::synchronouslyUpdateProps(
    const std::unordered_map<Tag, AnimatedProps>& updates) {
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
