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
#include <vector>

#include <folly/json.h>

#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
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
      if (chance(15)) {
        props["position"] = "absolute";
        if (chance(60)) props["top"] = static_cast<double>(pick(0, 50));
        if (chance(60)) props["left"] = static_cast<double>(pick(0, 50));
        if (chance(20)) props["right"] = static_cast<double>(pick(0, 50));
        if (chance(20)) props["bottom"] = static_cast<double>(pick(0, 50));
      }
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

inline std::shared_ptr<const ComponentDescriptorRegistry> fabricRegistry() {
  ComponentDescriptorProviderRegistry providers;
  providers.add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
  return providers.createComponentDescriptorRegistry(ComponentDescriptorParameters{
      .eventDispatcher = EventDispatcher::Shared{}, .contextContainer = nullptr, .flavor = nullptr});
}

inline std::shared_ptr<ViewShadowNode> buildFabric(const ComponentBuilder& builder, const Tree& tree) {
  struct Local {
    static std::shared_ptr<ViewShadowNode> build(const ComponentBuilder& builder, const Tree& tree) {
      std::vector<std::shared_ptr<ViewShadowNode>> children;
      for (const auto& child : tree.children) {
        children.push_back(build(builder, child));
      }
      auto props = std::make_shared<ViewProps>(loom_detail::parseViewProps(tree.props));
      auto element = Element<ViewShadowNode>().props([props] { return props; });
      auto node = builder.build(element);
      for (const auto& child : children) {
        node->appendChild(child);
      }
      return node;
    }
  };
  return Local::build(builder, tree);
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
  renderer.createNode(tag, "RCTView", tree.props);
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
