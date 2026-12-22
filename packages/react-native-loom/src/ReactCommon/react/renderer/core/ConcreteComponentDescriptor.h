/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <memory>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <folly/dynamic.h>

#include <react/debug/react_native_assert.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/renderer/core/ComponentDescriptor.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/core/Props.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/ShadowNode.h>
#include <react/renderer/core/ShadowNodeFragment.h>
#include <react/renderer/core/State.h>
#include <react/renderer/graphics/Float.h>

namespace facebook::react {

/**
 * Loom: whether a component's props are built key by key through `setProp`. A library's props class may declare a
 * `setProp` that handles only some of its props and reads the rest in its parsing constructor, as stock React Native
 * runs it with `enableCppPropsIteratorSetter` off; only React Native's own components are known to set every prop.
 * The others take the parsing constructor.
 */
inline bool loomPropsSetKeyByKey(std::string_view name)
{
  static const std::unordered_set<std::string_view> components{
      "View", "Image", "Paragraph", "Text", "RawText", "ScrollView", "ScrollContentView", "Switch", "AndroidSwitch",
      "ActivityIndicatorView", "AndroidProgressBar", "SafeAreaView", "ModalHostView", "TextInput", "AndroidTextInput",
      "PullToRefreshView", "InputAccessoryView", "AndroidSwipeRefreshLayout", "AndroidHorizontalScrollContentView",
      "DebuggingOverlay", "UnimplementedNativeView", "RootView"};
  return components.count(name) > 0;
}

/**
 * Loom: while Loom runs a library's shadow-tree commit against its on-demand
 * tree, every props clone records the raw props it applied, so the commit's
 * prop changes can be handed to Loom's renderer. Null outside such a commit
 * (one call, no recording). Defined in `LoomFabricBridge.cpp`.
 */
struct LoomRawPropsCapture;
LoomRawPropsCapture *loomActiveRawPropsCapture();
void loomRecordRawProps(LoomRawPropsCapture &capture, const Props *props, folly::dynamic rawProps);

/*
 * Default template-based implementation of ComponentDescriptor.
 * Use your `ShadowNode` type as a template argument and override any methods
 * if necessary.
 */
template <typename ShadowNodeT>
class ConcreteComponentDescriptor : public ComponentDescriptor {
  static_assert(std::is_base_of<ShadowNode, ShadowNodeT>::value, "ShadowNodeT must be a descendant of ShadowNode");

  using SharedShadowNodeT = std::shared_ptr<const ShadowNodeT>;

 public:
  using ConcreteShadowNode = ShadowNodeT;
  using ConcreteProps = typename ShadowNodeT::ConcreteProps;
  using SharedConcreteProps = typename ShadowNodeT::SharedConcreteProps;
  using ConcreteEventEmitter = typename ShadowNodeT::ConcreteEventEmitter;
  using SharedConcreteEventEmitter = typename ShadowNodeT::SharedConcreteEventEmitter;
  using ConcreteState = typename ShadowNodeT::ConcreteState;
  using ConcreteStateData = typename ShadowNodeT::ConcreteState::Data;

  explicit ConcreteComponentDescriptor(
      const ComponentDescriptorParameters &parameters,
      RawPropsParser &&rawPropsParser = {})
      : ComponentDescriptor(parameters, std::move(rawPropsParser))
  {
    // The parser's `keys_` / `nameToIndex_` are only consumed by
    // `RawProps::at()`, which is reached exclusively through the classic
    // per-field `convertRawProp` path. When `ConcreteProps` opts into the
    // iterator-setter path and the runtime flag is on, `parse()` is never
    // called, so the O(n²) preparation here is wasted. Skip it.
    // Loom: React Native's own props that support the iterator setter always take it (see `cloneProps`).
    if constexpr (!HasIteratorSetterCtor<ConcreteProps>) {
      rawPropsParser_.prepare<ConcreteProps>();
    } else if (!loomPropsSetKeyByKey(ShadowNodeT::Name())) {
      rawPropsParser_.prepare<ConcreteProps>();
    }
#ifndef RN_SERIALIZABLE_STATE // the dynamic props accumulation reads RawProps
    if constexpr (HasIteratorSetterCtor<ConcreteProps> && !RawPropsFilterable<ShadowNodeT>) {
      if (loomPropsSetKeyByKey(ShadowNodeT::Name())) {
        loomRegisterCloneProps(ShadowNodeT::Handle(), &loomClonePropsOf);
      }
    }
#endif
  }

  ComponentHandle getComponentHandle() const override
  {
    return ShadowNodeT::Handle();
  }

  ComponentName getComponentName() const override
  {
    return ShadowNodeT::Name();
  }

  ShadowNodeTraits getTraits() const override
  {
    return ShadowNodeT::BaseTraits();
  }

  std::shared_ptr<ShadowNode> createShadowNode(
      const ShadowNodeFragment &fragment,
      const ShadowNodeFamily::Shared &family) const override
  {
    auto shadowNode = std::make_shared<ShadowNodeT>(fragment, family, getTraits());

    adopt(*shadowNode);

    return shadowNode;
  }

  std::shared_ptr<ShadowNode> cloneShadowNode(const ShadowNode &sourceShadowNode, const ShadowNodeFragment &fragment)
      const override
  {
    auto shadowNode = std::make_shared<ShadowNodeT>(sourceShadowNode, fragment);
    shadowNode->completeClone(sourceShadowNode, fragment);
    sourceShadowNode.transferRuntimeShadowNodeReference(shadowNode, fragment);

    adopt(*shadowNode);
    return shadowNode;
  }

  void appendChild(
      const std::shared_ptr<const ShadowNode> &parentShadowNode,
      const std::shared_ptr<const ShadowNode> &childShadowNode) const override
  {
    auto &concreteParentShadowNode = static_cast<const ShadowNodeT &>(*parentShadowNode);
    const_cast<ShadowNodeT &>(concreteParentShadowNode).appendChild(childShadowNode);
  }

  virtual Props::Shared cloneProps(const PropsParserContext &context, const Props::Shared &props, RawProps rawProps)
      const override
  {
    // Optimization:
    // Quite often nodes are constructed with default/empty props: the base
    // `props` object is `null` (there no base because it's not cloning) and the
    // `rawProps` is empty. In this case, we can return the default props object
    // of a concrete type entirely bypassing parsing.
    if (!props && rawProps.isEmpty()) {
      return ShadowNodeT::defaultSharedProps();
    }

    auto *loomCapture = loomActiveRawPropsCapture();
    std::optional<folly::dynamic> loomCapturedRawProps;
    if (loomCapture != nullptr) {
      loomCapturedRawProps = rawProps.toDynamic();
    }

    if constexpr (RawPropsFilterable<ShadowNodeT>) {
      ShadowNodeT::filterRawProps(rawProps);
    }

    // Two construction paths:
    //  - Iterator-setter (only available when `ConcreteProps` satisfies
    //    `HasIteratorSetterCtor` AND the runtime flag is on): copy-construct
    //    from sourceProps, then walk rawProps in-place via `forEachItem` and
    //    route each entry through `setProp`. Skips both
    //    `RawProps::parse(parser)` and the `folly::dynamic` materialization
    //    that the legacy path needed.
    //  - Classic (the fallback for any `ConcreteProps` that doesn't opt in,
    //    and the only path when the flag is off): parse + per-field
    //    `convertRawProp` via the 3-arg ctor.
    constexpr bool kSupportsIteratorSetter = HasIteratorSetterCtor<ConcreteProps>;
    // Loom: always, not behind the flag, for React Native's own props. Props are built from Loom's typed props off
    // the JS thread (on iOS on the main thread), so a full parse of every field per create or patch is the cost
    // to avoid; only the keys present are set. A library's props are parsed by their constructor.
    static const bool useIteratorSetter = kSupportsIteratorSetter && loomPropsSetKeyByKey(ShadowNodeT::Name());

    std::shared_ptr<ConcreteProps> shadowNodeProps;
    if constexpr (kSupportsIteratorSetter) {
      if (useIteratorSetter) {
        shadowNodeProps = ShadowNodeT::Props(props);
      }
    }
    if (!useIteratorSetter) {
      rawProps.parse(rawPropsParser_);
      shadowNodeProps = ShadowNodeT::Props(context, rawProps, props);
    }

#ifdef RN_SERIALIZABLE_STATE
    bool fallbackToDynamicRawPropsAccumulation = true;
    if (ReactNativeFeatureFlags::enableExclusivePropsUpdateAndroid() &&
        ReactNativeFeatureFlags::enableAccumulatedUpdatesInRawPropsAndroid()) {
      // When exclusive props update is enabled, we only apply Props 1.5 processing
      // (raw props merging) when Props 2.0 is not available.
      if (ReactNativeFeatureFlags::enablePropsUpdateReconciliationAndroid()) {
        // Cast to base Props reference to safely call virtual method
        const auto &baseProps = static_cast<const Props &>(*shadowNodeProps);
        if (strcmp(ShadowNodeT::Name(), baseProps.getDiffPropsImplementationTarget()) == 0) {
          // Props 2.0 supported for this component, Props 1.5 processing can be skipped
          fallbackToDynamicRawPropsAccumulation = false;
        }
      }
    }
    if (fallbackToDynamicRawPropsAccumulation) {
      ShadowNodeT::initializeDynamicProps(shadowNodeProps, rawProps, props);
    }
#endif

    if constexpr (kSupportsIteratorSetter) {
      if (useIteratorSetter) {
        rawProps.forEachItem([&](std::string_view name, const RawValue &value) {
          shadowNodeProps->setProp(context, RAW_PROPS_KEY_HASH(name), name.data(), value);
        });
      }
    }
    if (loomCapture != nullptr) {
      loomRecordRawProps(*loomCapture, shadowNodeProps.get(), std::move(*loomCapturedRawProps));
    }
    return shadowNodeProps;
  };

  static Props::Shared loomClonePropsOf(
      const PropsParserContext &context,
      const Props::Shared &props,
      const std::function<void(const LoomPropFn &)> &forEach)
  {
    // A snapshot capture records the raw props map: that one takes `cloneProps`.
    if (loomActiveRawPropsCapture() != nullptr) {
      return nullptr;
    }
    auto next = ShadowNodeT::Props(props);
    forEach([&](std::string_view name, const RawValue &value) {
      loomReadProp(name, value, [&](const RawValue &read) {
        next->setProp(context, RAW_PROPS_KEY_HASH(name), name.data(), read);
      });
    });
    return next;
  }

  virtual State::Shared createInitialState(const Props::Shared &props, const ShadowNodeFamily::Shared &family)
      const override
  {
    if (std::is_same<ConcreteStateData, StateData>::value) {
      // Default case: Returning `null` for nodes that don't use `State`.
      return nullptr;
    }

    return std::make_shared<ConcreteState>(
        std::make_shared<const ConcreteStateData>(ConcreteShadowNode::initialStateData(props, family, *this)), family);
  }

  virtual State::Shared createState(const ShadowNodeFamily &family, const StateData::Shared &data) const override
  {
    if (std::is_same<ConcreteStateData, StateData>::value) {
      // Default case: Returning `null` for nodes that don't use `State`.
      return nullptr;
    }

    react_native_assert(data && "Provided `data` is nullptr.");

    return std::make_shared<const ConcreteState>(
        std::static_pointer_cast<const ConcreteStateData>(data), *family.getMostRecentState());
  }

  ShadowNodeFamily::Shared createFamily(const ShadowNodeFamilyFragment &fragment) const override
  {
    auto eventEmitter = std::make_shared<ConcreteEventEmitter>(
        std::make_shared<EventTarget>(fragment.instanceHandle, fragment.surfaceId), eventDispatcher_);
    auto family = std::make_shared<ShadowNodeFamily>(fragment, eventEmitter, eventDispatcher_, *this);
    eventEmitter->setShadowNodeFamily(family);
    return family;
  }

 protected:
  virtual void adopt(ShadowNode &shadowNode) const override
  {
    // Default implementation does nothing.
    react_native_assert(shadowNode.getComponentHandle() == getComponentHandle());
  }
};

template <typename TManager>
std::shared_ptr<TManager> getManagerByName(std::shared_ptr<const ContextContainer> &contextContainer, const char name[])
{
  if (contextContainer) {
    if (auto manager = contextContainer->find<std::shared_ptr<TManager>>(name); manager.has_value()) {
      return manager.value();
    }
  }
  return std::make_shared<TManager>(contextContainer);
}

} // namespace facebook::react
