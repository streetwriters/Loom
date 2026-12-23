/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "CoreComponentsRegistry.h"

#include <react/renderer/componentregistry/ComponentDescriptorRegistry.h>
#include <react/renderer/components/FBReactNativeSpec/ComponentDescriptors.h>
#include <react/renderer/components/androidswitch/AndroidSwitchComponentDescriptor.h>
#include <react/renderer/components/androidtextinput/AndroidTextInputComponentDescriptor.h>
#include <react/renderer/components/image/ImageComponentDescriptor.h>
#include <react/renderer/components/modal/ModalHostViewComponentDescriptor.h>
#include <react/renderer/components/progressbar/AndroidProgressBarComponentDescriptor.h>
#include <react/renderer/components/safeareaview/SafeAreaViewComponentDescriptor.h>
#include <react/renderer/components/scrollview/AndroidHorizontalScrollContentViewComponentDescriptor.h>
#include <react/renderer/components/scrollview/ScrollViewComponentDescriptor.h>
#include <react/renderer/components/text/ParagraphComponentDescriptor.h>
#include <react/renderer/components/text/RawTextComponentDescriptor.h>
#include <react/renderer/components/text/SelectableParagraphComponentDescriptor.h>
#include <react/renderer/components/text/TextComponentDescriptor.h>
#include <react/renderer/components/text/TextEffectComponentDescriptor.h>
#include <react/renderer/components/view/LayoutConformanceComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/components/virtualview/VirtualViewComponentDescriptor.h>
#if LOOM_RENDERER
#include <react/renderer/loom/compat/LoomNamedComponentDescriptor.h>
#endif

namespace facebook::react::CoreComponentsRegistry {

#if LOOM_RENDERER
namespace {

/**
 * What a library gets for a text or an image, which Loom lays out and draws itself: a node with the
 * component's name, traits, props and events, without Fabric's text layout, image loading and state behind it. Loom
 * gives the node its layout.
 */
template <typename CoreShadowNode, const char* name, typename PropsT, typename EventEmitterT>
class LoomCoreShadowNode : public ConcreteViewShadowNode<name, PropsT, EventEmitterT> {
 public:
  using Base = ConcreteViewShadowNode<name, PropsT, EventEmitterT>;
  using Base::Base;

  static ShadowNodeTraits BaseTraits() {
    auto traits = CoreShadowNode::BaseTraits();
    traits.unset(ShadowNodeTraits::Trait::MeasurableYogaNode);
    traits.unset(ShadowNodeTraits::Trait::BaselineYogaNode);
    return traits;
  }
};

using LoomParagraphShadowNode =
    LoomCoreShadowNode<ParagraphShadowNode, ParagraphComponentName, ParagraphProps, ParagraphEventEmitter>;

class LoomSelectableParagraphShadowNode final : public LoomParagraphShadowNode {
 public:
  using LoomParagraphShadowNode::LoomParagraphShadowNode;

  static ComponentName Name() {
    return SelectableParagraphShadowNode::Name();
  }

  static ComponentHandle Handle() {
    return SelectableParagraphShadowNode::Handle();
  }
};

using LoomParagraphComponentDescriptor = ConcreteComponentDescriptor<LoomParagraphShadowNode>;
using LoomSelectableParagraphComponentDescriptor = ConcreteComponentDescriptor<LoomSelectableParagraphShadowNode>;
using LoomImageComponentDescriptor = ConcreteComponentDescriptor<
    LoomCoreShadowNode<ImageShadowNode, ImageComponentName, ImageProps, ImageEventEmitter>>;

} // namespace
#else
using LoomParagraphComponentDescriptor = ParagraphComponentDescriptor;
using LoomSelectableParagraphComponentDescriptor = SelectableParagraphComponentDescriptor;
using LoomImageComponentDescriptor = ImageComponentDescriptor;
#endif

namespace {
/** A component Loom lays out and draws itself, whose own props no library reads through its node. */
template <typename ComponentDescriptorT>
void addNamed(const ComponentDescriptorProviderRegistry& registry) {
#if LOOM_RENDERER
  registry.add(LoomNamedComponentDescriptor::provider(ComponentDescriptorT::ConcreteShadowNode::Name()));
#else
  registry.add(concreteComponentDescriptorProvider<ComponentDescriptorT>());
#endif
}
} // namespace

std::shared_ptr<const ComponentDescriptorProviderRegistry>
sharedProviderRegistry() {
  static auto providerRegistry =
      std::make_shared<ComponentDescriptorProviderRegistry>();
  return providerRegistry;
}

void addCoreComponents(
    std::shared_ptr<const ComponentDescriptorProviderRegistry>
        providerRegistry) {
  if (providerRegistry == nullptr) {
    return;
  }

  providerRegistry->add(
      concreteComponentDescriptorProvider<
          AndroidProgressBarComponentDescriptor>());
  addNamed<AndroidSwipeRefreshLayoutComponentDescriptor>(*providerRegistry);
  addNamed<ActivityIndicatorViewComponentDescriptor>(*providerRegistry);
  addNamed<AndroidTextInputComponentDescriptor>(*providerRegistry);
  providerRegistry->add(
      concreteComponentDescriptorProvider<ViewComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<LoomImageComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<ModalHostViewComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<AndroidSwitchComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<SafeAreaViewComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<TextComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<TextEffectComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<RawTextComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<ScrollViewComponentDescriptor>());
  addNamed<AndroidHorizontalScrollContentViewComponentDescriptor>(*providerRegistry);
  providerRegistry->add(
      concreteComponentDescriptorProvider<LoomParagraphComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<
          LoomSelectableParagraphComponentDescriptor>());
  addNamed<AndroidDrawerLayoutComponentDescriptor>(*providerRegistry);
  addNamed<DebuggingOverlayComponentDescriptor>(*providerRegistry);
  providerRegistry->add(
      concreteComponentDescriptorProvider<
          LayoutConformanceComponentDescriptor>());
  providerRegistry->add(
      concreteComponentDescriptorProvider<VirtualViewComponentDescriptor>());
}

} // namespace facebook::react::CoreComponentsRegistry
