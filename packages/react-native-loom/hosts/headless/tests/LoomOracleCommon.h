/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <cmath>
#include <memory>
#include <random>
#include <string>
#include <set>
#include <vector>

#include <folly/json.h>

#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/components/scrollview/ScrollViewComponentDescriptor.h>
#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/element/ComponentBuilder.h>
#include <react/renderer/element/Element.h>
#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/core/LoomViewClassification.h>
#include <react/renderer/loom/tests/LoomTestTraits.h>

namespace facebook::react::oracle {

struct Tree {
  folly::dynamic props = folly::dynamic::object();
  std::vector<Tree> children;
};

struct Frame {
  float x{0};
  float y{0};
  float width{0};
  float height{0};
};

template <class Engine = std::mt19937>
class GeneratorT {
 public:
  template <class... Args>
  explicit GeneratorT(Args&&... args) : random_(std::forward<Args>(args)...) {}

  /** Nodes may get `display: contents`: layout tests that read every node's frame leave it out. */
  bool contents{false};

  Tree make(int depth) {
    Tree tree;
    tree.props = props(depth == 0);
    if (depth < 3) {
      const int count = pick(0, depth == 0 ? 4 : 3);
      for (int index = 0; index < count; ++index) {
        tree.children.push_back(make(depth + 1));
      }
    }
    return tree;
  }

 private:
  int pick(int low, int high) {
    return std::uniform_int_distribution<int>(low, high)(random_);
  }
  bool chance(int percent) {
    return pick(0, 99) < percent;
  }
  template <size_t N>
  const char* oneOf(const char* const (&values)[N]) {
    return values[pick(0, static_cast<int>(N) - 1)];
  }
  folly::dynamic size(bool allowPercent) {
    if (allowPercent && chance(25)) {
      return std::to_string(pick(10, 100)) + "%";
    }
    return static_cast<double>(pick(0, 120));
  }

  folly::dynamic props(bool root) {
    folly::dynamic props = folly::dynamic::object("collapsable", false);
    if (root) {
      props["width"] = 300.0;
      props["height"] = 400.0;
    } else {
      if (chance(45)) props["width"] = size(true);
      if (chance(45)) props["height"] = size(true);
      if (chance(35)) props["flex"] = static_cast<double>(pick(0, 3));
      if (chance(15)) props["flexGrow"] = static_cast<double>(pick(0, 2));
      if (chance(15)) props["flexShrink"] = static_cast<double>(pick(0, 2));
      if (chance(15)) props["aspectRatio"] = 0.5 + pick(0, 6) * 0.25;
      if (chance(10)) props["minWidth"] = static_cast<double>(pick(0, 60));
      if (chance(10)) props["maxHeight"] = static_cast<double>(pick(20, 150));
      if (chance(20)) props["margin"] = static_cast<double>(pick(0, 16));
      if (chance(10)) props["marginHorizontal"] = static_cast<double>(pick(0, 16));
      if (chance(10)) props["marginTop"] = static_cast<double>(pick(0, 16));
      if (chance(10)) props["position"] = oneOf({"relative", "static"});
      if (chance(10)) props["zIndex"] = static_cast<double>(pick(-2, 3));
      if (chance(15)) {
        props["position"] = "absolute";
        if (chance(60)) props["top"] = static_cast<double>(pick(0, 50));
        if (chance(60)) props["left"] = static_cast<double>(pick(0, 50));
        if (chance(20)) props["right"] = static_cast<double>(pick(0, 50));
        if (chance(20)) props["bottom"] = static_cast<double>(pick(0, 50));
      }
      if (contents && chance(8)) props["display"] = "contents";
      if (chance(10)) props["alignSelf"] = oneOf({"flex-start", "center", "flex-end", "stretch"});
    }
    if (chance(40)) props["flexDirection"] = oneOf({"row", "column", "row-reverse", "column-reverse"});
    if (chance(35)) props["justifyContent"] = oneOf({"flex-start", "center", "flex-end", "space-between", "space-around", "space-evenly"});
    if (chance(35)) props["alignItems"] = oneOf({"flex-start", "center", "flex-end", "stretch", "baseline"});
    if (chance(15)) props["alignContent"] = oneOf({"flex-start", "center", "flex-end", "stretch", "space-between"});
    if (chance(20)) props["flexWrap"] = oneOf({"wrap", "nowrap", "wrap-reverse"});
    if (chance(25)) props["padding"] = static_cast<double>(pick(0, 16));
    if (chance(10)) props["paddingLeft"] = static_cast<double>(pick(0, 16));
    if (chance(15)) props["gap"] = static_cast<double>(pick(0, 12));
    if (chance(10)) props["borderWidth"] = static_cast<double>(pick(0, 4));
    return props;
  }

  Engine random_;
};

using Generator = GeneratorT<>;

inline std::string jsonOf(const Tree& tree) {
  folly::dynamic value = folly::dynamic::object("props", tree.props);
  auto children = folly::dynamic::array();
  for (const auto& child : tree.children) {
    children.push_back(folly::parseJson(jsonOf(child)));
  }
  value["children"] = std::move(children);
  return folly::toJson(value);
}

inline bool isAbsolutePositioned(const Tree& tree) {
  return tree.props.getDefault("position", "relative") == "absolute";
}

inline const char* fabricBugShapeOf(const Tree& tree) {
  const auto& props = tree.props;
  const bool anyInFlow = std::any_of(tree.children.begin(), tree.children.end(), [](const Tree& child) { return !isAbsolutePositioned(child); });
  if (props.getDefault("justifyContent", "flex-start") == "space-around" && !anyInFlow) {
    return "space-around over no in-flow children";
  }
  const auto direction = props.getDefault("flexDirection", "column");
  const bool row = direction == "row" || direction == "row-reverse";
  if (row && props.getDefault("alignItems", "stretch") == "baseline") {
    for (const auto& child : tree.children) {
      if (!isAbsolutePositioned(child) && !child.children.empty()) return "baseline alignment over a nested child";
    }
  }
  for (const auto& child : tree.children) {
    if (const char* shape = fabricBugShapeOf(child)) return shape;
  }
  return nullptr;
}

/** Trees that hit a Yoga bug Fabric has and Loom fixes: Fabric is no reference there; named tests hold the correct values. */
inline bool fabricBugShape(const Tree& tree, unsigned seed) {
  const char* shape = fabricBugShapeOf(tree);
  static std::set<std::pair<unsigned, const char*>> reported;
  if (shape != nullptr && reported.emplace(seed, shape).second) std::printf("[Fabric bug, Loom correct] seed %u: %s\n", seed, shape);
  return shape != nullptr;
}

/** A leaf whose size comes from a measure function of its `nativeID`: 8pt per character, wrapped at the available width, 12pt a line. */
inline constexpr char kOracleMeasureName[] = "OracleMeasure";
class OracleMeasureShadowNode final : public ConcreteViewShadowNode<kOracleMeasureName, ViewProps, ViewEventEmitter> {
 public:
  using ConcreteViewShadowNode::ConcreteViewShadowNode;

  // A component marks itself dirty when what it measures changes.
  OracleMeasureShadowNode(const ShadowNode& source, const ShadowNodeFragment& fragment)
      : ConcreteViewShadowNode(source, fragment) {
    if (fragment.props != nullptr && static_cast<const OracleMeasureShadowNode&>(source).getConcreteProps().nativeId != getConcreteProps().nativeId) {
      dirtyLayout();
    }
  }

  static ShadowNodeTraits BaseTraits() {
    auto traits = ConcreteViewShadowNode::BaseTraits();
    traits.set(ShadowNodeTraits::Trait::LeafYogaNode);
    traits.set(ShadowNodeTraits::Trait::MeasurableYogaNode);
    return traits;
  }

  Size measureContent(const LayoutContext&, const LayoutConstraints& constraints) const override {
    const double natural = 8.0 * static_cast<double>(getConcreteProps().nativeId.size());
    const double available = constraints.maximumSize.width;
    const double lines = natural <= available || natural == 0 ? 1.0 : std::ceil(natural / std::max(available, 1.0));
    Size size{static_cast<Float>(std::min(natural, available)), static_cast<Float>(12.0 * lines)};
    return constraints.clamp(size);
  }
};
using OracleMeasureDescriptor = ConcreteComponentDescriptor<OracleMeasureShadowNode>;

/**
 * A View as Fabric's Android build slices it: `isHiddenWhenSlicing` ignores the Hidden trait while `useTraitHiddenOnAndroid`
 * is off (its default), so a `display: none` view is mounted like any other. That check is the only Android-specific branch
 * of the differentiator's inputs; clearing the trait on the node gives the same slicing without a second build of it.
 * `ViewShadowNode` is final, so the traits that decide flattening are read from one made with the same props.
 */
inline constexpr char kOracleAndroidViewName[] = "OracleAndroidView";
class OracleAndroidViewShadowNode final : public ConcreteViewShadowNode<kOracleAndroidViewName, ViewProps, ViewEventEmitter> {
 public:
  OracleAndroidViewShadowNode(const ShadowNodeFragment& fragment, const ShadowNodeFamily::Shared& family, ShadowNodeTraits traits)
      : ConcreteViewShadowNode(fragment, family, traits) {
    sliceAsAndroidView();
  }
  OracleAndroidViewShadowNode(const ShadowNode& source, const ShadowNodeFragment& fragment) : ConcreteViewShadowNode(source, fragment) {
    sliceAsAndroidView();
  }

 private:
  void sliceAsAndroidView() {
    const ViewShadowNode view(ShadowNodeFragment{.props = getProps()}, getFamilyShared(), ViewShadowNode::BaseTraits());
    for (const auto trait :
         {ShadowNodeTraits::Trait::FormsView,
          ShadowNodeTraits::Trait::FormsStackingContext,
          ShadowNodeTraits::Trait::ChildrenFormStackingContext}) {
      if (view.getTraits().check(trait)) {
        traits_.set(trait);
      } else {
        traits_.unset(trait);
      }
    }
    traits_.unset(ShadowNodeTraits::Trait::Hidden);
  }
};
using OracleAndroidViewDescriptor = ConcreteComponentDescriptor<OracleAndroidViewShadowNode>;

inline bool isMeasureLeaf(const folly::dynamic& props) {
  return props.isObject() && props.count("measureLeaf") != 0;
}

inline std::shared_ptr<const ComponentDescriptorRegistry> fabricRegistry() {
  ComponentDescriptorProviderRegistry providers;
  providers.add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
  providers.add(concreteComponentDescriptorProvider<OracleMeasureDescriptor>());
  providers.add(concreteComponentDescriptorProvider<OracleAndroidViewDescriptor>());
  providers.add(concreteComponentDescriptorProvider<ScrollViewComponentDescriptor>());
  return providers.createComponentDescriptorRegistry(ComponentDescriptorParameters{
      .eventDispatcher = EventDispatcher::Shared{}, .contextContainer = nullptr, .flavor = nullptr});
}

/** A node with `oracleScroll: [x, y]` is a ScrollView at that content offset: Fabric's carries it in its state, Loom's in `contentOffset`. */
inline bool isOracleScroll(const folly::dynamic& props) {
  return props.isObject() && props.count("oracleScroll") != 0;
}

inline std::shared_ptr<ViewShadowNode> buildFabric(const ComponentBuilder& builder, const Tree& tree) {
  struct Local {
    static std::shared_ptr<ShadowNode> build(const ComponentBuilder& builder, const Tree& tree) {
      std::vector<std::shared_ptr<ShadowNode>> children;
      for (const auto& child : tree.children) {
        children.push_back(build(builder, child));
      }
      std::shared_ptr<ShadowNode> node;
      if (isOracleScroll(tree.props)) {
        const auto offset = tree.props["oracleScroll"];
        folly::dynamic raw = tree.props;
        raw.erase("oracleScroll");
        static const ContextContainer contextContainer;
        static const RawPropsParser parser = [] {
          RawPropsParser prepared;
          prepared.prepare<ScrollViewProps>();
          return prepared;
        }();
        PropsParserContext context{-1, contextContainer};
        RawProps rawProps(raw);
        rawProps.parse(parser);
        auto props = std::make_shared<ScrollViewProps>(context, ScrollViewProps(), rawProps);
        auto element = Element<ScrollViewShadowNode>().props([props] { return props; }).stateData([offset](ScrollViewState& state) {
          state.contentOffset = {static_cast<Float>(offset[0].asDouble()), static_cast<Float>(offset[1].asDouble())};
        });
        node = builder.build(element);
      } else {
        auto props = std::make_shared<ViewProps>(loom_detail::parseViewProps(tree.props));
        auto element = Element<ViewShadowNode>().props([props] { return props; });
        node = builder.build(element);
      }
      for (const auto& child : children) {
        node->appendChild(child);
      }
      return node;
    }
  };
  return std::static_pointer_cast<ViewShadowNode>(Local::build(builder, tree));
}

inline void collectFabric(const ShadowNode& node, float originX, float originY, std::vector<Frame>& out) {
  const auto* layoutable = dynamic_cast<const LayoutableShadowNode*>(&node);
  const auto frame = layoutable->getLayoutMetrics().frame;
  out.push_back({originX + frame.origin.x, originY + frame.origin.y, frame.size.width, frame.size.height});
  for (const auto& child : node.getChildren()) {
    collectFabric(*child, originX + frame.origin.x, originY + frame.origin.y, out);
  }
}

inline Tag createLoom(LoomRenderer& renderer, const Tree& tree, Tag& next, std::vector<Tag>& order) {
  const Tag tag = next++;
  order.push_back(tag);
  if (isOracleScroll(tree.props)) {
    folly::dynamic props = tree.props;
    const auto offset = props["oracleScroll"];
    props.erase("oracleScroll");
    props["contentOffset"] = folly::dynamic::object("x", offset[0])("y", offset[1]);
    renderer.createNode(tag, "RCTScrollView", props);
  } else {
    renderer.createNode(tag, "RCTView", tree.props);
  }
  std::vector<Tag> children;
  for (const auto& child : tree.children) {
    children.push_back(createLoom(renderer, child, next, order));
  }
  renderer.setChildren(tag, children);
  return tag;
}

inline bool near(float a, float b) {
  return a == b || (std::isnan(a) && std::isnan(b)) || std::fabs(a - b) <= 0.01f;
}


} // namespace facebook::react::oracle

namespace facebook::react::oracle {

/** The Loom side of `OracleMeasure`: a compat component resolved from this registry. */
inline std::shared_ptr<LoomCompat> oracleCompat(std::shared_ptr<const ComponentDescriptorRegistry>& registry) {
  auto contextContainer = std::make_shared<ContextContainer>();
  ComponentDescriptorProviderRegistry providerRegistry{};
  providerRegistry.add(concreteComponentDescriptorProvider<OracleMeasureDescriptor>());
  registry = providerRegistry.createComponentDescriptorRegistry(ComponentDescriptorParameters{
      .eventDispatcher = EventDispatcher::Shared{}, .contextContainer = contextContainer, .flavor = nullptr});
  contextContainer->insert(
      "ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE", std::weak_ptr<const ComponentDescriptorRegistry>(registry));
  return std::make_shared<LoomCompat>(contextContainer);
}

} // namespace facebook::react::oracle
