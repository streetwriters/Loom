/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/*
 * Differential test: Loom's view classification against Fabric's own `ViewShadowNode`.
 *
 * For every case the same prop map is fed to `loom_detail::isLayoutOnlyView` / `formsStackingContext`
 * and to a real `ViewShadowNode` built by `ComponentBuilder`; the traits Fabric sets
 * (`FormsView`, `FormsStackingContext`) must agree with Loom's answer. A mismatch prints the props.
 *
 * The headless build uses the cxx `HostPlatformViewTraitsInitializer`, so Android-only terms
 * (elevation, nativeBackground, focusable, nextFocus*, …) are not covered here; the device
 * view-count check covers those.
 */

#include <algorithm>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include <folly/json.h>
#include <gtest/gtest.h>

#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/element/ComponentBuilder.h>
#include <react/renderer/element/Element.h>

#include <react/renderer/loom/core/LoomViewClassification.h>

namespace facebook::react {

namespace {

struct FabricAnswer {
  bool formsView;
  bool formsStackingContext;
};

FabricAnswer fabricClassify(const folly::dynamic& props) {
  // Only the View descriptor: the full `simpleComponentBuilder` pulls the modal descriptor, whose
  // generated spec headers the headless build does not produce.
  static const ComponentBuilder builder = [] {
    ComponentDescriptorProviderRegistry registry;
    registry.add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
    auto descriptors = registry.createComponentDescriptorRegistry(
        ComponentDescriptorParameters{
            .eventDispatcher = EventDispatcher::Shared{},
            .contextContainer = nullptr,
            .flavor = nullptr});
    return ComponentBuilder{descriptors};
  }();
  auto sharedProps = std::make_shared<ViewProps>(loom_detail::parseViewProps(props));
  auto element = Element<ViewShadowNode>().props(
      [sharedProps] { return sharedProps; });
  auto shadowNode = builder.build(element);
  return FabricAnswer{
      .formsView =
          shadowNode->getTraits().check(ShadowNodeTraits::Trait::FormsView),
      .formsStackingContext = shadowNode->getTraits().check(
          ShadowNodeTraits::Trait::FormsStackingContext)};
}

std::string jsonOf(const folly::dynamic& props) {
  std::string out;
  try {
    out = folly::toJson(props);
  } catch (...) {
    out = "<unserializable>";
  }
  if (out.size() > 400) {
    out.resize(400);
    out += "…";
  }
  return out;
}

void expectSameClassification(const folly::dynamic& props) {
  const auto fabric = fabricClassify(props);
  const auto viewProps = loom_detail::parseViewProps(props);
  ASSERT_EQ(loom_detail::formsStackingContext(viewProps), fabric.formsStackingContext)
      << "formsStackingContext mismatch for " << jsonOf(props);
  ASSERT_EQ(loom_detail::formsStackingContextOfProps(LoomProps::fromDynamic(props)), fabric.formsStackingContext)
      << "typed formsStackingContext mismatch for " << jsonOf(props);
  ASSERT_EQ(!loom_detail::isLayoutOnlyView(true, props), fabric.formsView)
      << "FormsView mismatch for " << jsonOf(props);
}

// (key, {default-ish value, alternative value}) for one-key cases.
const std::vector<std::pair<const char*, std::vector<folly::dynamic>>>&
singleKeyCases() {
  static const auto cases = std::vector<
      std::pair<const char*, std::vector<folly::dynamic>>>{
      {"pointerEvents", {"auto", "box-none", "box-only", "none"}},
      {"accessible", {false, true}},
      {"importantForAccessibility", {"auto", "yes", "no", "no-hide-descendants"}},
      {"opacity", {1.0, 0.5}},
      {"backgroundColor", {nullptr, "transparent", "#ff0000"}},
      {"borderWidth", {0.0, 1.0}},
      {"borderColor", {"red"}},
      {"borderRadius", {4.0}},
      {"testID", {"", "x"}},
      {"nativeID", {"", "x"}},
      {"collapsable", {true, false}},
      {"collapsableChildren", {true, false}},
      {"transform", {folly::dynamic::array(), folly::parseJson(R"([{"scale":2}])")}},
      {"zIndex", {1.0}},
      {"overflow", {"visible", "hidden"}},
      {"display", {"flex", "none"}},
      {"shadowColor", {nullptr, "red"}},
      {"shadowOpacity", {0.5}},
      {"boxShadow", {"none", "0 0 4px red"}},
      {"onLayout", {true}},
      {"onPointerEnter", {true}},
      {"onClick", {true}},
      {"accessibilityLiveRegion", {"none", "polite"}},
      {"accessibilityElementsHidden", {false, true}},
      {"removeClippedSubviews", {false, true}},
      {"cursor", {"auto", "pointer"}},
      {"filter", {folly::dynamic::array(), folly::parseJson(R"([{"brightness":0.5}])")}},
      {"mixBlendMode", {"normal", "multiply"}},
      {"isolation", {"auto", "isolate"}},
      {"outlineWidth", {0.0, 2.0}},
      {"experimental_backgroundImage", {"none", "linear-gradient(red, blue)"}},
      // Processed values, as the JS layer sends them (a colour is an ARGB int).
      {"backgroundColor", {0, static_cast<int64_t>(0xFFFF0000), static_cast<int64_t>(0x01000000)}},
      // The same colours as doubles, the type the JS commit buffer delivers.
      {"backgroundColor", {0.0, 4294901760.0, 16777216.0, 2164195328.0, -65536.0}},
      {"borderTopWidth", {0.0, 2.0}},
      {"borderStartWidth", {1.0}},
      {"borderVerticalWidth", {0.0}},
      {"opacity", {0.0, 1.0, 0.25}},
      {"flexDirection", {"row", "column"}},
      {"alignItems", {"center"}},
      {"justifyContent", {"center"}},
      {"flexWrap", {"wrap"}},
      {"position", {"absolute", "relative"}},
      {"flex", {1.0}},
      {"padding", {4.0}},
      {"margin", {4.0}},
      {"width", {10.0}},
  };
  return cases;
}

} // namespace

TEST(LoomFlatteningParityTest, SingleKeyTableMatchesFabric) {
  for (const auto& [key, values] : singleKeyCases()) {
    for (const auto& value : values) {
      folly::dynamic props = folly::dynamic::object();
      props[key] = value;
      expectSameClassification(props);
    }
  }
  // `position` changes what `zIndex` means, so it needs the pair.
  {
    folly::dynamic props =
        folly::dynamic::object("zIndex", 1.0)("position", "static");
    expectSameClassification(props);
    props["position"] = "absolute";
    expectSameClassification(props);
  }
}

TEST(LoomFlatteningParityTest, RandomMapsMatchFabric) {
  const auto& cases = singleKeyCases();
  std::mt19937 rng(0x100 /* the fixed seed from the design */);
  std::uniform_int_distribution<size_t> keyPick(0, cases.size() - 1);
  std::uniform_int_distribution<size_t> keyCount(1, 6);
  std::uniform_int_distribution<size_t> valuePick(0, 3);

  for (int index = 0; index < 5000; ++index) {
    folly::dynamic props = folly::dynamic::object();
    const auto count = keyCount(rng);
    for (size_t added = 0; added < count; ++added) {
      const auto& [key, values] = cases[keyPick(rng) % cases.size()];
      props[key] = values[valuePick(rng) % values.size()];
    }
    expectSameClassification(props);
  }
}

} // namespace facebook::react
