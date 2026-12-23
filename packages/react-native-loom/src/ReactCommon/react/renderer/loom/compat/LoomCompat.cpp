/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomCompat.h"
#include "LoomNamedComponentDescriptor.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include "../host/LoomPlatformTraits.h"

#if LOOM_RENDERER

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <typeinfo>
#include <unordered_set>

#include <glog/logging.h>
#include <react/renderer/componentregistry/componentNameByReactViewName.h>
#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/components/view/ViewEventEmitter.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/components/view/YogaLayoutableShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawProps.h>
#include <react/renderer/core/ShadowNodeFragment.h>

namespace facebook::react {

/** Named friend of YogaLayoutableShadowNode (see the Loom patch there). */
class LoomCompatAccess {
 public:
  static YGNodeConstRef yogaNode(const YogaLayoutableShadowNode& node) {
    return &node.yogaNode_;
  }
  static const StateData::Shared& data(const State& state) {
    return state.getDataPointer();
  }
};

namespace {

constexpr const char* kRegistryKey =
    "ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE";

/**
 * Components Loom renders with its own logic (unified Fabric names). They keep
 * Loom's path even though their descriptors are custom: Loom already
 * reproduces what their ShadowNodes do (text, scroll, image, root).
 */
bool isLoomNativeComponent(const std::string& unifiedName) {
  return LoomPlatformTraits::current().components.has(
      unifiedName, LoomComponentTable::CoreRendered);
}

constexpr char kHostedChildComponentName[] = "LoomHostedChild";

/** A hosted child's style as a component reads it, and the layout its `measure` runs. */
class LoomHostedChildProps final : public ViewProps {
 public:
  LoomHostedChildProps() = default;
  LoomHostedChildProps(
      const PropsParserContext& context,
      const LoomHostedChildProps& sourceProps,
      const RawProps& rawProps)
      : ViewProps(context, sourceProps, rawProps), layout(sourceProps.layout) {}

  LoomFunction<Size(const LayoutConstraints&)> layout;
};

/**
 * Stands in for a hosted child under its component's ShadowNode. Loom owns the child's real
 * subtree, so `measure` lays that out instead of a ShadowNode tree.
 */
class LoomHostedChildShadowNode final : public ConcreteViewShadowNode<
                                            kHostedChildComponentName,
                                            LoomHostedChildProps,
                                            ViewEventEmitter> {
 public:
  using ConcreteViewShadowNode::ConcreteViewShadowNode;

  Size measure(
      const LayoutContext& /*layoutContext*/,
      const LayoutConstraints& layoutConstraints) const override {
    const auto& layout = getConcreteProps().layout;
    return layout ? layout(layoutConstraints) : Size{};
  }
};

bool sameLength(Float a, Float b) {
  return a == b || (std::isnan(a) && std::isnan(b));
}

bool sameHostedChild(
    const LoomCompatNode::HostedChild& a,
    const LoomCompatNode::HostedChild& b) {
  return a.tag == b.tag && sameLength(a.minWidth, b.minWidth) &&
      sameLength(a.maxWidth, b.maxWidth) && sameLength(a.minHeight, b.minHeight) &&
      sameLength(a.maxHeight, b.maxHeight) && a.content == b.content;
}

yoga::Style::SizeLength pointsOrUndefined(Float value) {
  return std::isnan(value) ? yoga::Style::SizeLength::undefined()
                           : yoga::Style::SizeLength::points(value);
}

bool hasTypePrefix(const std::type_info& type, const char* prefix) {
  return std::strncmp(type.name(), prefix, std::strlen(prefix)) == 0;
}

/**
 * A component whose descriptor and ShadowNode are the bare codegen templates,
 * without custom state or measurement, has no C++ behaviour Loom's generic
 * path does not already reproduce.
 */
bool isPlainCodegenComponent(
    const ComponentDescriptor& descriptor,
    const ShadowNode& node) {
  // Itanium mangling: facebook::react::ConcreteComponentDescriptor<...> and
  // facebook::react::ConcreteViewShadowNode<...>. A hand-written subclass has
  // its own name and may override `adopt`, `layout` or `measureContent`.
  if (!hasTypePrefix(
          typeid(descriptor),
          "N8facebook5react27ConcreteComponentDescriptorI")) {
    return false;
  }
  if (!hasTypePrefix(typeid(node), "N8facebook5react22ConcreteViewShadowNodeI")) {
    return false;
  }
  if (node.getState() != nullptr) {
    return false;
  }
  return !node.getTraits().check(ShadowNodeTraits::Trait::MeasurableYogaNode);
}

} // namespace

LoomCompat::LoomCompat(std::shared_ptr<const ContextContainer> contextContainer)
    : contextContainer_(std::move(contextContainer)) {}

std::shared_ptr<const ComponentDescriptorRegistry> LoomCompat::registry() {
  if (registry_ == nullptr && contextContainer_ != nullptr) {
    auto weak =
        contextContainer_->find<std::weak_ptr<const ComponentDescriptorRegistry>>(
            kRegistryKey);
    if (weak.has_value()) {
      registry_ = weak->lock();
    }
  }
  return registry_;
}

const ComponentDescriptor* LoomCompat::descriptorFor(
    const std::string& componentName) {
  std::lock_guard lock(mutex_);
  auto cached = cache_.find(componentName);
  if (cached != cache_.end()) {
    return cached->second;
  }
  const auto* descriptor = classify(componentName);
  // A missing registry is not cached: it may simply not be published yet.
  if (descriptor != nullptr || registry_ != nullptr) {
    cache_.emplace(componentName, descriptor);
  }
  return descriptor;
}

bool LoomCompat::keepsViewWithDisplayContents(const std::string& componentName) {
  const auto* descriptor = descriptorFor(componentName);
  if (descriptor == nullptr) {
    return false;
  }
  std::lock_guard lock(mutex_);
  if (auto cached = keepsContentsView_.find(componentName);
      cached != keepsContentsView_.end()) {
    return cached->second;
  }
  bool keeps = false;
  try {
    PropsParserContext context{-1, *contextContainer_};
    auto props = descriptor->cloneProps(
        context, nullptr, RawProps(folly::dynamic::object("display", "contents")));
    auto family = descriptor->createFamily(
        ShadowNodeFamilyFragment{.tag = -1, .surfaceId = -1, .instanceHandle = nullptr});
    auto state = descriptor->createInitialState(props, family);
    auto probe = descriptor->createShadowNode(
        ShadowNodeFragment{.props = props, .state = state}, family);
    keeps = !probe->getTraits().check(ShadowNodeTraits::Trait::ForceFlattenView);
  } catch (const std::exception& error) {
    LOG(WARNING) << "Loom compat: cannot probe " << componentName << ": " << error.what();
  }
  keepsContentsView_.emplace(componentName, keeps);
  return keeps;
}

const ComponentDescriptor& LoomCompat::hostedChildDescriptor() {
  std::lock_guard lock(mutex_);
  if (hostedChildDescriptor_ == nullptr) {
    hostedChildDescriptor_ =
        std::make_unique<ConcreteComponentDescriptor<LoomHostedChildShadowNode>>(
            ComponentDescriptorParameters{
                .eventDispatcher = {},
                .contextContainer = contextContainer_,
                .flavor = nullptr});
  }
  return *hostedChildDescriptor_;
}

const ComponentDescriptor* LoomCompat::childDescriptorFor(const std::string& componentName) {
  if (isLoomNativeComponent(componentNameByReactViewName(componentName))) {
    return nullptr;
  }
  return registeredDescriptorFor(componentName);
}

const ComponentDescriptor* LoomCompat::registeredDescriptorFor(
    const std::string& componentName) {
  std::lock_guard lock(mutex_);
  auto descriptors = registry();
  if (descriptors == nullptr) {
    return nullptr;
  }
  try {
    return &descriptors->at(componentName);
  } catch (const std::exception& error) {
    LOG(WARNING) << "Loom compat: no descriptor for " << componentName << ": "
                 << error.what();
    return nullptr;
  }
}

const ComponentDescriptor* LoomCompat::classify(
    const std::string& componentName) {
  const auto unifiedName = componentNameByReactViewName(componentName);
  if (isLoomNativeComponent(unifiedName)) {
    return nullptr;
  }
  auto descriptors = registry();
  if (descriptors == nullptr) {
    return nullptr;
  }
  try {
    const auto& descriptor = descriptors->at(componentName);
    const auto fallback = descriptors->getFallbackComponentDescriptor();
    if (fallback != nullptr && &descriptor == fallback.get()) {
      return nullptr;
    }
    if (typeid(descriptor) == typeid(LoomNamedComponentDescriptor)) {
      return nullptr;
    }
    // One throwaway node answers what only an instance can: its dynamic type
    // and whether the component has state.
    PropsParserContext context{-1, *contextContainer_};
    auto props = descriptor.cloneProps(
        context, nullptr, RawProps(folly::dynamic::object()));
    auto family = descriptor.createFamily(
        ShadowNodeFamilyFragment{.tag = 0, .surfaceId = -1, .instanceHandle = nullptr});
    auto state = descriptor.createInitialState(props, family);
    auto probe = descriptor.createShadowNode(
        ShadowNodeFragment{.props = props, .state = state}, family);
    if (isPlainCodegenComponent(descriptor, *probe)) {
      return nullptr;
    }
    const ShadowNode& probeNode = *probe;
    LOG(INFO) << "Loom compat: " << componentName
              << " is backed by its ComponentDescriptor ("
              << typeid(probeNode).name() << ")";
    return &descriptor;
  } catch (const std::exception& error) {
    LOG(WARNING) << "Loom compat: cannot classify " << componentName << ": "
                 << error.what();
    return nullptr;
  }
}

LoomCompatNode::LoomCompatNode(
    std::shared_ptr<LoomCompat> compat,
    const ComponentDescriptor& descriptor,
    Tag tag,
    SurfaceId surfaceId,
    InstanceHandle::Shared instanceHandle,
    const folly::dynamic& props)
    : LoomCompatNode(
          compat,
          descriptor,
          tag,
          surfaceId,
          std::move(instanceHandle),
          descriptor.cloneProps(
              PropsParserContext{surfaceId, compat->contextContainer()},
              nullptr,
              RawProps(props))) {}

LoomCompatNode::LoomCompatNode(
    std::shared_ptr<LoomCompat> compat,
    const ComponentDescriptor& descriptor,
    Tag tag,
    SurfaceId surfaceId,
    InstanceHandle::Shared instanceHandle,
    Props::Shared parsed)
    : compat_(std::move(compat)), descriptor_(descriptor) {
  auto family = descriptor_.createFamily(ShadowNodeFamilyFragment{
      .tag = tag,
      .surfaceId = surfaceId,
      .instanceHandle = std::move(instanceHandle)});
  auto state = descriptor_.createInitialState(parsed, family);
  node_ = descriptor_.createShadowNode(
      ShadowNodeFragment{.props = parsed, .state = state}, family);
  node_->setMounted(true);
  revision_ = nextRevision();
}

void LoomCompatNode::updateProps(const folly::dynamic& props) {
  PropsParserContext context{node_->getSurfaceId(), compat_->contextContainer()};
  auto parsed = descriptor_.cloneProps(context, node_->getProps(), RawProps(props));
  updateProps(std::move(parsed));
}

void LoomCompatNode::updateProps(Props::Shared props) {
  ++layoutStamp_;
  const auto previousState = node_->getState();
  node_ = node_->clone(ShadowNodeFragment{.props = std::move(props)});
  node_->setMounted(true);
  revision_ = nextRevision();
  // A descriptor's `adopt` may derive state from the props (Nitro views carry their props in state on Android):
  // the host needs that state as Fabric would mount it.
  if (node_->getState() != previousState) {
    stateDirty = true;
  }
}

bool LoomCompatNode::updateState(const StateUpdate& update) {
  if (update.family.get() != &node_->getFamily()) {
    return false;
  }
  const auto& oldState = node_->getState();
  if (oldState == nullptr) {
    return false;
  }
  auto newData = update.callback(LoomCompatAccess::data(*oldState));
  if (!newData) {
    return false;
  }
  auto newState = descriptor_.createState(node_->getFamily(), newData);
  node_ = node_->clone(ShadowNodeFragment{.state = newState});
  node_->setMounted(true);
  revision_ = nextRevision();
  stateDirty = true;
  return true;
}

bool LoomCompatNode::setHostedChildren(
    const std::vector<HostedChild>& children,
    const HostedLayout& layout) {
  if (children.size() == hostedChildren_.size() &&
      std::equal(
          children.begin(), children.end(), hostedChildren_.begin(), sameHostedChild)) {
    return false;
  }
  const auto& descriptor = compat_->hostedChildDescriptor();
  auto list = std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>();
  list->reserve(children.size());
  for (const auto& child : children) {
    if (child.content != nullptr) {
      list->push_back(child.content);
      continue;
    }
    auto props = std::make_shared<LoomHostedChildProps>();
    props->yogaStyle.setMinDimension(yoga::Dimension::Width, pointsOrUndefined(child.minWidth));
    props->yogaStyle.setMaxDimension(yoga::Dimension::Width, pointsOrUndefined(child.maxWidth));
    props->yogaStyle.setMinDimension(yoga::Dimension::Height, pointsOrUndefined(child.minHeight));
    props->yogaStyle.setMaxDimension(yoga::Dimension::Height, pointsOrUndefined(child.maxHeight));
    props->layout = [layout, tag = child.tag](const LayoutConstraints& constraints) {
      return layout(tag, constraints);
    };
    auto family = descriptor.createFamily(ShadowNodeFamilyFragment{
        .tag = child.tag, .surfaceId = node_->getSurfaceId(), .instanceHandle = nullptr});
    list->push_back(descriptor.createShadowNode(ShadowNodeFragment{.props = props}, family));
  }
  const std::shared_ptr<const std::vector<std::shared_ptr<const ShadowNode>>> standIns = std::move(list);
  node_ = node_->clone(ShadowNodeFragment{.children = standIns});
  node_->setMounted(true);
  ++layoutStamp_;
  revision_ = nextRevision();
  hostedChildren_ = children;
  return true;
}

void LoomCompatNode::layout(const LayoutContext& layoutContext, Size size) {
  if (layoutStamp_ == laidOutStamp_ && size == laidOutSize_) {
    return;
  }
  laidOutStamp_ = layoutStamp_;
  laidOutSize_ = size;
  auto* layoutable = dynamic_cast<YogaLayoutableShadowNode*>(const_cast<ShadowNode*>(node_.get()));
  if (layoutable == nullptr) {
    return;
  }
  LayoutMetrics metrics;
  metrics.pointScaleFactor = layoutContext.pointScaleFactor;
  metrics.frame.size = size;
  layoutable->setLayoutMetrics(metrics);
  // Its own Yoga node is never calculated (Loom's node is): a clone leaves it dirty, which Fabric's calculation of
  // the parent would have cleared before `layout` reads it.
  auto* yoga = const_cast<yoga::Node*>(static_cast<const yoga::Node*>(LoomCompatAccess::yogaNode(*layoutable)));
  if (yoga != nullptr) {
    yoga->setDirty(false);
  }
  layoutable->layout(layoutContext);
}

YGNodeConstRef LoomCompatNode::yogaNode() const {
  const auto* layoutable =
      dynamic_cast<const YogaLayoutableShadowNode*>(node_.get());
  return layoutable == nullptr ? nullptr : LoomCompatAccess::yogaNode(*layoutable);
}

bool LoomCompatNode::measurable() const {
  // Fabric measures any node whose Yoga node has a measure function. Besides the
  // MeasurableYogaNode trait, a descriptor can switch measurement on at runtime
  // (`adopt` calling `enableMeasurement()`, as the slider's does).
  if (node_->getTraits().check(ShadowNodeTraits::Trait::MeasurableYogaNode)) {
    return true;
  }
  auto yoga = yogaNode();
  return yoga != nullptr && YGNodeHasMeasureFunc(yoga);
}

Size LoomCompatNode::measure(
    const LayoutContext& layoutContext,
    const LayoutConstraints& layoutConstraints) const {
  const auto* layoutable =
      dynamic_cast<const LayoutableShadowNode*>(node_.get());
  if (layoutable == nullptr) {
    return {};
  }
  return layoutable->measureContent(layoutContext, layoutConstraints);
}

bool LoomCompatNode::layout(
    const LayoutContext& layoutContext,
    const LayoutMetrics& layoutMetrics) {
  auto* layoutable = dynamic_cast<YogaLayoutableShadowNode*>(const_cast<ShadowNode*>(node_.get()));
  if (layoutable == nullptr) {
    return false;
  }
  // Fabric lays out clean nodes only. Here the flag is a measurement signal the live Yoga node already has.
  const_cast<yoga::Node*>(static_cast<const yoga::Node*>(yogaNode()))->setDirty(false);
  const auto previousState = node_->getState();
  const auto previousFrame = layoutable->getLayoutMetrics().frame;
  layoutable->setLayoutMetrics(layoutMetrics);
  layoutable->layout(layoutContext);
  if (previousFrame != layoutMetrics.frame) {
    layouts().fetch_add(1, std::memory_order_release);
  }
  if (node_->getState() == previousState) {
    return false;
  }
  stateDirty = true;
  return true;
}

bool LoomCompatNode::readopt() {
  const auto count = layouts().load(std::memory_order_acquire);
  if (adoptedAtLayout_ == count) {
    return false;
  }
  adoptedAtLayout_ = count;
  const std::shared_ptr<const ShadowNode> adopted = node_->clone({});
  const auto* layoutable = dynamic_cast<const YogaLayoutableShadowNode*>(adopted.get());
  if (layoutable == nullptr ||
      static_cast<const yoga::Node*>(LoomCompatAccess::yogaNode(*layoutable))->style() ==
          static_cast<const yoga::Node*>(yogaNode())->style()) {
    return false;
  }
  stateDirty = stateDirty || adopted->getState() != node_->getState();
  node_ = adopted;
  node_->setMounted(true);
  revision_ = nextRevision();
  return true;
}

} // namespace facebook::react

#endif // LOOM_RENDERER
