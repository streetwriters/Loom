/* Loom adapter for react-native-reanimated. See ../README.md. */

#pragma once

#if !defined(LOOM_REANIMATED_GE_4_9)

#include <reanimated/LayoutAnimations/LayoutAnimationsProxyCommon.h>

#else

#include <reanimated/LayoutAnimations/LayoutAnimationsProxy.h>

namespace reanimated::loom {

/**
 * Reanimated's layout-animation bookkeeping without its light tree. From 4.9.0 both are one class with private state and
 * no virtual methods; this one gives a subclass the state and the methods it needs, and the virtual methods the
 * adapter's `LayoutAnimationsProxyRegistry.cpp` calls. The light tree stays empty: nothing calls `initializeLightTree`.
 */
class LayoutAnimationsProxyCommon : public LayoutAnimationsProxy {
 public:
  LayoutAnimationsProxyCommon(SurfaceId surfaceId, const LayoutAnimationsProxyDependencies &dependencies);

  virtual void startSurface(
      const ShadowTree &shadowTree,
      std::weak_ptr<const MountingOverrideDelegate> mountingOverrideDelegate) = 0;
  virtual void surfaceDidUnmount();
  virtual std::optional<SurfaceId> endLayoutAnimation(int tag, bool shouldRemove) const = 0;
  virtual std::optional<SurfaceId>
  onTransitionProgress(int tag, double progress, bool isClosing, bool isGoingForward) = 0;
  virtual std::optional<SurfaceId> onGestureCancel(int tag) = 0;

 protected:
  void transferConfigFromNativeID(const std::string &nativeId, int tag) const;
  void enqueueLayoutAnimation(ManagedLayoutAnimationStart start) const;
  void enqueueLayoutAnimation(ProgressLayoutAnimationStart start) const;
  void flushLayoutAnimationOperations(std::unique_lock<std::recursive_mutex> &lock) const;
  void cancelLayoutAnimation(Tag tag) const;
  bool hasPendingLayoutAnimation(Tag tag) const;
  void updateLayoutAnimationTarget(
      Tag tag,
      const ShadowView &finalView,
      const Props::Shared &frameProps,
      const std::shared_ptr<Serializable> &config) const;

  const SurfaceId surfaceId_;
  const std::shared_ptr<LayoutAnimationsManager> layoutAnimationsManager_;
  const std::shared_ptr<const ContextContainer> contextContainer_;
  const SharedComponentDescriptorRegistry componentDescriptorRegistry_;
  jsi::Runtime &uiRuntime_;

  // The base class's own.
  std::recursive_mutex &mutex;
  std::unordered_map<Tag, UpdateValues> &updateMap_;
  Rect &window_;
  std::unordered_map<Tag, LayoutAnimation> &layoutAnimations_;
  std::unordered_map<Tag, CompletedLayoutAnimation> &completedAnimations_;
};

} // namespace reanimated::loom

#endif
