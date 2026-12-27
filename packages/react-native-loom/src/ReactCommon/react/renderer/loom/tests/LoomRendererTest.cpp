/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <map>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <iostream>
#include <string>
#include <set>
#include <memory>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

#include <folly/json.h>
#include <gtest/gtest.h>
#include <thread>
#include "../core/LoomInput.h"
#include "../../../loom/Loom.h"
#include <react/renderer/loom/binding/LoomSourceLink.h>
#include <react/renderer/loom/binding/LoomCommitApply.h>
#include <react/renderer/loom/core/LoomSources.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/components/root/RootComponentDescriptor.h>
#include <react/renderer/components/scrollview/ScrollContentViewComponentDescriptor.h>
#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/core/ComponentDescriptor.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/uimanager/UIManager.h>
#include "LoomTestTraits.h"
#include <react/renderer/loom/binding/LoomApiInternal.h>
#include "TestUIManagerDelegate.h"

#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/featureflags/ReactNativeFeatureFlagsDefaults.h>
#include <react/renderer/animationbackend/AnimatedProps.h>
#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/core/LoomViewClassification.h>
#include <react/renderer/loom/core/LoomSignalTable.h>
#include <react/renderer/loom/binding/LoomBinding.h>
#include <react/renderer/loom/worker/LoomWorker.h>

namespace facebook::react {

namespace {

LoomRenderer::NativeOperations testOperations() {
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {
  };
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  return operations;
}

folly::dynamic encodeForTest(const LoomMountBatch& batch) {
  auto encoded = folly::dynamic::array();
  size_t instructionCount = 0;
  size_t objectCount = 0;
  for (const auto& operation : batch.operations) {
    std::visit(
        [&](const auto& typed) {
          using T = std::decay_t<decltype(typed)>;
          if constexpr (std::is_same_v<T, DirectCreateOperation>) {
            instructionCount += 3;
            objectCount += 2;
            encoded.push_back(0);
            encoded.push_back(static_cast<int>(typed.tag));
            encoded.push_back(typed.layoutable ? 1 : 0);
            encoded.push_back(typed.componentName);
            encoded.push_back(typed.props.toDynamic());
          } else if constexpr (std::is_same_v<T, DirectUpdatePropsOperation>) {
            instructionCount += 2;
            objectCount += 1;
            encoded.push_back(1);
            encoded.push_back(static_cast<int>(typed.tag));
            encoded.push_back(typed.props.toDynamic());
          } else if constexpr (
              std::is_same_v<T, DirectInsertOperation> ||
              std::is_same_v<T, DirectRemoveOperation>) {
            instructionCount += 4;
            encoded.push_back(std::is_same_v<T, DirectInsertOperation> ? 2 : 3);
            encoded.push_back(static_cast<int>(typed.parentTag));
            encoded.push_back(static_cast<int>(typed.tag));
            encoded.push_back(static_cast<int>(typed.index));
          } else if constexpr (std::is_same_v<T, DirectLayoutOperation>) {
            instructionCount += 9;
            encoded.push_back(4);
            encoded.push_back(static_cast<int>(typed.tag));
            encoded.push_back(static_cast<int>(typed.parentTag));
            encoded.push_back(typed.displayType);
            encoded.push_back(typed.layoutDirection);
            encoded.push_back(typed.x);
            encoded.push_back(typed.y);
            encoded.push_back(typed.width);
            encoded.push_back(typed.height);
          } else if constexpr (std::is_same_v<T, DirectDeleteOperation>) {
            instructionCount += 2;
            encoded.push_back(5);
            encoded.push_back(static_cast<int>(typed.tag));
          } else {
            instructionCount += 6;
            encoded.push_back(
                std::is_same_v<T, DirectPaddingOperation> ? 6 : 7);
            encoded.push_back(static_cast<int>(typed.tag));
            for (const auto inset : typed.insets)
              encoded.push_back(inset);
          }
        },
        operation);
  }
  EXPECT_EQ(instructionCount, batch.instructionCount);
  EXPECT_EQ(objectCount, batch.objectCount);
  return encoded;
}

folly::dynamic sizedProps(float width) {
  // Most existing tests exercise host-view mounting explicitly. Flattening is
  // covered separately using the production default (collapsable=true).
  return folly::dynamic::object("width", width)("height", 20.0)(
      "collapsable", false);
}

void makeRoot(
    LoomRenderer& renderer,
    float width = 200,
    float height = 200) {
  renderer.setConstraints(width, height, width, height);
  renderer.createNode(1, "Root", folly::dynamic::object());
}

std::vector<std::tuple<int, int, int, int>> structureOperations(
    const folly::dynamic& operations) {
  std::vector<std::tuple<int, int, int, int>> result;
  for (size_t index = 0; index < operations.size();) {
    const auto operation = static_cast<int>(operations[index++].asInt());
    switch (operation) {
      case 0: // Create: 4 operands.
        index += 4;
        break;
      case 1: // UpdateProps: 2 operands.
        index += 2;
        break;
      case 2: // Insert
      case 3: { // Remove
        const auto parent = static_cast<int>(operations[index++].asInt());
        const auto child = static_cast<int>(operations[index++].asInt());
        const auto childIndex = static_cast<int>(operations[index++].asInt());
        result.emplace_back(operation, parent, child, childIndex);
        break;
      }
      case 4: // Layout: 8 operands.
        index += 8;
        break;
      case 5: // Delete: 1 operand.
        index += 1;
        break;
      case 6: // Padding
      case 7: // Overflow inset
        index += 5;
        break;
      default:
        ADD_FAILURE() << "Unknown direct operation " << operation;
        return result;
    }
    if (index > operations.size()) {
      ADD_FAILURE() << "Direct operation overruns its instruction batch";
      return result;
    }
  }
  return result;
}

// The sequence of direct-operation kinds in a batch, decoded with the same
// operand widths the other helpers use. Lets a test assert on which kinds a
// batch contains without depending on the tags or props inside it.
std::vector<int> operationKinds(const folly::dynamic& operations) {
  std::vector<int> result;
  for (size_t index = 0; index < operations.size();) {
    const auto operation = static_cast<int>(operations[index++].asInt());
    result.push_back(operation);
    switch (operation) {
      case 0: // Create
        index += 4;
        break;
      case 1: // UpdateProps
        index += 2;
        break;
      case 2: // Insert
      case 3: // Remove
        index += 3;
        break;
      case 4: // Layout
        index += 8;
        break;
      case 5: // Delete
        index += 1;
        break;
      case 6: // Padding
      case 7: // Overflow inset
        index += 5;
        break;
      default:
        ADD_FAILURE() << "Unknown direct operation " << operation;
        return result;
    }
  }
  return result;
}

std::vector<Tag> deletedTags(const folly::dynamic& operations) {
  std::vector<Tag> result;
  for (size_t index = 0; index < operations.size();) {
    const auto operation = static_cast<int>(operations[index++].asInt());
    switch (operation) {
      case 0:
        index += 4;
        break;
      case 1:
        index += 2;
        break;
      case 2:
      case 3:
        index += 3;
        break;
      case 4:
        index += 8;
        break;
      case 5:
        result.push_back(static_cast<Tag>(operations[index++].asInt()));
        break;
      case 6:
      case 7:
        index += 5;
        break;
      default:
        ADD_FAILURE() << "Unknown direct operation " << operation;
        return result;
    }
  }
  return result;
}

std::vector<Tag> createdTags(const folly::dynamic& operations) {
  std::vector<Tag> result;
  for (size_t index = 0; index < operations.size();) {
    const auto operation = static_cast<int>(operations[index++].asInt());
    switch (operation) {
      case 0:
        result.push_back(static_cast<Tag>(operations[index].asInt()));
        index += 4;
        break;
      case 1:
        index += 2;
        break;
      case 2:
      case 3:
        index += 3;
        break;
      case 4:
        index += 8;
        break;
      case 5:
        index += 1;
        break;
      case 6:
      case 7:
        index += 5;
        break;
      default:
        ADD_FAILURE() << "Unknown direct operation " << operation;
        return result;
    }
  }
  return result;
}

std::vector<folly::dynamic> updatedProps(const folly::dynamic& operations) {
  std::vector<folly::dynamic> result;
  for (size_t index = 0; index < operations.size();) {
    const auto operation = static_cast<int>(operations[index++].asInt());
    switch (operation) {
      case 0:
        index += 4;
        break;
      case 1:
        index++; // tag
        result.push_back(operations[index++]);
        break;
      case 2:
      case 3:
        index += 3;
        break;
      case 4:
        index += 8;
        break;
      case 5:
        index++;
        break;
      case 6:
      case 7:
        index += 5;
        break;
      default:
        ADD_FAILURE() << "Unknown direct operation " << operation;
        return result;
    }
  }
  return result;
}

std::vector<std::pair<Tag, Tag>> layoutOperations(
    const folly::dynamic& operations) {
  std::vector<std::pair<Tag, Tag>> result;
  for (size_t index = 0; index < operations.size();) {
    const auto operation = static_cast<int>(operations[index++].asInt());
    switch (operation) {
      case 0:
        index += 4;
        break;
      case 1:
        index += 2;
        break;
      case 2:
      case 3:
        index += 3;
        break;
      case 4: {
        const auto tag = static_cast<Tag>(operations[index++].asInt());
        const auto parent = static_cast<Tag>(operations[index++].asInt());
        result.emplace_back(tag, parent);
        index += 6;
        break;
      }
      case 5:
        index += 1;
        break;
      case 6:
      case 7:
        index += 5;
        break;
      default:
        ADD_FAILURE() << "Unknown direct operation " << operation;
        return result;
    }
    if (index > operations.size()) {
      ADD_FAILURE() << "Direct operation overruns its instruction batch";
      return result;
    }
  }
  return result;
}

std::vector<std::pair<Tag, std::array<float, 4>>> overflowOperations(
    const folly::dynamic& operations) {
  std::vector<std::pair<Tag, std::array<float, 4>>> result;
  for (size_t index = 0; index < operations.size();) {
    const auto operation = static_cast<int>(operations[index++].asInt());
    if (operation == 7) {
      const auto tag = static_cast<Tag>(operations[index++].asInt());
      std::array<float, 4> insets{};
      for (auto& inset : insets)
        inset = operations[index++].asDouble();
      result.emplace_back(tag, insets);
    } else if (operation == 0) {
      index += 4;
    } else if (operation == 1 || operation == 5) {
      index += operation == 1 ? 2 : 1;
    } else if (operation == 2 || operation == 3) {
      index += 3;
    } else if (operation == 4) {
      index += 8;
    } else if (operation == 6) {
      index += 5;
    } else {
      ADD_FAILURE() << "Unknown direct operation " << operation;
      break;
    }
  }
  return result;
}


// A host component that measures itself: its size is the one the platform
// reported into its state, as a desktop or native view does.
struct MeasuredSelfStateData {
  float width{10};
};
inline constexpr char kMeasuredSelfName[] = "LoomTestMeasuredSelf";
ShadowNodeFamily::Shared measuredSelfFamily;
class MeasuredSelfShadowNode final
    : public ConcreteViewShadowNode<
          kMeasuredSelfName,
          ViewProps,
          ViewEventEmitter,
          MeasuredSelfStateData> {
 public:
  using ConcreteViewShadowNode::ConcreteViewShadowNode;
  static ShadowNodeTraits BaseTraits() {
    auto traits = ConcreteViewShadowNode::BaseTraits();
    traits.set(ShadowNodeTraits::Trait::LeafYogaNode);
    traits.set(ShadowNodeTraits::Trait::MeasurableYogaNode);
    return traits;
  }
  Size measureContent(const LayoutContext&, const LayoutConstraints&)
      const override {
    measuredSelfFamily = getFamilyShared();
    return {getStateData().width, 20};
  }
};
using MeasuredSelfDescriptor =
    ConcreteComponentDescriptor<MeasuredSelfShadowNode>;

ShadowNodeFamily::Shared scrollContentFamily;
// The descriptor React Native ships, which also keeps the family of the node it adopts.
class CapturingScrollContentDescriptor final : public ConcreteComponentDescriptor<ScrollContentViewShadowNode> {
 public:
  using ConcreteComponentDescriptor::ConcreteComponentDescriptor;
  void adopt(ShadowNode& shadowNode) const override {
    static_cast<ScrollContentViewShadowNode&>(shadowNode).applySafeAreaPadding();
    ConcreteComponentDescriptor::adopt(shadowNode);
    scrollContentFamily = shadowNode.getFamilyShared();
  }
};

float lastLayoutY(const LoomMountBatch& batch, Tag tag) {
  float y = -1;
  for (const auto& operation : batch.operations) {
    if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation); layout != nullptr && layout->tag == tag) {
      y = layout->y;
    }
  }
  return y;
}

float lastLayoutWidth(const LoomMountBatch& batch, Tag tag) {
  float width = -1;
  for (const auto& operation : batch.operations) {
    if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation);
        layout != nullptr && layout->tag == tag) {
      width = layout->width;
    }
  }
  return width;
}

} // namespace

// A component view's native state update reaches its ShadowNode and changes the next commit's layout, as in Fabric:
// the scroll content view pads its content for the safe area the scroll view reports.
namespace {
/** Fabric on Android keeps `display: none` views mounted; on iOS it leaves them out. */
struct ScopedHiddenViews {
  explicit ScopedHiddenViews(bool unmounted) {
    LoomRenderer::overrideUnmountsHiddenForTesting(unmounted ? 1 : 0);
  }
  ~ScopedHiddenViews() {
    LoomRenderer::overrideUnmountsHiddenForTesting(-1);
  }
};
} // namespace

TEST(LoomRendererTest, ScrollContentViewStateUpdatePadsItsContent) {
  auto contextContainer = std::make_shared<ContextContainer>();
  ComponentDescriptorProviderRegistry providerRegistry{};
  providerRegistry.add(concreteComponentDescriptorProvider<CapturingScrollContentDescriptor>());
  std::shared_ptr<const ComponentDescriptorRegistry> registry = providerRegistry.createComponentDescriptorRegistry(
      ComponentDescriptorParameters{.eventDispatcher = EventDispatcher::Shared{}, .contextContainer = contextContainer, .flavor = nullptr});
  contextContainer->insert("ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE", std::weak_ptr<const ComponentDescriptorRegistry>(registry));

  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) { batch = std::move(next); };
  LoomRenderer renderer(1, std::move(operations));
  renderer.setCompat(std::make_shared<LoomCompat>(contextContainer));
  makeRoot(renderer);
  renderer.createNode(2, "ScrollContentView", folly::dynamic::object("collapsable", false));
  renderer.createNode(3, "View", folly::dynamic::object("width", 10)("height", 10)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  EXPECT_EQ(lastLayoutY(batch, 3), 0);
  ASSERT_NE(scrollContentFamily, nullptr);

  batch = {};
  ASSERT_TRUE(renderer.applyComponentState(StateUpdate{
      .family = scrollContentFamily,
      .callback = [](const StateData::Shared&) -> StateData::Shared {
        auto data = std::make_shared<ScrollContentViewState>();
        data->safeAreaPadding = {0, 47, 0, 0};
        return data;
      }}));
  EXPECT_EQ(lastLayoutY(batch, 3), 47);
  scrollContentFamily.reset();
}

// Fabric dirties a measurable node when a new revision (here, new state)
// invalidates its measurement. Loom must ask the component again rather than
// keep Yoga's cached measurement until the style changes.
TEST(LoomRendererTest, StateUpdateRemeasuresAComponentThatMeasuresItself) {
  auto contextContainer = std::make_shared<ContextContainer>();
  ComponentDescriptorProviderRegistry providerRegistry{};
  providerRegistry.add(
      concreteComponentDescriptorProvider<MeasuredSelfDescriptor>());
  std::shared_ptr<const ComponentDescriptorRegistry> registry =
      providerRegistry.createComponentDescriptorRegistry(
          ComponentDescriptorParameters{
              .eventDispatcher = EventDispatcher::Shared{},
              .contextContainer = contextContainer,
              .flavor = nullptr});
  contextContainer->insert(
      "ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE",
      std::weak_ptr<const ComponentDescriptorRegistry>(registry));

  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  renderer.setCompat(std::make_shared<LoomCompat>(contextContainer));
  makeRoot(renderer);
  renderer.createNode(
      2,
      kMeasuredSelfName,
      folly::dynamic::object("position", "absolute")("collapsable", false));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(lastLayoutWidth(batch, 2), 10);
  ASSERT_NE(measuredSelfFamily, nullptr);

  batch = {};
  ASSERT_TRUE(renderer.applyComponentState(StateUpdate{
      .family = measuredSelfFamily,
      .callback = [](const StateData::Shared&) -> StateData::Shared {
        auto data = std::make_shared<MeasuredSelfStateData>();
        data->width = 40;
        return data;
      }}));
  EXPECT_EQ(lastLayoutWidth(batch, 2), 40);
  measuredSelfFamily.reset();
}

namespace {

// Places its content below its layout origin by an offset its native view reports in state, as
// react-native-screens' screen does on iOS (the height of the native header above it).
struct ContentOffsetStateData {
  float offsetY{0};
};
inline constexpr char kContentOffsetName[] = "LoomTestContentOffset";
ShadowNodeFamily::Shared contentOffsetFamily;
class ContentOffsetShadowNode final
    : public ConcreteViewShadowNode<
          kContentOffsetName,
          ViewProps,
          ViewEventEmitter,
          ContentOffsetStateData> {
 public:
  using ConcreteViewShadowNode::ConcreteViewShadowNode;
  Point getContentOriginOffset(bool /*includeTransform*/) const override {
    contentOffsetFamily = getFamilyShared();
    return {0, getStateData().offsetY};
  }
};
using ContentOffsetDescriptor =
    ConcreteComponentDescriptor<ContentOffsetShadowNode>;

} // namespace

// What IntersectionObserver and ResizeObserver report: boxes from the layout, clipped by the ancestors that clip.
TEST(LoomRendererTest, ObservedBoxesFollowScrollClippingAndDisplay) {
  const auto box = [](folly::dynamic props) {
    props["collapsable"] = false;
    return props;
  };
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer, 400, 400);
  renderer.createNode(2, "RCTScrollView", box(folly::dynamic::object("height", 100.0)("marginTop", 50.0)));
  renderer.createNode(3, "RCTScrollContentView", box(folly::dynamic::object()));
  renderer.createNode(
      4, "RCTView", box(folly::dynamic::object("height", 60.0)("width", 80.0)("padding", 5.0)("borderWidth", 2.0)));
  renderer.createNode(5, "RCTView", box(folly::dynamic::object("height", 60.0)("width", 80.0)));
  renderer.setChildren(3, {4, 5});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  const auto content = renderer.observedBox(4);
  EXPECT_TRUE(content.connected);
  EXPECT_EQ(content.depth, 4);
  EXPECT_EQ(content.width, 80);
  EXPECT_EQ(content.contentWidth, 66);
  EXPECT_EQ(content.contentHeight, 46);
  EXPECT_EQ(content.paddingLeft, 5) << "the content rect starts at the padding, borders left out";

  std::vector<Tag> scrollers;
  renderer.collectScrollAncestors(5, scrollers);
  EXPECT_EQ(scrollers, std::vector<Tag>{2});

  LoomRenderer::Metrics rect;
  ASSERT_TRUE(renderer.observedRect(5, 0, false, {}, rect));
  EXPECT_EQ(rect.y, 110);
  EXPECT_EQ(rect.height, 60);
  ASSERT_TRUE(renderer.observedRect(5, 0, true, {}, rect));
  EXPECT_EQ(rect.height, 40) << "cut by the scroll view";
  ASSERT_TRUE(renderer.observedRect(5, 2, true, {}, rect));
  EXPECT_EQ(rect.height, 60) << "the observation root itself does not clip";

  TagMap<std::pair<float, float>> scrolled;
  scrolled[2] = {0, 30};
  ASSERT_TRUE(renderer.observedRect(5, 0, true, scrolled, rect));
  EXPECT_EQ(rect.y, 80);
  EXPECT_EQ(rect.height, 60);
  scrolled[2] = {0, 90};
  EXPECT_FALSE(renderer.observedRect(4, 0, true, scrolled, rect)) << "scrolled out";
  EXPECT_FALSE(renderer.observedRect(4, 5, true, scrolled, rect)) << "not an ancestor";

  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("display", "none"));
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(renderer.observedBox(4).hidden);
  EXPECT_FALSE(renderer.observedRect(4, 0, false, {}, rect));
  renderer.completeRoot(1, {});
  EXPECT_FALSE(renderer.observedBox(4).connected);
}

// Fabric's measure (getRelativeLayoutMetrics with transforms) adds every ancestor's
// getContentOriginOffset; measureLayout, without transforms, does not. Pressability compares a
// touch against `measure`'s page position, so a missing offset cancels every press below it.
TEST(LoomRendererTest, MeasureIncludesAnAncestorsContentOriginOffset) {
  auto contextContainer = std::make_shared<ContextContainer>();
  ComponentDescriptorProviderRegistry providerRegistry{};
  providerRegistry.add(
      concreteComponentDescriptorProvider<ContentOffsetDescriptor>());
  std::shared_ptr<const ComponentDescriptorRegistry> registry =
      providerRegistry.createComponentDescriptorRegistry(
          ComponentDescriptorParameters{
              .eventDispatcher = EventDispatcher::Shared{},
              .contextContainer = contextContainer,
              .flavor = nullptr});
  contextContainer->insert(
      "ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE",
      std::weak_ptr<const ComponentDescriptorRegistry>(registry));

  LoomRenderer renderer(1, testOperations());
  renderer.setCompat(std::make_shared<LoomCompat>(contextContainer));
  makeRoot(renderer, 400, 400);
  renderer.createNode(
      2, kContentOffsetName, folly::dynamic::object("flex", 1.0)("collapsable", false));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("marginTop", 10.0)("height", 20.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
  EXPECT_EQ(metrics.y, 10);
  ASSERT_NE(contentOffsetFamily, nullptr);

  ASSERT_TRUE(renderer.applyComponentState(StateUpdate{
      .family = contentOffsetFamily,
      .callback = [](const StateData::Shared&) -> StateData::Shared {
        auto data = std::make_shared<ContentOffsetStateData>();
        data->offsetY = 64;
        return data;
      }}));
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
  EXPECT_EQ(metrics.y, 74) << "measure must include the screen's content offset";
  EXPECT_EQ(metrics.height, 20);
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 2, metrics));
  EXPECT_EQ(metrics.y, 74) << "relative to the screen itself, as Fabric adds the ancestor's too";
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics, false, false));
  EXPECT_EQ(metrics.y, 10) << "measureLayout leaves content offsets out";
  contentOffsetFamily.reset();
}

// The UI thread reads a published view while the next commit computes: it must give what the live renderer
// gave when it was published, content offsets included, and keep giving it while the renderer moves on.
TEST(LoomRendererTest, APublishedViewMeasuresAsTheRendererDidWhenItWasPublished) {
  auto contextContainer = std::make_shared<ContextContainer>();
  ComponentDescriptorProviderRegistry providerRegistry{};
  providerRegistry.add(
      concreteComponentDescriptorProvider<ContentOffsetDescriptor>());
  std::shared_ptr<const ComponentDescriptorRegistry> registry =
      providerRegistry.createComponentDescriptorRegistry(
          ComponentDescriptorParameters{
              .eventDispatcher = EventDispatcher::Shared{},
              .contextContainer = contextContainer,
              .flavor = nullptr});
  contextContainer->insert(
      "ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE",
      std::weak_ptr<const ComponentDescriptorRegistry>(registry));

  LoomRenderer renderer(1, testOperations());
  renderer.setCompat(std::make_shared<LoomCompat>(contextContainer));
  makeRoot(renderer, 400, 400);
  renderer.createNode(
      2, kContentOffsetName, folly::dynamic::object("flex", 1.0)("collapsable", false));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("marginTop", 10.0)("paddingLeft", 5.0)("collapsable", false));
  renderer.createNode(
      4,
      "RCTView",
      folly::dynamic::object("marginTop", 7.0)("height", 20.0)("transform", folly::dynamic::array(folly::dynamic::object("scale", 2.0)))(
          "collapsable", false));
  renderer.createNode(5, "RCTView", folly::dynamic::object("height", 30.0)("collapsable", false));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3, 5});
  renderer.completeRoot(1, {2});
  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(4, 0, metrics));
  ASSERT_NE(contentOffsetFamily, nullptr);
  ASSERT_TRUE(renderer.applyComponentState(StateUpdate{
      .family = contentOffsetFamily,
      .callback = [](const StateData::Shared&) -> StateData::Shared {
        auto data = std::make_shared<ContentOffsetStateData>();
        data->offsetY = 64;
        return data;
      }}));

  const auto expectSame = [&](const LoomRenderer::PublishedView& view, Tag tag, Tag ancestor, bool transform, bool scroll) {
    LoomRenderer::Metrics live;
    LoomRenderer::Metrics published;
    ASSERT_TRUE(renderer.metricsRelativeTo(tag, ancestor, live, transform, scroll));
    ASSERT_TRUE(renderer.metricsFromPublished(view, tag, ancestor, published, transform, scroll));
    EXPECT_EQ(published.x, live.x);
    EXPECT_EQ(published.y, live.y);
    EXPECT_EQ(published.width, live.width);
    EXPECT_EQ(published.height, live.height);
  };
  const auto view = renderer.publish({4}, nullptr);
  EXPECT_EQ(view->find(5), nullptr) << "only held nodes and their ancestors are published";
  ASSERT_NE(view->find(2), nullptr);
  EXPECT_EQ(view->find(2)->originY, 64);
  for (const bool transform : {true, false}) {
    expectSame(*view, 4, 0, transform, true);
    expectSame(*view, 4, 2, transform, false);
    expectSame(*view, 4, 3, transform, true);
  }
  LoomRenderer::Metrics before;
  ASSERT_TRUE(renderer.metricsFromPublished(*view, 4, 0, before));

  renderer.cloneNodeWithNewProps(3, folly::dynamic::object("marginTop", 40.0));
  renderer.completeRoot(1, {2});
  LoomRenderer::Metrics after;
  ASSERT_TRUE(renderer.metricsFromPublished(*view, 4, 0, after));
  EXPECT_EQ(after.y, before.y) << "a published view does not move with the renderer";
  const auto next = renderer.publish({4}, view);
  expectSame(*next, 4, 0, true, true);
  EXPECT_EQ(next->nodes.at(4), view->nodes.at(4)) << "an unchanged node keeps its record";
  EXPECT_NE(next->nodes.at(3), view->nodes.at(3));
  EXPECT_EQ(renderer.publish({4}, next), next) << "nothing changed: the same view";
  contentOffsetFamily.reset();
}

TEST(
    LoomRendererTest,
    RetainedNodeWithUnchangedGeometryDoesNotReemitLayout) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  // `cloneNode` is a no-op by contract (same props, same children), so a second
  // commit of the unchanged node is the same statement - and is the path the
  // reconciler actually takes.
  renderer.completeRoot(1, {2});

  EXPECT_TRUE(layoutOperations(batch).empty());
}

// An absolutely positioned child without insets: classic React Native layout
// (every Yoga erratum) places it at the parent's border box, strict
// conformance at its content box, inside the padding. `mode` selects the
// errata for the subtree as Fabric's resolveErrata does.
static float absoluteChildLeft(const char* mode) {
  auto operations = testOperations();
  float left = -1;
  operations.applyBatch = [&left](SurfaceId, LoomMountBatch next) {
    for (const auto& operation : next.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation);
          layout != nullptr && layout->tag == 4) {
        left = layout->x;
      }
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  renderer.createNode(
      2,
      "LayoutConformance",
      folly::dynamic::object("mode", mode)("display", "contents"));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 200.0)("height", 200.0)("padding", 10.0)(
          "collapsable", false));
  renderer.createNode(
      4,
      "RCTView",
      folly::dynamic::object("position", "absolute")("width", 20.0)(
          "height", 20.0)("collapsable", false));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  return left;
}

// A tag React reuses for a new node starts a new version: an offscreen hiding
// of the node it replaces must not hide the new one.
TEST(LoomRendererTest, RecreatingAHiddenTagShowsTheNewNode) {
  int displayType = -1;
  auto operations = testOperations();
  operations.applyBatch = [&displayType](SurfaceId, LoomMountBatch next) {
    for (const auto& operation : next.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation);
          layout != nullptr && layout->tag == 2) {
        displayType = layout->displayType;
      }
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.setOffscreenHidden(2, true);
  renderer.completeRoot(1, {2});
  ASSERT_EQ(displayType, 0);

  renderer.createNode(2, "RCTView", sizedProps(80));
  renderer.completeRoot(1, {2});
  EXPECT_FALSE(renderer.offscreenHidden(2));
  EXPECT_EQ(displayType, 1);
}

// Nodes with the same layout props share one Yoga style template: hiding one
// (a hidden Activity) takes it out of the layout, and hides no other node.
TEST(LoomRendererTest, OffscreenHidingANodeOfASharedShapeTakesItOutOfLayout) {
  std::map<Tag, DirectLayoutOperation> layouts;
  auto operations = testOperations();
  operations.applyBatch = [&layouts](SurfaceId, LoomMountBatch next) {
    for (const auto& operation : next.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
        layouts.insert_or_assign(layout->tag, *layout);
      }
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2, "RCTView", folly::dynamic::object("collapsable", false));
  renderer.createNode(3, "RCTView", sizedProps(100));
  renderer.createNode(4, "RCTView", sizedProps(100));
  renderer.setChildren(2, {3, 4});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(layouts.at(4).y, 20);

  renderer.setOffscreenHidden(3, true);
  renderer.completeRoot(1, {2});
  EXPECT_EQ(layouts.at(3).displayType, 0);
  EXPECT_EQ(layouts.at(4).displayType, 1);
  EXPECT_EQ(layouts.at(4).y, 0);

  renderer.createNode(5, "RCTView", sizedProps(100));
  renderer.setChildren(2, {3, 4, 5});
  renderer.completeRoot(1, {2});
  EXPECT_EQ(layouts.at(5).displayType, 1);
  EXPECT_EQ(layouts.at(5).y, 20);

  renderer.setOffscreenHidden(3, false);
  renderer.completeRoot(1, {2});
  EXPECT_EQ(layouts.at(3).displayType, 1);
  EXPECT_EQ(layouts.at(4).y, 20);
  EXPECT_EQ(layouts.at(5).y, 40);
}

TEST(LoomRendererTest, LayoutConformanceModeSelectsTheYogaErrata) {
  EXPECT_EQ(absoluteChildLeft("compatibility"), 0);
  EXPECT_EQ(absoluteChildLeft("strict"), 10);
}

TEST(LoomRendererTest, LayoutConformanceUsesAndroidViewHostName) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "LayoutConformance",
      folly::dynamic::object("mode", "strict")("collapsable", false));
  renderer.completeRoot(1, {2});

  const auto created = std::find_if(
      batch.operations.begin(),
      batch.operations.end(),
      [](const auto& operation) {
        return std::holds_alternative<DirectCreateOperation>(operation);
      });
  ASSERT_NE(created, batch.operations.end());
  EXPECT_EQ(std::get<DirectCreateOperation>(*created).componentName, "RCTView");
}

TEST(
    LoomRendererTest,
    LayoutOnlyViewFlattensChildrenAndPreservesLayoutEvent) {
  LoomMountBatch batch;
  std::vector<Tag> layoutEvents;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  operations.dispatchEvent = [&layoutEvents](
                                 SurfaceId,
                                 Tag tag,
                                 const std::string&,
                                 folly::dynamic,
                                 RawEvent::Category,
                                 bool) { layoutEvents.push_back(tag); };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 100.0)("height", 100.0)("left", 20.0)(
          "top", 30.0)("position", "absolute")("padding", 10.0)(
          "onLayout", true));
  renderer.createNode(3, "RCTView", sizedProps(30));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  bool wrapperIsVirtual = true;
  bool childInsertedAtRoot = false;
  bool childHasFlattenedFrame = false;
  for (const auto& operation : batch.operations) {
    if (const auto* create = std::get_if<DirectCreateOperation>(&operation);
        create != nullptr && create->tag == 2) {
      wrapperIsVirtual = false; // a flattened wrapper is never created on the host
    } else if (const auto* insert =
                   std::get_if<DirectInsertOperation>(&operation);
               insert != nullptr && insert->tag == 3) {
      childInsertedAtRoot = insert->parentTag == 1;
    } else if (const auto* layout =
                   std::get_if<DirectLayoutOperation>(&operation);
               layout != nullptr && layout->tag == 3) {
      childHasFlattenedFrame = layout->parentTag == 1 &&
          std::abs(layout->x - 30.0f) < 0.01f &&
          std::abs(layout->y - 40.0f) < 0.01f;
    }
  }
  EXPECT_TRUE(wrapperIsVirtual);
  EXPECT_TRUE(childInsertedAtRoot);
  EXPECT_TRUE(childHasFlattenedFrame);
  EXPECT_EQ(layoutEvents, (std::vector<Tag>{2}));
}

TEST(LoomRendererTest, PlatformColorsReachTheHostAsTheColorTheyResolveTo) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  operations.resolvePlatformColor = [](SurfaceId, const std::vector<std::string>& paths) -> std::optional<int32_t> {
    if (paths.size() == 2 && paths[0] == "?missing" && paths[1] == "@color/known") {
      return static_cast<int32_t>(0xFF336699);
    }
    return std::nullopt;
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "RCTView",
      folly::parseJson(R"({"width":50,"height":50,"backgroundColor":{"resource_paths":["?missing","@color/known"]},)"
                       R"("borderColor":{"resource_paths":["?none"],"fallback":"#ff0000"},)"
                       R"("shadowColor":{"resource_paths":["?none"]}})"));
  renderer.completeRoot(1, {2});

  std::optional<LoomProps> created;
  for (const auto& operation : batch.operations) {
    if (const auto* create = std::get_if<DirectCreateOperation>(&operation); create != nullptr && create->tag == 2) {
      created = create->props;
    }
  }
  ASSERT_TRUE(created.has_value());
  EXPECT_EQ(created->get("backgroundColor")->asInt(), static_cast<int32_t>(0xFF336699));
  EXPECT_EQ(created->get("borderColor")->asInt(), static_cast<int32_t>(0xFFFF0000));
  EXPECT_EQ(created->get("shadowColor")->asInt(), 0);
}

TEST(LoomRendererTest, ValuesOfTheWrongTypeResetTheirPropAndNestedPlatformColorsResolve) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  operations.resolvePlatformColor = [](SurfaceId, const std::vector<std::string>& paths) -> std::optional<int32_t> {
    return paths.size() == 1 && paths[0] == "?shadow" ? std::optional<int32_t>(static_cast<int32_t>(0xFF102030)) : std::nullopt;
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "RCTView",
      folly::parseJson(R"({"width":50,"height":50,"opacity":"0.5","accessible":1,"zIndex":3,)"
                       R"("boxShadow":[{"offsetX":1,"offsetY":2,"color":{"resource_paths":["?shadow"]}}],)"
                       R"("backgroundImage":[{"type":"linear-gradient","colorStops":[{"color":{"resource_paths":["?shadow"]},"positions":["0%"]}]}]})"));
  renderer.completeRoot(1, {2});

  std::optional<LoomProps> created;
  for (const auto& operation : batch.operations) {
    if (const auto* create = std::get_if<DirectCreateOperation>(&operation); create != nullptr && create->tag == 2) {
      created = create->props;
    }
  }
  ASSERT_TRUE(created.has_value());
  const auto* opacity = created->get("opacity");
  EXPECT_TRUE(opacity == nullptr || opacity->isNull());
  const auto* accessible = created->get("accessible");
  EXPECT_TRUE(accessible == nullptr || accessible->isNull());
  EXPECT_EQ(created->get("zIndex")->asInt(), 3);
  const auto* shadow = created->get("boxShadow")->array()->items[0].object()->get("color");
  EXPECT_EQ(shadow->asInt(), static_cast<int32_t>(0xFF102030));
  const auto* stop = created->get("backgroundImage")->array()->items[0].object()->get("colorStops")->array()->items[0].object()->get("color");
  EXPECT_EQ(stop->asInt(), static_cast<int32_t>(0xFF102030));
}

// A structured prop Fabric's parser reads as nothing resets at the boundary; every other value reaches the host unchanged.
TEST(LoomRendererTest, StructuredPropsKeepOrResetAsFabricParsesThem) {
  const std::vector<std::pair<std::string, std::vector<std::string>>> cases = {
      {"boxShadow",
       {R"j([{"offsetX":1,"offsetY":2}])j", R"j([{"offsetX":1,"offsetY":2,"blurRadius":3,"spreadDistance":4,"inset":true,"color":"red"}])j",
        R"j([{"offsetX":1}])j", R"j([{"offsetX":"1","offsetY":2}])j", R"j([{"offsetX":1,"offsetY":2,"inset":1}])j", R"j([1])j",
        R"j("1px 2px 3px red")j", R"j("nonsense")j", R"j(5)j", R"j({"offsetX":1,"offsetY":2})j", R"j([])j",
        R"j([{"offsetX":1,"offsetY":2},{"offsetY":2}])j"}},
      {"filter",
       {R"j([{"blur":2}])j", R"j([{"brightness":1.5},{"opacity":0.5}])j", R"j([{"dropShadow":{"offsetX":1,"offsetY":2}}])j", R"j([{"nonsense":1}])j",
        R"j([{"blur":"x"}])j", R"j("blur(2px)")j", R"j("nonsense")j", R"j(3)j", R"j([])j", R"j([{"hueRotate":"30deg"}])j", R"j([5])j"}},
      {"backgroundImage",
       {R"j([{"type":"linear-gradient","colorStops":[{"color":"red","positions":["0%"]},{"color":"blue","positions":["100%"]}]}])j",
        R"j([{"type":"radial-gradient","colorStops":[{"color":"red"},{"color":"blue"}]}])j", R"j([{"type":"nonsense"}])j",
        R"j("linear-gradient(red, blue)")j", R"j("nonsense")j", R"j(7)j", R"j([])j", R"j([{"type":"linear-gradient"}])j", R"j([3])j"}}};
  Tag next = 10;
  for (const auto& [key, values] : cases) {
    for (const auto& text : values) {
      LoomMountBatch batch;
      auto operations = testOperations();
      operations.applyBatch = [&batch](SurfaceId, LoomMountBatch applied) {
        batch = std::move(applied);
      };
      LoomRenderer renderer(1, std::move(operations));
      makeRoot(renderer);
      const Tag tag = next++;
      folly::dynamic props = folly::dynamic::object("width", 20)("height", 20)("collapsable", false);
      props[key] = folly::parseJson(text);
      const auto fabric = loom_detail::parseViewProps(props);
      const bool fabricKeeps = key == "boxShadow" ? !fabric.boxShadow.empty()
          : key == "filter"                       ? !fabric.filter.empty()
                                                  : !fabric.backgroundImage.empty();
      renderer.createNode(tag, "RCTView", props);
      renderer.completeRoot(1, {tag});
      std::optional<LoomProps> created;
      for (const auto& operation : batch.operations) {
        if (const auto* create = std::get_if<DirectCreateOperation>(&operation); create != nullptr && create->tag == tag) {
          created = create->props;
        }
      }
      ASSERT_TRUE(created.has_value()) << key << ' ' << text;
      const auto* value = created->get(key);
      const bool kept = value != nullptr && !value->isNull() && !(value->isArray() && value->array()->items.empty());
      EXPECT_EQ(kept, fabricKeeps) << key << ' ' << text;
    }
  }
}

// Every fixed prop key, written with a value of each JS type at create and at update: nothing crashes, and a key Fabric reads as
// a number or a bool holds a value of that type or none.
TEST(LoomRendererTest, EveryFixedKeyTakesAnyValueTypeAtCreateAndUpdate) {
  const std::vector<std::string> keys = {
#define LOOM_PROP_KEY(Id, name) name,
#include <react/renderer/loom/props/LoomPropKeyTable.h>
#undef LOOM_PROP_KEY
  };
  const std::vector<folly::dynamic> values = {
      "text", 0.5, true, nullptr, folly::dynamic::object("a", 1), folly::dynamic::array(1, 2)};
  Tag next = 10;
  for (const auto& key : keys) {
    if (key == "style") {
      continue;
    }
    for (const auto& value : values) {
      LoomMountBatch batch;
      auto operations = testOperations();
      operations.applyBatch = [&batch](SurfaceId, LoomMountBatch applied) {
        batch = std::move(applied);
      };
      LoomRenderer renderer(1, std::move(operations));
      makeRoot(renderer);
      const Tag tag = next++;
      renderer.createNode(tag, "RCTView", folly::dynamic::object("width", 20.0)("height", 20.0)(key, value));
      renderer.completeRoot(1, {tag});
      renderer.cloneNodeWithNewProps(tag, folly::dynamic::object(key, value));
      renderer.completeRoot(1, {tag});
      const auto id = LoomPropKeys::idOf(key);
      const bool number = LoomPropKeys::has(id, kLoomKeyNumber);
      const bool boolean = LoomPropKeys::has(id, kLoomKeyBool);
      if (!number && !boolean) {
        continue;
      }
      for (const auto& operation : batch.operations) {
        if (const auto* create = std::get_if<DirectCreateOperation>(&operation); create != nullptr && create->tag == tag) {
          const auto* held = create->props.get(id);
          EXPECT_TRUE(held == nullptr || held->isNull() || (number && held->isNumber()) || (boolean && held->isBool())) << key;
        }
      }
    }
  }
}

TEST(LoomRendererTest, NativeVisibleViewPropPreventsFlattening) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 100.0)("height", 100.0)(
          "backgroundColor", 0xFF00FF00));
  renderer.createNode(3, "RCTView", sizedProps(30));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  bool wrapperIsReal = false;
  bool childInsertedAtWrapper = false;
  for (const auto& operation : batch.operations) {
    if (const auto* create = std::get_if<DirectCreateOperation>(&operation);
        create != nullptr && create->tag == 2) {
      wrapperIsReal = create->layoutable;
    } else if (const auto* insert =
                   std::get_if<DirectInsertOperation>(&operation);
               insert != nullptr && insert->tag == 3) {
      childInsertedAtWrapper = insert->parentTag == 1;
    }
  }
  // A view that forms no stacking context is mounted as a leaf; its child mounts beside it.
  EXPECT_TRUE(wrapperIsReal);
  EXPECT_TRUE(childInsertedAtWrapper);
}

TEST(LoomRendererTest, PaintPatchCannotLeaveLayoutOnlyNodeUnmaterialized) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2, "RCTView", folly::dynamic::object("width", 100.0)("height", 100.0));
  renderer.createNode(3, "RCTView", sizedProps(30));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_FALSE(renderer.tryCommitPaintOnlyProps(
      {{2, folly::dynamic::object("backgroundColor", 0xFF00FF00)}}));

  renderer.cloneNodeWithNewProps(
      2, folly::dynamic::object("backgroundColor", 0xFF00FF00));
  renderer.completeRoot(1, {2});
  bool wrapperIsReal = false;
  for (const auto& operation : batch.operations) {
    if (const auto* create = std::get_if<DirectCreateOperation>(&operation);
        create != nullptr && create->tag == 2) {
      wrapperIsReal = create->layoutable;
    }
  }
  EXPECT_TRUE(wrapperIsReal);
}

TEST(LoomRendererTest, RetainedNodeWithChangedGeometryEmitsLayout) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("width", 70.0));
  renderer.completeRoot(1, {2});

  EXPECT_EQ(
      layoutOperations(batch), (std::vector<std::pair<Tag, Tag>>{{2, 1}}));
}

TEST(LoomRendererTest, RetainedNodeMoveEmitsLayoutWhenParentChangesOnly) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.createNode(3, "RCTView", sizedProps(20));
  renderer.createNode(4, "RCTView", sizedProps(100));
  renderer.setIdentity(2, 2);
  renderer.setIdentity(3, 3);
  renderer.setIdentity(4, 4);
  renderer.setChildren(2, {3});
  renderer.setChildren(1, {2, 4});
  renderer.completeRoot(1, {2, 4});

  batch = folly::dynamic::array();
  renderer.captureRemovedMountedEdges({{1, 0}, {2, 2}, {3, 3}, {4, 4}});
  renderer.setChildren(2, {});
  renderer.setChildren(4, {3});
  renderer.setChildren(1, {2, 4});
  renderer.completeRoot(1, {2, 4});

  const auto layouts = layoutOperations(batch);
  EXPECT_EQ(
      std::count(layouts.begin(), layouts.end(), std::make_pair(3, 4)), 1);
}

namespace {

// A tab view that keeps every scene mounted and shows one by flipping `display` on the scene's
// wrapper: the content of the hidden scenes must not take up space.
void expectDisplayToggleSwitchesScenes(bool wrapperIsAView) {
  // Per-step records; `alive` and `layouts` persist (host state), the rest is cleared per step.
  std::map<Tag, DirectLayoutOperation> layouts;
  std::set<Tag> alive;
  std::vector<Tag> deleted;
  std::vector<Tag> created;
  std::vector<std::string> log; // G2: ordered op stream for tags 2..5
  const auto record = [&](const LoomMountBatch& next) {
    for (const auto& operation : next.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
        layouts[layout->tag] = *layout;
        if (layout->tag >= 2 && layout->tag <= 5) {
          log.push_back(
              "layout " + std::to_string(layout->tag) + " display=" +
              std::to_string(layout->displayType) +
              (alive.count(layout->tag) ? "" : " [NOT CREATED]"));
        }
      } else if (const auto* remove = std::get_if<DirectDeleteOperation>(&operation)) {
        deleted.push_back(remove->tag);
        alive.erase(remove->tag);
        if (remove->tag >= 2 && remove->tag <= 5) {
          log.push_back("delete " + std::to_string(remove->tag));
        }
      } else if (const auto* create = std::get_if<DirectCreateOperation>(&operation)) {
        created.push_back(create->tag);
        if (create->layoutable) {
          alive.insert(create->tag);
        } else {
          alive.erase(create->tag);
        }
        if (create->tag >= 2 && create->tag <= 5) {
          log.push_back("create " + std::to_string(create->tag) +
              (create->layoutable ? "" : " (no view)"));
        }
      }
    }
  };
  auto operations = testOperations();
  operations.applyBatch = [&record](SurfaceId, LoomMountBatch next) { record(next); };
  operations.applyBatchEarly = [&record](SurfaceId, LoomMountBatch next) { record(next); };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  const auto wrapperProps = [&](const char* display) {
    auto props = folly::dynamic::object("flex", 1.0)("display", display);
    if (wrapperIsAView) {
      props("collapsable", false);
    }
    return props;
  };
  const auto scene = [&](Tag wrapper, Tag content, const char* display) {
    renderer.createNode(wrapper, "RCTView", wrapperProps(display));
    renderer.createNode(
        content,
        "RCTView",
        folly::dynamic::object("width", 100.0)("height", 50.0)(
            "collapsable", false));
    renderer.setChildren(wrapper, {content});
  };
  scene(2, 4, "flex");
  scene(3, 5, "none");
  renderer.completeRoot(1, {2, 3});
  // Visible: the content has a live view laid out shown with a size, and its wrapper, if the
  // wrapper currently has a view, is shown. A wrapper with no live view contributes nothing.
  const auto visible = [&](Tag tag) {
    const auto found = layouts.find(tag);
    if (!alive.count(tag) || found == layouts.end() || found->second.displayType == 0 ||
        found->second.width <= 0 || found->second.height <= 0) {
      return false;
    }
    const Tag wrapperTag = tag == 4 ? 2 : 3;
    if (alive.count(wrapperTag)) {
      const auto wrapper = layouts.find(wrapperTag);
      return wrapper != layouts.end() && wrapper->second.displayType != 0;
    }
    return true;
  };
  EXPECT_TRUE(visible(4));
  EXPECT_FALSE(visible(5));

  // Tab switch. Content views that already existed must be moved, never deleted or recreated.
  const std::set<Tag> aliveBefore = alive;
  deleted.clear();
  created.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("none"));
  renderer.cloneNodeWithNewProps(3, wrapperProps("flex"));
  renderer.completeRoot(1, {2, 3});
  for (const Tag content : {Tag{4}, Tag{5}}) {
    if (aliveBefore.count(content)) {
      EXPECT_EQ(std::count(deleted.begin(), deleted.end(), content), 0)
          << "tab switch deleted existing content " << content;
      EXPECT_EQ(std::count(created.begin(), created.end(), content), 0)
          << "tab switch recreated existing content " << content;
    }
  }
  for (const auto& line : log) {
    if (line.find("[NOT CREATED]") != std::string::npos) {
      ADD_FAILURE() << "layout sent to a view the host never created: " << line;
    }
  }
  EXPECT_FALSE(visible(4));
  EXPECT_TRUE(visible(5));
  if (::testing::Test::HasFailure()) {
    for (const auto& line : log) {
      std::cerr << "  op: " << line << "\n";
    }
  }
}

} // namespace

namespace {
struct ScopedLoomSetting {
  ScopedLoomSetting(LoomSettingId id, int value) : id(id), previous(LoomSettings::get(id)) {
    LoomSettings::set(id, value);
  }
  ~ScopedLoomSetting() {
    LoomSettings::set(id, previous);
  }
  LoomSettingId id;
  int previous;
};

struct RecordedOps {
  std::vector<Tag> created;
  std::vector<Tag> deleted;
  std::vector<std::pair<Tag, Tag>> inserted; // parent, child
  std::vector<std::pair<Tag, Tag>> removed;
  std::map<Tag, DirectLayoutOperation> layouts;
  std::vector<std::tuple<Tag, double, double>> layoutEvents; // tag, width, height
  std::vector<Tag> layoutOps; // every layout operation, in order
  bool createdTag(Tag tag) const {
    return std::find(created.begin(), created.end(), tag) != created.end();
  }
  bool insertedInto(Tag parent, Tag child) const {
    return std::find(inserted.begin(), inserted.end(), std::make_pair(parent, child)) !=
        inserted.end();
  }
  void clear() {
    layoutEvents.clear();
    layoutOps.clear();
    created.clear();
    deleted.clear();
    inserted.clear();
    removed.clear();
  }
};

LoomRenderer::NativeOperations recordingOperations(RecordedOps& ops) {
  auto operations = testOperations();
  // Early creates (`emitEarlyCreates`) arrive in a batch of their own, ahead of the commit's.
  operations.applyBatch = operations.applyBatchEarly = [&ops](SurfaceId, LoomMountBatch next) {
    for (const auto& operation : next.operations) {
      if (const auto* create = std::get_if<DirectCreateOperation>(&operation)) {
        ops.created.push_back(create->tag);
      } else if (const auto* insert = std::get_if<DirectInsertOperation>(&operation)) {
        ops.inserted.emplace_back(insert->parentTag, insert->tag);
      } else if (const auto* remove = std::get_if<DirectRemoveOperation>(&operation)) {
        ops.removed.emplace_back(remove->parentTag, remove->tag);
      } else if (const auto* deletion = std::get_if<DirectDeleteOperation>(&operation)) {
        ops.deleted.push_back(deletion->tag);
      } else if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
        ops.layouts[layout->tag] = *layout;
        ops.layoutOps.push_back(layout->tag);
      }
    }
  };
  operations.dispatchEvent = [&ops](
                                 SurfaceId,
                                 Tag tag,
                                 const std::string& name,
                                 folly::dynamic payload,
                                 RawEvent::Category,
                                 bool) {
    if (name == "topLayout") {
      const auto& layout = payload["layout"];
      ops.layoutEvents.emplace_back(tag, layout["width"].asDouble(), layout["height"].asDouble());
    }
  };
  return operations;
}

// `deferHiddenViews`: a subtree hidden on its first mount gets no views until it is shown, and
// then it is created and inserted. `wrapperIsAView` covers a wrapper that keeps its own view and
// one that is flattened into its parent.
void expectHiddenOnFirstMountIsCreatedWhenShown(bool wrapperIsAView) {
  ScopedLoomSetting setting(LoomSettingId::DeferHiddenViews, 1);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  const auto wrapperProps = [&](const char* display) {
    auto props = folly::dynamic::object("flex", 1.0)("display", display);
    if (wrapperIsAView) {
      props("collapsable", false);
    }
    return props;
  };
  renderer.createNode(2, "RCTView", wrapperProps("none"));
  renderer.createNode(
      3, "RCTView",
      folly::dynamic::object("width", 100.0)("height", 50.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.createNode(
      4, "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0)("collapsable", false));
  renderer.completeRoot(1, {2, 4});
  EXPECT_TRUE(ops.createdTag(4));
  EXPECT_TRUE(ops.insertedInto(1, 4));
  EXPECT_FALSE(ops.createdTag(2)) << "hidden wrapper was created";
  EXPECT_FALSE(ops.createdTag(3)) << "content of a hidden wrapper was created";
  EXPECT_EQ(ops.layouts.count(3), 0u);

  ops.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("flex"));
  renderer.completeRoot(1, {2, 4});
  EXPECT_TRUE(ops.createdTag(3)) << "content was not created once shown";
  const Tag host = wrapperIsAView ? 2 : 1;
  if (wrapperIsAView) {
    EXPECT_TRUE(ops.createdTag(2));
    EXPECT_TRUE(ops.insertedInto(1, 2));
  }
  EXPECT_TRUE(ops.insertedInto(host, 3)) << "content was not inserted into its host";
  ASSERT_EQ(ops.layouts.count(3), 1u);
  EXPECT_GT(ops.layouts[3].width, 0);
  EXPECT_TRUE(ops.deleted.empty());
}

} // namespace

TEST(LoomRendererTest, DeferHiddenViewsCreatesAHiddenWrapperViewWhenShown) {
  expectHiddenOnFirstMountIsCreatedWhenShown(true);
}

TEST(LoomRendererTest, DeferHiddenViewsCreatesAHiddenFlattenedWrapperWhenShown) {
  expectHiddenOnFirstMountIsCreatedWhenShown(false);
}

// A list in a hidden tab scene: the scene mounts hidden with an empty list, its rows arrive in
// a later commit while it is still hidden, and then the scene is shown. Enough rows are shown at
// once for the commit to create them ahead of itself (`emitEarlyCreates`); every one of them
// must still be inserted.
TEST(LoomRendererTest, DeferHiddenViewsInsertsContentAddedWhileHiddenWhenShown) {
  ScopedLoomSetting defer(LoomSettingId::DeferHiddenViews, 1);
  ScopedLoomSetting early(LoomSettingId::EarlyCreate, 1);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  const auto sceneProps = [](const char* display) {
    return folly::dynamic::object("flex", 1.0)("display", display)("testID", "scene");
  };
  const auto boxProps = [](double height) {
    return folly::dynamic::object("height", height)("collapsable", false);
  };
  renderer.createNode(2, "RCTView", sceneProps("none"));
  renderer.createNode(3, "RCTView", boxProps(300));
  renderer.setChildren(2, {3});
  renderer.createNode(4, "RCTView", boxProps(10));
  renderer.completeRoot(1, {2, 4});
  EXPECT_FALSE(ops.createdTag(3));

  ops.clear();
  std::vector<Tag> rows;
  for (Tag tag = 10; tag < 70; ++tag) {
    renderer.createNode(tag, "RCTView", boxProps(5));
    rows.push_back(tag);
  }
  renderer.setChildren(3, rows);
  renderer.completeRoot(1, {2, 4});
  EXPECT_FALSE(ops.createdTag(10)) << "row of a hidden scene was created";

  ops.clear();
  renderer.cloneNodeWithNewProps(2, sceneProps("flex"));
  renderer.completeRoot(1, {2, 4});
  EXPECT_TRUE(ops.insertedInto(1, 2)) << "scene was not inserted";
  EXPECT_TRUE(ops.insertedInto(1, 3)) << "list was not inserted";
  for (const Tag row : rows) {
    EXPECT_TRUE(ops.createdTag(row)) << row << " was not created";
    EXPECT_TRUE(ops.insertedInto(3, row)) << row << " was not inserted";
  }
}

TEST(LoomRendererTest, DeferHiddenViewsKeepsAViewHiddenAfterItWasCreated) {
  ScopedHiddenViews android(false);
  ScopedLoomSetting setting(LoomSettingId::DeferHiddenViews, 1);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  const auto wrapperProps = [](const char* display) {
    return folly::dynamic::object("flex", 1.0)("display", display)("collapsable", false);
  };
  renderer.createNode(2, "RCTView", wrapperProps("flex"));
  renderer.createNode(
      3, "RCTView",
      folly::dynamic::object("width", 100.0)("height", 50.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(ops.createdTag(2));
  EXPECT_TRUE(ops.createdTag(3));

  ops.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("none"));
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(ops.deleted.empty()) << "a created view was deleted when hidden";
  EXPECT_TRUE(ops.removed.empty()) << "a created view was removed when hidden";
  ASSERT_EQ(ops.layouts.count(2), 1u);
  EXPECT_EQ(ops.layouts[2].displayType, 0) << "the hidden view was not laid out as display:none";

  // A child added while the view is hidden waits until it is shown.
  ops.clear();
  renderer.createNode(
      5, "RCTView",
      folly::dynamic::object("width", 20.0)("height", 20.0)("collapsable", false));
  renderer.setChildren(2, {3, 5});
  renderer.completeRoot(1, {2});
  EXPECT_FALSE(ops.createdTag(5));
  ops.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("flex"));
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(ops.createdTag(5));
  EXPECT_TRUE(ops.insertedInto(2, 5));
}

// Fabric on iOS (and Android with useTraitHiddenOnAndroid) leaves a `display: none` subtree out of the mounted tree.
TEST(LoomRendererTest, AHiddenSubtreeHasNoViewsUntilItIsShownAndLosesThemWhenHiddenAgain) {
  ScopedHiddenViews ios(true);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  const auto wrapperProps = [](const char* display) {
    return folly::dynamic::object("flex", 1.0)("display", display)("collapsable", false);
  };
  const folly::dynamic leaf = folly::dynamic::object("width", 100.0)("height", 50.0)("collapsable", false);
  renderer.createNode(2, "RCTView", wrapperProps("none"));
  renderer.createNode(3, "RCTView", leaf);
  renderer.createNode(4, "RCTView", leaf);
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  for (const Tag tag : {Tag{2}, Tag{3}, Tag{4}}) {
    EXPECT_FALSE(ops.createdTag(tag)) << tag << " was created while hidden";
  }

  ops.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("flex"));
  renderer.completeRoot(1, {2});
  for (const Tag tag : {Tag{2}, Tag{3}, Tag{4}}) {
    EXPECT_TRUE(ops.createdTag(tag)) << tag << " was not created when shown";
  }
  EXPECT_TRUE(ops.insertedInto(3, 4));

  ops.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("none"));
  renderer.completeRoot(1, {2});
  for (const Tag tag : {Tag{2}, Tag{3}, Tag{4}}) {
    EXPECT_EQ(std::count(ops.deleted.begin(), ops.deleted.end(), tag), 1) << tag << " kept its view while hidden";
  }

  // A hide and a show in one batch change nothing.
  ops.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("flex"));
  renderer.completeRoot(1, {2});
  ops.clear();
  renderer.cloneNodeWithNewProps(2, wrapperProps("none"));
  renderer.cloneNodeWithNewProps(2, wrapperProps("flex"));
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(ops.deleted.empty());
  EXPECT_FALSE(ops.createdTag(3));
}

TEST(LoomRendererTest, HidingAWrapperGivesItAHiddenViewAndKeepsItsChildren) {
  ScopedHiddenViews android(false);
  // Fabric: `display:none` forms a stacking context, so the wrapper keeps a view of its own and
  // that view is hidden. The children stay mounted under it with their last frames.
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  const auto wrapperProps = [](const char* display) {
    return folly::dynamic::object("flex", 1.0)("display", display);
  };
  renderer.createNode(2, "RCTView", wrapperProps("flex"));
  renderer.createNode(
      3, "RCTView",
      folly::dynamic::object("width", 100.0)("height", 50.0)("marginTop", 300.0)(
          "collapsable", false)("onLayout", true));
  renderer.createNode(
      4, "RCTView",
      folly::dynamic::object("width", 80.0)("height", 20.0)("collapsable", false)(
          "onLayout", true));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(ops.layouts.count(3), 1u);
  EXPECT_NE(ops.layouts[3].displayType, 0);
  ops.clear();

  renderer.cloneNodeWithNewProps(2, wrapperProps("none"));
  renderer.completeRoot(1, {2});
  ASSERT_EQ(ops.layouts.count(2), 1u) << "the hidden wrapper has no view";
  EXPECT_EQ(ops.layouts[2].displayType, 0) << "the wrapper's view was not hidden";
  EXPECT_NE(ops.layouts[3].displayType, 0)
      << "the child was hidden itself instead of by its wrapper's view";
  // Hidden, not collapsed: Fabric never reads layout below a display:none node, so the view keeps
  // its last frame and nothing under it is told it has no size.
  EXPECT_GT(ops.layouts[3].height, 0) << "the hidden view was collapsed";
  EXPECT_EQ(std::count(ops.layoutOps.begin(), ops.layoutOps.end(), Tag{4}), 0)
      << "a view inside a hidden view was laid out";
  for (const auto& [tag, eventWidth, eventHeight] : ops.layoutEvents) {
    EXPECT_FALSE(eventWidth == 0 && eventHeight == 0)
        << "tag " << tag << " was told it has no size";
  }
  // Hiding moves views into the wrapper's view; it must not recreate them.
  EXPECT_EQ(std::count(ops.deleted.begin(), ops.deleted.end(), Tag{3}), 0)
      << "hiding deleted the child";
  EXPECT_EQ(std::count(ops.deleted.begin(), ops.deleted.end(), Tag{4}), 0)
      << "hiding deleted the grandchild";
  EXPECT_FALSE(ops.createdTag(3)) << "hiding recreated the child";
  EXPECT_FALSE(ops.createdTag(4)) << "hiding recreated the grandchild";
  ops.clear();

  renderer.cloneNodeWithNewProps(2, wrapperProps("flex"));
  renderer.completeRoot(1, {2});
  EXPECT_NE(ops.layouts[3].displayType, 0) << "the view did not show again";
  EXPECT_GT(ops.layouts[3].height, 0);
  EXPECT_EQ(std::count(ops.deleted.begin(), ops.deleted.end(), Tag{3}), 0)
      << "showing deleted the child";
  EXPECT_EQ(std::count(ops.deleted.begin(), ops.deleted.end(), Tag{4}), 0)
      << "showing deleted the grandchild";
  EXPECT_FALSE(ops.createdTag(3)) << "showing recreated the child";
  EXPECT_FALSE(ops.createdTag(4)) << "showing recreated the grandchild";
}

TEST(LoomRendererTest, ScrollContainersOnlyAsksTheUIThreadAboutScrollViewsNotAboutPositions) {
  // On a host whose layout tree mirrors its views, `measure` needs the live offset of each scroll
  // view above a view and nothing else: its position comes from the layout.
  std::vector<std::pair<std::vector<Tag>, Tag>> asked;
  auto operations = testOperations();
  operations.readLive = [&asked](SurfaceId, const std::vector<Tag>& tags, Tag locationTag) {
    asked.emplace_back(tags, locationTag);
    LoomLiveReads result;
    result.scrollOffsets.assign(tags.size(), {0.0f, 30.0f});
    return result;
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  const auto scrollName = LoomPlatformTraits::current().components.hostName("ScrollView");
  renderer.createNode(2, "RCTView", folly::dynamic::object("width", 200.0)("height", 100.0)("collapsable", false));
  renderer.createNode(3, scrollName, folly::dynamic::object("width", 200.0)("height", 100.0));
  renderer.createNode(4, "RCTView", folly::dynamic::object("width", 50.0)("height", 20.0)("collapsable", false));
  renderer.createNode(5, "RCTView", folly::dynamic::object("width", 50.0)("height", 20.0)("collapsable", false));
  renderer.setChildren(2, {5});
  renderer.setChildren(3, {4});
  renderer.completeRoot(1, {2, 3});

  const LoomFunction<bool(Tag)> mounted = [](Tag) { return true; };
  {
    LoomRenderer::LiveReadScope scope(renderer, 5, true, &mounted, nullptr, true);
    LoomRenderer::Metrics metrics;
    EXPECT_TRUE(renderer.metricsRelativeTo(5, 0, metrics));
    EXPECT_FALSE(renderer.viewLocationInSurface(5).has_value());
  }
  EXPECT_TRUE(asked.empty()) << "a view with no scroll view above it caused a UI thread read";

  {
    LoomRenderer::LiveReadScope scope(renderer, 4, true, &mounted, nullptr, true);
    LoomRenderer::Metrics metrics;
    EXPECT_TRUE(renderer.metricsRelativeTo(4, 0, metrics));
    EXPECT_FALSE(renderer.viewLocationInSurface(4).has_value());
  }
  ASSERT_EQ(asked.size(), 1u);
  EXPECT_EQ(asked[0].first, std::vector<Tag>{3}) << "only the scroll view is asked about";
  EXPECT_EQ(asked[0].second, 0) << "no position was asked for";
}

TEST(LoomRendererTest, HasNativelyPositionedAncestorSaysWhetherAScrollViewOrNativeContainerSitsAboveAView) {
  // `measure` uses it to skip the UI thread read of a view's position when the layout alone places
  // the view: only a view inside a scroll container still asks.
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer, 400, 400);
  const auto scrollName = LoomPlatformTraits::current().components.hostName("ScrollView");
  renderer.createNode(2, "RCTView", folly::dynamic::object("width", 200.0)("height", 100.0)("collapsable", false));
  renderer.createNode(3, scrollName, folly::dynamic::object("width", 200.0)("height", 100.0));
  renderer.createNode(4, "RCTView", folly::dynamic::object("width", 50.0)("height", 20.0)("collapsable", false));
  renderer.createNode(5, "RCTView", folly::dynamic::object("width", 50.0)("height", 20.0)("collapsable", false));
  renderer.createNode(6, "RCTView", folly::dynamic::object("width", 10.0)("height", 10.0)("collapsable", false));
  renderer.setChildren(2, {5});
  renderer.setChildren(3, {4});
  renderer.setChildren(4, {6});
  renderer.completeRoot(1, {2, 3});

  EXPECT_FALSE(renderer.hasNativelyPositionedAncestor(2)) << "a top-level view";
  EXPECT_FALSE(renderer.hasNativelyPositionedAncestor(5)) << "a view under plain views only";
  EXPECT_FALSE(renderer.hasNativelyPositionedAncestor(3)) << "the scroll view itself has none above it";
  EXPECT_TRUE(renderer.hasNativelyPositionedAncestor(4)) << "a child of a scroll view";
  EXPECT_TRUE(renderer.hasNativelyPositionedAncestor(6)) << "a deeper descendant of a scroll view";
  EXPECT_FALSE(renderer.hasNativelyPositionedAncestor(99)) << "an unknown tag";

  // A native-stack header item is placed by the native toolbar, not by Yoga: the item and what it holds
  // need the live read, and so does the content of a Modal.
  renderer.createNode(7, "RNSScreenStackHeaderSubview", folly::dynamic::object("width", 40.0)("height", 40.0));
  renderer.createNode(8, "RCTView", folly::dynamic::object("width", 10.0)("height", 10.0)("collapsable", false));
  renderer.createNode(9, "RCTModalHostView", folly::dynamic::object("width", 100.0)("height", 100.0));
  renderer.createNode(10, "RCTView", folly::dynamic::object("width", 10.0)("height", 10.0)("collapsable", false));
  renderer.setChildren(7, {8});
  renderer.setChildren(9, {10});
  renderer.completeRoot(1, {2, 3, 7, 9});
  EXPECT_TRUE(renderer.hasNativelyPositionedAncestor(7)) << "a header item";
  EXPECT_TRUE(renderer.hasNativelyPositionedAncestor(8)) << "inside a header item";
  EXPECT_TRUE(renderer.hasNativelyPositionedAncestor(10)) << "inside a Modal";
  EXPECT_FALSE(renderer.readsLivePosition(10, false)) << "a platform that measures from the layout";

  // A row of a LoomList reads its view on every platform; the list itself is placed by the layout.
  renderer.createNode(11, "LoomListView", folly::dynamic::object("width", 100.0)("height", 100.0));
  renderer.createNode(12, "RCTView", folly::dynamic::object("width", 10.0)("height", 10.0)("collapsable", false));
  renderer.setChildren(11, {12});
  renderer.completeRoot(1, {2, 3, 7, 9, 11});
  EXPECT_TRUE(renderer.readsLivePosition(12, false)) << "a row of a LoomList";
  EXPECT_FALSE(renderer.readsLivePosition(11, false)) << "the list itself";
}

TEST(LoomRendererTest, LiveReadsAskNothingOfAViewThatIsNotMountedYet) {
  // `measure` of a view whose commit has not been applied has no native view to read: the UI
  // thread is not asked for its scroll offsets or its position, and the layout answers.
  int reads = 0;
  auto operations = testOperations();
  operations.readLive = [&reads](SurfaceId, const std::vector<Tag>& tags, Tag locationTag) {
    ++reads;
    LoomLiveReads result;
    result.scrollOffsets.assign(tags.size(), {0.0f, 0.0f});
    if (locationTag != 0) {
      result.location = std::make_pair(7.0f, 9.0f);
    }
    return result;
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  renderer.createNode(2, "RCTView", folly::dynamic::object("width", 200.0)("height", 100.0)("collapsable", false));
  renderer.createNode(3, "RCTView", folly::dynamic::object("width", 50.0)("height", 20.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  const LoomFunction<bool(Tag)> notMounted = [](Tag) { return false; };
  {
    LoomRenderer::LiveReadScope scope(renderer, 3, true, &notMounted);
    LoomRenderer::Metrics metrics;
    EXPECT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
    EXPECT_FLOAT_EQ(metrics.width, 50.0f);
    EXPECT_FALSE(renderer.viewLocationInSurface(3).has_value());
  }
  EXPECT_EQ(reads, 0) << "the UI thread was asked about a view that does not exist";

  const LoomFunction<bool(Tag)> mounted = [](Tag) { return true; };
  {
    LoomRenderer::LiveReadScope scope(renderer, 3, true, &mounted);
    LoomRenderer::Metrics metrics;
    EXPECT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
    const auto location = renderer.viewLocationInSurface(3);
    ASSERT_TRUE(location.has_value());
    EXPECT_FLOAT_EQ(location->first, 7.0f);
  }
  EXPECT_EQ(reads, 1) << "a mounted view is read once";
}

TEST(LoomRendererTest, TogglingDisplayOnAFlattenedWrapperSwitchesItsContent) {
  ScopedHiddenViews android(false);
  expectDisplayToggleSwitchesScenes(false);
}

TEST(LoomRendererTest, TogglingDisplayOnAWrapperViewSwitchesItsContent) {
  ScopedHiddenViews android(false);
  expectDisplayToggleSwitchesScenes(true);
}

TEST(LoomRendererTest, NewHostNodeEmitsInitialLayoutAndOnLayoutEvent) {
  folly::dynamic batch = folly::dynamic::array();
  std::vector<std::pair<Tag, std::string>> events;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  operations.dispatchEvent = [&events](
                                 SurfaceId,
                                 Tag tag,
                                 const std::string& type,
                                 folly::dynamic,
                                 RawEvent::Category,
                                 bool) { events.emplace_back(tag, type); };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  auto props = sizedProps(30);
  props["onLayout"] = true;
  renderer.createNode(2, "RCTView", props);
  renderer.completeRoot(1, {2});

  EXPECT_EQ(
      layoutOperations(batch), (std::vector<std::pair<Tag, Tag>>{{2, 1}}));
  EXPECT_EQ(
      events, (std::vector<std::pair<Tag, std::string>>{{2, "topLayout"}}));
}

namespace {
/** Installs a prop-diff policy for one test and restores the previous traits. */
struct ScopedPropDiffPolicy {
  explicit ScopedPropDiffPolicy(bool (*policy)(const std::string&))
      : saved_(LoomPlatformTraits::current()) {
    auto traits = saved_;
    traits.sendsPropDiffs = policy;
    LoomPlatformTraits::install(std::move(traits));
  }
  ~ScopedPropDiffPolicy() {
    LoomPlatformTraits::install(saved_);
  }
  LoomPlatformTraits saved_;
};

/** Diffs for the core view managers only; every other component gets full props. */
bool coreViewsSendPropDiffs(const std::string& name) {
  return name == "RCTView" || name == "RCTImageView" ||
      name == "RCTScrollView" || name == "AndroidHorizontalScrollView";
}
} // namespace

TEST(LoomRendererTest, PaintOnlyPropsCommitSkipsLayoutAndKeepsFullProps) {
  const ScopedPropDiffPolicy policy(coreViewsSendPropDiffs);
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "LoomTestLibraryView", sizedProps(100));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  const auto accepted = renderer.tryCommitPaintOnlyProps(
      {{2,
        folly::dynamic::object(
            "style", folly::dynamic::object("backgroundColor", 0xff00ff))}});

  ASSERT_TRUE(accepted);
  EXPECT_EQ(batch.size(), 3);
  EXPECT_EQ(batch[0].asInt(), 1);
  EXPECT_EQ(batch[1].asInt(), 2);
  EXPECT_EQ(batch[2]["width"].asDouble(), 100.0);
  EXPECT_EQ(batch[2]["height"].asDouble(), 20.0);
  EXPECT_EQ(batch[2]["backgroundColor"].asInt(), 0xff00ff);
}

TEST(LoomRendererTest, PaintOnlyPropsRejectLayoutAndTextChanges) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  EXPECT_FALSE(renderer.tryCommitPaintOnlyProps(
      {{2,
        folly::dynamic::object(
            "style", folly::dynamic::object("width", 80.0))}}));
  EXPECT_FALSE(renderer.tryCommitPaintOnlyProps(
      {{2, folly::dynamic::object("accessibilityLabel", "changed")}}));
}

// Include the upstream AnimatedProps header above as a compile-time regression
// check: the lane type must coexist with the backend type in the same TU.
TEST(LoomRendererTest, AnimationLaneClassifiesNativeDriverTransform) {
  AnimatedProps backendProps;
  EXPECT_TRUE(backendProps.props.empty());
  auto transform =
      folly::dynamic::array(folly::dynamic::object("translateX", 0));
  const std::vector<folly::dynamic> payloads{
           folly::dynamic::object("transform", transform),
           folly::dynamic::object(
               "style", folly::dynamic::object("transform", transform))};
  for (const auto& payload : payloads) {
    auto classified = classifyAnimatedProps(payload);
    EXPECT_EQ(classified.paint.toDynamic().at("transform"), transform);
    EXPECT_TRUE(classified.layout.empty());
    EXPECT_FALSE(classified.text);
  }
}

TEST(LoomRendererTest, AnimationLaneSplitsPaintLayoutAndText) {
  auto classified = classifyAnimatedProps(
      folly::dynamic::object("opacity", 0.5)("width", 40)("zIndex", 2)(
          "fontSize", 16));
  folly::dynamic expectedPaint = folly::dynamic::object("opacity", 0.5);
  folly::dynamic expectedLayout =
      folly::dynamic::object("width", 40)("zIndex", 2)("fontSize", 16);
  EXPECT_EQ(classified.paint.toDynamic(), expectedPaint);
  EXPECT_EQ(classified.layout.toDynamic(), expectedLayout);
  EXPECT_TRUE(classified.text);
  EXPECT_TRUE(classifyAnimatedProps(nullptr).empty());
  EXPECT_TRUE(classifyAnimatedProps(folly::dynamic::array()).empty());
  auto clearedStyle =
      classifyAnimatedProps(folly::dynamic::object("style", nullptr));
  EXPECT_TRUE(clearedStyle.paint.empty());
  // Prop names are strings: a key no JS object can have is not a prop.
  auto nonStringKey = classifyAnimatedProps(folly::dynamic::object(42, true));
  EXPECT_TRUE(nonStringKey.empty());
}

TEST(LoomRendererTest, NativeAnimatedPatchShapesUseThePaintOnlyPath) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  // Native Animated sends a nested style object, not a flattened prop. Both keys
  // it animates have to be on the paint-only allow-list, otherwise every
  // animated frame on every node silently falls back to a full commit - which is
  // the regression this pins.
  EXPECT_TRUE(renderer.tryCommitPaintOnlyProps(
      {{2,
        folly::dynamic::object(
            "style", folly::dynamic::object("opacity", 0.5))}}));
  EXPECT_TRUE(renderer.tryCommitPaintOnlyProps(
      {{2,
        folly::dynamic::object(
            "style", folly::dynamic::object("backgroundColor", 0xff00ff))}}));

  // A patch that can affect layout or text is not animatable this way.
  EXPECT_FALSE(renderer.tryCommitPaintOnlyProps(
      {{2, folly::dynamic::object("style", folly::dynamic::object("width", 20.0))}}));
}

/*
 * `setNativeProps` consults the paint-only path first and falls back to a full
 * commit. The fast path merges props exactly as `patchProps` does and skips only
 * work that is a no-op for the props it accepts, so the emitted batch and the
 * resulting node state are identical either way - this test pins that observable
 * contract (merged props, no structure operations, layout patches still
 * layouting) rather than the path taken, which is not visible from a batch.
 */
TEST(LoomRendererTest, PaintOnlySetNativePropsMergesPropsWithoutStructuralWork) {
  const ScopedPropDiffPolicy policy(coreViewsSendPropDiffs);
  std::vector<folly::dynamic> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch next) {
    batches.push_back(encodeForTest(next));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "LoomTestLibraryView", sizedProps(100));
  renderer.completeRoot(1, {2});

  batches.clear();
  renderer.setNativeProps(
      2,
      folly::dynamic::object(
          "style", folly::dynamic::object("opacity", 0.5)));

  ASSERT_EQ(batches.size(), 1);
  EXPECT_EQ(operationKinds(batches[0]), (std::vector<int>{1}));
  EXPECT_EQ(batches[0][2]["opacity"].asDouble(), 0.5);
  // The patch merges onto the existing props rather than replacing them, so the
  // host view keeps its layout size even though no layout ran.
  EXPECT_EQ(batches[0][2]["width"].asDouble(), 100.0);

  // A layout change cannot use the fast path, so it must still commit fully.
  batches.clear();
  renderer.setNativeProps(2, folly::dynamic::object("width", 20.0));

  ASSERT_EQ(batches.size(), 1);
  const auto kinds = operationKinds(batches[0]);
  EXPECT_NE(std::find(kinds.begin(), kinds.end(), 4), kinds.end())
      << "a layout-affecting setNativeProps must still emit a Layout operation";
}

TEST(LoomRendererTest, NestedOverflowInsetsIncludeDescendantBounds) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(40));
  auto childProps = sizedProps(80);
  childProps["left"] = 10.0;
  renderer.createNode(3, "RCTView", childProps);
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  const auto overflow = overflowOperations(batch);
  const auto rootContainer =
      std::find_if(overflow.begin(), overflow.end(), [](const auto& entry) {
        return entry.first == 2;
      });
  ASSERT_NE(rootContainer, overflow.end());
  EXPECT_EQ(rootContainer->second[2], -50.0f);
}

TEST(LoomRendererTest, IdenticalChildOrderDoesNotEmitStructureOperations) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.createNode(3, "RCTView", sizedProps(20));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_TRUE(structureOperations(batch).empty());
}

TEST(LoomRendererTest, MountedChildrenFollowStableZIndexOrder) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  auto frontProps = sizedProps(100);
  frontProps["zIndex"] = 10.0;
  auto backProps = sizedProps(100);
  backProps["zIndex"] = 0.0;
  renderer.createNode(2, "RCTView", frontProps);
  renderer.createNode(3, "RCTView", backProps);
  renderer.setChildren(1, {2, 3});
  renderer.completeRoot(1, {2, 3});

  EXPECT_EQ(
      structureOperations(encodeForTest(batch)),
      (std::vector<std::tuple<int, int, int, int>>{
          {2, 1, 3, 0}, {2, 1, 2, 1}}));
}

TEST(LoomRendererTest, SurfaceStopDuringStateApplicationAbortsTheBatch) {
  bool surfaceActive = true;
  int stateUpdates = 0;
  int batches = 0;
  int layoutEvents = 0;
  int finishedCommits = 0;
  auto operations = testOperations();
  operations.isSurfaceActive = [&surfaceActive](SurfaceId) {
    return surfaceActive;
  };
  operations.updateState = [&surfaceActive, &stateUpdates](LoomTextStateUpdate update) {
    ++stateUpdates;
    surfaceActive = false;
  };
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch) {
    ++batches;
  };
  operations.dispatchEvent = [&layoutEvents](
                                 SurfaceId,
                                 Tag,
                                 const std::string&,
                                 folly::dynamic,
                                 RawEvent::Category,
                                 bool) { ++layoutEvents; };
  operations.commitFinished = [&finishedCommits](SurfaceId) {
    ++finishedCommits;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  auto props = sizedProps(100);
  props["onLayout"] = true;
  renderer.createNode(2, "RCTScrollView", props);
  renderer.completeRoot(1, {2});

  EXPECT_EQ(stateUpdates, 1);
  EXPECT_EQ(batches, 0);
  EXPECT_EQ(layoutEvents, 0);
  EXPECT_EQ(finishedCommits, 0);
}

TEST(LoomRendererTest, StateFailureFailStopsSurfaceAndResetsCommitGuard) {
  bool surfaceActive = true;
  std::string failureReason;
  int finishedCommits = 0;
  auto operations = testOperations();
  operations.isSurfaceActive = [&surfaceActive](SurfaceId) {
    return surfaceActive;
  };
  operations.updateState = [](LoomTextStateUpdate update) {
    throw std::runtime_error("state preparation failed");
  };
  operations.failSurface = [&surfaceActive, &failureReason](
                               SurfaceId, const std::string& reason) {
    surfaceActive = false;
    failureReason = reason;
  };
  operations.commitFinished = [&finishedCommits](SurfaceId) {
    ++finishedCommits;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTScrollView", sizedProps(100));

  EXPECT_THROW(renderer.completeRoot(1, {2}), std::runtime_error);
  EXPECT_EQ(failureReason, "state preparation failed");
  EXPECT_FALSE(renderer.isCommitting());
  EXPECT_TRUE(renderer.hasFailed());
  EXPECT_EQ(finishedCommits, 0);
}

TEST(LoomRendererTest, TextPreparationFailureFailStopsSurface) {
  bool surfaceActive = true;
  std::string failureReason;
  auto operations = testOperations();
  operations.isSurfaceActive = [&surfaceActive](SurfaceId) {
    return surfaceActive;
  };
  operations.parseTextAttributes = [](SurfaceId,
                                      const std::string&,
                                      const LoomProps&,
                                      const TextAttributes&,
                                      ParagraphAttributes*) -> TextAttributes {
    throw std::runtime_error("text attribute preparation failed");
  };
  operations.failSurface = [&surfaceActive, &failureReason](
                               SurfaceId, const std::string& reason) {
    surfaceActive = false;
    failureReason = reason;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", sizedProps(100));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(2, {3});

  EXPECT_THROW(renderer.completeRoot(1, {2}), std::runtime_error);
  EXPECT_EQ(failureReason, "text attribute preparation failed");
  EXPECT_TRUE(renderer.hasFailed());
  EXPECT_FALSE(renderer.isCommitting());
}

TEST(LoomRendererTest, BatchFailureFailStopsSurface) {
  bool surfaceActive = true;
  std::string failureReason;
  auto operations = testOperations();
  operations.isSurfaceActive = [&surfaceActive](SurfaceId) {
    return surfaceActive;
  };
  operations.applyBatch = [](SurfaceId, LoomMountBatch) {
    throw std::runtime_error("host batch failed");
  };
  operations.failSurface = [&surfaceActive, &failureReason](
                               SurfaceId, const std::string& reason) {
    surfaceActive = false;
    failureReason = reason;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(30));

  EXPECT_THROW(renderer.completeRoot(1, {2}), std::runtime_error);
  EXPECT_EQ(failureReason, "host batch failed");
  EXPECT_FALSE(renderer.isCommitting());
  EXPECT_TRUE(renderer.hasFailed());
}

TEST(
    LoomRendererTest,
    SurfaceStopDuringLayoutEventSuppressesLaterCallbacks) {
  bool surfaceActive = true;
  int layoutEvents = 0;
  int finishedCommits = 0;
  auto operations = testOperations();
  operations.isSurfaceActive = [&surfaceActive](SurfaceId) {
    return surfaceActive;
  };
  operations.dispatchEvent = [&surfaceActive, &layoutEvents](
                                 SurfaceId,
                                 Tag,
                                 const std::string&,
                                 folly::dynamic,
                                 RawEvent::Category,
                                 bool) {
    ++layoutEvents;
    surfaceActive = false;
  };
  operations.commitFinished = [&finishedCommits](SurfaceId) {
    ++finishedCommits;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  auto firstProps = sizedProps(40);
  firstProps["onLayout"] = true;
  auto secondProps = sizedProps(40);
  secondProps["onLayout"] = true;
  renderer.createNode(2, "RCTView", firstProps);
  renderer.createNode(3, "RCTView", secondProps);
  renderer.completeRoot(1, {2, 3});

  EXPECT_EQ(layoutEvents, 1);
  EXPECT_EQ(finishedCommits, 0);
}

TEST(
    LoomRendererTest,
    UsesPreparedTextOnlyWhenItMatchesFinalYogaContentSize) {
  bool preparedStatePublished = false;
  int prepareCalls = 0;
  auto operations = testOperations();
  operations.prepareText = [&prepareCalls](
                               SurfaceId,
                               const AttributedString&,
                               const ParagraphAttributes&,
                               const Size& minimum,
                               const Size& maximum) {
    ++prepareCalls;
    LoomTextMeasurement result;
    result.size = {100, 20};
    result.minimumSize = minimum;
    result.maximumSize = maximum;
    result.valid = true;
    result.preparedLayout = std::make_shared<int>(42);
    return result;
  };
  operations.updateState = [&preparedStatePublished](LoomTextStateUpdate update) {
    const auto& prepared = update.prepared;
    preparedStatePublished =
        preparedStatePublished || (prepared.valid && prepared.preparedLayout);
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", folly::dynamic::object("width", 100.0));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_EQ(prepareCalls, 1);
  LoomRenderer::Metrics metrics;
  EXPECT_TRUE(renderer.metricsRelativeTo(2, 1, metrics));
  EXPECT_TRUE(preparedStatePublished)
      << "final text frame=" << metrics.width << "x" << metrics.height;
}

TEST(
    LoomRendererTest,
    PaintOnlyTextChangeRefreshesLayoutWithoutYogaMeasure) {
  int yogaPreparations = 0;
  int mountPreparations = 0;
  std::vector<SharedColor> publishedColors;
  auto operations = testOperations();
  operations.parseTextAttributes = [](SurfaceId,
                                      const std::string&,
                                      const LoomProps& typedProps,
                                      const TextAttributes& inherited,
                                      ParagraphAttributes*) {
    const auto props = typedProps.toDynamic();
    auto attributes = inherited;
    if (props.getDefault("color", "red").asString() == "blue") {
      attributes.foregroundColor = colorFromRGBA(0, 0, 255, 255);
    } else {
      attributes.foregroundColor = colorFromRGBA(255, 0, 0, 255);
    }
    return attributes;
  };
  operations.prepareText = [&yogaPreparations](
                               SurfaceId,
                               const AttributedString&,
                               const ParagraphAttributes&,
                               const Size& minimum,
                               const Size& maximum) {
    ++yogaPreparations;
    LoomTextMeasurement measurement;
    measurement.size = {100, 20};
    measurement.minimumSize = minimum;
    measurement.maximumSize = maximum;
    measurement.valid = true;
    measurement.preparedLayout = std::make_shared<int>(yogaPreparations);
    return measurement;
  };
  operations.prepareTextForMount = [&mountPreparations](
                                       SurfaceId,
                                       const AttributedString&,
                                       const ParagraphAttributes&,
                                       const Size& minimum,
                                       const Size& maximum) {
    ++mountPreparations;
    LoomTextMeasurement prepared;
    prepared.valid = true;
    prepared.preparedLayout = std::make_shared<int>(mountPreparations);
    prepared.minimumSize = minimum;
    prepared.maximumSize = maximum;
    return prepared;
  };
  operations.updateState = [&publishedColors](LoomTextStateUpdate update) {
    const auto& prepared = update.prepared;
    const auto& text = *update.attributedString;
    ASSERT_TRUE(prepared.valid);
    ASSERT_FALSE(text.getFragments().empty());
    publishedColors.push_back(
        text.getFragments().front().textAttributes.foregroundColor);
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2, "RCTText", folly::dynamic::object("width", 100.0)("color", "red"));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(yogaPreparations, 1);

  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("color", "blue"));
  renderer.completeRoot(1, {2});

  EXPECT_EQ(yogaPreparations, 1);
  EXPECT_EQ(mountPreparations, 1);
  ASSERT_EQ(publishedColors.size(), 2u);
  EXPECT_EQ(publishedColors.back(), colorFromRGBA(0, 0, 255, 255));
}

// Yoga zeroes a hidden subtree, while the views in it keep the frame they were mounted with: shown again at that same
// frame, a text must not be left with a layout made for the zeroed box.
TEST(LoomRendererTest, TextChangedWhileHiddenIsPreparedForItsShownBox) {
  int published = 0;
  SharedColor publishedColor;
  float publishedWidth = -1;
  auto operations = testOperations();
  operations.parseTextAttributes = [](SurfaceId,
                                      const std::string&,
                                      const LoomProps& typedProps,
                                      const TextAttributes& inherited,
                                      ParagraphAttributes*) {
    auto attributes = inherited;
    attributes.foregroundColor = typedProps.toDynamic().getDefault("color", "red").asString() == "blue"
        ? colorFromRGBA(0, 0, 255, 255)
        : colorFromRGBA(255, 0, 0, 255);
    return attributes;
  };
  const auto prepare = [](SurfaceId,
                          const AttributedString&,
                          const ParagraphAttributes&,
                          const Size& minimum,
                          const Size& maximum) {
    LoomTextMeasurement measurement;
    measurement.size = {100, 20};
    measurement.minimumSize = minimum;
    measurement.maximumSize = maximum;
    measurement.valid = true;
    measurement.preparedLayout = std::make_shared<int>(0);
    return measurement;
  };
  operations.prepareText = prepare;
  operations.prepareTextForMount = prepare;
  operations.updateState = [&](LoomTextStateUpdate update) {
    ++published;
    publishedWidth = update.prepared.size.width;
    publishedColor = update.attributedString->getFragments().front().textAttributes.foregroundColor;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", folly::dynamic::object("collapsable", false));
  renderer.createNode(3, "RCTView", folly::dynamic::object("collapsable", false));
  renderer.createNode(4, "RCTText", folly::dynamic::object("width", 100.0)("color", "red"));
  renderer.createNode(5, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(4, {5});
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(publishedWidth, 100);

  renderer.setOffscreenHidden(2, true);
  renderer.completeRoot(1, {2});
  renderer.cloneNodeWithNewProps(4, folly::dynamic::object("color", "blue"));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(published, 1);

  renderer.setOffscreenHidden(2, false);
  renderer.completeRoot(1, {2});
  EXPECT_EQ(published, 2);
  EXPECT_EQ(publishedWidth, 100);
  EXPECT_EQ(publishedColor, colorFromRGBA(0, 0, 255, 255));
}

TEST(
    LoomRendererTest,
    SkipsMountReprepareWhenMeasurementHasNoRenderableLayout) {
  int yogaPreparations = 0;
  int mountPreparations = 0;
  bool stateReceivedPreparedLayout = true;
  auto operations = testOperations();
  operations.prepareTextForMountProvidesLayout = false;
  operations.prepareText = [&yogaPreparations](
                               SurfaceId,
                               const AttributedString&,
                               const ParagraphAttributes&,
                               const Size& minimum,
                               const Size& maximum) {
    ++yogaPreparations;
    LoomTextMeasurement measurement;
    measurement.size = {100, 20};
    measurement.minimumSize = minimum;
    measurement.maximumSize = maximum;
    measurement.valid = true;
    return measurement;
  };
  operations.prepareTextForMount = [&mountPreparations](
                                       SurfaceId,
                                       const AttributedString&,
                                       const ParagraphAttributes&,
                                       const Size& minimum,
                                       const Size& maximum) {
    ++mountPreparations;
    LoomTextMeasurement measurement;
    measurement.size = {100, 20};
    measurement.minimumSize = minimum;
    measurement.maximumSize = maximum;
    measurement.valid = true;
    return measurement;
  };
  operations.updateState = [&stateReceivedPreparedLayout](LoomTextStateUpdate update) {
    const auto& prepared = update.prepared;
    stateReceivedPreparedLayout = prepared.valid && prepared.preparedLayout;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", folly::dynamic::object("width", 100.0));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_EQ(yogaPreparations, 1);
  EXPECT_EQ(mountPreparations, 0);
  EXPECT_FALSE(stateReceivedPreparedLayout);
}

/**
 * G9: `aspectRatio` also accepts a CSS ratio string, but only under the same
 * feature flag Fabric's `convertAspectRatio` uses, and a degenerate ratio is
 * ignored there too.
 *
 * The flag has to be installed before anything reads a flag at all — the
 * renderer's constructor reads one, and the API refuses to override afterwards —
 * so this is a static initialiser rather than a per-test override. Everything
 * else keeps its default, including `fixYogaFlexBasisFitContentInMainAxis`.
 */
class AspectRatioFlagOverride : public ReactNativeFeatureFlagsDefaults {
 public:
  bool enableNativeCSSParsing() override {
    return true;
  }
};

const bool aspectRatioFlagInstalled = [] {
  ReactNativeFeatureFlags::override(std::make_unique<AspectRatioFlagOverride>());
  return true;
}();

TEST(LoomRendererTest, AspectRatioAcceptsACssRatioStringWhenEnabled) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  // Width fixed, height unset: the ratio decides the height.
  renderer.createNode(
      2, "RCTView",
      folly::dynamic::object("width", 160.0)("aspectRatio", "16/9"));
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(2, 0, metrics));
  EXPECT_FLOAT_EQ(metrics.width, 160);
  EXPECT_FLOAT_EQ(metrics.height, 90);
}

TEST(LoomRendererTest, DegenerateAspectRatioStringIsIgnored) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  // A zero denominator is degenerate: Fabric ignores the ratio, and so does the
  // Loom renderer, so the height stays unset rather than becoming infinite.
  renderer.createNode(
      2, "RCTView",
      folly::dynamic::object("width", 160.0)("aspectRatio", "16/0"));
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(2, 0, metrics));
  EXPECT_FLOAT_EQ(metrics.width, 160);
  EXPECT_FLOAT_EQ(metrics.height, 0);
}

TEST(LoomRendererTest, UnchangedTextNodesAreNotReparsedOnRebuild) {
  // A text root rebuilds its whole subtree whenever anything under it changes.
  // Every node in that subtree used to cross the attribute bridge again, even
  // the ones whose props and inherited attributes were untouched. Counting the
  // bridge calls is the only way to see the difference, because the rendering
  // result is identical either way.
  int parseCalls = 0;
  auto operations = testOperations();
  operations.parseTextAttributes = [&parseCalls](
                                      SurfaceId,
                                      const std::string&,
                                      const LoomProps& typedProps,
                                      const TextAttributes& inherited,
                                      ParagraphAttributes*) {
    const auto props = typedProps.toDynamic();
    ++parseCalls;
    auto attributes = inherited;
    attributes.fontSize = props.getDefault("fontSize", 14.0).asDouble();
    return attributes;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2, "RCTText", folly::dynamic::object("width", 100.0)("fontSize", 14.0));
  // Two virtual text children with different sizes; only one will change.
  renderer.createNode(
      3, "RCTVirtualText", folly::dynamic::object("fontSize", 12.0));
  renderer.createNode(
      4, "RCTVirtualText", folly::dynamic::object("fontSize", 16.0));
  renderer.createNode(5, "RCTRawText", folly::dynamic::object("text", "a"));
  renderer.createNode(6, "RCTRawText", folly::dynamic::object("text", "b"));
  renderer.setChildren(3, {5});
  renderer.setChildren(4, {6});
  renderer.setChildren(2, {3, 4});
  renderer.completeRoot(1, {2});

  // Rebuild the subtree by changing only tag 4. Tag 3 keeps its props and its
  // inherited attributes, so its parse is still valid.
  const auto parsedBefore = parseCalls;
  renderer.cloneNodeWithNewProps(
      4, folly::dynamic::object("fontSize", 20.0));
  renderer.completeRoot(1, {2});

  // Tag 4 must be reparsed; the paragraph root and tag 3 need not be.
  const auto reparsed = parseCalls - parsedBefore;
  EXPECT_GT(reparsed, 0) << "the changed node must be reparsed";
  // Only `textLike` nodes cross the bridge: raw-text leaves are appended with
  // the attributes they inherit. So a rebuild touches the paragraph root and the
  // two virtual-text children, and of those only tag 4 changed. Everything else
  // must come from the parse cache.
  EXPECT_EQ(reparsed, 1)
      << "only the changed text node may be reparsed";

  // A second commit with no changes at all must not reparse anything.
  const auto parsedAfterChange = parseCalls;
  renderer.completeRoot(1, {2});
  EXPECT_EQ(parseCalls, parsedAfterChange)
      << "a rebuild with no prop changes must reuse every parse";
}

TEST(LoomRendererTest, FontSizeChangeInvalidatesTextMeasurement) {
  int yogaPreparations = 0;
  auto operations = testOperations();
  operations.parseTextAttributes = [](SurfaceId,
                                      const std::string&,
                                      const LoomProps& typedProps,
                                      const TextAttributes& inherited,
                                      ParagraphAttributes*) {
    const auto props = typedProps.toDynamic();
    auto attributes = inherited;
    attributes.fontSize = props.getDefault("fontSize", 14.0).asDouble();
    return attributes;
  };
  operations.prepareText = [&yogaPreparations](
                               SurfaceId,
                               const AttributedString&,
                               const ParagraphAttributes&,
                               const Size& minimum,
                               const Size& maximum) {
    ++yogaPreparations;
    LoomTextMeasurement measurement;
    measurement.size = {100, 20};
    measurement.minimumSize = minimum;
    measurement.maximumSize = maximum;
    measurement.valid = true;
    measurement.preparedLayout = std::make_shared<int>(yogaPreparations);
    return measurement;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2, "RCTText", folly::dynamic::object("width", 100.0)("fontSize", 14.0));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(yogaPreparations, 1);

  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("fontSize", 22.0));
  renderer.completeRoot(1, {2});

  EXPECT_EQ(yogaPreparations, 2);
}

TEST(LoomRendererTest, ControlledTextInputStateTracksItsValueProp) {
  std::vector<std::string> publishedValues;
  auto operations = testOperations();
  operations.updateState = [&publishedValues](LoomTextStateUpdate update) {
    const auto& text = *update.attributedString;
    ASSERT_EQ(update.kind, LoomTextStateKind::TextInput);
    std::string value;
    for (const auto& fragment : text.getFragments()) {
      value += fragment.string;
    }
    publishedValues.push_back(std::move(value));
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "AndroidTextInput",
      folly::dynamic::object("width", 160.0)("height", 40.0)("value", ""));
  renderer.completeRoot(1, {2});

  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("value", "x"));
  renderer.completeRoot(1, {2});

  ASSERT_EQ(publishedValues.size(), 2u);
  EXPECT_EQ(publishedValues[0], "");
  EXPECT_EQ(publishedValues[1], "x");
}

/** Drives the private text-measurement path, which is otherwise unreachable. */
struct LoomRendererTestAccess {
  static LoomRenderer::TextMeasurement measure(
      const LoomRenderer& renderer,
      Tag tag,
      const Size& minimum,
      const Size& maximum) {
    const auto* node = renderer.find(tag);
    if (node == nullptr) {
      throw std::logic_error("no such node");
    }
    return renderer.measureTextNode(*node, minimum, maximum);
  }

  /** The children the host view of `tag` currently has, in mount order. */
  static std::vector<Tag> mounted(const LoomRenderer& renderer, Tag tag) {
    const auto* node = renderer.find(tag);
    if (node == nullptr) {
      throw std::logic_error("no such node");
    }
    return node->mountedChildren;
  }

  static void printSizes() {
    printf(
        "[probe] sizeof Node=%zu TextData=%zu LayoutStyle=%zu TextAttributes=%zu "
        "ParagraphAttributes=%zu TextMeasurement=%zu\n",
        sizeof(LoomRenderer::Node),
        sizeof(LoomRenderer::Node::TextData),
        sizeof(LoomRenderer::LayoutStyle),
        sizeof(TextAttributes),
        sizeof(ParagraphAttributes),
        sizeof(LoomRenderer::TextMeasurement));
  }
};

namespace {
/** A handle the renderer only stores and passes on; never dereferenced. */
InstanceHandle::Shared fakeInstanceHandle() {
  static int storage = 0;
  return InstanceHandle::Shared(
      std::shared_ptr<void>{}, reinterpret_cast<const InstanceHandle*>(&storage));
}

/** Mounts 1 > 2 > 3 > {4, 5} (all host views with event targets), then unmounts 2. */
struct SubtreeUnmount {
  folly::dynamic batch = folly::dynamic::array();
  std::vector<Tag> singleReleases;
  std::vector<std::vector<Tag>> batchedReleases;

  void run(bool batchedHost) {
    auto operations = testOperations();
    operations.applyBatch = [this](SurfaceId, LoomMountBatch next) {
      batch = encodeForTest(next);
    };
    operations.unregisterEventTarget = [this](SurfaceId, Tag tag) {
      singleReleases.push_back(tag);
    };
    if (batchedHost) {
      operations.unregisterEventTargets = [this](SurfaceId, std::vector<Tag> tags) {
        batchedReleases.push_back(std::move(tags));
      };
    }
    LoomRenderer renderer(1, std::move(operations));
    makeRoot(renderer);
    for (Tag tag = 2; tag <= 5; ++tag) {
      renderer.createNode(tag, "RCTView", sizedProps(10), fakeInstanceHandle());
    }
    renderer.setChildren(3, {4, 5});
    renderer.setChildren(2, {3});
    renderer.completeRoot(1, {2});
    renderer.completeRoot(1, {});
  }
};
} // namespace

// An unmount releases its subtree's event targets in one call when the host
// takes them batched, and one call per node (as before) when it does not.
TEST(LoomRendererTest, UnmountReleasesEventTargetsInOneBatch) {
  SubtreeUnmount perNode;
  perNode.run(/*batchedHost*/ false);
  std::sort(perNode.singleReleases.begin(), perNode.singleReleases.end());
  EXPECT_EQ(perNode.singleReleases, (std::vector<Tag>{2, 3, 4, 5}));

  SubtreeUnmount batched;
  batched.run(/*batchedHost*/ true);
  EXPECT_TRUE(batched.singleReleases.empty());
  ASSERT_EQ(batched.batchedReleases.size(), 1u);
  auto released = batched.batchedReleases[0];
  std::sort(released.begin(), released.end());
  EXPECT_EQ(released, (std::vector<Tag>{2, 3, 4, 5}));
}

TEST(LoomRendererTest, NodeSizeProbe) {
  LoomRendererTestAccess::printSizes();
}

// TagMap's nodes come from an arena; it must still behave as a std::unordered_map.
TEST(LoomRendererTest, TagMapKeepsMapSemanticsOnArenaNodes) {
  TagMap<int> map;
  int* first = nullptr;
  for (Tag tag = 1; tag <= 2000; ++tag) {
    map[tag] = static_cast<int>(tag) * 2;
    if (tag == 1) {
      first = &map[1];
    }
  }
  // References survive growth.
  EXPECT_EQ(first, &map[1]);
  EXPECT_EQ(map.size(), 2000u);
  for (Tag tag = 1; tag <= 2000; tag += 2) {
    map.erase(tag);
  }
  EXPECT_EQ(map.size(), 1000u);
  EXPECT_EQ(map.count(3), 0u);
  EXPECT_EQ(map.at(4), 8);

  TagMap<int> copy = map;
  copy[4] = 1;
  EXPECT_EQ(map.at(4), 8);
  TagMap<int> moved = std::move(copy);
  EXPECT_EQ(moved.at(4), 1);
  TagMap<int> assigned;
  assigned[7] = 7;
  assigned = moved;
  EXPECT_EQ(assigned.size(), 1000u);
  assigned = std::move(map);
  EXPECT_EQ(assigned.at(2000), 4000);
  std::swap(assigned, moved);
  EXPECT_EQ(assigned.at(4), 1);
  EXPECT_EQ(moved.at(4), 8);
  for (Tag tag = 2; tag <= 2000; tag += 2) {
    moved.erase(tag);
  }
  EXPECT_TRUE(moved.empty());
  moved[5] = 5;
  EXPECT_EQ(moved.at(5), 5);
}

TEST(LoomRendererTest, EmptyTextInputMeasuresItsPlaceholderButPublishesNothing) {
  // G4: an empty TextInput measured an empty attributed string, so an
  // auto-height input collapsed to zero while Fabric sizes it from the
  // placeholder. The substitution must be measurement-only - the hint is not
  // the user's text, so publishing it would put the placeholder into the field.
  std::vector<std::string> measuredContents;
  std::vector<std::string> publishedValues;
  auto operations = testOperations();
  operations.measureText = [&measuredContents](
                               SurfaceId,
                               const AttributedString& text,
                               const ParagraphAttributes&,
                               const Size&,
                               const Size& maximum) {
    std::string content;
    for (const auto& fragment : text.getFragments()) {
      content += fragment.string;
    }
    measuredContents.push_back(std::move(content));
    LoomRenderer::TextMeasurement result;
    // Report a real height only when there is something to draw; that is what
    // makes the measurement, not the assertion, the thing under test.
    result.width = maximum.width;
    result.height = text.getString().empty() ? 0.0f : 18.0f;
    result.valid = true;
    return result;
  };
  operations.updateState = [&publishedValues](LoomTextStateUpdate update) {
    const auto& text = *update.attributedString;
    std::string value;
    for (const auto& fragment : text.getFragments()) {
      value += fragment.string;
    }
    publishedValues.push_back(std::move(value));
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "AndroidTextInput",
      folly::dynamic::object("width", 160.0)("value", "")(
          "placeholder", "Search"));
  renderer.completeRoot(1, {2});

  const auto measurement =
      LoomRendererTestAccess::measure(renderer, 2, Size{}, Size{160, 1000});
  EXPECT_GT(measurement.height, 0.0f)
      << "an empty input with a placeholder must not measure zero height";

  ASSERT_FALSE(measuredContents.empty());
  EXPECT_EQ(measuredContents.front(), "Search")
      << "the placeholder is what gets measured";

  // And the published state is still the empty text, never the hint.
  ASSERT_FALSE(publishedValues.empty());
  EXPECT_EQ(publishedValues.front(), "")
      << "the placeholder must not be published as the input's value";
}

TEST(LoomRendererTest, NativeTextInputContentSizesAMultilineFieldUntilReactPublishesNewText) {
  // A multiline input grows with what the user types, which only the native view knows. The renderer measures the
  // native content from the moment the view reports it, and goes back to React's text when React changes it.
  auto operations = testOperations();
  operations.measureText = [](SurfaceId, const AttributedString& text, const ParagraphAttributes&, const Size&, const Size& maximum) {
    LoomRenderer::TextMeasurement result;
    result.width = maximum.width;
    result.height = 20.0f;
    result.valid = true;
    return result;
  };
  std::vector<int64_t> measuredContents;
  operations.measureNativeContent = [&measuredContents](
                                        SurfaceId, int64_t contentId, const AttributedStringBox*, const ParagraphAttributes&, const Size&, const Size& maximum) {
    measuredContents.push_back(contentId);
    LoomRenderer::TextMeasurement result;
    result.width = maximum.width;
    result.height = 20.0f * static_cast<float>(contentId);
    result.valid = true;
    return result;
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "AndroidTextInput", folly::dynamic::object("width", 160.0)("multiline", true)("value", "a"));
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(2, 0, metrics));
  EXPECT_EQ(metrics.height, 20.0f);

  for (int64_t lines = 2; lines <= 4; ++lines) {
    ASSERT_TRUE(renderer.applyNativeTextInput(2, lines, nullptr));
    ASSERT_TRUE(renderer.metricsRelativeTo(2, 0, metrics));
    EXPECT_EQ(metrics.height, 20.0f * static_cast<float>(lines)) << "after " << lines << " native lines";
  }

  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("value", "reset"));
  renderer.completeRoot(1, {2});
  ASSERT_TRUE(renderer.metricsRelativeTo(2, 0, metrics));
  EXPECT_EQ(metrics.height, 20.0f) << "React's new text is measured again";
}

TEST(
    LoomRendererTest,
    ExistingViewsReceiveFullMergedPropsAndExplicitResets) {
  const ScopedPropDiffPolicy policy(coreViewsSendPropDiffs);
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "LoomTestLibraryView",
      folly::dynamic::object(
          "style",
          folly::dynamic::object("width", 100.0)("backgroundColor", "red")));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.cloneNodeWithNewProps(
      2,
      folly::dynamic::object(
          "style", folly::dynamic::object("backgroundColor", "blue")));
  renderer.completeRoot(1, {2});
  auto patches = updatedProps(batch);
  ASSERT_EQ(patches.size(), 1u);
  ASSERT_EQ(patches[0].size(), 2u);
  EXPECT_DOUBLE_EQ(patches[0]["width"].asDouble(), 100.0);
  EXPECT_EQ(patches[0]["backgroundColor"].asString(), "blue");

  batch = folly::dynamic::array();
  renderer.cloneNodeWithNewProps(
      2,
      folly::dynamic::object(
          "style", folly::dynamic::object("backgroundColor", nullptr)));
  renderer.completeRoot(1, {2});
  patches = updatedProps(batch);
  ASSERT_EQ(patches.size(), 1u);
  ASSERT_EQ(patches[0].size(), 2u);
  EXPECT_DOUBLE_EQ(patches[0]["width"].asDouble(), 100.0);
  EXPECT_TRUE(patches[0]["backgroundColor"].isNull());

  batch = folly::dynamic::array();
  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("style", nullptr));
  renderer.completeRoot(1, {2});
  patches = updatedProps(batch);
  ASSERT_EQ(patches.size(), 1u);
  EXPECT_TRUE(patches[0]["width"].isNull());
  EXPECT_TRUE(patches[0]["backgroundColor"].isNull());
}


// A host whose core view managers apply props incrementally sends only the
// keys that changed for an update to an existing core view (resets as explicit
// nulls). Library components keep receiving the full merged set (above).
TEST(LoomRendererTest, CoreViewsReceiveOnlyChangedPropsAndExplicitResets) {
  const ScopedPropDiffPolicy policy(coreViewsSendPropDiffs);
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  // `collapsable: false` keeps the view when its background is reset below;
  // without it the view would be flattened, as in Fabric.
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("collapsable", false)(
          "style",
          folly::dynamic::object("width", 100.0)("backgroundColor", "red")));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.cloneNodeWithNewProps(
      2,
      folly::dynamic::object(
          "style", folly::dynamic::object("backgroundColor", "blue")));
  renderer.completeRoot(1, {2});
  auto patches = updatedProps(batch);
  ASSERT_EQ(patches.size(), 1u);
  ASSERT_EQ(patches[0].size(), 1u);
  EXPECT_EQ(patches[0]["backgroundColor"].asString(), "blue");

  batch = folly::dynamic::array();
  renderer.cloneNodeWithNewProps(
      2,
      folly::dynamic::object(
          "style", folly::dynamic::object("backgroundColor", nullptr)));
  renderer.completeRoot(1, {2});
  patches = updatedProps(batch);
  ASSERT_EQ(patches.size(), 1u);
  ASSERT_EQ(patches[0].size(), 1u);
  EXPECT_TRUE(patches[0]["backgroundColor"].isNull());
}

namespace {
// The batch's operations in the order a host applies them (phase by phase).
std::vector<const DirectMountOperation*> inApplyOrder(const LoomMountBatch& batch) {
  std::vector<const DirectMountOperation*> ordered;
  for (const auto& phase : batch.phaseOperationIndexes) {
    for (const auto index : phase) {
      ordered.push_back(&batch.operations[index]);
    }
  }
  return ordered;
}

// Where, in apply order, the first operation of type `T` for `tag` is (-1: none).
template <typename T>
int positionOf(const LoomMountBatch& batch, Tag tag) {
  const auto ordered = inApplyOrder(batch);
  for (size_t index = 0; index < ordered.size(); ++index) {
    if (const auto* operation = std::get_if<T>(ordered[index]);
        operation != nullptr && operation->tag == tag) {
      return static_cast<int>(index);
    }
  }
  return -1;
}
} // namespace

// A tag re-created in place is retired by the batch itself: the old view is removed from its
// parent and deleted before the create that reuses the tag, in plain apply order, so no host
// needs a replacement pre-pass (`requiresTagReplacement` is never set).
TEST(LoomRendererTest, TagReuseRetiresTheOldViewBeforeTheCreate) {
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch batch) {
    batches.push_back(std::move(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(80));
  renderer.completeRoot(1, {2});
  renderer.createNode(2, "RCTView", sizedProps(80));
  renderer.completeRoot(1, {2});

  ASSERT_EQ(batches.size(), 2u);
  for (const auto& batch : batches) {
    EXPECT_FALSE(batch.requiresTagReplacement);
  }
  const auto& replacement = batches[1];
  const int removed = positionOf<DirectRemoveOperation>(replacement, 2);
  const int deleted = positionOf<DirectDeleteOperation>(replacement, 2);
  const int created = positionOf<DirectCreateOperation>(replacement, 2);
  const int inserted = positionOf<DirectInsertOperation>(replacement, 2);
  ASSERT_GE(removed, 0);
  ASSERT_GE(deleted, 0);
  ASSERT_GE(created, 0);
  ASSERT_GE(inserted, 0);
  EXPECT_LT(removed, deleted);
  EXPECT_LT(deleted, created);
  EXPECT_LT(created, inserted);
}

// A host that rewrites a batch (the Reanimated adapter) appends each operation back with its
// phase: appended without it, the retire falls behind the create that reuses the tag.
TEST(LoomRendererTest, RebuiltBatchKeepsTheRetireAheadOfTheCreate) {
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch batch) {
    batches.push_back(std::move(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(80));
  renderer.completeRoot(1, {2});
  renderer.createNode(2, "RCTView", sizedProps(80));
  renderer.completeRoot(1, {2});
  ASSERT_EQ(batches.size(), 2u);

  LoomMountBatch rebuilt;
  rebuilt.appendAll(std::move(batches[1]));
  EXPECT_LT(
      positionOf<DirectRemoveOperation>(rebuilt, 2),
      positionOf<DirectDeleteOperation>(rebuilt, 2));
  EXPECT_LT(
      positionOf<DirectDeleteOperation>(rebuilt, 2),
      positionOf<DirectCreateOperation>(rebuilt, 2));
  EXPECT_LT(
      positionOf<DirectCreateOperation>(rebuilt, 2),
      positionOf<DirectInsertOperation>(rebuilt, 2));
}

TEST(LoomRendererTest, FlattenAndNativeSwitchEmitsDeleteAndCreateForSameTag) {
  // A View that switches between layout-only and native within one commit
  // re-uses its own tag: the batch must retire the previous incarnation
  // (Delete) before it creates the new one (Create) for that tag. Hosts key
  // views by tag and apply the batch in order; a delete after the create would
  // tear down the live tag instead.
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch batch) {
    batches.push_back(std::move(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  const folly::dynamic layoutOnlyProps =
      folly::dynamic::object("width", 80.0)("height", 20.0);
  renderer.createNode(2, "RCTView", sizedProps(80));
  renderer.completeRoot(1, {2});
  // Native -> flattened.
  renderer.createNode(2, "RCTView", layoutOnlyProps);
  renderer.completeRoot(1, {2});
  // Flattened -> native (a paint prop needs a host view).
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 80.0)("height", 20.0)(
          "backgroundColor", "red"));
  renderer.completeRoot(1, {2});

  ASSERT_EQ(batches.size(), 3u);
  const auto transitions = [](const LoomMountBatch& batch) {
    bool created = false;
    bool deleted = false;
    for (const auto& operation : batch.operations) {
      if (const auto* create = std::get_if<DirectCreateOperation>(&operation);
          create != nullptr && create->tag == 2) {
        created = true;
      }
      if (std::holds_alternative<DirectDeleteOperation>(operation) &&
          std::get<DirectDeleteOperation>(operation).tag == 2) {
        deleted = true;
      }
    }
    return std::make_pair(created, deleted);
  };

  EXPECT_EQ(transitions(batches[0]), std::make_pair(true, false));

  for (const auto index : {0u, 1u, 2u}) {
    EXPECT_FALSE(batches[index].requiresTagReplacement);
  }
  // Native -> flattened retires the view and flattened -> native creates one: a flattened node has no host entry.
  EXPECT_EQ(transitions(batches[1]), std::make_pair(false, true));
  EXPECT_EQ(transitions(batches[2]), std::make_pair(true, false));
}

TEST(LoomRendererTest, UnflatteningViewReparentsItsMountedChildren) {
  // When a flattened (layout-only) view receives a prop that requires a host
  // view (e.g. pointerEvents: "none"), it transitions to a real view without
  // having had a host view before (`hostCreated == false`). Its mounted child
  // list must still be marked dirty so its children are reparented into it
  // instead of being dropped when the parent removes them.
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch batch) {
    batches.push_back(std::move(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 100.0)("height", 50.0)(
          "pointerEvents", "auto"));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 100.0)("height", 50.0)(
          "backgroundColor", "red"));
  renderer.insertChildTag(2, 3, 0);
  renderer.completeRoot(1, {2});

  // Tag 2 is flattened, so tag 3 is mounted directly under root (1).
  EXPECT_EQ(renderer.mountedChildCount(1), 1u);
  EXPECT_EQ(renderer.mountedChildCount(2), 0u);

  // Unflatten tag 2 via a prop update (the existing node is reused).
  renderer.cloneNodeWithNewProps(
      2, folly::dynamic::object("pointerEvents", "none"));
  renderer.completeRoot(1, {2});

  // Tag 2 is now a real host view under root (1), and tag 3 must be mounted
  // inside tag 2.
  EXPECT_EQ(renderer.mountedChildCount(1), 1u);
  EXPECT_EQ(renderer.mountedChildCount(2), 1u);
  ASSERT_EQ(batches.size(), 2u);
  bool insertedChildIntoUnflattened = false;
  for (const auto& op : batches[1].operations) {
    if (const auto* ins = std::get_if<DirectInsertOperation>(&op);
        ins != nullptr && ins->parentTag == 2 && ins->tag == 3) {
      insertedChildIntoUnflattened = true;
    }
  }
  EXPECT_TRUE(insertedChildIntoUnflattened);

  // Re-flattening tag 2 moves tag 3 back under root (1).
  renderer.cloneNodeWithNewProps(
      2, folly::dynamic::object("pointerEvents", "auto"));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(renderer.mountedChildCount(1), 1u);
  EXPECT_EQ(renderer.mountedChildCount(2), 0u);
}

TEST(LoomRendererTest, AnimationPropsCoverReactsPatchAndKeepItsBaseline) {
  // Values an animation has for the commit being applied (a CSS transition the same React change
  // started) cover React's values for a node the commit updates, React's values stay the baseline,
  // and a node the commit does not update ignores them.
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  loom_commit::SurfaceState state;
  const auto viewType = std::make_shared<const std::string>("RCTView");
  const auto number = [](LoomPropKey key, double value) {
    loom_commit::Entry entry;
    entry.kind = loom_commit::Kind::Number;
    entry.number = value;
    entry.propKey = key;
    return entry;
  };
  const auto widthOf = [&renderer](Tag tag) {
    LoomRenderer::Metrics metrics;
    EXPECT_TRUE(renderer.metricsRelativeTo(tag, 0, metrics));
    return metrics.width;
  };
  const auto updateWidth = [&](double width, const TagMap<LoomProps>* animationProps) {
    loom_commit::Commit commit;
    commit.surface = 1;
    commit.entries = {number(LoomKey::Width, width)};
    loom_commit::Op op;
    op.code = loom_commit::Opcode::Update;
    op.tag = 2;
    op.styleBegin = 0;
    op.styleCount = 1;
    op.styleDelta = true;
    commit.ops.push_back(std::move(op));
    loom_commit::ApplyResult result;
    loom_commit::applyCommit(renderer, state, commit, result, nullptr, animationProps);
  };

  {
    loom_commit::Commit commit;
    commit.surface = 1;
    commit.entries = {number(LoomKey::Width, 60.0), number(LoomKey::Height, 40.0)};
    for (const Tag tag : {2, 3}) {
      loom_commit::Op op;
      op.code = loom_commit::Opcode::Create;
      op.tag = tag;
      op.a = 1;
      op.typeName = viewType;
      op.identity = static_cast<uint64_t>(tag);
      op.styleBegin = 0;
      op.styleCount = 2;
      commit.ops.push_back(std::move(op));
    }
    loom_commit::ApplyResult result;
    loom_commit::applyCommit(renderer, state, commit, result, nullptr);
  }
  ASSERT_EQ(widthOf(2), 60);

  TagMap<LoomProps> animationProps;
  animationProps[2] = LoomProps::hoisted(folly::dynamic::object("width", 100.0));
  animationProps[3] = LoomProps::hoisted(folly::dynamic::object("width", 140.0));
  updateWidth(180.0, &animationProps);
  EXPECT_EQ(widthOf(2), 100);
  EXPECT_EQ(widthOf(3), 60);
  const auto* baseline = state.styleBaseline[2].get(LoomKey::Width);
  ASSERT_NE(baseline, nullptr);
  EXPECT_EQ(baseline->asDouble(), 180.0);

  // React sending the same value again leaves the animated one.
  updateWidth(180.0, nullptr);
  EXPECT_EQ(widthOf(2), 100);
}

TEST(LoomRendererTest, StyleDeltaEqualToBaselineDoesNotOverwriteNativeProps) {
  // Style deltas (`op.styleDelta == true`) must compare incoming values against
  // `SurfaceState::styleBaseline` just like full-style diffs do. When a React
  // re-render passes a fresh array/object (e.g. `transform`) whose contents
  // equal the last committed React baseline, JS's reference check emits a style
  // delta; without a baseline check in C++, that re-send overwrites Reanimated
  // or `setNativeProps` values.
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch batch) {
    batches.push_back(std::move(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);

  loom_commit::SurfaceState state;
  const auto makeTranslateY = [](double y) {
    return LoomValue::fromDynamic(
        folly::dynamic::array(folly::dynamic::object("translateY", y)));
  };
  const auto viewType = std::make_shared<const std::string>("RCTView");

  // Commit 1: create tag 2 with initial React transform translateY = 272.
  {
    loom_commit::Commit commit;
    commit.surface = 1;
    loom_commit::Entry widthEntry;
    widthEntry.kind = loom_commit::Kind::Number;
    widthEntry.number = 100.0;
    widthEntry.propKey = LoomKey::Width;
    loom_commit::Entry heightEntry;
    heightEntry.kind = loom_commit::Kind::Number;
    heightEntry.number = 50.0;
    heightEntry.propKey = LoomKey::Height;
    loom_commit::Entry transformEntry;
    transformEntry.kind = loom_commit::Kind::Side;
    transformEntry.propKey = LoomKey::Transform;
    transformEntry.value = makeTranslateY(272.0);
    commit.entries = {widthEntry, heightEntry, transformEntry};

    loom_commit::Op createOp;
    createOp.code = loom_commit::Opcode::Create;
    createOp.tag = 2;
    createOp.a = 1; // append to root
    createOp.typeName = viewType;
    createOp.identity = 1;
    createOp.styleBegin = 0;
    createOp.styleCount = 3;
    commit.ops.push_back(std::move(createOp));

    loom_commit::ApplyResult result;
    loom_commit::applyCommit(renderer, state, commit, result, nullptr);
  }

  // Native / Reanimated moves tag 2 to translateY = 110.
  renderer.setNativeProps(
      2,
      folly::dynamic::object(
          "transform",
          folly::dynamic::array(folly::dynamic::object("translateY", 110.0))));

  const size_t batchesBefore = batches.size();

  // Commit 2: React re-renders with a style delta carrying the same baseline
  // transform (translateY = 272), e.g. from a fresh array reference.
  {
    loom_commit::Commit commit;
    commit.surface = 1;
    loom_commit::Entry transformEntry;
    transformEntry.kind = loom_commit::Kind::Side;
    transformEntry.propKey = LoomKey::Transform;
    transformEntry.value = makeTranslateY(272.0);
    commit.entries = {transformEntry};

    loom_commit::Op updateOp;
    updateOp.code = loom_commit::Opcode::Update;
    updateOp.tag = 2;
    updateOp.styleBegin = 0;
    updateOp.styleCount = 1;
    updateOp.styleDelta = true;
    commit.ops.push_back(std::move(updateOp));

    loom_commit::ApplyResult result;
    loom_commit::applyCommit(renderer, state, commit, result, nullptr);
  }

  // No update batch should overwrite the native transform.
  EXPECT_EQ(batches.size(), batchesBefore);

  // Commit 3: a genuine React change (translateY = 300) must still apply.
  {
    loom_commit::Commit commit;
    commit.surface = 1;
    loom_commit::Entry transformEntry;
    transformEntry.kind = loom_commit::Kind::Side;
    transformEntry.propKey = LoomKey::Transform;
    transformEntry.value = makeTranslateY(300.0);
    commit.entries = {transformEntry};

    loom_commit::Op updateOp;
    updateOp.code = loom_commit::Opcode::Update;
    updateOp.tag = 2;
    updateOp.styleBegin = 0;
    updateOp.styleCount = 1;
    updateOp.styleDelta = true;
    commit.ops.push_back(std::move(updateOp));

    loom_commit::ApplyResult result;
    loom_commit::applyCommit(renderer, state, commit, result, nullptr);
  }

  EXPECT_EQ(batches.size(), batchesBefore + 1);
}


TEST(LoomRendererTest, TextMeasurementCacheServesSeveralConstraintPairs) {
  // Yoga measures one paragraph under several constraint pairs in a layout pass.
  // A single cache slot meant the second pair evicted the first, so returning to
  // the first pair rebuilt the platform layout. The bridge call count is the
  // cost being avoided, so that is what this asserts.
  int prepareCalls = 0;
  auto operations = testOperations();
  operations.prepareText = [&prepareCalls](
                               SurfaceId,
                               const AttributedString&,
                               const ParagraphAttributes&,
                               const Size& minimum,
                               const Size& maximum) {
    ++prepareCalls;
    LoomTextMeasurement result;
    result.size = Size{maximum.width, minimum.height};
    result.valid = true;
    result.preparedLayout = std::make_shared<int>(7);
    return result;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  // `maxHeight` makes Yoga measure the paragraph: with an explicit height there
  // is nothing to measure and the bridge is never called.
  renderer.createNode(
      2, "RCTText", folly::dynamic::object("width", 100.0)("maxHeight", 10.0));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  const auto afterCommit = prepareCalls;
  ASSERT_GE(afterCommit, 1) << "the commit must have measured the paragraph";

  const auto wide = LoomRendererTestAccess::measure(
      renderer, 2, Size{0, 0}, Size{100, 20});
  const auto afterWide = prepareCalls;
  // A second pair, which used to evict the first.
  LoomRendererTestAccess::measure(renderer, 2, Size{0, 0}, Size{50, 20});
  EXPECT_EQ(prepareCalls, afterWide + 1);

  // Back to the first pair: it must come from the cache, not the bridge.
  const auto wideAgain = LoomRendererTestAccess::measure(
      renderer, 2, Size{0, 0}, Size{100, 20});
  EXPECT_EQ(prepareCalls, afterWide + 1)
      << "the first constraint pair must still be cached";
  EXPECT_FLOAT_EQ(wideAgain.width, wide.width);
}

TEST(LoomRendererTest, RepreparesTextForYogaClampedContentSize) {
  bool preparedStatePublished = false;
  int prepareCalls = 0;
  Size finalMinimum;
  Size finalMaximum;
  auto operations = testOperations();
  operations.prepareText = [&prepareCalls, &finalMinimum, &finalMaximum](
                               SurfaceId,
                               const AttributedString&,
                               const ParagraphAttributes&,
                               const Size& minimum,
                               const Size& maximum) {
    ++prepareCalls;
    LoomTextMeasurement result;
    // Simulate an unconstrained intrinsic measurement that Yoga clamps, then
    // a second preparation at the exact final content size.
    result.size = prepareCalls == 1 ? Size{100, 20} : maximum;
    result.minimumSize = minimum;
    result.maximumSize = maximum;
    result.valid = true;
    result.preparedLayout = std::make_shared<int>(42);
    if (prepareCalls == 2) {
      finalMinimum = minimum;
      finalMaximum = maximum;
    }
    return result;
  };
  operations.updateState = [&preparedStatePublished](LoomTextStateUpdate update) {
    const auto& prepared = update.prepared;
    preparedStatePublished =
        preparedStatePublished || (prepared.valid && prepared.preparedLayout);
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2, "RCTText", folly::dynamic::object("width", 100.0)("maxHeight", 10.0));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "hello"));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_EQ(prepareCalls, 2);
  EXPECT_TRUE(preparedStatePublished);
  EXPECT_FLOAT_EQ(finalMinimum.width, 100);
  EXPECT_FLOAT_EQ(finalMinimum.height, 10);
  EXPECT_FLOAT_EQ(finalMaximum.width, 100);
  EXPECT_FLOAT_EQ(finalMaximum.height, 10);
}

TEST(LoomRendererTest, LiveTreeReplacesRawTextChildWithoutRetainingOldTag) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", sizedProps(100));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "old"));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  renderer.setChildren(2, {});
  renderer.createNode(5, "RCTRawText", folly::dynamic::object("text", "new"));
  renderer.setChildren(2, {5});
  renderer.completeRoot(1, {2});

  EXPECT_TRUE(deletedTags(batch).empty());
  EXPECT_TRUE(createdTags(batch).empty());
  EXPECT_TRUE(renderer.exists(5));
  EXPECT_FALSE(renderer.exists(3));
  EXPECT_EQ(renderer.textContent(2), "new");
}

TEST(LoomRendererTest, RawTextIsAParagraphOwnedLeafWithNoHostLifecycle) {
  folly::dynamic batch = folly::dynamic::array();
  std::vector<std::pair<Tag, std::string>> events;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  operations.dispatchEvent = [&events](
                                 SurfaceId,
                                 Tag tag,
                                 const std::string& type,
                                 folly::dynamic,
                                 RawEvent::Category,
                                 bool) { events.emplace_back(tag, type); };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  auto paragraphProps = sizedProps(100);
  paragraphProps["onLayout"] = true;
  renderer.createNode(2, "RCTText", paragraphProps);
  renderer.createNode(3, "RCTVirtualText", folly::dynamic::object());
  renderer.createNode(
      4,
      "RCTRawText",
      folly::dynamic::object("text", "nested")("onLayout", true));
  renderer.setIdentity(4, 44);
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_TRUE(renderer.exists(4));
  EXPECT_EQ(renderer.identityOf(4), 44);
  EXPECT_EQ(renderer.componentName(4), "RCTRawText");
  EXPECT_EQ(renderer.parentOf(4), 3);
  EXPECT_EQ(renderer.textContent(2), "nested");
  EXPECT_EQ(createdTags(batch), (std::vector<Tag>{2, 3}));
  EXPECT_TRUE(deletedTags(batch).empty());
  EXPECT_EQ(
      events, (std::vector<std::pair<Tag, std::string>>{{2, "topLayout"}}));
}

TEST(LoomRendererTest, TypedRawTextUpdateInvalidatesOnlyItsParagraph) {
  folly::dynamic batch = folly::dynamic::array();
  std::string mountedText;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  operations.updateState = [&mountedText](LoomTextStateUpdate update) {
    const auto& text = *update.attributedString;
    mountedText.clear();
    for (const auto& fragment : text.getFragments()) {
      mountedText += fragment.string;
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", sizedProps(100));
  renderer.createRawTextNode(3, "old");
  renderer.setIdentity(3, 31);
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.updateRawText(3, "new");
  renderer.completeRoot(1, {2});

  EXPECT_EQ(mountedText, "new");
  EXPECT_EQ(renderer.textContent(2), "new");
  EXPECT_TRUE(createdTags(batch).empty());
  EXPECT_TRUE(deletedTags(batch).empty());
}

TEST(LoomRendererTest, ABatchCarriesTheTextItsCommitResized) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) { batch = std::move(next); };
  operations.parseTextAttributes = [](SurfaceId,
                                      const std::string&,
                                      const LoomProps& props,
                                      const TextAttributes& inherited,
                                      ParagraphAttributes*) {
    auto attributes = inherited;
    attributes.fontSize = props.toDynamic().getDefault("fontSize", 14.0).asDouble();
    return attributes;
  };
  loomTextSizesWatched().store(true);
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", folly::dynamic::object("width", 100.0)("height", 20.0)("fontSize", 10.0));
  renderer.createRawTextNode(3, "text");
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(batch.previousTexts.empty());

  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("width", 200.0)("height", 40.0)("fontSize", 30.0));
  renderer.completeRoot(1, {2});
  ASSERT_EQ(batch.previousTexts.count(2), 1u);
  const auto from = batch.previousTexts.at(2);
  const auto to = renderer.textContentOf(2);
  ASSERT_NE(to, nullptr);
  EXPECT_FLOAT_EQ(loomFontSizeOf(*from), 10);
  EXPECT_FLOAT_EQ(from->box.width, 100);
  EXPECT_FLOAT_EQ(loomFontSizeOf(*to), 30);

  const auto half = loomTextBetween(from, to, 0.5);
  EXPECT_FLOAT_EQ(half->string->getFragments()[0].textAttributes.fontSize, 20);
  EXPECT_FLOAT_EQ(half->box.width, 150);
  EXPECT_FLOAT_EQ(half->fullHeight, 40);
  EXPECT_EQ(loomTextBetween(from, to, 1), to);

  // Another string keeps the target's text and scales it.
  auto other = std::make_shared<LoomTextContent>(*from);
  auto string = *from->string;
  string.getFragments()[0].string = "other";
  other->string = std::make_shared<const AttributedString>(std::move(string));
  const auto scaled = loomTextBetween(other, to, 0.5);
  EXPECT_EQ(scaled->string->getFragments()[0].string, "text");
  EXPECT_FLOAT_EQ(loomFontSizeOf(*scaled), 20);

  // A change that keeps the sizes is no resize.
  renderer.updateRawText(3, "new");
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(batch.previousTexts.empty());
  loomTextSizesWatched().store(false);
}

TEST(LoomRendererTest, AnimatedTextWritesTheFirstRawTextChildAndMeasuresAgain) {
  folly::dynamic batch = folly::dynamic::array();
  std::string mountedText;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  operations.updateState = [&mountedText](LoomTextStateUpdate update) {
    mountedText.clear();
    for (const auto& fragment : update.attributedString->getFragments()) {
      mountedText += fragment.string;
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  // <Text>{count}<Text>{unit}</Text> left</Text>: the first raw text is the paragraph's own child.
  renderer.createNode(2, "RCTText", sizedProps(200));
  renderer.createRawTextNode(3, "1");
  renderer.createNode(4, "RCTVirtualText", folly::dynamic::object());
  renderer.createRawTextNode(5, " kg");
  renderer.setChildren(4, {5});
  renderer.createRawTextNode(6, " left");
  renderer.setChildren(2, {3, 4, 6});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(renderer.textContent(2), "1 kg left");

  batch = folly::dynamic::array();
  renderer.setAnimatedText(2, "42");
  EXPECT_EQ(renderer.textContent(2), "42 kg left");
  EXPECT_EQ(mountedText, "42 kg left");
  EXPECT_TRUE(createdTags(batch).empty());
  EXPECT_TRUE(deletedTags(batch).empty());

  // The same text again commits nothing.
  mountedText.clear();
  renderer.setAnimatedText(2, "42");
  EXPECT_TRUE(mountedText.empty());

  // A nested span's first raw text child is its own.
  renderer.setAnimatedText(4, " lb");
  EXPECT_EQ(renderer.textContent(2), "42 lb left");

  // A node with no raw text child keeps its children.
  renderer.setAnimatedText(1, "x");
  EXPECT_EQ(renderer.textContent(2), "42 lb left");

  // A component with a `text` prop of its own gets the value as that prop.
  renderer.createNode(7, "Gauge", sizedProps(20));
  renderer.completeRoot(1, {2, 7});
  renderer.setAnimatedText(7, "9", LoomValue(9.0));
  ASSERT_NE(renderer.propsOf(7)->get(LoomPropKeys::idOf("text")), nullptr);
  EXPECT_EQ(renderer.propsOf(7)->get(LoomPropKeys::idOf("text"))->asDouble(), 9);
}

TEST(
    LoomRendererTest,
    ReusedRawTextTagChangesIdentityWithoutViewOperations) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", sizedProps(100));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "old"));
  renderer.setIdentity(3, 31);
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.setChildren(2, {});
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "new"));
  renderer.setIdentity(3, 32);
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_TRUE(renderer.exists(3));
  EXPECT_NE(renderer.identityOf(3), 31);
  EXPECT_EQ(renderer.identityOf(3), 32);
  EXPECT_EQ(renderer.parentOf(3), 2);
  EXPECT_EQ(renderer.textContent(2), "new");
  EXPECT_TRUE(createdTags(batch).empty());
  EXPECT_TRUE(deletedTags(batch).empty());
}

TEST(LoomRendererTest, RemovedRawTextDoesNotLeaveAStaleHandle) {
  auto operations = testOperations();
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", sizedProps(100));
  renderer.createNode(3, "RCTRawText", folly::dynamic::object("text", "old"));
  renderer.setIdentity(3, 31);
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  renderer.setChildren(2, {});
  renderer.completeRoot(1, {2});

  EXPECT_FALSE(renderer.exists(3));
  EXPECT_EQ(renderer.identityOf(3), 0);
  EXPECT_TRUE(renderer.componentName(3).empty());
  EXPECT_EQ(renderer.parentOf(3), 0);
}

TEST(LoomRendererTest, LiveTreeMovesRetainedChildWithoutDeletingIt) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.createNode(3, "RCTView", sizedProps(30));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  renderer.setChildren(2, {});
  renderer.createNode(4, "RCTView", sizedProps(100));
  renderer.setChildren(4, {3});
  renderer.setChildren(1, {2, 4});
  renderer.completeRoot(1, {2, 4});

  EXPECT_TRUE(deletedTags(batch).empty());
  EXPECT_EQ(
      structureOperations(batch),
      (std::vector<std::tuple<int, int, int, int>>{
          {3, 2, 3, 0}, {2, 4, 3, 0}, {2, 1, 4, 1}}));
  EXPECT_TRUE(renderer.exists(3));
  EXPECT_EQ(renderer.childrenOf(2), std::vector<Tag>{});
  EXPECT_EQ(renderer.childrenOf(4), (std::vector<Tag>{3}));
}

TEST(LoomRendererTest, RemovedNestedViewsDetachAndDeleteChildBeforeParent) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.createNode(3, "RCTView", sizedProps(80));
  renderer.createNode(4, "RCTView", sizedProps(60));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  renderer.captureRemovedMountedEdges({{1, 0}});
  renderer.completeRoot(1, {});

  EXPECT_EQ(deletedTags(batch), (std::vector<Tag>{4, 3, 2}));
  EXPECT_EQ(
      structureOperations(batch),
      (std::vector<std::tuple<int, int, int, int>>{
          {3, 3, 4, 0}, {3, 2, 3, 0}, {3, 1, 2, 0}}));
}

TEST(
    LoomRendererTest,
    RemovingFlattenedWrapperDoesNotRemoveThroughNonNativeParent) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 100.0)("height", 100.0)("padding", 4.0));
  renderer.createNode(3, "RCTView", sizedProps(30));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  renderer.captureRemovedMountedEdges({{1, 0}});
  renderer.completeRoot(1, {});

  EXPECT_EQ(deletedTags(batch), (std::vector<Tag>{3}));
  EXPECT_EQ(
      structureOperations(batch),
      (std::vector<std::tuple<int, int, int, int>>{{3, 1, 3, 0}}));
}

TEST(LoomRendererTest, RemovedParentDetachesButDoesNotDeleteMovedChild) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.createNode(3, "RCTView", sizedProps(30));
  renderer.setIdentity(2, 2);
  renderer.setIdentity(3, 3);
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  renderer.captureRemovedMountedEdges({{1, 0}, {3, 3}});
  renderer.createNode(4, "RCTView", sizedProps(100));
  renderer.setIdentity(4, 4);
  renderer.setChildren(4, {3});
  renderer.completeRoot(1, {4});

  EXPECT_EQ(deletedTags(batch), (std::vector<Tag>{2}));
  const auto structure = structureOperations(batch);
  const std::vector<std::tuple<int, int, int, int>> expected{
      {3, 2, 3, 0}, {3, 1, 2, 0}, {2, 4, 3, 0}, {2, 1, 4, 0}};
  EXPECT_EQ(structure, expected);
}

TEST(LoomRendererTest, UncommittedNodeCreationDoesNotAffectLiveTree) {
  std::vector<folly::dynamic> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch next) {
    batches.push_back(encodeForTest(next));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.createNode(3, "RCTView", sizedProps(30));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  // Speculative draft nodes are owned by the binding, not this live renderer.
  // Until a selected root includes a tag, the persistent node table and native
  // operation stream remain unchanged.
  EXPECT_EQ(batches.size(), 1);
  EXPECT_TRUE(renderer.exists(3));
  EXPECT_FALSE(renderer.exists(4));
}

TEST(LoomRendererTest, UnmountedSpeculativeNodeDoesNotEmitHostDelete) {
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch = [&](SurfaceId, LoomMountBatch batch) {
    batches.push_back(std::move(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(10));
  renderer.createNode(3, "RCTView", sizedProps(20));
  renderer.completeRoot(1, {3});

  ASSERT_EQ(batches.size(), 1);
  for (const auto& operation : batches.front().operations) {
    EXPECT_FALSE(std::holds_alternative<DirectDeleteOperation>(operation));
  }
}

TEST(LoomRendererTest, ReentrantHostUpdateIsCoalescedAfterTheActiveCommit) {
  std::shared_ptr<LoomRenderer> renderer;
  size_t batchCount = 0;
  auto operations = testOperations();
  operations.applyBatch = [&](SurfaceId, LoomMountBatch) {
    batchCount += 1;
    if (batchCount == 1) {
      renderer->setNativeProps(2, folly::dynamic::object("width", 20.0));
    }
  };

  renderer = std::make_shared<LoomRenderer>(1, std::move(operations));
  makeRoot(*renderer);
  renderer->createNode(2, "RCTView", sizedProps(10));
  renderer->completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer->metricsRelativeTo(2, 0, metrics));
  EXPECT_EQ(batchCount, 2);
  EXPECT_FLOAT_EQ(metrics.width, 20);
}

TEST(LoomRendererTest, RootRelativeMetricsAccumulateAllAncestors) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 100.0)("height", 100.0)(
          "marginLeft", 10.0)("marginTop", 11.0));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 20.0)("height", 20.0)("marginLeft", 7.0)(
          "marginTop", 9.0));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
  EXPECT_FLOAT_EQ(metrics.x, 17);
  EXPECT_FLOAT_EQ(metrics.y, 20);
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 2, metrics));
  EXPECT_FLOAT_EQ(metrics.x, 7);
  EXPECT_FLOAT_EQ(metrics.y, 9);
}

TEST(LoomRendererTest, DocumentPositionIncludesRawTextLeaves) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", sizedProps(100));
  renderer.createRawTextNode(3, "first");
  renderer.createRawTextNode(4, "second");
  renderer.setChildren(2, {3, 4});
  renderer.completeRoot(1, {2});

  constexpr unsigned disconnected = 0x01;
  constexpr unsigned preceding = 0x02;
  constexpr unsigned following = 0x04;
  constexpr unsigned contains = 0x08;
  constexpr unsigned containedBy = 0x10;
  EXPECT_EQ(renderer.compareDocumentPosition(2, 3), containedBy | following);
  EXPECT_EQ(renderer.compareDocumentPosition(3, 2), contains | preceding);
  EXPECT_EQ(renderer.compareDocumentPosition(3, 4), following);
  EXPECT_EQ(renderer.compareDocumentPosition(4, 3), preceding);
  EXPECT_EQ(renderer.compareDocumentPosition(1, 3), containedBy | following);

  // A live handle for a speculative-but-not-connected node is disconnected
  // from the committed document, as is an unknown/deleted tag.
  renderer.createRawTextNode(5, "detached");
  EXPECT_EQ(renderer.compareDocumentPosition(3, 5), disconnected);
  EXPECT_EQ(renderer.compareDocumentPosition(3, 99), disconnected);
}

TEST(
    LoomRendererTest,
    NativeIdAndTextQueriesUseOnlyCommittedConnectedTree) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  auto containerProps = sizedProps(100);
  containerProps["nativeID"] = "content";
  renderer.createNode(2, "RCTView", containerProps);
  renderer.createNode(3, "RCTText", sizedProps(100));
  renderer.createRawTextNode(4, "hello ");
  renderer.createRawTextNode(5, "world");
  renderer.setChildren(3, {4, 5});
  renderer.setChildren(2, {3});
  auto detachedProps = sizedProps(10);
  detachedProps["nativeID"] = "detached";
  renderer.createNode(6, "RCTView", detachedProps);
  renderer.completeRoot(1, {2});

  EXPECT_EQ(renderer.findByNativeId("content"), 2);
  EXPECT_EQ(renderer.findByNativeId("detached"), 0);
  EXPECT_EQ(renderer.findByNativeId("missing"), 0);
  EXPECT_EQ(renderer.textContent(2), "hello world");
  EXPECT_EQ(renderer.textContent(3), "hello world");
  EXPECT_EQ(renderer.textContent(4), "hello ");
  EXPECT_EQ(renderer.textContent(5), "world");
}

TEST(LoomRendererTest, RelativeMetricsFailForNonAncestorAndDetachedNodes) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(80));
  renderer.createNode(3, "RCTView", sizedProps(20));
  renderer.createNode(4, "RCTView", sizedProps(20));
  renderer.setChildren(2, {3, 4});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  EXPECT_FALSE(renderer.metricsRelativeTo(3, 4, metrics));

  renderer.createNode(5, "RCTView", sizedProps(10));
  EXPECT_FALSE(renderer.metricsRelativeTo(5, 0, metrics));
}

TEST(LoomRendererTest, MetricsComposeAffineTransformsAroundOrigin) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer, 100, 100);
  auto parentProps = sizedProps(40);
  parentProps["transform"] =
      folly::dynamic::array(folly::dynamic::object("scale", 2.0));
  parentProps["transformOrigin"] = folly::dynamic::array("left", "top");
  renderer.createNode(2, "RCTView", parentProps);
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0)("marginLeft", 10.0)(
          "marginTop", 5.0));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
  EXPECT_FLOAT_EQ(metrics.x, 20);
  EXPECT_FLOAT_EQ(metrics.y, 10);
  EXPECT_FLOAT_EQ(metrics.width, 20);
  EXPECT_FLOAT_EQ(metrics.height, 20);
}

TEST(LoomRendererTest, MetricsProjectThreeDimensionalTransforms) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer, 100, 100);
  auto props = sizedProps(40);
  props["transform"] = folly::dynamic::array(
      folly::dynamic::object("perspective", 500.0), folly::dynamic::object("rotateX", "60deg"),
      folly::dynamic::object("rotateY", "180deg"));
  renderer.createNode(2, "RCTView", props);
  renderer.createNode(3, "RCTView", sizedProps(20));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(2, 0, metrics));
  EXPECT_NEAR(metrics.y, 5, 0.01);
  EXPECT_NEAR(metrics.width, 40, 0.01);
  EXPECT_NEAR(metrics.height, 10, 0.01);
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
  EXPECT_NEAR(metrics.x, 20, 0.01);
  EXPECT_NEAR(metrics.width, 20, 0.01);
  EXPECT_NEAR(metrics.height, 10, 0.01);
}

TEST(LoomRendererTest, MetricsUseLiveNativeScrollOffsets) {
  auto operations = testOperations();
  operations.getScrollOffset = [](SurfaceId, Tag tag) {
    return tag == 2 ? std::pair<float, float>{7, 9}
                    : std::pair<float, float>{0, 0};
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 100, 100);
  renderer.createNode(2, "RCTScrollView", sizedProps(80));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 20.0)("height", 20.0)("marginLeft", 30.0)(
          "marginTop", 25.0));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics, false, true));
  EXPECT_FLOAT_EQ(metrics.x, 23);
  EXPECT_FLOAT_EQ(metrics.y, 16);
}

namespace {
struct LiveReadCounts {
  int batches{0};
  int singleScrolls{0};
  int singleLocations{0};
  std::vector<Tag> lastScrollTags;
  Tag lastLocationTag{0};
};

// A renderer whose live reads are counted: tag 2 is scrolled by (7, 9) and
// every view sits at (50, 60) in its surface. Root 1 > scroll view 2 >
// view 4 > view 3.
std::unique_ptr<LoomRenderer> makeLiveReadRenderer(LiveReadCounts& counts) {
  auto operations = testOperations();
  operations.getScrollOffset = [&counts](SurfaceId, Tag) {
    ++counts.singleScrolls;
    return std::pair<float, float>{0, 0};
  };
  operations.getViewLocationInSurface =
      [&counts](SurfaceId, Tag) -> std::optional<std::pair<float, float>> {
    ++counts.singleLocations;
    return std::pair<float, float>{50, 60};
  };
  operations.readLive = [&counts](
                            SurfaceId,
                            const std::vector<Tag>& scrollTags,
                            Tag locationTag) {
    ++counts.batches;
    counts.lastScrollTags = scrollTags;
    counts.lastLocationTag = locationTag;
    LoomLiveReads reads;
    for (const Tag tag : scrollTags) {
      reads.scrollOffsets.push_back(
          tag == 2 ? std::pair<float, float>{7, 9}
                   : std::pair<float, float>{0, 0});
    }
    if (locationTag != 0) {
      reads.location = std::pair<float, float>{50, 60};
    }
    return reads;
  };
  auto renderer = std::make_unique<LoomRenderer>(1, std::move(operations));
  makeRoot(*renderer, 100, 100);
  renderer->createNode(2, "RCTScrollView", sizedProps(80));
  renderer->createNode(4, "RCTView", sizedProps(70));
  renderer->createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 20.0)("height", 20.0)("marginLeft", 30.0)(
          "marginTop", 25.0));
  renderer->setChildren(4, {3});
  renderer->setChildren(2, {4});
  renderer->completeRoot(1, {2});
  return renderer;
}
} // namespace

TEST(LoomRendererTest, MetricsReadEveryAncestorScrollOffsetInOneBatch) {
  LiveReadCounts counts;
  auto renderer = makeLiveReadRenderer(counts);

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer->metricsRelativeTo(3, 0, metrics, false, true));
  // The same answer as reading each ancestor on its own...
  EXPECT_FLOAT_EQ(metrics.x, 23);
  EXPECT_FLOAT_EQ(metrics.y, 16);
  // ...but every ancestor (4, 2 and the root) is read in a single call.
  EXPECT_EQ(counts.batches, 1);
  EXPECT_EQ(counts.singleScrolls, 0);
  EXPECT_EQ(counts.lastScrollTags.size(), 3u);
  EXPECT_EQ(counts.lastLocationTag, 0);
}

TEST(LoomRendererTest, LiveReadScopeAnswersEveryMetricFromOneRead) {
  LiveReadCounts counts;
  auto renderer = makeLiveReadRenderer(counts);

  {
    LoomRenderer::LiveReadScope scope(*renderer, 3, true);
    EXPECT_EQ(counts.batches, 1);
    EXPECT_EQ(counts.lastLocationTag, 3);

    // What `measure` computes for a view: its size relative to the root, its
    // origin relative to its parent, and its live location in the surface.
    LoomRenderer::Metrics fromRoot;
    LoomRenderer::Metrics fromParent;
    ASSERT_TRUE(renderer->metricsRelativeTo(3, 0, fromRoot));
    ASSERT_TRUE(renderer->metricsRelativeTo(3, 4, fromParent));
    ASSERT_TRUE(renderer->metricsRelativeTo(3, 0, fromRoot, false, true));
    EXPECT_FLOAT_EQ(fromRoot.x, 23);
    const auto location = renderer->viewLocationInSurface(3);
    ASSERT_TRUE(location.has_value());
    EXPECT_FLOAT_EQ(location->first, 50);
    EXPECT_FLOAT_EQ(location->second, 60);

    // Nothing above went back to the host.
    EXPECT_EQ(counts.batches, 1);
    EXPECT_EQ(counts.singleScrolls, 0);
    EXPECT_EQ(counts.singleLocations, 0);
  }

  // Outside the scope every read is live again.
  const auto before = counts.batches;
  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer->metricsRelativeTo(3, 0, metrics, false, true));
  EXPECT_EQ(counts.batches, before + 1);
  (void)renderer->viewLocationInSurface(3);
  EXPECT_EQ(counts.singleLocations, 1);
}

TEST(LoomRendererTest, ScrollContentBoundsUseLaidOutContentChild) {
  Rect reportedBounds{};
  int scrollBoundsUpdates = 0;
  auto operations = testOperations();
  operations.updateScrollContentBounds =
      [&reportedBounds, &scrollBoundsUpdates](
          SurfaceId, Tag tag, const LoomProps&, const Rect& bounds) {
        ASSERT_EQ(tag, 2);
        reportedBounds = bounds;
        ++scrollBoundsUpdates;
      };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 100, 100);
  renderer.createNode(2, "RCTScrollView", sizedProps(80));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 80.0)("height", 600.0)(
          "collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_EQ(scrollBoundsUpdates, 1);
  EXPECT_FLOAT_EQ(reportedBounds.origin.x, 0);
  EXPECT_FLOAT_EQ(reportedBounds.origin.y, 0);
  EXPECT_FLOAT_EQ(reportedBounds.size.width, 80);
  EXPECT_FLOAT_EQ(reportedBounds.size.height, 600);
}

TEST(LoomRendererTest, ScrollContentBoundsIncludeTheScrollViewPadding) {
  Rect reportedBounds{};
  auto operations = testOperations();
  operations.updateScrollContentBounds =
      [&reportedBounds](SurfaceId, Tag, const LoomProps&, const Rect& bounds) {
        reportedBounds = bounds;
      };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 100, 100);
  auto scrollProps = sizedProps(80);
  scrollProps["paddingHorizontal"] = 16.0;
  renderer.createNode(2, "RCTScrollView", scrollProps);
  renderer.createNode(
      3, "RCTView", folly::dynamic::object("height", 48.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_FLOAT_EQ(reportedBounds.origin.x, 0);
  EXPECT_FLOAT_EQ(reportedBounds.size.width, 64);
}

TEST(LoomRendererTest, HorizontalScrollViewKeepsItsHostName) {
  std::string createdName;
  Rect reportedBounds{};
  int scrollBoundsUpdates = 0;
  auto operations = testOperations();
  operations.applyBatch = [&createdName](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* create = std::get_if<DirectCreateOperation>(&operation)) {
        if (create->tag == 2) {
          createdName = create->componentName;
        }
      }
    }
  };
  operations.updateScrollContentBounds =
      [&reportedBounds, &scrollBoundsUpdates](
          SurfaceId, Tag tag, const LoomProps&, const Rect& bounds) {
        ASSERT_EQ(tag, 2);
        reportedBounds = bounds;
        ++scrollBoundsUpdates;
      };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 100, 100);
  renderer.createNode(2, "AndroidHorizontalScrollView", sizedProps(80));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 600.0)("height", 80.0)(
          "collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  // The JS component name is already the Android horizontal manager's name; the core must not
  // translate it to the vertical one.
  EXPECT_EQ(createdName, "AndroidHorizontalScrollView");
  EXPECT_EQ(scrollBoundsUpdates, 1);
  EXPECT_FLOAT_EQ(reportedBounds.size.width, 600);
  EXPECT_FLOAT_EQ(reportedBounds.size.height, 80);
}

TEST(LoomRendererTest, CollapsableChildrenFalseKeepsChildViews) {
  std::vector<Tag> created;
  std::vector<Tag> deleted;
  auto operations = testOperations();
  operations.applyBatch = [&created, &deleted](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* create = std::get_if<DirectCreateOperation>(&operation)) {
        created.push_back(create->tag);
      } else if (const auto* remove = std::get_if<DirectDeleteOperation>(&operation)) {
        deleted.push_back(remove->tag);
      }
    }
  };
  const auto parentProps = [](bool collapsableChildren) {
    return folly::dynamic::object("width", 100.0)("height", 100.0)(
        "collapsable", false)("collapsableChildren", collapsableChildren);
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", parentProps(false));
  renderer.createNode(
      3, "RCTView", folly::dynamic::object("width", 10.0)("height", 10.0));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  // `collapsableChildren={false}`: the layout-only child still needs a view.
  EXPECT_NE(std::find(created.begin(), created.end(), 3), created.end());

  created.clear();
  deleted.clear();
  renderer.cloneNodeWithNewProps(2, parentProps(true));
  renderer.completeRoot(1, {2});
  // Flattened now: its view is retired.
  EXPECT_NE(std::find(deleted.begin(), deleted.end(), 3), deleted.end());

  created.clear();
  renderer.cloneNodeWithNewProps(2, parentProps(false));
  renderer.completeRoot(1, {2});
  EXPECT_NE(std::find(created.begin(), created.end(), 3), created.end());
}

TEST(LoomRendererTest, GapStylesReachYogaLayout) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer, 100, 40);
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 100.0)("height", 40.0)(
          "flexDirection", "row")("gap", 5.0));
  renderer.createNode(3, "RCTView", sizedProps(10));
  renderer.createNode(4, "RCTView", sizedProps(10));
  renderer.setChildren(2, {3, 4});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(4, 2, metrics));
  EXPECT_FLOAT_EQ(metrics.x, 15);
}

TEST(LoomRendererTest, HitTestingDoesNotTargetAnAncestorOutsideItsBounds) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer, 100, 100);
  renderer.createNode(2, "RCTView", sizedProps(20));
  renderer.completeRoot(1, {2});

  EXPECT_EQ(renderer.findNodeAtPoint(1, 10, 10), 2);
  EXPECT_EQ(renderer.findNodeAtPoint(1, 150, 10), 0);
}

TEST(LoomRendererTest, BoxOnlyDoesNotCaptureOutsideItsBounds) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer, 100, 100);
  renderer.createNode(
      2,
      "RCTView",
      folly::dynamic::object("width", 20.0)("height", 20.0)(
          "pointerEvents", "box-only"));
  renderer.createNode(3, "RCTView", sizedProps(10));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  EXPECT_EQ(renderer.findNodeAtPoint(1, 10, 10), 2);
  EXPECT_EQ(renderer.findNodeAtPoint(1, 50, 10), 0);
}

TEST(LoomRendererTest, WideChildReorderEmitsOrderedMoves) {
  std::vector<folly::dynamic> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](
                              SurfaceId, LoomMountBatch batch) {
    batches.push_back(encodeForTest(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  for (Tag tag = 3; tag <= 6; ++tag) {
    renderer.createNode(tag, "RCTView", sizedProps(10));
  }
  renderer.setChildren(2, {3, 4, 5, 6});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(batches.size(), 1);

  batches.clear();
  renderer.setChildren(2, {5, 6, 3, 4});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(batches.size(), 1);
  const std::vector<std::tuple<int, int, int, int>> expected{
      {3, 2, 4, 1}, {3, 2, 3, 0}, {2, 2, 3, 2}, {2, 2, 4, 3}};
  EXPECT_EQ(structureOperations(batches.back()), expected);

  batches.clear();
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(batches.empty());
}

TEST(LoomRendererTest, WorkerPreparesTextAndLayoutAndAppliesViewsOnUI) {
  const auto ui = std::this_thread::get_id();
  LoomWorker worker([] { return true; });
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch =
      worker.defer(LoomFunction<void(SurfaceId, LoomMountBatch)>(
          [&](SurfaceId, LoomMountBatch batch) {
            EXPECT_EQ(std::this_thread::get_id(), ui);
            batches.push_back(std::move(batch));
          }));
  operations.measureText = [ui](
                               SurfaceId,
                               const AttributedString&,
                               const ParagraphAttributes&,
                               const Size&,
                               const Size&) {
    EXPECT_NE(std::this_thread::get_id(), ui);
    return LoomRenderer::TextMeasurement{
        .width = 50, .height = 20, .valid = true};
  };
  LoomRenderer renderer(1, std::move(operations));
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [&] {
    makeRoot(renderer);
    renderer.createNode(2, "RCTText", folly::dynamic::object());
    renderer.createRawTextNode(3, "worker text");
    renderer.setChildren(2, {3});
    renderer.completeRoot(1, {2});
  };
  worker.submit(std::move(job));
  worker.synchronize();
  ASSERT_EQ(batches.size(), 1);
  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(2, 1, metrics));
  EXPECT_FLOAT_EQ(metrics.height, 20);
}

TEST(
    LoomRendererTest,
    WorkerNativePropsDeltaSurvivesFollowingReactCommitAndSyncBorrow) {
  LoomWorker worker([] { return true; });
  std::vector<folly::dynamic> batches;
  auto operations = testOperations();
  operations.applyBatch =
      worker.defer(LoomFunction<void(SurfaceId, LoomMountBatch)>(
          [&](SurfaceId, LoomMountBatch batch) {
            batches.push_back(encodeForTest(batch));
          }));
  LoomRenderer renderer(1, std::move(operations));
  auto submit = [&](LoomFunction<void()> compute, bool sync = false) {
    auto job = std::make_unique<LoomWorker::Job>();
    job->compute = std::move(compute);
    job->synchronous = sync;
    worker.submit(std::move(job));
  };
  submit([&] {
    makeRoot(renderer);
    renderer.createNode(2, "RCTView", sizedProps(100));
    renderer.completeRoot(1, {2});
  });
  submit([&] {
    renderer.setNativeProps(
        2, folly::dynamic::object("width", 75)("opacity", 0.5));
  });
  submit(
      [&] {
        renderer.cloneNodeWithNewProps(
            2, folly::dynamic::object("backgroundColor", 123));
        renderer.completeRoot(1, {2});
      },
      true);
  worker.synchronize();
  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(2, 1, metrics));
  EXPECT_FLOAT_EQ(metrics.width, 75);
  EXPECT_EQ(renderer.numericProp(2, "opacity"), 0.5);
  EXPECT_EQ(batches.size(), 3);
}

/**
 * Drives the binding's reconciler directly. It is the same code both production
 * paths run - the worker reconciler and the synchronous one differ only in who
 * calls it and whether it compacts - so these tests cover the real commit path
 * rather than the draft API the older tests exercise.
 */
struct LoomBindingTestAccess {
  using Binding = LoomBinding;
  using Draft = Binding::DraftNode;
  using Token = Binding::SurfaceToken;

  static std::shared_ptr<Token> token(SurfaceId surfaceId, uint64_t generation) {
    auto token = std::make_shared<Token>();
    token->surfaceId = surfaceId;
    token->generation = generation;
    return token;
  }

  /** Mirrors the host `createNode` draft exactly. */
  static std::shared_ptr<Draft> draft(
      SurfaceId surfaceId,
      uint64_t generation,
      uint64_t identity,
      Tag tag,
      std::string componentName,
      folly::dynamic props) {
    auto node = std::make_shared<Draft>();
    node->surfaceId = surfaceId;
    node->surfaceGeneration = generation;
    node->identity = identity;
    node->tag = tag;
    node->componentName = std::make_shared<const std::string>(std::move(componentName));
    node->initialProps = LoomProps::hoisted(props);
    node->hasInitialProps = true;
    node->roles = LoomPlatformTraits::current().components.classify(
        *node->componentName);
    return node;
  }

  /** The token the binding already holds for a surface, or a fresh one. */
  static std::shared_ptr<Token> tokenFor(
      Binding& binding,
      SurfaceId surfaceId) {
    return binding.tokenFor(surfaceId);
  }

  static std::shared_ptr<Binding::NodeRef> nodeRef(
      SurfaceId surfaceId,
      Tag tag,
      std::shared_ptr<Token> token,
      std::shared_ptr<Draft> draft) {
    return std::make_shared<Binding::NodeRef>(
        surfaceId, tag, std::move(token), std::move(draft));
  }

  /** The host's clone step (`cloneNode*`, and `appendChild` on a published parent). */
  static std::shared_ptr<Draft> clone(
      Binding& binding,
      const std::shared_ptr<Binding::NodeRef>& source,
      bool replaceChildren = false) {
    return binding.cloneDraft(source, replaceChildren);
  }

  /** Drives the publication path, which the host API normally reaches. */
  static void publish(
      Binding& binding,
      SurfaceId surfaceId,
      const std::vector<std::shared_ptr<Binding::NodeRef>>& children,
      bool forceSync = false) {
    binding.publishWorkerCommit(surfaceId, children, forceSync);
  }

  static size_t submittedIdentityCount(
      const Binding& binding,
      SurfaceId surface = 1) {
    const auto found = binding.submittedIdentities_.find(surface);
    return found == binding.submittedIdentities_.end() ? 0
                                                      : found->second.size();
  }

  static uint64_t submittedIdentity(
      const Binding& binding,
      Tag tag,
      SurfaceId surface = 1) {
    const auto found = binding.submittedIdentities_.find(surface);
    if (found == binding.submittedIdentities_.end())
      return 0;
    const auto entry = found->second.find(tag);
    return entry == found->second.end() ? 0 : entry->second;
  }

  /** Drops a submitted entry, to observe whether a later walk re-inserts it. */
  static void clearSubmittedIdentity(
      Binding& binding,
      Tag tag,
      SurfaceId surface = 1) {
    if (auto found = binding.submittedIdentities_.find(surface);
        found != binding.submittedIdentities_.end())
      found->second.erase(tag);
  }

  static size_t mountedCount(const Binding& binding) {
    return binding.mounted_.size();
  }

  static uint64_t mountedIdentity(const Binding& binding, Tag tag) {
    const auto found = binding.mounted_.find(tag);
    return found == binding.mounted_.end() ? 0 : found->second.identity;
  }

  static std::shared_ptr<Token> mountedToken(const Binding& binding, Tag tag) {
    const auto found = binding.mounted_.find(tag);
    return found == binding.mounted_.end() ? nullptr : found->second.token;
  }

  /** Drives the reconcile the commit result normally performs on UI. */
  static void applyPublishedIdentities(
      Binding& binding,
      std::shared_ptr<Token> token,
      const TagMap<uint64_t>& identities,
      const std::vector<std::shared_ptr<Draft>>& committedDrafts = {}) {
    binding.applyPublishedIdentities(token, identities, committedDrafts);
  }

  /** Appends a pending props patch, as `cloneNodeWithNewProps` does. */
  static void patch(const std::shared_ptr<Draft>& node, folly::dynamic props) {
    auto next = std::make_shared<Binding::PropsPatch>();
    next->previous = node->propsTail;
    next->props = LoomProps::hoisted(props);
    node->propsTail = std::move(next);
  }

  static Binding::CommitSelection select(
      LoomRenderer& renderer,
      SurfaceId surfaceId,
      const Token& token,
      const std::vector<std::shared_ptr<Draft>>& roots) {
    return Binding::selectCommitDrafts(renderer, surfaceId, token, roots);
  }

  static void reconcile(
      LoomRenderer& renderer,
      SurfaceId surfaceId,
      const Binding::CommitSelection& selection,
      bool compact) {
    // No library listens in these tests: a private API instance receives the commit notifications.
    static loom::internal::Instance api;
    Binding::reconcileSelectedDrafts(renderer, surfaceId, selection, compact, api);
  }
};

/**
 * P1 evidence, not an assertion. A steady-state commit usually changes one prop,
 * and the complaint is that its *fixed* per-commit cost is O(tree). This measures
 * that fixed cost in isolation: the tree is committed unchanged, so every pass
 * (`prepare`, emission, child order, overflow, layout) has nothing to emit and
 * only its traversal and per-node guards are paid. It prints rather than asserts
 * because a wall-clock bound in a unit suite is flaky by construction; the number
 * is what tells us which per-node work is worth removing, and it is compared
 * across builds rather than against a threshold.
 */
TEST(LoomRendererTest, SteadyStateCommitCostProbe) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 1000, 1000);

  constexpr Tag kGroups = 20;
  constexpr Tag kLeavesPerGroup = 20;
  std::vector<Tag> groups;
  groups.reserve(kGroups);
  Tag nextTag = 2;
  for (Tag group = 0; group < kGroups; ++group) {
    const auto groupTag = nextTag++;
    renderer.createNode(groupTag, "RCTView", sizedProps(100));
    std::vector<Tag> leaves;
    leaves.reserve(kLeavesPerGroup);
    for (Tag leaf = 0; leaf < kLeavesPerGroup; ++leaf) {
      const auto leafTag = nextTag++;
      renderer.createNode(leafTag, "RCTView", sizedProps(10));
      leaves.push_back(leafTag);
    }
    renderer.setChildren(groupTag, leaves);
    groups.push_back(groupTag);
  }

  // Warm commit: creates every host view and lays the tree out once.
  renderer.completeRoot(1, groups);
  ASSERT_FALSE(renderer.hasFailed());

  // Report the fastest iteration, not the average: the minimum is the sample
  // least disturbed by scheduler and thermal noise, and across invocations it is
  // the stable statistic. The mean is printed too, because a change that helps
  // the minimum but not the mean is not a real win.
  constexpr int kIterations = 500;
  batch = folly::dynamic::array();
  long long bestMicros = std::numeric_limits<long long>::max();
  long long totalMicros = 0;
  for (int iteration = 0; iteration < kIterations; ++iteration) {
    const auto start = std::chrono::steady_clock::now();
    renderer.completeRoot(1, groups);
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    bestMicros = std::min(bestMicros, elapsed);
    totalMicros += elapsed;
  }

  // An unchanged tree must emit nothing, so the measurement really is fixed cost
  // and not the cost of one prop's operations.
  EXPECT_TRUE(layoutOperations(batch).empty());
  EXPECT_TRUE(structureOperations(batch).empty());

  const auto nodeCount = static_cast<size_t>(nextTag - 1);
  printf(
      "[probe] steady-state commit, %zu nodes: min=%lld us mean=%lld us\n",
      nodeCount,
      bestMicros,
      totalMicros / kIterations);
}

/**
 * The same P1 measurement on a shape the wide probe is blind to.
 *
 * `emitLayout` walks from a node's tree parent up to its *layout* parent
 * (`LoomRenderer.cpp`, the `while (ancestorTag != parent.tag)` loop), and
 * that loop only iterates when the two differ - which is exactly a chain of
 * flattened (layout-only) or virtual nodes. The wide probe sets
 * `collapsable: false` on every node, so its walk never iterates and its number
 * says nothing about this cost. Here every node sits under a chain of collapsable
 * Views, which is the production default, so the review's "O(n*depth)" claim is
 * measurable: per node the walk is proportional to its distance from its layout
 * parent.
 */
TEST(LoomRendererTest, SteadyStateCommitCostProbeNestedLayoutOnlyChains) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 1000, 2000);

  constexpr Tag kChains = 20;
  constexpr int kDepth = 19;
  std::vector<Tag> chainRoots;
  chainRoots.reserve(kChains);
  Tag nextTag = 2;
  for (Tag chain = 0; chain < kChains; ++chain) {
    std::vector<Tag> chainTags;
    chainTags.reserve(kDepth);
    for (int depth = 0; depth < kDepth; ++depth) {
      chainTags.push_back(nextTag++);
    }
    for (const Tag tag : chainTags) {
      // No `collapsable: false`, and only style props, so these are layout-only
      // and the host never sees them. That is the production default.
      renderer.createNode(
          tag,
          "RCTView",
          folly::dynamic::object("width", 100.0)("height", 20.0));
    }
    for (size_t index = 1; index < chainTags.size(); ++index) {
      renderer.setChildren(chainTags[index - 1], {chainTags[index]});
    }
    // One materialized leaf so each chain ends in something the host mounts.
    const auto leafTag = nextTag++;
    renderer.createNode(leafTag, "RCTView", sizedProps(10));
    renderer.setChildren(chainTags.back(), {leafTag});
    chainRoots.push_back(chainTags.front());
  }

  renderer.completeRoot(1, chainRoots);
  ASSERT_FALSE(renderer.hasFailed());

  constexpr int kIterations = 500;
  batch = folly::dynamic::array();
  long long bestMicros = std::numeric_limits<long long>::max();
  long long totalMicros = 0;
  for (int iteration = 0; iteration < kIterations; ++iteration) {
    const auto start = std::chrono::steady_clock::now();
    renderer.completeRoot(1, chainRoots);
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    bestMicros = std::min(bestMicros, elapsed);
    totalMicros += elapsed;
  }

  EXPECT_TRUE(layoutOperations(batch).empty());

  const auto nodeCount = static_cast<size_t>(nextTag - 1);
  printf(
      "[probe] steady-state commit, %zu nodes in %d-deep layout-only chains: "
      "min=%lld us mean=%lld us\n",
      nodeCount,
      kDepth,
      bestMicros,
      totalMicros / kIterations);
}

/**
 * Covers the publication path, which the host API normally reaches and the rest
 * of the suite therefore never touches: `freeze`, its stamp dedup, and the
 * submitted bookkeeping it feeds. It needs a real `UIManager` because the
 * binding reads its host from the UIManager's context container, and a host
 * that returns a UI executor.
 */
class LoomRendererPublishTest : public ::testing::Test {
 protected:
  void SetUp() override {
    contextContainer_ = std::make_shared<ContextContainer>();
    LoomHost::registerIn(*contextContainer_, std::make_shared<TestLoomHost>());
    ComponentDescriptorProviderRegistry providerRegistry{};
    auto registry = providerRegistry.createComponentDescriptorRegistry(
        ComponentDescriptorParameters{
            .eventDispatcher = EventDispatcher::Shared{},
            .contextContainer = contextContainer_,
            .flavor = nullptr});
    providerRegistry.add(
        concreteComponentDescriptorProvider<RootComponentDescriptor>());
    providerRegistry.add(
        concreteComponentDescriptorProvider<ViewComponentDescriptor>());

    RuntimeExecutor runtimeExecutor =
        [](LoomFunction<void(jsi::Runtime&)>&&) {};
    auto manager =
        std::make_shared<UIManager>(runtimeExecutor, contextContainer_);
    manager->setComponentDescriptorRegistry(std::move(registry));
    manager->setDelegate(&delegate_);
    uiManager_ = std::move(manager);
    binding_ = std::make_shared<LoomBinding>(uiManager_);
  }

  void TearDown() override {
    binding_.reset();
    uiManager_->setDelegate(nullptr);
  }

  std::shared_ptr<ContextContainer> contextContainer_;
  std::shared_ptr<UIManager> uiManager_;
  std::shared_ptr<LoomBinding> binding_;
  TestUIManagerDelegate delegate_;
};

TEST_F(LoomRendererPublishTest, TheSchedulerCanCreateTheBindingEarlyAndInstallTakesIt) {
  // A manager of its own, so the fixture's live binding is not the one found.
  RuntimeExecutor runtimeExecutor = [](LoomFunction<void(jsi::Runtime&)>&&) {};
  auto manager = std::make_shared<UIManager>(runtimeExecutor, contextContainer_);
  auto early = LoomBinding::createEarly(manager);
  ASSERT_NE(early, nullptr);
  // Idempotent for the same manager, and keyed by it: another manager gets its own.
  EXPECT_EQ(LoomBinding::createEarly(manager), early);
  auto other = std::make_shared<UIManager>(runtimeExecutor, contextContainer_);
  const auto other2 = LoomBinding::createEarly(other);
  EXPECT_NE(other2, early);
  // The JS install takes the early binding exactly once.
  EXPECT_EQ(LoomBinding::takeEarly(manager), early);
  EXPECT_EQ(LoomBinding::takeEarly(manager), nullptr);
  EXPECT_EQ(LoomBinding::takeEarly(other), other2);
  EXPECT_EQ(LoomBinding::takeEarly(other), nullptr);
}

TEST_F(LoomRendererPublishTest, PublicationRecordsIdentitiesForEveryDraft) {
  const auto token = LoomBindingTestAccess::tokenFor(*binding_, 1);
  auto root = LoomBindingTestAccess::draft(
      1, token->generation, 11, 2, "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0));
  auto child = LoomBindingTestAccess::draft(
      1, token->generation, 12, 3, "RCTView",
      folly::dynamic::object("width", 5.0)("height", 5.0));
  root->children->push_back(child);

  LoomBindingTestAccess::publish(
      *binding_,
      1,
      {LoomBindingTestAccess::nodeRef(1, 2, token, root)});

  // Both drafts were frozen into the commit. (Their submitted entries are
  // dropped again once the commit is mounted, so the drafts are what to check.)
  EXPECT_TRUE(root->published);
  EXPECT_TRUE(child->published);
}

TEST_F(LoomRendererPublishTest, RepublishingAnUnchangedGraphSkipsTheFreezeWalk) {
  using Access = LoomBindingTestAccess;
  const auto token = Access::tokenFor(*binding_, 1);
  auto root = Access::draft(
      1, token->generation, 10, 1, "Root", folly::dynamic::object());
  auto child = Access::draft(
      1,
      token->generation,
      11,
      2,
      "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0));
  root->children = std::make_shared<std::vector<std::shared_ptr<Access::Draft>>>(
      std::vector<std::shared_ptr<Access::Draft>>{child});
  const auto ref = [&] { return Access::nodeRef(1, 1, token, root); };

  Access::publish(*binding_, 1, {ref()});
  EXPECT_EQ(Access::submittedIdentity(*binding_, 2), 11u);

  // Prove the second publish skipped the unchanged subtree rather than walking it
  // again: an entry removed by hand can only stay removed if nothing re-inserted
  // it. Freeze re-walking the whole graph on every commit is the cost this
  // removes, so a regression here is exactly that cost coming back.
  Access::clearSubmittedIdentity(*binding_, 2);
  Access::publish(*binding_, 1, {ref()});
  EXPECT_EQ(Access::submittedIdentity(*binding_, 2), 0u)
      << "an unchanged subtree must be skipped, not re-walked";
}

TEST_F(LoomRendererPublishTest, ACloneOfAPublishedVersionIsPublishedAgain) {
  using Access = LoomBindingTestAccess;
  const auto token = Access::tokenFor(*binding_, 1);
  auto root = Access::draft(
      1, token->generation, 10, 1, "Root", folly::dynamic::object());
  auto child = Access::draft(
      1,
      token->generation,
      11,
      2,
      "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0));
  root->children = std::make_shared<std::vector<std::shared_ptr<Access::Draft>>>(
      std::vector<std::shared_ptr<Access::Draft>>{child});
  Access::publish(*binding_, 1, {Access::nodeRef(1, 1, token, root)});
  Access::applyPublishedIdentities(
      *binding_, token, {{1, 10u}, {2, 11u}}, {root, child});
  ASSERT_TRUE(root->published);
  ASSERT_TRUE(root->workerCommitted);

  // React's next render clones the committed root with a new child list. The
  // clone is a new version: if it inherited the source's publication state,
  // freeze would skip it as unchanged and selection would read its children
  // back from the live tree, so the new child would never be mounted and every
  // commit after the first would be a no-op.
  auto next = Access::clone(*binding_, Access::nodeRef(1, 1, token, root), true);
  EXPECT_FALSE(next->published);
  EXPECT_FALSE(next->workerCommitted);
  auto added = Access::draft(
      1,
      token->generation,
      12,
      3,
      "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0));
  next->children->push_back(child);
  next->children->push_back(added);
  Access::publish(*binding_, 1, {Access::nodeRef(1, 1, token, next)});

  EXPECT_TRUE(next->published);
  EXPECT_TRUE(added->published)
      << "the clone's new child must be frozen into the commit";
}

TEST_F(LoomRendererPublishTest, TextEffectsScanIsCachedPerDraftVersion) {
  using Access = LoomBindingTestAccess;
  const auto token = Access::tokenFor(*binding_, 1);
  auto root = Access::draft(
      1,
      token->generation,
      11,
      2,
      "RCTView",
      folly::dynamic::object("textEffects", folly::dynamic::object())(
          "width", 10.0));
  Access::publish(*binding_, 1, {Access::nodeRef(1, 2, token, root)});

  // The scan is a full recursive walk of the props, and the worker path never
  // drops `initialProps` (it does not compact), so without the cache this walk
  // repeats for every unchanged node on every commit. A published version is
  // immutable, so the answer is computed once and reused; this pins that it is
  // computed and correct, which is the failure mode that would silently make
  // every commit rescan.
  EXPECT_TRUE(root->initialPropsTextScanned);
  EXPECT_TRUE(root->initialPropsHasTextEffects);
}

TEST_F(LoomRendererPublishTest, ApplyMarksThePublishedVersionsCommitted) {
  using Access = LoomBindingTestAccess;
  const auto token = Access::tokenFor(*binding_, 1);
  auto root = Access::draft(
      1, token->generation, 10, 1, "Root", folly::dynamic::object());
  auto child = Access::draft(
      1,
      token->generation,
      11,
      2,
      "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0));

  EXPECT_FALSE(root->workerCommitted);
  EXPECT_FALSE(child->workerCommitted);

  // This is the callback the commit result runs once the batch has landed, so the
  // live renderer is known to hold these versions. Deliberately *not* set while
  // freezing: a publish can be in flight with the live tree still on an older
  // revision, and treating that as committed would let a later reconcile skip a
  // subtree the renderer has not actually reached.
  Access::applyPublishedIdentities(
      *binding_, token, {{1, 10u}, {2, 11u}}, {root, child});

  EXPECT_TRUE(root->workerCommitted);
  EXPECT_TRUE(child->workerCommitted);
}

TEST_F(LoomRendererPublishTest, MountedBookkeepingReconcilesAsADelta) {
  using Access = LoomBindingTestAccess;
  const auto surfaceOne = Access::token(1, 7);
  const auto surfaceTwo = Access::token(2, 7);

  Access::applyPublishedIdentities(*binding_, surfaceOne, {{2, 11u}, {3, 12u}});
  Access::applyPublishedIdentities(*binding_, surfaceTwo, {{9, 90u}});
  EXPECT_EQ(Access::mountedCount(*binding_), 3);

  // A later commit on surface 1 that keeps 2 and drops 3. This reconcile is the
  // only thing that discovers removals, so absence has to erase.
  Access::applyPublishedIdentities(*binding_, surfaceOne, {{2, 11u}, {4, 14u}});
  EXPECT_EQ(Access::mountedIdentity(*binding_, 3), 0u);
  EXPECT_EQ(Access::mountedIdentity(*binding_, 2), 11u);
  EXPECT_EQ(Access::mountedIdentity(*binding_, 4), 14u);
  EXPECT_EQ(Access::mountedIdentity(*binding_, 9), 90u)
      << "another surface's entries must be left alone";

  // The same tag under a new token must be re-pointed even though its identity
  // is unchanged, so the "already agrees" shortcut cannot ignore the token.
  const auto replacement = Access::token(1, 8);
  Access::applyPublishedIdentities(*binding_, replacement, {{2, 11u}});
  EXPECT_EQ(Access::mountedToken(*binding_, 2), replacement);
  EXPECT_EQ(Access::mountedIdentity(*binding_, 4), 0u);
  EXPECT_EQ(Access::mountedCount(*binding_), 2);

  // Idempotent: a synchronous commit publishes on the worker and is then
  // reported on UI, so one commit runs this twice.
  Access::applyPublishedIdentities(*binding_, replacement, {{2, 11u}});
  EXPECT_EQ(Access::mountedCount(*binding_), 2);
  EXPECT_EQ(Access::mountedIdentity(*binding_, 2), 11u);
}

TEST_F(LoomRendererPublishTest, FreezeVisitsASharedDraftOnlyOnce) {
  // The stamp replaces a visited set, so a version reachable from two parents
  // must be processed once. A repeated tag would corrupt the identity map.
  const auto token = LoomBindingTestAccess::tokenFor(*binding_, 1);
  auto shared = LoomBindingTestAccess::draft(
      1, token->generation, 21, 4, "RCTView",
      folly::dynamic::object("width", 7.0)("height", 7.0));
  auto first = LoomBindingTestAccess::draft(
      1, token->generation, 22, 2, "RCTView", folly::dynamic::object());
  auto second = LoomBindingTestAccess::draft(
      1, token->generation, 23, 3, "RCTView", folly::dynamic::object());
  first->children->push_back(shared);
  second->children->push_back(shared);

  LoomBindingTestAccess::publish(
      *binding_,
      1,
      {LoomBindingTestAccess::nodeRef(1, 2, token, first),
       LoomBindingTestAccess::nodeRef(1, 3, token, second)});

  EXPECT_EQ(
      LoomBindingTestAccess::submittedIdentity(*binding_, 4), 21u);
}


TEST(LoomRendererTest, CommittedSubtreeIsNotReselected) {
  using Access = LoomBindingTestAccess;
  auto operations = testOperations();
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);

  const auto token = Access::token(1, 7);
  auto parent = Access::draft(
      1, 7, 11, 2, "RCTView",
      folly::dynamic::object("width", 50.0)("height", 20.0)("collapsable", false));
  auto child = Access::draft(
      1, 7, 12, 3, "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0)("collapsable", false));
  parent->children->push_back(child);

  // First commit: nothing is committed yet, so the whole graph is selected and
  // then applied.
  auto first = Access::select(renderer, 1, *token, {parent});
  ASSERT_EQ(first.selected.size(), 2u);
  Access::reconcile(renderer, 1, first, false);

  // What an applied commit leaves behind: both versions committed, with the live
  // renderer holding them. The worker path never compacts, so its drafts keep
  // their children, and the flag is what says the subtree needs no second look.
  parent->workerCommitted = true;
  child->workerCommitted = true;

  auto second = Access::select(renderer, 1, *token, {parent});
  EXPECT_EQ(second.selected.size(), 1u)
      << "a committed, unchanged subtree must not be walked again";
}

TEST(LoomRendererTest, ReconcilerCreatesSelectsAndAppliesDrafts) {
  // The merged reconciler, driven end to end: selection, creation, patch-free
  // first commit and the root commit, all against a live renderer.
  auto operations = testOperations();
  std::vector<LoomMountBatch> batches;
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch batch) {
    batches.push_back(std::move(batch));
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);

  const auto token = LoomBindingTestAccess::token(1, 7);
  auto parent = LoomBindingTestAccess::draft(
      1, 7, 11, 2, "RCTView",
      folly::dynamic::object("width", 50.0)("height", 20.0)("collapsable", false));
  auto child = LoomBindingTestAccess::draft(
      1, 7, 12, 3, "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0)(
          "collapsable", false));
  parent->children->push_back(child);

  auto selection = LoomBindingTestAccess::select(
      renderer, 1, *token, {parent});
  ASSERT_EQ(selection.selected.size(), 2u);
  EXPECT_EQ(selection.rootChildren, (std::vector<Tag>{2}));
  EXPECT_EQ(selection.rootTag, 1u);
  // The root plus both drafts carry an identity for removed-edge capture.
  EXPECT_EQ(selection.selectedIdentities.size(), 3u);

  LoomBindingTestAccess::reconcile(renderer, 1, selection, false);

  EXPECT_TRUE(renderer.exists(2));
  EXPECT_TRUE(renderer.exists(3));
  EXPECT_EQ(renderer.identityOf(2), 11u);
  EXPECT_EQ(renderer.identityOf(3), 12u);
  EXPECT_EQ(renderer.childrenOf(2), (std::vector<Tag>{3}));
  EXPECT_EQ(renderer.childrenOf(1), (std::vector<Tag>{2}));
  ASSERT_FALSE(batches.empty());
}

TEST(LoomRendererTest, ReconcilerCompactsOnlyWhenAsked) {
  // `compact` is the one real difference between the two production paths: the
  // synchronous path owns the renderer and drops the applied history, the worker
  // path leaves the drafts to the host. Both must apply the patch first.
  const auto runCommit = [](bool compact) {
    LoomRenderer renderer(1, testOperations());
    makeRoot(renderer);
    const auto token = LoomBindingTestAccess::token(1, 7);
    auto node = LoomBindingTestAccess::draft(
        1, 7, 21, 2, "RCTView",
        folly::dynamic::object("width", 40.0)("height", 10.0)(
            "collapsable", false));
    // A pending patch is what the two modes disagree about: both must apply it,
    // only the compacting path may then drop it.
    LoomBindingTestAccess::patch(
        node, folly::dynamic::object("backgroundColor", "red"));
    auto selection = LoomBindingTestAccess::select(
        renderer, 1, *token, {node});
    // Owned here: the compacting path drops the draft's reference to it.
    const auto pending = node->propsTail;
    LoomBindingTestAccess::reconcile(renderer, 1, selection, compact);
    return std::make_tuple(
        renderer.identityOf(2),
        node->propsTail != nullptr,
        pending->applied.load());
  };

  const auto [compactIdentity, compactTail, compactApplied] = runCommit(true);
  EXPECT_EQ(compactIdentity, 21u);
  EXPECT_TRUE(compactApplied) << "the patch must be applied before it is dropped";
  EXPECT_FALSE(compactTail) << "the compacting path must drop the applied history";

  const auto [workerIdentity, workerTail, workerApplied] = runCommit(false);
  EXPECT_EQ(workerIdentity, 21u);
  EXPECT_TRUE(workerApplied) << "the patch must be applied on the worker path too";
  EXPECT_TRUE(workerTail)
      << "the worker path must keep the draft chain for its host";
}

// A size the host measured lives on the node, apart from its props: a React commit that sends the same
// key does not replace it, and an axis it leaves unset still follows the style.
TEST(LoomRendererTest, MeasuredSizeSurvivesPropsThatCarryTheSameKey) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2,
      "View",
      folly::dynamic::object("width", 10)("height", 10)("collapsable", false));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(lastLayoutWidth(batch, 2), 10);

  LoomMeasuredSize measured;
  measured.width = 40;
  batch = {};
  renderer.applyAnimationFrame(
      {}, {{2, LoomRenderer::measuredSizeToPatch(measured)}});
  EXPECT_EQ(lastLayoutWidth(batch, 2), 40);

  // React resends width: the measured axis still wins; the unset axis follows the style.
  batch = {};
  renderer.setNativeProps(
      2, folly::dynamic::object("width", 12)("height", 30));
  EXPECT_EQ(lastLayoutWidth(batch, 2), 40);

  // Clearing hands the axis back to the style.
  batch = {};
  renderer.applyAnimationFrame(
      {}, {{2, LoomRenderer::measuredSizeToPatch(LoomMeasuredSize{})}});
  EXPECT_EQ(lastLayoutWidth(batch, 2), 12);
}

// A new subtree is assembled before it is attached, as Fabric's differ orders it: a node's
// children are inserted into it before it is inserted into its own parent. Native containers
// that attach to the window on insert (react-native-screens' tabs container) rely on this.
TEST(LoomRendererTest, NewSubtreeChildrenAreInsertedBeforeTheirParent) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  for (Tag tag : {2, 3, 4}) {
    renderer.createNode(
        tag,
        "View",
        folly::dynamic::object("width", 50)("height", 50)("collapsable", false));
  }
  renderer.setChildren(2, {3});
  renderer.setChildren(3, {4});
  renderer.completeRoot(1, {2});

  std::vector<std::pair<Tag, Tag>> inserts;
  for (const auto& operation : batch.operations) {
    if (const auto* insert = std::get_if<DirectInsertOperation>(&operation)) {
      inserts.emplace_back(insert->parentTag, insert->tag);
    }
  }
  // root > A(2) > B(3) > C(4): deepest edge first, the root edge last.
  EXPECT_EQ(
      inserts,
      (std::vector<std::pair<Tag, Tag>>{{3, 4}, {2, 3}, {1, 2}}));
}

TEST(LoomRendererTest, NewSubtreeSiblingsKeepTheirOrderInsideTheirParent) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  for (Tag tag : {2, 3, 4, 5}) {
    renderer.createNode(
        tag,
        "View",
        folly::dynamic::object("width", 50)("height", 50)("collapsable", false));
  }
  renderer.setChildren(2, {3, 4});
  renderer.setChildren(3, {5});
  renderer.completeRoot(1, {2});

  struct Edge {
    Tag parent;
    Tag child;
    size_t index;
    bool operator==(const Edge&) const = default;
  };
  std::vector<Edge> inserts;
  for (const auto& operation : batch.operations) {
    if (const auto* insert = std::get_if<DirectInsertOperation>(&operation)) {
      inserts.push_back({insert->parentTag, insert->tag, insert->index});
    }
  }
  auto position = [&](Tag parent, Tag child) {
    for (size_t i = 0; i < inserts.size(); ++i) {
      if (inserts[i].parent == parent && inserts[i].child == child) {
        return static_cast<int>(i);
      }
    }
    return -1;
  };
  // Both children of A carry their own index, and every child edge of A precedes A's own edge.
  ASSERT_NE(position(2, 3), -1);
  ASSERT_NE(position(2, 4), -1);
  ASSERT_NE(position(1, 2), -1);
  ASSERT_NE(position(3, 5), -1);
  EXPECT_EQ(inserts[position(2, 3)].index, 0u);
  EXPECT_EQ(inserts[position(2, 4)].index, 1u);
  EXPECT_LT(position(2, 3), position(1, 2));
  EXPECT_LT(position(2, 4), position(1, 2));
  EXPECT_LT(position(3, 5), position(2, 3));
}

// The animation frame carries a measured size beside other layout keys, in one commit.
TEST(LoomRendererTest, MeasuredSizeRidesTheAnimationFrameWithOtherLayoutKeys) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(
      2, "View", folly::dynamic::object("width", 10)("collapsable", false));
  renderer.createNode(
      3, "View", folly::dynamic::object("width", 10)("collapsable", false));
  renderer.completeRoot(1, {2, 3});

  LoomMeasuredSize measured;
  measured.width = 25;
  auto first = LoomRenderer::measuredSizeToPatch(measured);
  batch = {};
  renderer.applyAnimationFrame(
      {},
      {{2, first},
       {3, LoomProps::hoisted(folly::dynamic::object("width", 33))}});
  EXPECT_EQ(lastLayoutWidth(batch, 2), 25);
  EXPECT_EQ(lastLayoutWidth(batch, 3), 33);
}

// A component's starting size applies at creation, so the first layout is already right.
TEST(LoomRendererTest, InitialMeasuredSizeApplyAtCreation) {
  LoomMountBatch batch;
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  operations.initialMeasuredSize =
      [](Tag, const std::string& name,
         const LoomProps& props) -> std::optional<LoomMeasuredSize> {
    const auto* hint = props.get("hintWidth");
    if (name != "View" || hint == nullptr) {
      return std::nullopt;
    }
    LoomMeasuredSize size;
    size.width = static_cast<float>(hint->asDouble());
    return size;
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "View", folly::dynamic::object("hintWidth", 77)("collapsable", false));
  renderer.createNode(
      3, "View", folly::dynamic::object("width", 5)("collapsable", false));
  renderer.completeRoot(1, {2, 3});
  EXPECT_EQ(lastLayoutWidth(batch, 2), 77);
  EXPECT_EQ(lastLayoutWidth(batch, 3), 5);
}

// Fabric's third mounting class (ViewShadowNode traits, sliceChildShadowNodeViewPairs): a View that
// forms a view but not a stacking context is mounted as an empty leaf, and its children are mounted
// in its host ancestor right after it, so a zIndex inside it orders against the host's other
// children. This is the Expo template's home screen: a white hero section holding a zIndex: 100
// icon container, followed by siblings that must draw below the icon.
namespace {

folly::dynamic hoistBox(float width, float height) {
  return folly::dynamic::object("width", width)("height", height)(
      "collapsable", false);
}

constexpr int64_t kHoistWhite = 0xFFFFFFFF;

struct HoistFrame {
  Tag parent{0};
  float x{0};
  float y{0};
};

std::optional<HoistFrame> lastFrame(const LoomMountBatch& batch, Tag tag) {
  std::optional<HoistFrame> frame;
  for (const auto& operation : batch.operations) {
    if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation);
        layout != nullptr && layout->tag == tag) {
      frame = HoistFrame{layout->parentTag, layout->x, layout->y};
    }
  }
  return frame;
}

std::vector<std::tuple<int, int, int, int>> structureOf(
    const LoomMountBatch& batch) {
  return structureOperations(encodeForTest(batch));
}

bool hasStructure(
    const std::vector<std::tuple<int, int, int, int>>& operations,
    int kind,
    int parent,
    int child) {
  return std::any_of(
      operations.begin(), operations.end(), [&](const auto& operation) {
        return std::get<0>(operation) == kind &&
            std::get<1>(operation) == parent && std::get<2>(operation) == child;
      });
}

// root(1) > A(2) > [hero(3) > [icon(4, zIndex 100) > leaf(5), title(6)], text(7), card(8)].
// The hero sits at (5, 5) in A, with a 2pt border and 10pt padding: its children start at
// (12, 12) inside it, (17, 17) in A.
void buildHeroScreen(
    LoomRenderer& renderer,
    const folly::dynamic& heroExtra = folly::dynamic::object(),
    const folly::dynamic& screenExtra = folly::dynamic::object(),
    bool heroFormsView = true) {
  makeRoot(renderer, 200, 400);
  auto screen = hoistBox(200, 400);
  screen.update(screenExtra);
  renderer.createNode(2, "RCTView", screen);
  folly::dynamic hero = folly::dynamic::object("margin", 5.0)("padding", 10.0);
  if (heroFormsView) {
    hero["borderWidth"] = 2.0;
    hero["backgroundColor"] = kHoistWhite;
  }
  hero.update(heroExtra);
  renderer.createNode(3, "RCTView", hero);
  renderer.createNode(
      4,
      "RCTView",
      folly::dynamic::object("width", 20.0)("height", 20.0)("zIndex", 100.0));
  renderer.createNode(5, "RCTView", hoistBox(20, 20));
  renderer.createNode(6, "RCTView", hoistBox(50, 10));
  renderer.createNode(7, "RCTView", hoistBox(60, 10));
  renderer.createNode(
      8,
      "RCTView",
      folly::dynamic::object("height", 40.0)("backgroundColor", kHoistWhite));
  renderer.setChildren(4, {5});
  renderer.setChildren(3, {4, 6});
  renderer.setChildren(2, {3, 7, 8});
  renderer.completeRoot(1, {2});
}

LoomRenderer::NativeOperations capturingOperations(LoomMountBatch& batch) {
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = std::move(next);
  };
  return operations;
}

} // namespace

TEST(LoomRendererTest, NonStackingViewHoistsChildrenIntoItsHostByZIndex) {
  LoomMountBatch batch;
  LoomRenderer renderer(1, capturingOperations(batch));
  buildHeroScreen(renderer);

  // The hero leaf first, its children after it in React order, then the stable zIndex sort
  // carries the icon container past the hero's later siblings.
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 2),
      (std::vector<Tag>{3, 6, 7, 8, 4}));
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 3).empty());
  // The icon container forms a stacking context: its own children stay in it.
  EXPECT_EQ(LoomRendererTestAccess::mounted(renderer, 4), (std::vector<Tag>{5}));

  const auto structure = structureOf(batch);
  EXPECT_FALSE(hasStructure(structure, 2, 3, 4));
  EXPECT_FALSE(hasStructure(structure, 2, 3, 6));
  EXPECT_TRUE(hasStructure(structure, 2, 2, 4));
  EXPECT_TRUE(hasStructure(structure, 2, 2, 6));

  // The hoisted views are positioned in A through the hero's own origin; the hero keeps its
  // frame in A, and the icon's child stays relative to the icon.
  const auto hero = lastFrame(batch, 3);
  ASSERT_TRUE(hero.has_value());
  EXPECT_EQ(hero->parent, 2);
  EXPECT_FLOAT_EQ(hero->x, 5);
  EXPECT_FLOAT_EQ(hero->y, 5);
  const auto icon = lastFrame(batch, 4);
  ASSERT_TRUE(icon.has_value());
  EXPECT_EQ(icon->parent, 2);
  EXPECT_FLOAT_EQ(icon->x, 17);
  EXPECT_FLOAT_EQ(icon->y, 17);
  const auto title = lastFrame(batch, 6);
  ASSERT_TRUE(title.has_value());
  EXPECT_EQ(title->parent, 2);
  EXPECT_FLOAT_EQ(title->x, 17);
  EXPECT_FLOAT_EQ(title->y, 37);
  const auto leaf = lastFrame(batch, 5);
  ASSERT_TRUE(leaf.has_value());
  EXPECT_EQ(leaf->parent, 4);
  EXPECT_FLOAT_EQ(leaf->x, 0);
  EXPECT_FLOAT_EQ(leaf->y, 0);

  // Hit testing and measurement follow the shadow tree, as Fabric's do.
  EXPECT_EQ(renderer.findNodeAtPoint(1, 20, 20), 5);
  EXPECT_EQ(renderer.findNodeAtPoint(1, 20, 40), 6);
}

TEST(LoomRendererTest, HoistedChildrenFollowTheHoistingViewWhenItMoves) {
  LoomMountBatch batch;
  LoomRenderer renderer(1, capturingOperations(batch));
  buildHeroScreen(renderer);

  batch = {};
  renderer.cloneNodeWithNewProps(3, folly::dynamic::object("margin", 25.0));
  renderer.completeRoot(1, {2});
  const auto title = lastFrame(batch, 6);
  ASSERT_TRUE(title.has_value());
  EXPECT_EQ(title->parent, 2);
  EXPECT_FLOAT_EQ(title->x, 37);
  EXPECT_FLOAT_EQ(title->y, 57);
  const auto icon = lastFrame(batch, 4);
  ASSERT_TRUE(icon.has_value());
  EXPECT_FLOAT_EQ(icon->x, 37);
  EXPECT_FLOAT_EQ(icon->y, 37);
  // The icon's own child did not move inside it.
  EXPECT_FALSE(lastFrame(batch, 5).has_value());
  EXPECT_TRUE(structureOf(batch).empty());
}

TEST(LoomRendererTest, ViewThatStartsOrStopsFormingAStackingContextRenestsItsChildren) {
  LoomMountBatch batch;
  LoomRenderer renderer(1, capturingOperations(batch));
  buildHeroScreen(renderer);

  // Opacity makes the hero a stacking context: its children leave A and nest in it.
  batch = {};
  renderer.cloneNodeWithNewProps(3, folly::dynamic::object("opacity", 0.5));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 7, 8}));
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 3), (std::vector<Tag>{6, 4}));
  auto structure = structureOf(batch);
  EXPECT_TRUE(hasStructure(structure, 3, 2, 4));
  EXPECT_TRUE(hasStructure(structure, 3, 2, 6));
  EXPECT_TRUE(hasStructure(structure, 2, 3, 4));
  EXPECT_TRUE(hasStructure(structure, 2, 3, 6));
  EXPECT_FALSE(hasStructure(structure, 3, 2, 3));
  // Removes come first, at indexes valid when each applies.
  for (const auto& operation : structure) {
    if (std::get<0>(operation) == 3) {
      EXPECT_EQ(std::get<1>(operation), 2);
    }
  }
  const auto nestedTitle = lastFrame(batch, 6);
  ASSERT_TRUE(nestedTitle.has_value());
  EXPECT_EQ(nestedTitle->parent, 3);
  EXPECT_FLOAT_EQ(nestedTitle->x, 12);
  EXPECT_FLOAT_EQ(nestedTitle->y, 32);
  const auto nestedIcon = lastFrame(batch, 4);
  ASSERT_TRUE(nestedIcon.has_value());
  EXPECT_EQ(nestedIcon->parent, 3);
  EXPECT_FLOAT_EQ(nestedIcon->x, 12);
  EXPECT_FLOAT_EQ(nestedIcon->y, 12);

  // Resetting the opacity hoists them again.
  batch = {};
  renderer.cloneNodeWithNewProps(3, folly::dynamic::object("opacity", nullptr));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 2),
      (std::vector<Tag>{3, 6, 7, 8, 4}));
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 3).empty());
  structure = structureOf(batch);
  EXPECT_TRUE(hasStructure(structure, 3, 3, 4));
  EXPECT_TRUE(hasStructure(structure, 3, 3, 6));
  EXPECT_TRUE(hasStructure(structure, 2, 2, 4));
  EXPECT_TRUE(hasStructure(structure, 2, 2, 6));
  const auto title = lastFrame(batch, 6);
  ASSERT_TRUE(title.has_value());
  EXPECT_EQ(title->parent, 2);
  EXPECT_FLOAT_EQ(title->x, 17);
  EXPECT_FLOAT_EQ(title->y, 37);

  // An animation frame that folds opacity onto the hero re-nests in the same frame.
  batch = {};
  renderer.applyAnimationFrame({{3, folly::dynamic::object("opacity", 0.25)}}, {});
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 3), (std::vector<Tag>{6, 4}));
  EXPECT_TRUE(hasStructure(structureOf(batch), 2, 3, 4));
  // The paint-only lane cannot take a patch that moves children between views.
  EXPECT_FALSE(renderer.tryCommitPaintOnlyProps(
      {{3, folly::dynamic::object("opacity", 1.0)}}));
}

TEST(LoomRendererTest, ChildrenOfANonStackingViewMountBesideItAndOrderByZIndex) {
  LoomMountBatch batch;
  LoomRenderer renderer(1, capturingOperations(batch));
  makeRoot(renderer, 200, 400);
  renderer.createNode(2, "RCTView", hoistBox(200, 400));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("height", 100.0)("backgroundColor", kHoistWhite));
  renderer.createNode(4, "RCTView", hoistBox(20, 20));
  renderer.createNode(5, "RCTView", hoistBox(20, 20));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3, 5});
  renderer.completeRoot(1, {2});
  // The view forms no stacking context: its child mounts beside it, as in Fabric.
  EXPECT_EQ(LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 4, 5}));
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 3).empty());

  // A zIndex appears on the grandchild: now it must order against A's children.
  batch = {};
  renderer.cloneNodeWithNewProps(4, folly::dynamic::object("zIndex", 3.0));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 5, 4}));
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 3).empty());

  // A zIndex change re-sorts the host's list.
  renderer.cloneNodeWithNewProps(4, folly::dynamic::object("zIndex", -1.0));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{4, 3, 5}));

  // It goes away again: the child keeps its place beside the view, in document order.
  renderer.cloneNodeWithNewProps(4, folly::dynamic::object("zIndex", nullptr));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 4, 5}));
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 3).empty());

  // Android elevation orders siblings too, so it is an order key as well.
  renderer.cloneNodeWithNewProps(4, folly::dynamic::object("elevation", 4.0));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 4, 5}));

  // Elevation folded by an animation frame takes a commit when it turns off.
  batch = {};
  renderer.applyAnimationFrame({{4, folly::dynamic::object("elevation", 0.0)}}, {});
  EXPECT_EQ(LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 4, 5}));
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 3).empty());
}

// A host whose inserts carry a new view's first frame gets the hoisted children's frames in the
// host's coordinates on those inserts.
TEST(LoomRendererTest, HoistedChildrenCarryHostRelativeFramesOnTheirInserts) {
  const auto saved = LoomPlatformTraits::current();
  auto traits = saved;
  traits.insertsCarryInitialLayout = true;
  LoomPlatformTraits::install(std::move(traits));
  struct Restore {
    const LoomPlatformTraits& saved;
    ~Restore() {
      LoomPlatformTraits::install(saved);
    }
  } restore{saved};

  LoomMountBatch batch;
  LoomRenderer renderer(1, capturingOperations(batch));
  buildHeroScreen(renderer);
  bool titleCarried = false;
  for (const auto& operation : batch.operations) {
    if (const auto* insert = std::get_if<DirectInsertOperation>(&operation);
        insert != nullptr && insert->tag == 6) {
      EXPECT_EQ(insert->parentTag, 2);
      EXPECT_TRUE(insert->hasLayout);
      EXPECT_FLOAT_EQ(insert->x, 17);
      EXPECT_FLOAT_EQ(insert->y, 37);
      titleCarried = true;
    }
  }
  EXPECT_TRUE(titleCarried);
  EXPECT_FALSE(lastFrame(batch, 6).has_value());
}

TEST(LoomRendererTest, HoistingChainsPassThroughNestedNonStackingViews) {
  LoomMountBatch batch;
  LoomRenderer renderer(1, capturingOperations(batch));
  makeRoot(renderer, 200, 400);
  renderer.createNode(2, "RCTView", hoistBox(200, 400));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("padding", 10.0)("backgroundColor", kHoistWhite));
  // A layout-only wrapper and a second non-stacking view between the hero and the icon.
  renderer.createNode(4, "RCTView", folly::dynamic::object("paddingLeft", 7.0));
  renderer.createNode(
      5,
      "RCTView",
      folly::dynamic::object("marginTop", 3.0)("borderWidth", 1.0));
  renderer.createNode(
      6,
      "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0)("zIndex", 1.0));
  renderer.createNode(7, "RCTView", hoistBox(30, 30));
  renderer.setChildren(5, {6});
  renderer.setChildren(4, {5});
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3, 7});
  renderer.completeRoot(1, {2});

  EXPECT_EQ(
      LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 5, 7, 6}));
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 3).empty());
  EXPECT_TRUE(LoomRendererTestAccess::mounted(renderer, 5).empty());
  // hero padding 10 + wrapper padding 7, then the inner view's margin and border.
  const auto inner = lastFrame(batch, 5);
  ASSERT_TRUE(inner.has_value());
  EXPECT_EQ(inner->parent, 2);
  EXPECT_FLOAT_EQ(inner->x, 17);
  EXPECT_FLOAT_EQ(inner->y, 13);
  const auto icon = lastFrame(batch, 6);
  ASSERT_TRUE(icon.has_value());
  EXPECT_EQ(icon->parent, 2);
  EXPECT_FLOAT_EQ(icon->x, 18);
  EXPECT_FLOAT_EQ(icon->y, 14);

  // Removing the hero takes the hoisted views out of A with it.
  batch = {};
  renderer.setChildren(2, {7});
  renderer.completeRoot(1, {2});
  EXPECT_EQ(LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{7}));
  const auto structure = structureOf(batch);
  EXPECT_TRUE(hasStructure(structure, 3, 2, 3));
  EXPECT_TRUE(hasStructure(structure, 3, 2, 5));
  EXPECT_TRUE(hasStructure(structure, 3, 2, 6));
  const auto deleted = deletedTags(encodeForTest(batch));
  for (Tag tag : {3, 5, 6}) {
    EXPECT_NE(std::find(deleted.begin(), deleted.end(), tag), deleted.end())
        << "tag " << tag;
  }
  EXPECT_EQ(std::find(deleted.begin(), deleted.end(), 4), deleted.end()) << "the flattened wrapper was never created";
}

TEST(LoomRendererTest, StackingContextViewsKeepTheirChildren) {
  // Each of these forms a stacking context (or, without a background, is flattened as before).
  const std::vector<std::pair<const char*, folly::dynamic>> cases = {
      {"overflow", folly::dynamic::object("overflow", "hidden")},
      {"transform",
       folly::dynamic::object(
           "transform",
           folly::dynamic::array(folly::dynamic::object("scale", 2.0)))},
      {"zIndex", folly::dynamic::object("zIndex", 1.0)},
      {"opacity", folly::dynamic::object("opacity", 0.9)},
      {"accessible", folly::dynamic::object("accessible", true)},
      {"pointerEvents", folly::dynamic::object("pointerEvents", "box-only")},
      {"nativeID", folly::dynamic::object("nativeID", "hero")},
  };
  for (const auto& [name, extra] : cases) {
    LoomMountBatch batch;
    LoomRenderer renderer(1, capturingOperations(batch));
    buildHeroScreen(renderer, extra);
    EXPECT_EQ(
        LoomRendererTestAccess::mounted(renderer, 3), (std::vector<Tag>{6, 4}))
        << name;
    const auto expected = std::string(name) == "zIndex"
        ? std::vector<Tag>{7, 8, 3}
        : std::vector<Tag>{3, 7, 8};
    EXPECT_EQ(LoomRendererTestAccess::mounted(renderer, 2), expected) << name;
  }

  // A parent with collapsableChildren: false keeps each child's children nested.
  {
    LoomMountBatch batch;
    LoomRenderer renderer(1, capturingOperations(batch));
    buildHeroScreen(
        renderer,
        folly::dynamic::object(),
        folly::dynamic::object("collapsableChildren", false));
    EXPECT_EQ(
        LoomRendererTestAccess::mounted(renderer, 3), (std::vector<Tag>{6, 4}));
    EXPECT_EQ(
        LoomRendererTestAccess::mounted(renderer, 2), (std::vector<Tag>{3, 7, 8}));
  }

  // collapsableChildren: false on the hero itself does not stop the hero from hoisting
  // (Fabric reads it from the parent); it keeps the grandchildren nested in the hoisted children.
  {
    LoomMountBatch batch;
    LoomRenderer renderer(1, capturingOperations(batch));
    buildHeroScreen(renderer, folly::dynamic::object("collapsableChildren", false));
    EXPECT_EQ(
        LoomRendererTestAccess::mounted(renderer, 2),
        (std::vector<Tag>{3, 6, 7, 8, 4}));
  }

  // No background: the hero forms no view at all and is flattened, as before.
  {
    LoomMountBatch batch;
    LoomRenderer renderer(1, capturingOperations(batch));
    buildHeroScreen(
        renderer, folly::dynamic::object(), folly::dynamic::object(), false);
    EXPECT_EQ(
        LoomRendererTestAccess::mounted(renderer, 2),
        (std::vector<Tag>{6, 7, 8, 4}));
    const auto title = lastFrame(batch, 6);
    ASSERT_TRUE(title.has_value());
    EXPECT_EQ(title->parent, 2);
    EXPECT_FLOAT_EQ(title->x, 15);
    EXPECT_FLOAT_EQ(title->y, 35);
  }
}

TEST(LoomRendererTest, ReconcilerRejectsAStaleDraft) {
  // The reconciler is the only thing standing between a stale host draft and the
  // live tree, so its rejection path is worth pinning down.
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  const auto token = LoomBindingTestAccess::token(1, 7);
  auto stale = LoomBindingTestAccess::draft(
      1, 6, 31, 2, "RCTView", folly::dynamic::object("width", 10.0));
  EXPECT_THROW(
      LoomBindingTestAccess::select(renderer, 1, *token, {stale}),
      std::logic_error);
}

TEST(LoomRendererTest, InlineViewIsPlacedAtTheTextLayoutsAttachmentFrame) {
  std::vector<DirectLayoutOperation> layouts;
  auto operations = testOperations();
  operations.applyBatch = [&layouts](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
        if (layout->tag == 3) {
          layouts.push_back(*layout);
        }
      }
    }
  };
  // A deterministic placeholder layout: every attachment sits at (40, 5), sized from the fragment the core wrote.
  operations.measureText = [](
                               SurfaceId,
                               const AttributedString& attributedString,
                               const ParagraphAttributes&,
                               const Size&,
                               const Size&) {
    LoomRenderer::TextMeasurement measurement;
    auto frames = std::make_shared<std::vector<LoomTextAttachment>>();
    float width = 0;
    for (const auto& fragment : attributedString.getFragments()) {
      if (fragment.isAttachment()) {
        const auto size = fragment.parentShadowView.layoutMetrics.frame.size;
        frames->push_back(LoomTextAttachment{
            .x = 40, .y = 5, .width = size.width, .height = size.height, .clipped = false});
        width += size.width;
      } else {
        width += 7.0f * static_cast<float>(fragment.string.size());
      }
    }
    measurement.valid = true;
    measurement.width = width;
    measurement.height = 20;
    measurement.attachments = std::move(frames);
    return measurement;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  renderer.createNode(2, "RCTText", folly::dynamic::object("width", 200.0));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 24.0)("height", 24.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  ASSERT_FALSE(layouts.empty()) << "the inline view emitted no layout";
  const auto& layout = layouts.back();
  // The frame is the text layout's, in the paragraph's content box, and the view is mounted in the paragraph.
  EXPECT_EQ(layout.parentTag, 2);
  EXPECT_FLOAT_EQ(layout.x, 40);
  EXPECT_FLOAT_EQ(layout.y, 5);
  // Rounded up to the next pixel-grid value (Fabric's "+0.01 then ceil"). Fabric lays the paragraph out at its
  // final size, so the view is sized under the 20-high paragraph: its height is capped there.
  EXPECT_FLOAT_EQ(layout.width, 25);
  EXPECT_FLOAT_EQ(layout.height, 21);
  EXPECT_EQ(layout.displayType, 1); // DisplayType::Flex

  // A tap on the placeholder targets the inline view; a tap on text beside it still targets the paragraph.
  EXPECT_EQ(renderer.findNodeAtPoint(1, 50, 10), 3);
  EXPECT_EQ(renderer.findNodeAtPoint(1, 10, 10), 2);
}

TEST(LoomRendererTest, ClippedInlineViewIsNotDisplayed) {
  std::vector<DirectLayoutOperation> layouts;
  auto operations = testOperations();
  operations.applyBatch = [&layouts](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
        if (layout->tag == 3) {
          layouts.push_back(*layout);
        }
      }
    }
  };
  operations.measureText = [](
                               SurfaceId,
                               const AttributedString& attributedString,
                               const ParagraphAttributes&,
                               const Size&,
                               const Size&) {
    LoomRenderer::TextMeasurement measurement;
    auto frames = std::make_shared<std::vector<LoomTextAttachment>>();
    for (const auto& fragment : attributedString.getFragments()) {
      if (fragment.isAttachment()) {
        const auto size = fragment.parentShadowView.layoutMetrics.frame.size;
        frames->push_back(LoomTextAttachment{
            .x = 0, .y = 0, .width = size.width, .height = size.height, .clipped = true});
      }
    }
    measurement.valid = true;
    measurement.width = 10;
    measurement.height = 20;
    measurement.attachments = std::move(frames);
    return measurement;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  renderer.createNode(2, "RCTText", folly::dynamic::object("width", 200.0));
  renderer.createNode(
      3,
      "RCTView",
      folly::dynamic::object("width", 24.0)("height", 24.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  ASSERT_FALSE(layouts.empty());
  EXPECT_EQ(layouts.back().displayType, 0); // DisplayType::None
}

TEST(LoomRendererTest, AutoWidthInlineViewMeasuresItsContentNotTheParagraph) {
  std::map<Tag, DirectLayoutOperation> layouts;
  auto operations = testOperations();
  operations.applyBatch = [&layouts](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
        layouts[layout->tag] = *layout;
      }
    }
  };
  operations.measureText = [](
                               SurfaceId,
                               const AttributedString& attributedString,
                               const ParagraphAttributes&,
                               const Size&,
                               const Size&) {
    LoomRenderer::TextMeasurement measurement;
    auto frames = std::make_shared<std::vector<LoomTextAttachment>>();
    float width = 0;
    for (const auto& fragment : attributedString.getFragments()) {
      if (fragment.isAttachment()) {
        const auto size = fragment.parentShadowView.layoutMetrics.frame.size;
        frames->push_back(LoomTextAttachment{
            .x = 0, .y = 0, .width = size.width, .height = size.height, .clipped = false});
        width += size.width;
      } else {
        width += 7.0f * static_cast<float>(fragment.string.size());
      }
    }
    measurement.valid = true;
    measurement.width = width;
    measurement.height = 20;
    measurement.attachments = std::move(frames);
    return measurement;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  renderer.createNode(2, "RCTText", folly::dynamic::object("width", 200.0));
  renderer.createNode(3, "RCTView", folly::dynamic::object("collapsable", false));
  renderer.createNode(4, "RCTText", folly::dynamic::object());
  renderer.createNode(5, "RCTRawText", folly::dynamic::object("text", "hi"));
  renderer.setChildren(4, {5});
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  ASSERT_EQ(layouts.count(3), 1u);
  // "hi" measures 14; the placeholder is rounded up to the pixel grid. It is the content width, not the
  // paragraph's 200.
  EXPECT_FLOAT_EQ(layouts.at(3).width, 15);
  // The inner paragraph is stretched to the attachment's width, as a normal Yoga child is.
  EXPECT_FLOAT_EQ(layouts.at(4).width, 15);
}

TEST(LoomRendererTest, ChangingAChildOfAnInlineViewRemeasuresTheParagraph) {
  std::map<Tag, DirectLayoutOperation> layouts;
  auto operations = testOperations();
  operations.applyBatch = [&layouts](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
        layouts[layout->tag] = *layout;
      }
    }
  };
  operations.measureText = [](
                               SurfaceId,
                               const AttributedString& attributedString,
                               const ParagraphAttributes&,
                               const Size&,
                               const Size&) {
    LoomRenderer::TextMeasurement measurement;
    auto frames = std::make_shared<std::vector<LoomTextAttachment>>();
    float width = 0;
    for (const auto& fragment : attributedString.getFragments()) {
      if (fragment.isAttachment()) {
        const auto size = fragment.parentShadowView.layoutMetrics.frame.size;
        frames->push_back(LoomTextAttachment{
            .x = 0, .y = 0, .width = size.width, .height = size.height, .clipped = false});
        width += size.width;
      } else {
        width += 7.0f * static_cast<float>(fragment.string.size());
      }
    }
    measurement.valid = true;
    measurement.width = width;
    measurement.height = 20;
    measurement.attachments = std::move(frames);
    return measurement;
  };

  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  renderer.createNode(2, "RCTText", folly::dynamic::object("width", 200.0));
  renderer.createNode(3, "RCTView", folly::dynamic::object("collapsable", false));
  renderer.createNode(
      4,
      "RCTView",
      folly::dynamic::object("width", 10.0)("height", 10.0)("collapsable", false));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  ASSERT_EQ(layouts.count(3), 1u);
  EXPECT_FLOAT_EQ(layouts.at(3).width, 11);

  // The child grows; nothing outside the inline view changed. The attachment root is dirty, so the paragraph's
  // placeholders have to be re-measured.
  renderer.cloneNodeWithNewProps(
      4, folly::dynamic::object("width", 30.0)("height", 10.0)("collapsable", false));
  renderer.completeRoot(1, {2});

  EXPECT_FLOAT_EQ(layouts.at(3).width, 31);
}

namespace {

struct ScopedParagraphHoist {
  explicit ScopedParagraphHoist(bool value)
      : saved_(LoomPlatformTraits::current()) {
    auto traits = saved_;
    traits.paragraphHoistsAttachments = value;
    LoomPlatformTraits::install(std::move(traits));
  }
  ~ScopedParagraphHoist() {
    LoomPlatformTraits::install(saved_);
  }
  LoomPlatformTraits saved_;
};

// root > View(2) > Text(3, marginTop 10) > ["a ", View(4, 16x16), " b"]
void buildParagraphWithInlineView(LoomRenderer& renderer, Tag textTag = 3) {
  renderer.createNode(
      2, "RCTView",
      folly::dynamic::object("width", 200.0)("height", 200.0)("collapsable", false));
  renderer.createNode(
      textTag, "RCTText",
      folly::dynamic::object("width", 200.0)("height", 40.0)("marginTop", 10.0));
  renderer.createNode(
      4, "RCTView",
      folly::dynamic::object("width", 16.0)("height", 16.0)("collapsable", false));
  renderer.createNode(5, "RCTRawText", folly::dynamic::object("text", "a "));
  renderer.createNode(6, "RCTRawText", folly::dynamic::object("text", " b"));
  renderer.setChildren(textTag, {5, 4, 6});
  renderer.setChildren(2, {textTag});
  renderer.completeRoot(1, {2});
}

} // namespace

TEST(LoomRendererTest, ParagraphAttachmentsMountNextToTheParagraphOnAndroid) {
  ScopedParagraphHoist hoist(true);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  buildParagraphWithInlineView(renderer);

  // Fabric on Android: the paragraph forms no stacking context, so its inline view mounts next to
  // it in the host ancestor, after it, with the frame offset by the paragraph's origin.
  EXPECT_TRUE(ops.insertedInto(2, 4)) << "inline view not mounted in the paragraph's parent";
  EXPECT_TRUE(ops.insertedInto(3, 4) == false) << "inline view mounted inside the paragraph";
  ASSERT_EQ(ops.layouts.count(4), 1u);
  EXPECT_EQ(ops.layouts[4].parentTag, 2)
      << "first commit: attachment laid out in the paragraph";
  EXPECT_GE(ops.layouts[4].y, 10.0f) << "attachment frame not offset by the paragraph origin";
  // The paragraph must never be the host of the attachment on the first commit either.
  for (const auto& [parent, child] : ops.inserted) {
    EXPECT_FALSE(parent == 3 && child == 4) << "first commit: attachment inserted into the paragraph";
  }
  for (const auto& [tag, layout] : ops.layouts) {
    if (tag == 4) {
      EXPECT_NE(layout.parentTag, 3);
    }
  }
}

TEST(LoomRendererTest, ParagraphAttachmentsStayNestedWithoutTheAndroidTrait) {
  ScopedParagraphHoist hoist(false);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  buildParagraphWithInlineView(renderer);
  EXPECT_TRUE(ops.insertedInto(3, 4)) << "inline view not mounted inside the paragraph (iOS)";
  EXPECT_FALSE(ops.insertedInto(2, 4));
}

TEST(LoomRendererTest, AnAttachmentWithNoViewPropsIsFlattenedWhereTheParagraphHoistsAttachments) {
  for (const bool hoists : {true, false}) {
    ScopedParagraphHoist hoist(hoists);
    RecordedOps ops;
    LoomRenderer renderer(1, recordingOperations(ops));
    makeRoot(renderer, 400, 400);
    renderer.createNode(
        2, "RCTView",
        folly::dynamic::object("width", 200.0)("height", 200.0)("collapsable", false));
    renderer.createNode(3, "RCTText", folly::dynamic::object("width", 200.0)("height", 40.0));
    renderer.createNode(4, "RCTView", folly::dynamic::object("width", 16.0)("height", 16.0));
    renderer.createNode(5, "RCTRawText", folly::dynamic::object("text", "a "));
    renderer.setChildren(3, {5, 4});
    renderer.setChildren(2, {3});
    renderer.completeRoot(1, {2});
    EXPECT_EQ(ops.createdTag(4), !hoists) << "hoists=" << hoists;
  }
}

TEST(LoomRendererTest, HoistedAttachmentsMoveWithTheParagraph) {
  ScopedParagraphHoist hoist(true);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  buildParagraphWithInlineView(renderer);
  ASSERT_EQ(ops.layouts.count(4), 1u);
  const float before = ops.layouts[4].y;

  ops.clear();
  renderer.cloneNodeWithNewProps(
      3, folly::dynamic::object("width", 200.0)("height", 40.0)("marginTop", 30.0));
  renderer.completeRoot(1, {2});
  ASSERT_EQ(ops.layouts.count(4), 1u);
  EXPECT_FLOAT_EQ(ops.layouts[4].y - before, 20.0f) << "attachment did not move with its paragraph";
  EXPECT_FALSE(ops.createdTag(4)) << "moving the paragraph recreated the attachment";
  EXPECT_EQ(std::count(ops.deleted.begin(), ops.deleted.end(), Tag{4}), 0);
}

TEST(LoomRendererTest, NestedTextKeepsItsNestingUnderAHoistedAttachment) {
  ScopedParagraphHoist hoist(true);
  RecordedOps ops;
  LoomRenderer renderer(1, recordingOperations(ops));
  makeRoot(renderer, 400, 400);
  renderer.createNode(
      2, "RCTView",
      folly::dynamic::object("width", 200.0)("height", 200.0)("collapsable", false));
  renderer.createNode(
      3, "RCTText",
      folly::dynamic::object("width", 200.0)("height", 40.0));
  renderer.createNode(
      4, "RCTView",
      folly::dynamic::object("width", 60.0)("height", 24.0)("collapsable", false));
  // The inner Text has an inline view of its own (tag 8).
  renderer.createNode(
      7, "RCTText",
      folly::dynamic::object("width", 60.0)("height", 24.0));
  renderer.createNode(
      8, "RCTView",
      folly::dynamic::object("width", 12.0)("height", 12.0)("collapsable", false));
  renderer.createNode(9, "RCTRawText", folly::dynamic::object("text", "in"));
  renderer.setChildren(7, {9, 8});
  renderer.setChildren(4, {7});
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  // Only the outer paragraph's direct attachment hoists, into the outer host.
  EXPECT_TRUE(ops.insertedInto(2, 4));
  EXPECT_FALSE(ops.insertedInto(3, 4));
  // The inner paragraph keeps its nesting under the inline view...
  EXPECT_TRUE(ops.insertedInto(4, 7));
  // ...and the inner paragraph's own attachment hoists into the inline view, next to it.
  EXPECT_TRUE(ops.insertedInto(4, 8));
  EXPECT_FALSE(ops.insertedInto(7, 8));
  ASSERT_EQ(ops.layouts.count(8), 1u);
  EXPECT_EQ(ops.layouts[8].parentTag, 4);
}

TEST(LoomSignalTableTest, BindsSetsAndCoalescesPerTag) {
  LoomSignalTable table;
  table.bind(2, "opacity", 7);
  table.bind(3, "opacity", 7);
  table.bind(2, "backgroundColor", 8);
  table.set(7, 0.5);
  table.set(8, 0xff00ff);
  table.set(7, 0.25); // last write wins per (tag, key)

  auto patches = table.takePending();
  std::sort(
      patches.begin(),
      patches.end(),
      [](const auto& a, const auto& b) { return a.first < b.first; });
  ASSERT_EQ(patches.size(), 2u);
  EXPECT_EQ(patches[0].first, 2);
  EXPECT_EQ(patches[0].second.get(LoomKey::Opacity)->asDouble(), 0.25);
  EXPECT_EQ(patches[0].second.get(LoomKey::BackgroundColor)->asInt(), 0xff00ff);
  EXPECT_EQ(patches[1].first, 3);
  EXPECT_EQ(patches[1].second.get(LoomKey::Opacity)->asDouble(), 0.25);
  // The pending set is drained: a second take is empty.
  EXPECT_TRUE(table.takePending().empty());
}

TEST(LoomSignalTableTest, BindIsIdempotentAndRebindingReplacesTheSignal) {
  LoomSignalTable table;
  table.bind(2, "opacity", 1);
  table.bind(2, "opacity", 1);
  table.set(1, 0.5);
  EXPECT_EQ(table.takePending().size(), 1u);

  table.bind(2, "opacity", 2); // the same key now belongs to signal 2
  table.set(1, 0.1); // the old owner writes nothing
  EXPECT_TRUE(table.takePending().empty());
  table.set(2, 0.2);
  const auto patches = table.takePending();
  ASSERT_EQ(patches.size(), 1u);
  EXPECT_EQ(patches[0].second.get(LoomKey::Opacity)->asDouble(), 0.2);

  // And an unbind stops the updates for that tag.
  table.unbindTag(2);
  table.set(2, 0.3);
  EXPECT_TRUE(table.takePending().empty());
}

TEST(LoomSignalTableTest, PaintKeysAreThePaintOnlyLane) {
  const auto& keys = LoomSignalTable::paintKeys();
  for (const char* key :
       {"opacity",
        "backgroundColor",
        "transform",
        "tintColor",
        "color",
        "shadowColor",
        "shadowOpacity",
        "shadowRadius",
        "backfaceVisibility",
        "borderColor",
        "borderTopColor",
        "borderEndColor"}) {
    EXPECT_EQ(keys.count(key), 1u) << key;
  }
  // Layout, text and reordering keys never take the lane.
  for (const char* key : {"width", "margin", "fontSize", "zIndex", "borderWidth"}) {
    EXPECT_EQ(keys.count(key), 0u) << key;
  }
}

TEST(LoomRendererTest, SignalSetReachesTheViewThroughThePaintOnlyPath) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.bindSignal(2, "opacity", 11);
  renderer.setSignals(11, 0.5);

  ASSERT_EQ(batch.size(), 3); // one Update: op, tag, props
  EXPECT_EQ(batch[0].asInt(), 1);
  EXPECT_EQ(batch[1].asInt(), 2);
  EXPECT_EQ(batch[2]["opacity"].asDouble(), 0.5);
  // Paint-only: no layout op follows, so the update above is the whole batch.
}

TEST(LoomRendererTest, SignalSetFallsBackToACommitForANonPaintKey) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  // A key the paint-only path rejects: the value still reaches the view, through
  // the normal props path and one commit.
  renderer.bindSignal(2, "accessibilityLabel", 12);
  renderer.setSignals(12, "changed");
  ASSERT_FALSE(batch.empty());
  bool sawPropsUpdate = false;
  for (size_t index = 0; index < batch.size();) {
    const auto operation = static_cast<int>(batch[index++].asInt());
    if (operation == 1) { // Update props
      const auto tag = batch[index++].asInt();
      const auto& props = batch[index++];
      if (tag == 2 && props.count("accessibilityLabel") != 0) {
        sawPropsUpdate = true;
      }
    } else {
      index += operation == 0 ? 4 : 2;
    }
  }
  EXPECT_TRUE(sawPropsUpdate);
}

TEST(LoomRendererTest, UnbindingASignalStopsItsUpdates) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  renderer.bindSignal(2, "opacity", 13);
  renderer.setSignals(13, 0.5);
  batch = folly::dynamic::array();
  renderer.unbindSignals(2);
  renderer.setSignals(13, 0.9);
  EXPECT_TRUE(batch.empty());
}

namespace {

/** The ops of a test batch as `{op, tag, props}` for the Update opcode (1) only. */
std::vector<std::pair<int64_t, folly::dynamic>> updatesOf(
    const folly::dynamic& batch) {
  std::vector<std::pair<int64_t, folly::dynamic>> updates;
  for (size_t index = 0; index < batch.size();) {
    const auto operation = static_cast<int>(batch[index++].asInt());
    if (operation == 1) {
      const auto tag = batch[index++].asInt();
      updates.emplace_back(tag, batch[index++]);
    } else {
      index += operation == 0 ? 4 : 2;
    }
  }
  return updates;
}

} // namespace

TEST(LoomRendererTest, SignalSetTakesEveryPaintKeyThroughThePaintOnlyPath) {
  for (const auto& [key, value] : std::vector<std::pair<std::string, folly::dynamic>>{
           {"transform",
            folly::dynamic::array(folly::dynamic::object("scale", 2.0))},
           {"borderColor", 0xFF112233},
           {"borderTopColor", 0xFF112233},
           {"shadowColor", 0xFF000000},
           {"shadowOpacity", 0.5},
           {"shadowRadius", 4.0},
           {"tintColor", 0xFF00FF00},
           {"backfaceVisibility", "hidden"}}) {
    folly::dynamic batch = folly::dynamic::array();
    auto operations = testOperations();
    operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
      batch = encodeForTest(next);
    };
    LoomRenderer renderer(1, std::move(operations));
    makeRoot(renderer);
    renderer.createNode(2, "RCTView", sizedProps(100));
    renderer.completeRoot(1, {2});

    batch = folly::dynamic::array();
    renderer.bindSignal(2, key, 21);
    renderer.setSignals(21, LoomValue::fromDynamic(value));
    ASSERT_EQ(batch.size(), 3) << key; // one Update op, no layout
    EXPECT_EQ(batch[2][key], value) << key;
  }
}

TEST(LoomRendererTest, SignalSetOfAnIdentityTransformIsLeftToTheFullCommit) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  // A view that exists only for its transform may flatten when the transform is lifted.
  EXPECT_TRUE(renderer.tryCommitPaintOnlyProps(
      {{2,
        folly::dynamic::object(
            "transform",
            folly::dynamic::array(folly::dynamic::object("scale", 2.0)))}}));
  for (const auto& identity :
       {folly::dynamic::array(),
        folly::dynamic::array(folly::dynamic::object("scale", 1.0)),
        folly::dynamic::array(
            folly::dynamic::object("translateX", 0.0),
            folly::dynamic::object("rotate", "0deg"))}) {
    // The node is flattenable (nothing else keeps it): the lane declines.
    LoomRenderer plain(1, testOperations());
    makeRoot(plain);
    plain.createNode(2, "RCTView", folly::dynamic::object("width", 100.0));
    plain.createNode(3, "RCTView", sizedProps(30));
    plain.setChildren(2, {3});
    plain.completeRoot(1, {2});
    EXPECT_FALSE(plain.tryCommitPaintOnlyProps(
        {{2, folly::dynamic::object("transform", identity)}}));
  }
}

TEST(LoomRendererTest, SignalSetOfALayoutKeyPatchesAndCommitsNatively) {
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&batch](SurfaceId, LoomMountBatch next) {
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  batch = folly::dynamic::array();
  renderer.bindSignal(2, "width", 22);
  renderer.setSignals(22, 80.0);
  bool sawWidth = false;
  for (const auto& [tag, props] : updatesOf(batch)) {
    if (tag == 2 && props.count("width") != 0) {
      sawWidth = props["width"].asDouble() == 80.0;
    }
  }
  EXPECT_TRUE(sawWidth);
}

TEST(LoomRendererTest, SignalSetOfATextChildUpdatesTheRawTextAndCommits) {
  std::string mountedText;
  auto operations = testOperations();
  operations.updateState = [&mountedText](LoomTextStateUpdate update) {
    mountedText.clear();
    for (const auto& fragment : update.attributedString->getFragments()) {
      mountedText += fragment.string;
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTText", sizedProps(100));
  renderer.createRawTextNode(3, "old");
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  renderer.bindSignal(3, "text", 23);
  renderer.setSignals(23, "new");
  EXPECT_EQ(renderer.textContent(2), "new");
  EXPECT_EQ(mountedText, "new");
  // A write after the leaf's table entry is gone does nothing.
  renderer.unbindSignals(3);
  renderer.setSignals(23, "again");
  EXPECT_EQ(renderer.textContent(2), "new");
}

TEST(LoomRendererTest, SignalsWrittenTogetherApplyAsOneBatch) {
  int batches = 0;
  folly::dynamic batch = folly::dynamic::array();
  auto operations = testOperations();
  operations.applyBatch = [&](SurfaceId, LoomMountBatch next) {
    ++batches;
    batch = encodeForTest(next);
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.completeRoot(1, {2});

  renderer.bindSignal(2, "opacity", 41);
  renderer.bindSignal(2, "width", 42);
  batches = 0;
  std::vector<std::pair<uint32_t, LoomValue>> values;
  values.emplace_back(41, 0.5);
  values.emplace_back(42, 80.0);
  renderer.setSignalValues(std::move(values));
  EXPECT_EQ(batches, 1);
  bool opacity = false;
  bool width = false;
  for (const auto& [tag, props] : updatesOf(batch)) {
    opacity = opacity || (tag == 2 && props.count("opacity") != 0);
    width = width || (tag == 2 && props.count("width") != 0);
  }
  EXPECT_TRUE(opacity);
  EXPECT_TRUE(width);
}

TEST(LoomSourcesSpring, ReleaseSpringsToTheSnapPointTheVelocityPointsAt) {
  auto& sources = LoomSources::shared();
  auto& input = LoomInput::shared();
  constexpr Tag kTag = 9901;
  constexpr uint32_t kSource = 9902;
  sources.attach(kTag, kSource, LoomSources::Kind::Pan);
  LoomInput::Release release;
  release.snapX = {-300, 0, 300};
  input.setRelease(kSource, release);
  folly::dynamic spec = folly::dynamic::object("transform", folly::dynamic::array(
      folly::dynamic::array("translateX", folly::dynamic::array("source", kSource, 0))));
  double shown = 0;
  LoomSources::setApplier([&shown](LoomSources::Frame frame, bool) {
    for (const auto& [tag, props] : frame) {
      if (const auto* transform = props.get(LoomKey::Transform); transform != nullptr && transform->isTransform() &&
          !transform->transform()->operations.empty()) {
        shown = transform->transform()->operations[0].value;
      }
    }
  });
  sources.bind(kTag, spec);
  input.panned(kTag, 40, 0, true);
  // Released at 40 moving right fast: it heads for 300, not back to 0.
  input.panned(kTag, 40, 0, false, 1500, 0);
  bool running = true;
  for (int frame = 0; frame < 600 && running; frame++) {
    running = sources.stepSprings(1.0 / 60);
  }
  EXPECT_FALSE(running);
  EXPECT_NEAR(shown, 300, 0.5);
  input.panned(kTag, 0, 0, true);
  input.panned(kTag, -20, 0, false, 0, 0);
  // A new drag starts where the spring left it (300): released at 280 with no speed, it settles back on 300.
  running = true;
  for (int frame = 0; frame < 600 && running; frame++) {
    running = sources.stepSprings(1.0 / 60);
  }
  EXPECT_FALSE(running);
  EXPECT_NEAR(shown, 300, 0.5);
  LoomSources::setApplier(nullptr);
  sources.dropTag(kTag);
}

TEST(LoomSourcesFollow, ConditionSelectsAndTimingEasesToTheNewTarget) {
  auto& sources = LoomSources::shared();
  constexpr Tag kTag = 9911;
  constexpr uint32_t kSource = 9912;
  sources.attach(kTag + 1, kSource, LoomSources::Kind::Scroll);
  // opacity: scroll.y.isAbove(50).select(1, 0).timing(100ms, linear)
  const auto y = folly::dynamic::array("source", kSource, 1);
  const auto chosen = folly::dynamic::array("select", folly::dynamic::array("above", y, 50), 1, 0);
  folly::dynamic spec = folly::dynamic::object(
      "props", folly::dynamic::object("opacity", folly::dynamic::array("timing", chosen, 100, nullptr)));
  std::vector<double> shown;
  LoomSources::setApplier([&shown](LoomSources::Frame frame, bool) {
    for (const auto& [tag, props] : frame) {
      if (const auto* opacity = props.get(LoomKey::Opacity); opacity != nullptr) {
        shown.push_back(opacity->asDouble());
      }
    }
  });
  sources.bind(kTag, spec);
  sources.scrolled(kTag + 1, 0, 10);
  ASSERT_FALSE(shown.empty());
  EXPECT_EQ(shown.back(), 0); // below 50: no animation from the first value
  sources.scrolled(kTag + 1, 0, 80);
  EXPECT_EQ(shown.back(), 0); // the target changed; it moves from the next frame
  EXPECT_TRUE(sources.stepSprings(0.05));
  EXPECT_NEAR(shown.back(), 0.5, 1e-6);
  EXPECT_FALSE(sources.stepSprings(0.05));
  EXPECT_EQ(shown.back(), 1);
  LoomSources::setApplier(nullptr);
  sources.dropTag(kTag);
  sources.dropTag(kTag + 1);
}

TEST(LoomSourcesFollow, SpringSettlesOnTheTargetAndWatchesReportChanges) {
  auto& sources = LoomSources::shared();
  constexpr Tag kTag = 9921;
  constexpr uint32_t kSource = 9922;
  sources.attach(kTag + 1, kSource, LoomSources::Kind::Scroll);
  const auto y = folly::dynamic::array("source", kSource, 1);
  folly::dynamic spec = folly::dynamic::object(
      "props", folly::dynamic::object("height", folly::dynamic::array("spring", y, 170, 26, 1)));
  double height = -1;
  LoomSources::setLayoutApplier([&height](LoomSources::Frame frame) {
    for (const auto& [tag, props] : frame) {
      if (const auto* value = props.get(LoomKey::Height); value != nullptr) {
        height = value->asDouble();
      }
    }
  });
  int notified = 0;
  LoomSources::setWatchNotifier([&notified] { notified++; });
  sources.watch(1, folly::dynamic::array("above", y, 50));
  sources.bind(kTag, spec);
  sources.scrolled(kTag + 1, 0, 100);
  bool running = true;
  for (int frame = 0; frame < 600 && running; frame++) {
    running = sources.stepSprings(1.0 / 60);
  }
  EXPECT_FALSE(running);
  EXPECT_NEAR(height, 100, 0.2);
  // The watch changed once (0 -> 1) and notified once; more changes before the drain don't notify again.
  EXPECT_EQ(notified, 1);
  sources.scrolled(kTag + 1, 0, 10);
  EXPECT_EQ(notified, 1);
  const auto changes = sources.takeWatchChanges();
  ASSERT_EQ(changes.size(), 2u);
  EXPECT_EQ(changes[0].second, 1);
  EXPECT_EQ(changes[1].second, 0);
  EXPECT_EQ(sources.read(kSource, 1), 10);
  sources.unwatch(1);
  LoomSources::setWatchNotifier(nullptr);
  LoomSources::setLayoutApplier(nullptr);
  sources.dropTag(kTag);
  sources.dropTag(kTag + 1);
}

LoomSources::NamedSource namedSource(LoomSources& sources, const std::string& name, uint8_t channels) {
  return sources.registerNamed(name, channels).value();
}

// One React instance's ContextContainer with the loom host registered: what a library's `Renderer::from` needs.
struct ApiInstance {
  std::shared_ptr<ContextContainer> container{[] {
    auto made = std::make_shared<ContextContainer>();
    LoomHost::registerIn(*made, std::make_shared<TestLoomHost>());
    return made;
  }()};
  loom::Renderer runtime{*loom::Renderer::from(*container)};
  void end() const {
    loom::internal::Instance::in(*container)->end();
  }
};

TEST(LoomSourceReader, FollowsASpringAndHearsOneChangeOnce) {
  auto& sources = LoomSources::shared();
  constexpr uint32_t kSource = 99411;
  const std::string source = "[\"source\"," + std::to_string(kSource) + ",";
  const auto first = loomReadSource("{\"v\":1,\"e\":" + source + "0]}");
  const auto second = loomReadSource("{\"v\":1,\"e\":" + source + "1]}");
  const auto spring = loomReadSource("{\"v\":1,\"e\":[\"spring\"," + source + "2],170,26,1]}");
  EXPECT_EQ(loomReadSource("{\"v\":1,\"e\":[\"unknown\",1]}"), nullptr);
  int heard = 0;
  int changes = 0;
  const auto hear = [&](double) {
    if (heard++ == 0) {
      LoomSourceReader::afterChanges([&] {
        changes++;
        EXPECT_EQ(heard, 2);
        heard = 0;
      });
    }
  };
  first->follow(hear);
  second->follow(hear);
  sources.publishBatch(kSource, {{0, 4}, {1, 5}}, true, true);
  EXPECT_EQ(changes, 1);
  EXPECT_EQ(first->value(), 4);
  first->stop();
  second->stop();
  sources.publishBatch(kSource, {{0, 6}}, true, true);
  EXPECT_EQ(heard, 0);
  EXPECT_EQ(first->value(), 6);

  std::vector<double> seen;
  spring->follow([&](double value) { seen.push_back(value); });
  sources.publishBatch(kSource, {{2, 100}}, true, true);
  EXPECT_TRUE(seen.empty());
  int frames = 0;
  while (sources.stepSprings(1.0 / 60) && frames < 600) {
    frames++;
  }
  EXPECT_LT(frames, 600);
  ASSERT_GT(seen.size(), 10u);
  EXPECT_LT(seen.front(), 50);
  EXPECT_EQ(seen.back(), 100);
  spring->stop();
  sources.publishBatch(kSource, {{2, 0}}, true, true);
  EXPECT_FALSE(sources.stepSprings(1.0 / 60));
}

TEST(LoomSourcesBatch, AViewThatFollowsSeveralValuesIsWrittenOnceAtTheEnd) {
  auto& sources = LoomSources::shared();
  constexpr uint32_t kFirst = 99401;
  constexpr uint32_t kSecond = 99402;
  constexpr Tag kTag = 99403;
  std::vector<double> shown;
  sources.bind(
      kTag,
      folly::dynamic::object(
          "props",
          folly::dynamic::object(
              "opacity",
              folly::dynamic::array(
                  "add", folly::dynamic::array("source", kFirst, 0), folly::dynamic::array("source", kSecond, 0))))(
          "transform", folly::dynamic::array()));
  LoomSources::setApplier([&shown](LoomSources::Frame frame, bool) {
    for (const auto& [tag, props] : frame) {
      shown.push_back(props.get(LoomKey::Opacity)->asDouble());
    }
  });
  {
    const LoomSources::Batch outer;
    sources.publishCollected(kFirst, 0.1, true);
    {
      const LoomSources::Batch inner;
      sources.publishCollected(kSecond, 0.25, true);
    }
    sources.publishCollected(kFirst, 0.5, true);
    EXPECT_TRUE(shown.empty());
  }
  EXPECT_EQ(shown, (std::vector<double>{0.75}));
  {
    // Another thread's value does not wait for this one's frame.
    const LoomSources::Batch batch;
    sources.publishCollected(kSecond, 0, false);
    EXPECT_EQ(shown.size(), 2u);
  }
  sources.publishCollected(kFirst, 1, true);
  EXPECT_EQ(shown, (std::vector<double>{0.75, 0.5, 1}));
  LoomSources::setApplier(nullptr);
  sources.dropTag(kTag);
  EXPECT_FALSE(sources.demanded(kFirst));
  sources.forget(kFirst);
  EXPECT_EQ(sources.read(kFirst, 0), 0);
}

TEST(LoomSourcesNamed, AnyThreadPublishesAndAnExpressionReadsIt) {
  auto& sources = LoomSources::shared();
  const auto made = namedSource(sources, "test.scene", 2);
  EXPECT_GE(made.id, LoomSources::kNamedBase);
  EXPECT_LT(made.id, LoomSources::kSignalBase);
  // The same name is the same source; another channel count for it is refused.
  const auto again = namedSource(sources, "test.scene", 2);
  EXPECT_EQ(again.id, made.id);
  EXPECT_FALSE(sources.registerNamed("test.scene", 3).has_value());
  ASSERT_TRUE(sources.findNamed("test.scene").has_value());
  EXPECT_FALSE(sources.findNamed("test.nothing").has_value());
  EXPECT_NE(namedSource(sources, "test.other", 1).id, made.id);

  const auto spec = folly::dynamic::array("mul", folly::dynamic::array("source", made.id, 1), 2);
  const auto compiled = LoomSources::compile(spec);
  ASSERT_NE(compiled, nullptr);
  EXPECT_EQ(sources.valueOf(compiled), 0);
  std::thread([&] { sources.publish(made.id, 1, 4); }).join();
  EXPECT_EQ(sources.read(made.id, 1), 4);
  EXPECT_EQ(sources.valueOf(compiled), 8);

  // A bound prop follows a published value from another thread, through the layout lane.
  constexpr Tag kTag = 9941;
  double height = -1;
  LoomSources::setLayoutApplier([&height](LoomSources::Frame frame) {
    for (const auto& [tag, props] : frame) {
      if (const auto* value = props.get(LoomKey::Height); value != nullptr) {
        height = value->asDouble();
      }
    }
  });
  sources.bind(kTag, folly::dynamic::object("props", folly::dynamic::object("height", spec)));
  std::thread([&] { sources.publish(made.id, 1, 6); }).join();
  EXPECT_EQ(height, 12);
  sources.dropTag(kTag);
  LoomSources::setLayoutApplier(nullptr);

  // A malformed spec is refused, not thrown.
  EXPECT_EQ(LoomSources::compile(folly::dynamic::array("nope", 1)), nullptr);
}

TEST(LoomSourcesInput, PanStaysAndReportsVelocityAndFingers) {
  auto& sources = LoomSources::shared();
  auto& input = LoomInput::shared();
  constexpr Tag kTag = 9931;
  constexpr uint32_t kSource = 9932;
  sources.attach(kTag, kSource, LoomSources::Kind::Pan);
  LoomInput::Release stay;
  stay.stay = true;
  input.setRelease(kSource, stay);
  sources.bind(kTag + 1, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", kSource, 0))));
  input.panned(kTag, 40, 10, true, 300, -50, 2);
  EXPECT_EQ(sources.read(kSource, 3), 300);
  EXPECT_EQ(sources.read(kSource, 4), -50);
  EXPECT_EQ(sources.read(kSource, 5), 2);
  input.panned(kTag, 40, 10, false, 0, 0, 0);
  // Released: the translation stays and the live channels rest.
  EXPECT_EQ(sources.read(kSource, 0), 40);
  EXPECT_EQ(sources.read(kSource, 3), 0);
  EXPECT_EQ(sources.read(kSource, 5), 0);
  // The next drag continues from there.
  input.panned(kTag, 5, 0, true, 0, 0, 1);
  EXPECT_EQ(sources.read(kSource, 0), 45);
  sources.dropTag(kTag);
  sources.dropTag(kTag + 1);
}

TEST(LoomSourcesInput, GestureStaysAcrossPinchesAndPointerKeepsItsLastPosition) {
  auto& sources = LoomSources::shared();
  auto& input = LoomInput::shared();
  constexpr Tag kTag = 9941;
  constexpr uint32_t kGesture = 9942;
  constexpr uint32_t kPointer = 9943;
  sources.attach(kTag, kGesture, LoomSources::Kind::Gesture);
  sources.attach(kTag, kPointer, LoomSources::Kind::Pointer);
  LoomInput::Release stay;
  stay.stay = true;
  input.setRelease(kGesture, stay);
  sources.bind(kTag + 1, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", kGesture, 0))));
  input.gestured(kTag, 2, 30, 0, 0, true, 2);
  EXPECT_EQ(sources.read(kGesture, 0), 1); // scale - 1
  input.gestured(kTag, 1, 0, 0, 0, false, 0);
  EXPECT_EQ(sources.read(kGesture, 0), 1); // stays at 2x
  EXPECT_EQ(sources.read(kGesture, 1), 30);
  input.gestured(kTag, 1.5, 15, 0, 0, true, 2);
  EXPECT_EQ(sources.read(kGesture, 0), 2); // 2 * 1.5 = 3x
  EXPECT_EQ(sources.read(kGesture, 1), 45);
  input.pointed(kTag, 12, 34, true);
  EXPECT_EQ(sources.read(kPointer, 2), 1);
  input.pointed(kTag, 0, 0, false);
  EXPECT_EQ(sources.read(kPointer, 0), 12);
  EXPECT_EQ(sources.read(kPointer, 2), 0);
  sources.dropTag(kTag);
  sources.dropTag(kTag + 1);
}

TEST(LoomSourcesKinds, AHookSeesEveryViewThatStartsAndStopsProducingAKind) {
  auto& sources = LoomSources::shared();
  const auto kind = sources.registerKind("test.kinds.video", 2);
  EXPECT_GE(kind, LoomSources::kFirstCustomKind);
  EXPECT_EQ(sources.registerKind("test.kinds.video", 1), kind);
  EXPECT_EQ(sources.kindChannels(kind), 2);
  std::vector<std::pair<Tag, uint32_t>> attached;
  std::vector<Tag> detached;
  LoomSources::KindHooks hooks;
  hooks.attach = [&](Tag tag, uint32_t id) { attached.emplace_back(tag, id); };
  hooks.detach = [&](Tag tag, uint32_t) { detached.push_back(tag); };
  const auto token = sources.addKindHooks(kind, hooks);
  sources.attach(9951, 9952, kind);
  sources.attach(9951, 9952, kind); // the same source again: nothing new
  ASSERT_EQ(attached.size(), 1u);
  EXPECT_EQ(attached[0], (std::pair<Tag, uint32_t>{9951, 9952}));
  EXPECT_EQ(sources.sourceOf(9951, kind), 9952u);
  sources.dropTag(9951);
  ASSERT_EQ(detached.size(), 1u);
  EXPECT_EQ(sources.sourceOf(9951, kind), 0u);
  // Hooks added after a view started producing the kind hear about it at once.
  sources.attach(9955, 9956, kind);
  const auto late = sources.addKindHooks(kind, hooks);
  EXPECT_EQ(attached.size(), 3u); // 9955 for the first hooks, then once more for the late ones
  EXPECT_EQ(attached.back(), (std::pair<Tag, uint32_t>{9955, 9956}));
  sources.removeKindHooks(late);
  sources.dropTag(9955);
  sources.removeKindHooks(token);
  sources.attach(9953, 9954, kind);
  EXPECT_EQ(attached.size(), 3u);
  sources.dropTag(9953);
}

TEST(LoomSourcesDemand, ReadersCountAndTheHookHearsTheFirstAndTheLast) {
  auto& sources = LoomSources::shared();
  const auto named = namedSource(sources, "test.demand.sensor", 1);
  std::vector<bool> heard;
  const auto token = sources.addDemandHook(named.id, [&heard](bool wanted) { heard.push_back(wanted); });
  EXPECT_TRUE(heard.empty());
  sources.bind(9961, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", named.id, 0))));
  sources.bind(9962, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", named.id, 0))));
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_TRUE(heard[0]);
  EXPECT_TRUE(sources.demanded(named.id));
  sources.unbind(9961);
  EXPECT_EQ(heard.size(), 1u);
  {
    const auto compiled = LoomSources::compile(folly::dynamic::array("source", named.id, 0));
    ASSERT_NE(compiled, nullptr);
    sources.unbind(9962);
    EXPECT_TRUE(sources.demanded(named.id)); // the compiled expression still reads it
  }
  ASSERT_EQ(heard.size(), 2u);
  EXPECT_FALSE(heard[1]);
  EXPECT_FALSE(sources.demanded(named.id));
  sources.bind(9963, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", named.id, 0))));
  ASSERT_EQ(heard.size(), 3u);
  sources.removeDemandHook(token);
  sources.unbind(9963);
  EXPECT_EQ(heard.size(), 3u);
}

TEST(LoomSourcesDemand, AHookAddedWhileWantedHearsItAtOnce) {
  auto& sources = LoomSources::shared();
  const auto named = namedSource(sources, "test.demand.late", 1);
  sources.bind(9965, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", named.id, 0))));
  bool wanted = false;
  const auto token = sources.addDemandHook(named.id, [&wanted](bool now) { wanted = now; });
  EXPECT_TRUE(wanted);
  sources.removeDemandHook(token);
  sources.unbind(9965);
}

TEST(LoomSourcesSettle, AChannelSpringsToTheNearestSnapAndANewValueStopsIt) {
  auto& sources = LoomSources::shared();
  const auto named = namedSource(sources, "test.settle.channel", 1);
  int drivers = 0;
  LoomSources::setSpringDriver([&drivers] { drivers++; });
  sources.publish(named.id, 0, 40);
  LoomSources::Settle settle;
  settle.snap = {0, 100, 200};
  settle.velocity = 400; // heads for 40 + 80 = 120: the nearest is 100
  sources.settle(named.id, 0, settle);
  EXPECT_EQ(drivers, 1);
  bool running = true;
  for (int frame = 0; frame < 600 && running; frame++) {
    running = sources.stepSprings(1.0 / 60);
  }
  EXPECT_FALSE(running);
  EXPECT_EQ(sources.read(named.id, 0), 100);
  settle.snap = {};
  settle.to = 0;
  settle.velocity = 0;
  sources.settle(named.id, 0, settle);
  EXPECT_TRUE(sources.stepSprings(1.0 / 60));
  sources.publish(named.id, 0, 7); // a new value replaces the motion
  EXPECT_FALSE(sources.stepSprings(1.0 / 60));
  EXPECT_EQ(sources.read(named.id, 0), 7);
  LoomSources::setSpringDriver(nullptr);
}

TEST(LoomSourcesObserve, ACallbackHearsEveryChangeUntilItIsRemoved) {
  auto& sources = LoomSources::shared();
  const auto named = namedSource(sources, "test.observe.value", 1);
  const auto compiled = LoomSources::compile(folly::dynamic::array("mul", folly::dynamic::array("source", named.id, 0), 2));
  ASSERT_NE(compiled, nullptr);
  std::vector<double> heard;
  const auto id = sources.observe(compiled, [&heard](double value) { heard.push_back(value); });
  sources.publish(named.id, 0, 3);
  sources.publish(named.id, 0, 3); // unchanged
  sources.publish(named.id, 0, 4);
  EXPECT_EQ(heard, (std::vector<double>{6, 8}));
  sources.unobserve(id);
  sources.publish(named.id, 0, 5);
  EXPECT_EQ(heard.size(), 2u);
  const auto inputs = LoomSources::inputsOf(compiled);
  ASSERT_EQ(inputs.size(), 1u);
  EXPECT_EQ(inputs[0], (std::pair<uint32_t, uint8_t>{named.id, 0}));
}

TEST(LoomSourcesNamed, ASpecIsVersionedAndUnknownThingsFailSafely) {
  auto& sources = LoomSources::shared();
  const auto named = namedSource(sources, "test.spec.value", 1);
  sources.publish(named.id, 0, 5);
  const folly::dynamic wrapped = folly::dynamic::object("v", 1)("e", folly::dynamic::array("add", folly::dynamic::array("source", named.id, 0), 1));
  const auto compiled = LoomSources::compile(wrapped);
  ASSERT_NE(compiled, nullptr);
  EXPECT_EQ(sources.valueOf(compiled), 6);
  EXPECT_EQ(LoomSources::specOf(compiled), folly::dynamic::array("add", folly::dynamic::array("source", named.id, 0), 1));
  EXPECT_EQ(LoomSources::compile(folly::dynamic::object("v", 99)("e", 1)), nullptr);
  EXPECT_EQ(LoomSources::compile(folly::dynamic::object("e", 1)), nullptr);
  EXPECT_EQ(LoomSources::compile(folly::dynamic::array("somethingFromTheFuture", 1)), nullptr);
}

TEST(LoomApiNativeValues, SourceExpressionBindingAndKindWorkThroughThePublicHeader) {
  ApiInstance api;
  auto level = loom::Source::create(api.runtime, "test.api.level", 2).value();
  EXPECT_EQ(loom::Source::find(api.runtime, "test.api.level")->id(), level.id());
  level.set({0.25, 0.75});
  EXPECT_EQ(level.get(1), 0.75);

  std::vector<bool> wanted;
  auto demand = level.onDemand([&wanted](bool now) { wanted.push_back(now); });
  std::vector<double> heard;
  {
    auto expression = loom::Expression::compile(api.runtime, folly::dynamic::object("v", 1)("e", folly::dynamic::array("mul", folly::dynamic::array("source", level.id(), 1), 4)));
    ASSERT_TRUE(expression.has_value());
    EXPECT_EQ(expression->value(), 3);
    EXPECT_EQ(expression->inputs().size(), 1u);
    auto observing = expression->observe([&heard](double value) { heard.push_back(value); });
    level.set(1, 1);
    EXPECT_EQ(heard, (std::vector<double>{4}));

    double shown = -1;
    LoomSources::setApplier([&shown](LoomSources::Frame frame, bool) {
      for (const auto& [tag, props] : frame) {
        if (const auto* value = props.get(LoomKey::Opacity); value != nullptr && value->isNumber()) {
          shown = value->asDouble();
        }
      }
    });
    {
      auto binding = loom::Binding::bind(api.runtime, 9971, {{"opacity", *loom::Expression::compile(api.runtime, folly::dynamic::array("source", level.id(), 0))}});
      ASSERT_TRUE(binding.has_value());
      level.set(0, 0.5);
      EXPECT_EQ(shown, 0.5);
      EXPECT_FALSE(loom::Binding::bind(api.runtime, 9972, {}, {{"opacity", *expression}}).has_value()); // not a transform operation
    }
    shown = -1;
    level.set(0, 0.9);
    EXPECT_EQ(shown, -1); // the binding ended with its handle
    LoomSources::setApplier(nullptr);
  }
  EXPECT_FALSE(wanted.empty());
  EXPECT_FALSE(wanted.back());

  std::vector<std::pair<Tag, uint32_t>> views;
  auto kind = loom::SourceKind::define(api.runtime, "test.api.kind", 3, {[&views](Tag tag, loom::Source source) { views.emplace_back(tag, source.id()); }, nullptr});
  LoomSources::shared().attach(9981, 9982, LoomSources::shared().registerKind("test.api.kind", 3));
  ASSERT_EQ(views.size(), 1u);
  EXPECT_EQ(views[0].second, 9982u);
  LoomSources::shared().dropTag(9981);
  kind.cancel();
}

TEST(LoomSourcesThreads, UICallbacksWaitForTheUIFrameAndKeepTheirOrder) {
  auto& sources = LoomSources::shared();
  const auto named = namedSource(sources, "test.threads.value", 1);
  int drivers = 0;
  LoomSources::setSpringDriver([&drivers] { drivers++; });
  const auto compiled = LoomSources::compile(folly::dynamic::array("source", named.id, 0));
  ASSERT_NE(compiled, nullptr);
  std::vector<std::string> log;
  const auto observed = sources.observe(compiled, [&log](double value) { log.push_back("ui:" + std::to_string(int(value))); }, true);
  const auto plain = sources.observe(compiled, [&log](double value) { log.push_back("now:" + std::to_string(int(value))); });
  std::thread([&] {
    sources.publish(named.id, 0, 1);
    sources.publish(named.id, 0, 2);
  }).join();
  EXPECT_EQ(log, (std::vector<std::string>{"now:1", "now:2"}));
  EXPECT_GT(drivers, 0);
  EXPECT_FALSE(sources.stepSprings(1.0 / 60)); // the queue drained: the loop can stop
  EXPECT_EQ(log, (std::vector<std::string>{"now:1", "now:2", "ui:1", "ui:2"}));
  EXPECT_FALSE(sources.stepSprings(1.0 / 60));
  sources.unobserve(observed);
  sources.unobserve(plain);

  std::vector<std::string> hooks;
  const auto kind = sources.registerKind("test.threads.kind", 1);
  LoomSources::KindHooks kindHooks;
  kindHooks.onUIThread = true;
  kindHooks.attach = [&hooks](Tag tag, uint32_t) { hooks.push_back("attach" + std::to_string(tag)); };
  kindHooks.detach = [&hooks](Tag tag, uint32_t) { hooks.push_back("detach" + std::to_string(tag)); };
  const auto token = sources.addKindHooks(kind, kindHooks);
  sources.attach(9991, 9992, kind);
  sources.dropTag(9991);
  EXPECT_TRUE(hooks.empty());
  sources.stepSprings(1.0 / 60);
  EXPECT_EQ(hooks, (std::vector<std::string>{"attach9991", "detach9991"}));
  sources.removeKindHooks(token);

  std::vector<bool> wanted;
  const auto demand = sources.addDemandHook(named.id, [&wanted](bool now) { wanted.push_back(now); }, true);
  sources.bind(9993, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", named.id, 0))));
  EXPECT_TRUE(wanted.empty());
  sources.stepSprings(1.0 / 60);
  EXPECT_EQ(wanted, (std::vector<bool>{true}));
  sources.removeDemandHook(demand);
  sources.unbind(9993);
  LoomSources::setSpringDriver(nullptr);
}

TEST(LoomSourcesOwners, SeveralOwnersShareAViewAndTheNewestWinsPerKey) {
  auto& sources = LoomSources::shared();
  const auto named = namedSource(sources, "test.owners.value", 2);
  std::mutex mutex;
  double opacity = -1;
  double translateX = -1;
  double scaleSeen = -1;
  int transforms = 0;
  LoomSources::setApplier([&](LoomSources::Frame frame, bool) {
    std::lock_guard lock(mutex);
    for (const auto& [tag, props] : frame) {
      if (tag != 9996) {
        continue;
      }
      if (const auto* value = props.get(LoomKey::Opacity); value != nullptr) {
        opacity = value->asDouble();
      }
      if (const auto* value = props.get(LoomKey::Transform); value != nullptr && value->isTransform()) {
        transforms++;
        for (const auto& operation : value->transform()->operations) {
          if (operation.op == LoomTransform::Op::TranslateX) {
            translateX = operation.value;
          }
          if (operation.op == LoomTransform::Op::Scale) {
            scaleSeen = operation.value;
          }
        }
      }
    }
  });
  const auto spec = [&](uint32_t channel, const char* key, bool transform) {
    return transform
        ? folly::dynamic::object("transform", folly::dynamic::array(folly::dynamic::array(key, folly::dynamic::array("source", named.id, channel))))
        : folly::dynamic::object("props", folly::dynamic::object(key, folly::dynamic::array("source", named.id, channel)));
  };
  const auto first = sources.newOwner();
  const auto second = sources.newOwner();
  sources.bind(
      9996,
      folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", named.id, 0)))(
          "transform", folly::dynamic::array(folly::dynamic::array("translateX", folly::dynamic::array("source", named.id, 0)))),
      first);
  sources.bind(9996, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("add", folly::dynamic::array("source", named.id, 1), 10))), second);
  sources.publish(named.id, 0, 0.25);
  sources.publish(named.id, 1, 0.5);
  {
    std::lock_guard lock(mutex);
    EXPECT_EQ(opacity, 10.5);  // the newest owner wins the key
    EXPECT_EQ(translateX, 0.25); // the other owner's transform still applies
  }
  EXPECT_TRUE(sources.owns(9996, LoomKey::Opacity));
  EXPECT_TRUE(sources.owns(9996, LoomKey::Transform));
  // The newest owner leaves: the first takes opacity over in the same call.
  sources.unbind(9996, second);
  {
    std::lock_guard lock(mutex);
    EXPECT_EQ(opacity, 0.25);
  }
  EXPECT_TRUE(sources.demanded(named.id));
  // A transform from another owner replaces an earlier owner's operation of the same name.
  const auto third = sources.newOwner();
  sources.bind(9996, spec(1, "translateX", true), third);
  sources.publish(named.id, 1, 7);
  {
    std::lock_guard lock(mutex);
    EXPECT_EQ(translateX, 7);
  }
  sources.unbind(9996, third);
  {
    std::lock_guard lock(mutex);
    EXPECT_EQ(translateX, 0.25); // back to the first owner's
  }
  // JavaScript's owner is separate: unbinding it leaves the others, and a deleted view drops all.
  sources.bind(9996, spec(1, "opacity", false));
  sources.unbind(9996);
  EXPECT_TRUE(sources.owns(9996, LoomKey::Opacity)); // the first owner still binds it
  sources.dropTag(9996);
  EXPECT_FALSE(sources.owns(9996, LoomKey::Opacity));
  EXPECT_FALSE(sources.demanded(named.id));
  (void)scaleSeen;
  (void)transforms;
  LoomSources::setApplier(nullptr);
}

TEST(LoomApiNativeValues, EverythingALibraryRegisteredEndsWithTheInstance) {
  ApiInstance api;
  auto level = loom::Source::create(api.runtime, "test.life.level", 1).value();
  EXPECT_FALSE(loom::Source::create(api.runtime, "test.life.level", 2).has_value()); // another channel count
  EXPECT_EQ(loom::Source::create(api.runtime, "test.life.level", 1)->id(), level.id());

  std::vector<bool> wanted;
  auto demand = level.onDemand([&wanted](bool now) { wanted.push_back(now); });
  std::vector<double> heard;
  auto expression = loom::Expression::compile(api.runtime, folly::dynamic::array("source", level.id(), 0)).value();
  auto observing = expression.observe([&heard](double value) { heard.push_back(value); });
  auto binding = loom::Binding::bind(api.runtime, 9961, {{"opacity", expression}});
  ASSERT_TRUE(binding.has_value());
  int attached = 0;
  auto kind = loom::SourceKind::define(api.runtime, "test.life.kind", 1, {[&attached](Tag, loom::Source) { attached++; }, nullptr});
  level.set(0, 2);
  EXPECT_EQ(level.get(0), 2);
  EXPECT_EQ(heard, (std::vector<double>{2}));
  EXPECT_TRUE(LoomSources::shared().owns(9961, LoomKey::Opacity));

  api.end();
  EXPECT_FALSE(LoomSources::shared().owns(9961, LoomKey::Opacity));
  EXPECT_FALSE(LoomSources::shared().demanded(level.id()));
  EXPECT_FALSE(wanted.empty());
  EXPECT_FALSE(wanted.back()); // the demand hook heard the last reader leave
  level.set(0, 5); // a handle from before does nothing
  EXPECT_EQ(level.get(0), 0);
  EXPECT_EQ(heard, (std::vector<double>{2}));
  EXPECT_FALSE(loom::Source::find(api.runtime, "test.life.level").has_value());
  EXPECT_FALSE(loom::Source::create(api.runtime, "test.life.again", 1).has_value());
  EXPECT_FALSE(loom::Expression::compile(api.runtime, folly::dynamic::array("source", level.id(), 0)).has_value());
  LoomSources::shared().attach(9962, 9963, LoomSources::shared().registerKind("test.life.kind", 1));
  EXPECT_EQ(attached, 0); // its hooks are gone
  LoomSources::shared().dropTag(9962);
  binding.reset(); // releasing after the end is safe
  kind.cancel();
  demand.cancel();
}

TEST(LoomApiNativeValues, ANewInstanceStartsWithoutTheOldOnesSources) {
  loom::internal::SourceInfo before;
  {
    ApiInstance first;
    auto old = loom::Source::create(first.runtime, "test.life.fresh", 1).value();
    old.set(0, 7);
    before = {old.id(), 1};
    first.end();
  }
  ApiInstance second;
  auto again = loom::Source::create(second.runtime, "test.life.fresh", 1).value();
  EXPECT_NE(again.id(), before.id); // ids are never reused, so a stale handle cannot reach a new source
  EXPECT_EQ(again.get(0), 0);
  EXPECT_TRUE(loom::Source::create(second.runtime, "test.life.fresh", 1).has_value());
}

TEST(LoomApiTypedValues, ASourceHoldsAnyValueAndExpressionsReadObserveAndBindIt) {
  ApiInstance api;
  auto label = loom::ValueSource::create(api.runtime, "test.typed.label", 2).value();
  EXPECT_FALSE(loom::Source::create(api.runtime, "test.typed.label", 2).has_value()); // a name is numeric or typed
  EXPECT_FALSE(loom::ValueSource::create(api.runtime, "test.typed.label", 3).has_value());
  EXPECT_FALSE(loom::Source::find(api.runtime, "test.typed.label").has_value());
  EXPECT_EQ(loom::ValueSource::find(api.runtime, "test.typed.label")->id(), label.id());
  auto index = loom::Source::create(api.runtime, "test.typed.index", 1).value();

  EXPECT_TRUE(label.get(0).isNull());
  label.set(0, "hello");
  label.set(1, loom::PropValue::fromDynamic(folly::dynamic::array(1, 2, 3)));
  EXPECT_EQ(label.get(0), "hello");
  EXPECT_EQ(label.get(1), loom::PropValue::fromDynamic(folly::dynamic::array(1, 2, 3)));

  const auto text = loom::ValueExpression::compile(api.runtime, folly::dynamic::object("v", 1)("e", folly::dynamic::array("value", label.id(), 0)));
  ASSERT_TRUE(text.has_value());
  EXPECT_EQ(text->value(), "hello");
  EXPECT_EQ(text->inputs().size(), 1u);

  // A number chooses among typed values.
  const auto pick = loom::ValueExpression::compile(
      api.runtime,
      folly::dynamic::array(
          "pick",
          folly::dynamic::array("source", index.id(), 0),
          folly::dynamic::array(
              folly::dynamic::array("const", "none"),
              folly::dynamic::array("const", "flex"),
              folly::dynamic::array("value", label.id(), 0))));
  ASSERT_TRUE(pick.has_value());
  EXPECT_EQ(pick->value(), "none");
  index.set(0, 1.9);
  EXPECT_EQ(pick->value(), "flex");
  index.set(0, 99);
  EXPECT_EQ(pick->value(), "hello"); // clamped to the last
  index.set(0, -5);
  EXPECT_EQ(pick->value(), "none");

  std::vector<loom::PropValue> heard;
  auto observing = pick->observe([&heard](const loom::PropValue& value) { heard.push_back(value); });
  index.set(0, 1);
  label.set(0, "again"); // not chosen: no change
  index.set(0, 2);
  label.set(0, "later");
  label.set(0, "later"); // equal: not an update
  EXPECT_EQ(heard, (std::vector<loom::PropValue>{"flex", "again", "later"}));
  std::vector<loom::PropValue> channelHeard;
  auto channel = label.observe(1, [&channelHeard](const loom::PropValue& value) { channelHeard.push_back(value); });
  const auto object = loom::PropValue::fromDynamic(folly::dynamic::object("a", 1));
  label.set(1, object);
  label.set(1, object); // the same shared value: not an update
  EXPECT_EQ(channelHeard, (std::vector<loom::PropValue>{object}));

  // Demand counts a typed reader, including the numeric index it follows.
  std::vector<bool> wanted;
  auto demand = label.onDemand([&wanted](bool now) { wanted.push_back(now); });
  EXPECT_TRUE(!wanted.empty() && wanted.back());

  // A typed binding writes a prop with the value now and on every change, through the props lane.
  std::vector<std::pair<Tag, LoomValue>> written;
  LoomSources::setLayoutApplier([&written](LoomSources::Frame frame) {
    for (const auto& [tag, props] : frame) {
      if (const auto* value = props.get(LoomPropKeys::idOf("display")); value != nullptr) {
        written.emplace_back(tag, *value);
      }
    }
  });
  {
    auto binding = loom::Binding::bindValues(api.runtime, 9951, {{"display", *pick}});
    ASSERT_TRUE(binding.has_value());
    EXPECT_TRUE(LoomSources::shared().owns(9951, LoomPropKeys::idOf("display")));
    EXPECT_EQ(written.size(), 1u);
    EXPECT_EQ(written.back().second, "later");
    index.set(0, 1);
    EXPECT_EQ(written.back().second, "flex");
    index.set(0, 0);
    EXPECT_EQ(written.back().second, "none");
  }
  const auto count = written.size();
  index.set(0, 1);
  EXPECT_EQ(written.size(), count); // the handle ended the binding
  EXPECT_FALSE(LoomSources::shared().owns(9951, LoomPropKeys::idOf("display")));

  auto dropped = loom::Binding::bindValues(api.runtime, 9952, {{"display", *text}});
  EXPECT_TRUE(LoomSources::shared().owns(9952, LoomPropKeys::idOf("display")));
  LoomSources::shared().dropTag(9952); // the view's deletion ends it
  EXPECT_FALSE(LoomSources::shared().owns(9952, LoomPropKeys::idOf("display")));
  LoomSources::setLayoutApplier(nullptr);

  // Malformed, newer or unknown specs do not compile.
  const std::vector<folly::dynamic> malformed{
      folly::dynamic::array("value", 1),
      folly::dynamic::array("nope"),
      folly::dynamic::array("pick", 1, folly::dynamic::array()),
      folly::dynamic(folly::dynamic::object("v", 99)("e", folly::dynamic::array("const", 1))),
      folly::dynamic(5)};
  for (const auto& bad : malformed) {
    EXPECT_FALSE(loom::ValueExpression::compile(api.runtime, bad).has_value());
  }

  api.end();
  EXPECT_TRUE(label.get(0).isNull());
  label.set(0, "after");
  EXPECT_TRUE(label.get(0).isNull());
  EXPECT_FALSE(loom::ValueExpression::compile(api.runtime, folly::dynamic::array("const", 1)).has_value());
  EXPECT_FALSE(wanted.back());
  dropped.reset();
}


TEST(LoomRendererTest, OnlyReactNativeTextInputsHaveTheTextInputRole) {
  for (const char* name : {"TextInput", "AndroidTextInput", "RCTSinglelineTextInputView", "RCTMultilineTextInputView"}) {
    EXPECT_TRUE(LoomComponentTable::isTextInput(name)) << name;
  }
  for (const char* name : {"EnrichedTextInputView", "MyTextInput", "TextInputWrapper"}) {
    EXPECT_FALSE(LoomComponentTable::isTextInput(name)) << name;
  }
}

namespace {

// Sets its traits from its props in its constructor, as Expo's views do: ChildrenFormStackingContext
// while `collapsableChildren` is true, no ForceFlattenView under `display: contents` with nativeID
// "keep" (Expo's `disableForceFlatten`), and RootNodeKind with nativeID "root" (`layoutRoot`).
inline constexpr char kTraitsFromPropsName[] = "LoomTestTraitsFromProps";
class TraitsFromPropsShadowNode final
    : public ConcreteViewShadowNode<kTraitsFromPropsName, ViewProps, ViewEventEmitter> {
 public:
  TraitsFromPropsShadowNode(
      const ShadowNodeFragment& fragment,
      const ShadowNodeFamily::Shared& family,
      ShadowNodeTraits traits)
      : ConcreteViewShadowNode(fragment, family, traits) {
    initialize();
  }
  TraitsFromPropsShadowNode(const ShadowNode& source, const ShadowNodeFragment& fragment)
      : ConcreteViewShadowNode(source, fragment) {
    initialize();
  }

 private:
  void initialize() {
    const auto& props = getConcreteProps();
    if (props.collapsableChildren) {
      traits_.set(ShadowNodeTraits::Trait::ChildrenFormStackingContext);
    } else {
      traits_.unset(ShadowNodeTraits::Trait::ChildrenFormStackingContext);
    }
    if (props.nativeId == "keep") {
      traits_.unset(ShadowNodeTraits::Trait::ForceFlattenView);
    }
    if (props.nativeId == "root") {
      traits_.set(ShadowNodeTraits::Trait::RootNodeKind);
    } else {
      traits_.unset(ShadowNodeTraits::Trait::RootNodeKind);
    }
  }
};
using TraitsFromPropsDescriptor = ConcreteComponentDescriptor<TraitsFromPropsShadowNode>;

std::shared_ptr<LoomCompat> traitsFromPropsCompat(
    std::shared_ptr<const ComponentDescriptorRegistry>& registry) {
  auto contextContainer = std::make_shared<ContextContainer>();
  ComponentDescriptorProviderRegistry providerRegistry{};
  providerRegistry.add(concreteComponentDescriptorProvider<TraitsFromPropsDescriptor>());
  registry = providerRegistry.createComponentDescriptorRegistry(ComponentDescriptorParameters{
      .eventDispatcher = EventDispatcher::Shared{},
      .contextContainer = contextContainer,
      .flavor = nullptr});
  contextContainer->insert(
      "ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE",
      std::weak_ptr<const ComponentDescriptorRegistry>(registry));
  return std::make_shared<LoomCompat>(contextContainer);
}

/** Tags created with a host view or flattened away, per batch; a flattened node is created too, but not layoutable. */
struct ViewLog {
  std::vector<Tag> views;
  std::vector<Tag> deleted;
  void attach(LoomRenderer::NativeOperations& operations) {
    operations.applyBatch = [this](SurfaceId, LoomMountBatch batch) {
      for (const auto& operation : batch.operations) {
        if (const auto* create = std::get_if<DirectCreateOperation>(&operation);
            create != nullptr && create->layoutable) {
          views.push_back(create->tag);
        } else if (const auto* remove = std::get_if<DirectDeleteOperation>(&operation)) {
          deleted.push_back(remove->tag);
        }
      }
    };
  }
  bool hasView(Tag tag) const {
    return std::find(views.begin(), views.end(), tag) != views.end();
  }
  bool lostView(Tag tag) const {
    return std::find(deleted.begin(), deleted.end(), tag) != deleted.end();
  }
};

} // namespace

TEST(LoomRendererTest, ChildrenKeepTheirViewsWhileTheComponentsShadowNodeFormsTheirStackingContext) {
  std::shared_ptr<const ComponentDescriptorRegistry> registry;
  ViewLog log;
  auto operations = testOperations();
  log.attach(operations);
  LoomRenderer renderer(1, std::move(operations));
  renderer.setCompat(traitsFromPropsCompat(registry));
  makeRoot(renderer);
  const auto parentProps = [](bool collapsableChildren) {
    return folly::dynamic::object("width", 100.0)("height", 100.0)(
        "collapsableChildren", collapsableChildren);
  };
  renderer.createNode(2, kTraitsFromPropsName, parentProps(true));
  renderer.createNode(3, "View", folly::dynamic::object("flexDirection", "row")("width", 50.0));
  renderer.createNode(4, "View", folly::dynamic::object("width", 10.0)("height", 10.0));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(log.hasView(3)) << "a layout-only child of the component keeps its view, as in Fabric";
  EXPECT_FALSE(log.hasView(4)) << "its own layout-only child is flattened, as in Fabric";

  // The trait follows the component's props: without it the child is flattened again.
  renderer.cloneNodeWithNewProps(2, parentProps(false));
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(log.lostView(3));

  log.views.clear();
  renderer.cloneNodeWithNewProps(2, parentProps(true));
  renderer.completeRoot(1, {2});
  EXPECT_TRUE(log.hasView(3));
}

TEST(LoomRendererTest, DisplayContentsKeepsAViewOnlyWhereTheComponentsShadowNodeClearsForceFlatten) {
  std::shared_ptr<const ComponentDescriptorRegistry> registry;
  ViewLog log;
  auto operations = testOperations();
  log.attach(operations);
  LoomRenderer renderer(1, std::move(operations));
  renderer.setCompat(traitsFromPropsCompat(registry));
  makeRoot(renderer);
  renderer.createNode(
      2, kTraitsFromPropsName, folly::dynamic::object("display", "contents")("nativeID", "keep"));
  renderer.createNode(3, kTraitsFromPropsName, folly::dynamic::object("display", "contents"));
  renderer.completeRoot(1, {2, 3});
  EXPECT_TRUE(log.hasView(2));
  EXPECT_FALSE(log.hasView(3)) << "the same component without the opt-out is force-flattened";
}

TEST(LoomRendererTest, MeasureStopsAtAnAncestorWhoseShadowNodeIsARootNodeKind) {
  std::shared_ptr<const ComponentDescriptorRegistry> registry;
  LoomRenderer renderer(1, testOperations());
  renderer.setCompat(traitsFromPropsCompat(registry));
  makeRoot(renderer, 400, 400);
  const auto hostProps = [](const char* nativeID) {
    return folly::dynamic::object("marginTop", 30.0)("width", 200.0)("height", 200.0)(
        "nativeID", nativeID);
  };
  renderer.createNode(2, "View", folly::dynamic::object("marginTop", 50.0)("collapsable", false));
  renderer.createNode(3, kTraitsFromPropsName, hostProps("root"));
  renderer.createNode(
      4, "View", folly::dynamic::object("marginTop", 10.0)("height", 20.0)("collapsable", false));
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(4, 0, metrics));
  EXPECT_EQ(metrics.y, 10) << "measured from the root kind, the space its own touches arrive in";
  ASSERT_TRUE(renderer.metricsRelativeTo(3, 0, metrics));
  EXPECT_EQ(metrics.y, 80) << "the root kind itself is measured from outside";

  renderer.cloneNodeWithNewProps(3, hostProps("other"));
  renderer.completeRoot(1, {2});
  ASSERT_TRUE(renderer.metricsRelativeTo(4, 0, metrics));
  EXPECT_EQ(metrics.y, 90);
}

namespace {

// Sizes itself to its first child, as Expo's RNHostView does with `matchContents`: a measurable
// LeafYogaNode whose measureContent measures the child within the child's own min/max only, or
// also within its own space with nativeID "bounded" (`expoInternalBoundedByHost`).
inline constexpr char kSizesToContentName[] = "LoomTestSizesToContent";
class SizesToContentShadowNode final
    : public ConcreteViewShadowNode<kSizesToContentName, ViewProps, ViewEventEmitter> {
 public:
  using ConcreteViewShadowNode::ConcreteViewShadowNode;

  static ShadowNodeTraits BaseTraits() {
    auto traits = ConcreteViewShadowNode::BaseTraits();
    traits.set(ShadowNodeTraits::Trait::LeafYogaNode);
    traits.set(ShadowNodeTraits::Trait::MeasurableYogaNode);
    return traits;
  }

  Size measureContent(const LayoutContext& context, const LayoutConstraints& constraints)
      const override {
    if (getChildren().empty()) {
      return {};
    }
    const auto& content = dynamic_cast<const LayoutableShadowNode&>(*getChildren().front());
    const auto& style = dynamic_cast<const ViewProps&>(*content.getProps()).yogaStyle;
    LayoutConstraints contentConstraints{};
    const auto points = [](yoga::Style::SizeLength length, Float& constraint) {
      if (length.isPoints()) {
        constraint = length.value().unwrap();
      }
    };
    points(style.minDimension(yoga::Dimension::Width), contentConstraints.minimumSize.width);
    points(style.maxDimension(yoga::Dimension::Width), contentConstraints.maximumSize.width);
    points(style.minDimension(yoga::Dimension::Height), contentConstraints.minimumSize.height);
    points(style.maxDimension(yoga::Dimension::Height), contentConstraints.maximumSize.height);
    if (getConcreteProps().nativeId == "bounded") {
      contentConstraints.maximumSize.width =
          std::min(contentConstraints.maximumSize.width, constraints.maximumSize.width);
      contentConstraints.maximumSize.height =
          std::min(contentConstraints.maximumSize.height, constraints.maximumSize.height);
    }
    return content.measure(context, contentConstraints);
  }
};
using SizesToContentDescriptor = ConcreteComponentDescriptor<SizesToContentShadowNode>;

std::shared_ptr<LoomCompat> sizesToContentCompat(
    std::shared_ptr<const ComponentDescriptorRegistry>& registry) {
  auto contextContainer = std::make_shared<ContextContainer>();
  ComponentDescriptorProviderRegistry providerRegistry{};
  providerRegistry.add(concreteComponentDescriptorProvider<SizesToContentDescriptor>());
  registry = providerRegistry.createComponentDescriptorRegistry(ComponentDescriptorParameters{
      .eventDispatcher = EventDispatcher::Shared{},
      .contextContainer = contextContainer,
      .flavor = nullptr});
  contextContainer->insert(
      "ComponentDescriptorRegistry_DO_NOT_USE_PRETTY_PLEASE",
      std::weak_ptr<const ComponentDescriptorRegistry>(registry));
  return std::make_shared<LoomCompat>(contextContainer);
}

struct FrameLog {
  std::map<Tag, DirectLayoutOperation> frames;
  void attach(LoomRenderer::NativeOperations& operations) {
    operations.applyBatch = [this](SurfaceId, LoomMountBatch batch) {
      for (const auto& operation : batch.operations) {
        if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
          frames[layout->tag] = *layout;
        }
      }
    };
  }
};

} // namespace

TEST(LoomRendererTest, ALeafComponentSizesItselfToItsChildLaidOutOnItsOwn) {
  std::shared_ptr<const ComponentDescriptorRegistry> registry;
  FrameLog log;
  auto operations = testOperations();
  log.attach(operations);
  LoomRenderer renderer(1, std::move(operations));
  renderer.setCompat(sizesToContentCompat(registry));
  makeRoot(renderer, 400, 400);
  // A zero-sized anchor, as a sheet's: the content must not be squeezed into it.
  renderer.createNode(
      2,
      "View",
      folly::dynamic::object("marginLeft", 20.0)("marginTop", 50.0)("width", 0.0)("height", 0.0)(
          "collapsable", false));
  // Expo's descriptor makes its host `alignSelf: flex-start` in `adopt`.
  renderer.createNode(3, kSizesToContentName, folly::dynamic::object("alignSelf", "flex-start"));
  renderer.createNode(4, "View", folly::dynamic::object("padding", 10.0)("collapsable", false));
  renderer.createNode(
      5, "View", folly::dynamic::object("width", 120.0)("height", 30.0)("collapsable", false));
  renderer.createNode(
      6, "View", folly::dynamic::object("width", 80.0)("height", 20.0)("collapsable", false));
  renderer.setChildren(4, {5, 6});
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  ASSERT_TRUE(log.frames.count(3));
  EXPECT_EQ(log.frames[3].width, 140);
  EXPECT_EQ(log.frames[3].height, 70);
  ASSERT_TRUE(log.frames.count(4));
  EXPECT_EQ(log.frames[4].x, 0);
  EXPECT_EQ(log.frames[4].y, 0);
  EXPECT_EQ(log.frames[4].width, 140);
  EXPECT_EQ(log.frames[4].height, 70);
  ASSERT_TRUE(log.frames.count(5));
  EXPECT_EQ(log.frames[5].x, 10);
  EXPECT_EQ(log.frames[5].y, 10);
  LoomRenderer::Metrics metrics;
  ASSERT_TRUE(renderer.metricsRelativeTo(5, 0, metrics));
  EXPECT_EQ(metrics.x, 30);
  EXPECT_EQ(metrics.y, 60);

  // A change deep in the content resizes the component, though Yoga does not connect them.
  log.frames.clear();
  renderer.cloneNodeWithNewProps(
      5, folly::dynamic::object("width", 200.0)("height", 30.0)("collapsable", false));
  renderer.completeRoot(1, {2});
  ASSERT_TRUE(log.frames.count(5));
  EXPECT_EQ(log.frames[5].width, 200);
  ASSERT_TRUE(log.frames.count(3));
  EXPECT_EQ(log.frames[3].width, 220);
  ASSERT_TRUE(log.frames.count(4));
  EXPECT_EQ(log.frames[4].width, 220);

  // The child's own max style constrains it, as the component reads it.
  log.frames.clear();
  renderer.cloneNodeWithNewProps(
      4, folly::dynamic::object("padding", 10.0)("maxWidth", 100.0)("collapsable", false));
  renderer.completeRoot(1, {2});
  ASSERT_TRUE(log.frames.count(4));
  EXPECT_EQ(log.frames[4].width, 100);
  ASSERT_TRUE(log.frames.count(3));
  EXPECT_EQ(log.frames[3].width, 100);
}

TEST(LoomRendererTest, ALeafComponentBoundedByItsSpaceLaysItsChildOutWithinIt) {
  std::shared_ptr<const ComponentDescriptorRegistry> registry;
  FrameLog log;
  auto operations = testOperations();
  log.attach(operations);
  LoomRenderer renderer(1, std::move(operations));
  renderer.setCompat(sizesToContentCompat(registry));
  makeRoot(renderer, 400, 400);
  renderer.createNode(
      2, "View", folly::dynamic::object("width", 90.0)("alignItems", "flex-start")("collapsable", false));
  renderer.createNode(3, kSizesToContentName, folly::dynamic::object("nativeID", "bounded"));
  renderer.createNode(
      4, "View", folly::dynamic::object("flexDirection", "row")("flexWrap", "wrap")("collapsable", false));
  renderer.createNode(
      5, "View", folly::dynamic::object("width", 60.0)("height", 20.0)("collapsable", false));
  renderer.createNode(
      6, "View", folly::dynamic::object("width", 60.0)("height", 20.0)("collapsable", false));
  renderer.setChildren(4, {5, 6});
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});

  ASSERT_TRUE(log.frames.count(3));
  EXPECT_LE(log.frames[3].width, 90);
  EXPECT_EQ(log.frames[3].height, 40) << "the row wraps within the component's space";
  ASSERT_TRUE(log.frames.count(6));
  EXPECT_EQ(log.frames[6].x, 0);
  EXPECT_EQ(log.frames[6].y, 20);
}

TEST(LoomRendererTest, SingleLineTextInputMeasuresWithUnboundedWidth) {
  FrameLog log;
  auto operations = testOperations();
  log.attach(operations);
  std::vector<float> seenMaxWidths;
  operations.measureText = [&seenMaxWidths](
                               SurfaceId,
                               const AttributedString& str,
                               const ParagraphAttributes&,
                               const Size&,
                               const Size& maxSize) {
    seenMaxWidths.push_back(maxSize.width);
    LoomRenderer::TextMeasurement m;
    const float rawWidth = static_cast<float>(str.getString().size()) * 10.0f;
    if (std::isfinite(maxSize.width) && rawWidth > maxSize.width) {
      const float lines = std::ceil(rawWidth / maxSize.width);
      m.width = maxSize.width;
      m.height = lines * 20.0f;
    } else {
      m.width = rawWidth;
      m.height = 20.0f;
    }
    m.valid = true;
    return m;
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 400, 400);
  renderer.createNode(
      2,
      "View",
      folly::dynamic::object("width", 100.0)("collapsable", false));
  // Single-line iOS TextInput with a long value (250pt > 100pt container): must stay 1 line (20pt) and clamp width to 100.
  renderer.createNode(
      3,
      "RCTSinglelineTextInputView",
      folly::dynamic::object("text", "averylongemail@example.com"));
  // Multiline iOS TextInput with the same long value: must wrap within 100pt (3 lines = 60pt).
  renderer.createNode(
      4,
      "RCTMultilineTextInputView",
      folly::dynamic::object("text", "averylongemail@example.com"));
  // AndroidTextInput defaults to single-line (multiline = false) and measures placeholder when empty.
  renderer.createNode(
      5,
      "AndroidTextInput",
      folly::dynamic::object("placeholder", "Postal code placeholder"));
  // AndroidTextInput with multiline = true wraps within 100pt.
  renderer.createNode(
      6,
      "AndroidTextInput",
      folly::dynamic::object("text", "averylongemail@example.com")("multiline", true));
  renderer.setChildren(2, {3, 4, 5, 6});
  renderer.completeRoot(1, {2});

  ASSERT_TRUE(log.frames.count(3));
  EXPECT_EQ(log.frames[3].width, 100.0f);
  EXPECT_EQ(log.frames[3].height, 20.0f) << "single-line TextInput must not wrap vertically";
  ASSERT_TRUE(log.frames.count(4));
  EXPECT_EQ(log.frames[4].width, 100.0f);
  EXPECT_EQ(log.frames[4].height, 60.0f) << "multiline TextInput must still wrap";
  ASSERT_TRUE(log.frames.count(5));
  EXPECT_EQ(log.frames[5].width, 100.0f);
  EXPECT_EQ(log.frames[5].height, 20.0f) << "single-line AndroidTextInput placeholder must not wrap";
  ASSERT_TRUE(log.frames.count(6));
  EXPECT_EQ(log.frames[6].width, 100.0f);
  EXPECT_EQ(log.frames[6].height, 60.0f) << "multiline AndroidTextInput must still wrap";
}

} // namespace facebook::react

namespace facebook::react {
TEST(LoomRendererTest, RtlScrollContentIsAtTheOriginWhereTheHostScrollsToItsEnd) {
  struct Scoped {
    Scoped() : saved(LoomPlatformTraits::current()) {
      auto traits = saved;
      traits.rtlScrollContentAtOrigin = true;
      LoomPlatformTraits::install(std::move(traits));
    }
    ~Scoped() {
      LoomPlatformTraits::install(saved);
    }
    LoomPlatformTraits saved;
  } scoped;
  Rect bounds{};
  float contentX = -1;
  auto operations = testOperations();
  operations.updateScrollContentBounds = [&bounds](SurfaceId, Tag, const LoomProps&, const Rect& b) { bounds = b; };
  operations.applyBatch = [&contentX](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation); layout != nullptr && layout->tag == 3) {
        contentX = layout->x;
      }
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 320, 200);
  auto props = sizedProps(320);
  props["direction"] = "rtl";
  renderer.createNode(2, "RCTScrollView", props);
  renderer.createNode(3, "RCTView", folly::dynamic::object("width", 1272.0)("height", 80.0)("collapsable", false));
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  EXPECT_FLOAT_EQ(contentX, 0);
  EXPECT_FLOAT_EQ(bounds.origin.x, 0);
  EXPECT_FLOAT_EQ(bounds.size.width, 1272);

  // Content narrower than the scroll view is placed on the right by Yoga, and starts at the origin all the same.
  renderer.cloneNodeWithNewProps(3, folly::dynamic::object("width", 106.0)("height", 80.0)("collapsable", false));
  renderer.completeRoot(1, {2});
  EXPECT_FLOAT_EQ(contentX, 0);
  EXPECT_FLOAT_EQ(bounds.size.width, 106);

  // The scroll view's direction decides, not the content's own.
  contentX = -1;
  renderer.cloneNodeWithNewProps(
      3, folly::dynamic::object("width", 106.0)("height", 80.0)("direction", "ltr")("collapsable", false));
  renderer.completeRoot(1, {2});
  EXPECT_FLOAT_EQ(contentX, 0);
  EXPECT_FLOAT_EQ(bounds.origin.x, 0);
}
}

namespace facebook::react {
// Fabric keeps a flex child's computed basis when only its border or padding changes, so the parent keeps the old height
// (127); a layout of the same tree from scratch, which Loom matches, gives 131.
TEST(LoomRendererTest, AFlexChildWhoseBorderChangesResizesItsParent) {
  float parentHeight = -1;
  auto operations = testOperations();
  operations.applyBatch = [&parentHeight](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation); layout != nullptr && layout->tag == 2) {
        parentHeight = layout->height;
      }
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 200, 400);
  const auto flexChild = [](double border) {
    return folly::dynamic::object("flex", 1.0)("marginTop", 13.0)("flexDirection", "row")("borderWidth", border)(
        "collapsable", false);
  };
  renderer.createNode(
      2, "RCTView",
      folly::dynamic::object("width", 77.0)("borderWidth", 4.0)("flexDirection", "column-reverse")("collapsable", false));
  renderer.createNode(3, "RCTView", flexChild(0));
  renderer.createNode(4, "RCTView", folly::dynamic::object("height", 100.0)("margin", 3.0)("collapsable", false));
  renderer.setChildren(2, {3, 4});
  renderer.completeRoot(1, {2});
  EXPECT_FLOAT_EQ(parentHeight, 127);
  renderer.cloneNodeWithNewProps(3, flexChild(2));
  renderer.completeRoot(1, {2});
  EXPECT_FLOAT_EQ(parentHeight, 131);
}
}

namespace facebook::react {
TEST(LoomRendererTest, ScrollContentAtTheOriginFollowsTheNodeBetweenParents) {
  struct Scoped {
    Scoped() : saved(LoomPlatformTraits::current()) {
      auto traits = saved;
      traits.rtlScrollContentAtOrigin = true;
      LoomPlatformTraits::install(std::move(traits));
    }
    ~Scoped() {
      LoomPlatformTraits::install(saved);
    }
    LoomPlatformTraits saved;
  } scoped;
  float contentX = -1;
  auto operations = testOperations();
  operations.applyBatch = [&contentX](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation); layout != nullptr && layout->tag == 3) {
        contentX = layout->x;
      }
    }
  };
  LoomRenderer renderer(1, std::move(operations));
  makeRoot(renderer, 320, 200);
  auto scrollProps = sizedProps(320);
  scrollProps["direction"] = "rtl";
  renderer.createNode(2, "RCTScrollView", scrollProps);
  auto plainProps = sizedProps(320);
  plainProps["direction"] = "rtl";
  plainProps["collapsable"] = false;
  renderer.createNode(5, "RCTView", plainProps);
  renderer.createNode(3, "RCTView", folly::dynamic::object("width", 106.0)("height", 80.0)("collapsable", false));
  renderer.setChildren(5, {3});
  renderer.setChildren(2, {});
  renderer.completeRoot(1, {2, 5});
  EXPECT_FLOAT_EQ(contentX, 214);

  renderer.setChildren(5, {});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2, 5});
  EXPECT_FLOAT_EQ(contentX, 0);

  renderer.setChildren(2, {});
  renderer.setChildren(5, {3});
  renderer.completeRoot(1, {2, 5});
  EXPECT_FLOAT_EQ(contentX, 214);
}
}
