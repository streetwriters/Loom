/* Loom adapter for react-native-reanimated. See ../README.md. */

#include "LoomLayoutAnimationsBase.h"

#if defined(LOOM_REANIMATED_GE_4_9)

namespace reanimated::loom {

namespace {

// Names a private member of LayoutAnimationsProxy: access is not checked in the arguments of an explicit instantiation.
template <typename Name, typename Name::Type Member>
struct Expose {
  friend typename Name::Type member(Name) {
    return Member;
  }
};

#define LOOM_EXPOSE(Name, MemberName, ...)              \
  struct Name {                                         \
    using Type = __VA_ARGS__;                           \
    friend Type member(Name);                           \
  };                                                    \
  template struct Expose<Name, &LayoutAnimationsProxy::MemberName>

using Proxy = LayoutAnimationsProxy;

LOOM_EXPOSE(Mutex, mutex, std::recursive_mutex Proxy::*);
LOOM_EXPOSE(UpdateMap, updateMap_, std::unordered_map<Tag, UpdateValues> Proxy::*);
LOOM_EXPOSE(Window, window_, Rect Proxy::*);
LOOM_EXPOSE(Animations, layoutAnimations_, std::unordered_map<Tag, LayoutAnimation> Proxy::*);
LOOM_EXPOSE(Completed, completedAnimations_, std::unordered_map<Tag, CompletedLayoutAnimation> Proxy::*);

LOOM_EXPOSE(Transfer, transferConfigFromNativeID, void (Proxy::*)(const std::string &, int) const);
LOOM_EXPOSE(EnqueueManaged, enqueueLayoutAnimation, void (Proxy::*)(ManagedLayoutAnimationStart) const);
LOOM_EXPOSE(EnqueueProgress, enqueueLayoutAnimation, void (Proxy::*)(ProgressLayoutAnimationStart) const);
LOOM_EXPOSE(
    Flush,
    flushLayoutAnimationOperations,
    void (Proxy::*)(std::unique_lock<std::recursive_mutex> &) const);
LOOM_EXPOSE(Cancel, cancelLayoutAnimation, void (Proxy::*)(Tag) const);
LOOM_EXPOSE(HasPending, hasPendingLayoutAnimation, bool (Proxy::*)(Tag) const);
LOOM_EXPOSE(
    UpdateTarget,
    updateLayoutAnimationTarget,
    void (Proxy::*)(
        Tag,
        const ShadowView &,
        const Props::Shared &,
        const std::shared_ptr<Serializable> &,
        std::optional<ContentOpacityRange>,
        std::optional<AncestorClipRange>) const);

#undef LOOM_EXPOSE

} // namespace

LayoutAnimationsProxyCommon::LayoutAnimationsProxyCommon(
    const SurfaceId surfaceId,
    const LayoutAnimationsProxyDependencies &dependencies)
    : LayoutAnimationsProxy(surfaceId, dependencies),
      surfaceId_(surfaceId),
      layoutAnimationsManager_(dependencies.layoutAnimationsManager),
      contextContainer_(dependencies.contextContainer),
      componentDescriptorRegistry_(dependencies.componentDescriptorRegistry),
      uiRuntime_(dependencies.uiRuntime),
      mutex(this->*member(Mutex{})),
      updateMap_(this->*member(UpdateMap{})),
      window_(this->*member(Window{})),
      layoutAnimations_(this->*member(Animations{})),
      completedAnimations_(this->*member(Completed{})) {}

void LayoutAnimationsProxyCommon::surfaceDidUnmount() {
  LayoutAnimationsProxy::surfaceDidUnmount();
}

void LayoutAnimationsProxyCommon::transferConfigFromNativeID(const std::string &nativeId, const int tag) const {
  (this->*member(Transfer{}))(nativeId, tag);
}

void LayoutAnimationsProxyCommon::enqueueLayoutAnimation(ManagedLayoutAnimationStart start) const {
  (this->*member(EnqueueManaged{}))(std::move(start));
}

void LayoutAnimationsProxyCommon::enqueueLayoutAnimation(ProgressLayoutAnimationStart start) const {
  (this->*member(EnqueueProgress{}))(std::move(start));
}

void LayoutAnimationsProxyCommon::flushLayoutAnimationOperations(std::unique_lock<std::recursive_mutex> &lock) const {
  (this->*member(Flush{}))(lock);
}

void LayoutAnimationsProxyCommon::cancelLayoutAnimation(const Tag tag) const {
  (this->*member(Cancel{}))(tag);
}

bool LayoutAnimationsProxyCommon::hasPendingLayoutAnimation(const Tag tag) const {
  return (this->*member(HasPending{}))(tag);
}

void LayoutAnimationsProxyCommon::updateLayoutAnimationTarget(
    const Tag tag,
    const ShadowView &finalView,
    const Props::Shared &frameProps,
    const std::shared_ptr<Serializable> &config) const {
  (this->*member(UpdateTarget{}))(tag, finalView, frameProps, config, std::nullopt, std::nullopt);
}

} // namespace reanimated::loom

#endif
