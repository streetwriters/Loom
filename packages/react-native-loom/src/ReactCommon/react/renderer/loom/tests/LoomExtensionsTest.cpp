/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// An extension written only against react/loom/LoomExtensions.h, run through a renderer: what its props expand to lays
// out in the same commit, and the hooks see the prop's life.

#include "../../../loom/Loom.h"

#include <gtest/gtest.h>

#include "../core/LoomExtensions.h"
#include "../core/LoomRenderer.h"

namespace facebook::react {
namespace {

struct Frame {
  float width{-1};
  float height{-1};
};

class ExtensionRenderer {
 public:
  ExtensionRenderer() {
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [this](SurfaceId, LoomMountBatch batch) {
      for (const auto& operation : batch.operations) {
        if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation); layout != nullptr && layout->tag == 2) {
          frame.width = layout->width;
          frame.height = layout->height;
        }
      }
    };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    renderer = std::make_unique<LoomRenderer>(1, std::move(operations));
    renderer->setConstraints(200, 200, 200, 200);
    renderer->createNode(1, "Root", folly::dynamic::object());
    renderer->completeRoot(1, {});
  }

  void create(folly::dynamic props) {
    props["collapsable"] = false;
    renderer->createNode(2, "RCTView", std::move(props));
    renderer->completeRoot(1, {2});
  }
  void update(folly::dynamic props) {
    renderer->cloneNodeWithNewProps(2, props);
    renderer->completeRoot(1, {2});
  }

  Frame frame;
  std::unique_ptr<LoomRenderer> renderer;
};

class LoomExtensionsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    LoomExtensions::reset();
  }
  void TearDown() override {
    LoomExtensions::reset();
  }
};

/** A square: the prop's number is its side. */
void defineBox(loom::Precedence precedence = loom::Precedence::BelowElementProps) {
  const auto error = loom::defineExtension("test.box", [precedence](loom::Extension& ext) {
    ext.defineProp("extBox").affectsLayout(true).precedence(precedence).expand(
        [](const loom::PropValue& side, const loom::Environment&, loom::ExpandedProps& emit) {
          if (side.isNumber()) {
            emit.set(loom::Key::Width, side.asDouble());
            emit.set(loom::Key::Height, side.asDouble());
          }
        });
  });
  ASSERT_EQ(error, "");
}

TEST_F(LoomExtensionsTest, AnExpandedPropLaysOutInTheCommitThatSetsIt) {
  defineBox();
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extBox", 40));
  EXPECT_EQ(view.frame.width, 40);
  EXPECT_EQ(view.frame.height, 40);
}

TEST_F(LoomExtensionsTest, ChangingTheValueChangesWhatItEmitted) {
  defineBox();
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extBox", 40));
  view.update(folly::dynamic::object("extBox", 60));
  EXPECT_EQ(view.frame.width, 60);
  EXPECT_EQ(view.frame.height, 60);
}

TEST_F(LoomExtensionsTest, RemovingThePropResetsWhatItEmitted) {
  defineBox();
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extBox", 40));
  view.update(folly::dynamic::object("extBox", nullptr));
  EXPECT_EQ(view.frame.width, 200); // auto again: it stretches across its parent
  EXPECT_EQ(view.frame.height, 0);
}

TEST_F(LoomExtensionsTest, TheElementsOwnPropsWinUnderTheDefaultLayer) {
  defineBox();
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extBox", 40)("width", 90));
  EXPECT_EQ(view.frame.width, 90);
  EXPECT_EQ(view.frame.height, 40);
}

TEST_F(LoomExtensionsTest, AnOverLayerWinsOverTheElementsOwnProps) {
  defineBox(loom::Precedence::AboveElementProps);
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extBox", 40)("width", 90));
  EXPECT_EQ(view.frame.width, 40);
  view.update(folly::dynamic::object("width", 70));
  EXPECT_EQ(view.frame.width, 40);
}

TEST_F(LoomExtensionsTest, AnElementThatSetsAnEmittedKeyOwnsItFromThenOn) {
  defineBox();
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extBox", 40));
  view.update(folly::dynamic::object("width", 90));
  EXPECT_EQ(view.frame.width, 90);
  view.update(folly::dynamic::object("extBox", 50));
  EXPECT_EQ(view.frame.width, 90);
  EXPECT_EQ(view.frame.height, 50);
}

TEST_F(LoomExtensionsTest, HooksSeeTheLifeOfAProp) {
  std::vector<std::string> events;
  const auto error = loom::defineExtension("test.hooks", [&events](loom::Extension& ext) {
    ext.defineProp("extWatched")
        .onAdded([&events](const loom::NodeRef& node, const loom::PropValue& value) {
          events.push_back("set " + std::to_string(node.tag) + " " + std::to_string(int(value.asDouble())));
        })
        .onChanged([&events](const loom::NodeRef&, const loom::PropValue& from, const loom::PropValue& to) {
          events.push_back("change " + std::to_string(int(from.asDouble())) + " " + std::to_string(int(to.asDouble())));
        })
        .onRemoved([&events](const loom::NodeRef& node) { events.push_back("remove " + std::to_string(node.tag)); });
  });
  ASSERT_EQ(error, "");
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extWatched", 1));
  view.update(folly::dynamic::object("extWatched", 2));
  view.update(folly::dynamic::object("extWatched", 2));
  view.update(folly::dynamic::object("extWatched", nullptr));
  EXPECT_EQ(events, (std::vector<std::string>{"set 2 1", "change 1 2", "remove 2"}));
}

TEST_F(LoomExtensionsTest, ADeletedNodeRemovesItsProps) {
  int removed = 0;
  ASSERT_EQ(
      loom::defineExtension(
          "test.deleted",
          [&removed](loom::Extension& ext) {
            ext.defineProp("extDeleted").onRemoved([&removed](const loom::NodeRef&) { ++removed; });
          }),
      "");
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extDeleted", 1));
  view.renderer->completeRoot(1, {});
  EXPECT_EQ(removed, 1);
}

TEST_F(LoomExtensionsTest, APropFlagsTellLoomWhatItDoes) {
  ASSERT_EQ(
      loom::defineExtension(
          "test.flags",
          [](loom::Extension& ext) {
            ext.defineProp("extGlow").repaintOnly().needsNativeView(false);
            ext.defineProp("extGap").affectsLayout(true);
          }),
      "");
  const auto glow = LoomPropKeys::idOf("extGlow");
  const auto gap = LoomPropKeys::idOf("extGap");
  EXPECT_TRUE(LoomPropKeys::has(glow, kLoomKeyPaintLane));
  EXPECT_TRUE(LoomPropKeys::has(glow, kLoomKeyPaintWithoutView));
  EXPECT_FALSE(LoomPropKeys::has(glow, kLoomKeyLayoutShape));
  EXPECT_TRUE(LoomPropKeys::has(gap, kLoomKeyLayoutShape));
}

/** A surface the way the binding makes it: work submitted to its commit thread runs at once. */
std::shared_ptr<LoomExtensionSurface> makeSurface(ExtensionRenderer& view) {
  auto surface = std::make_shared<LoomExtensionSurface>();
  surface->surface = 1;
  surface->submit = [](std::function<void()> work) { work(); };
  LoomExtensions::attach(*surface, *view.renderer);
  return surface;
}

TEST_F(LoomExtensionsTest, AChannelHandlerReadsAndChangesTheTree) {
  std::string component;
  std::vector<Tag> children;
  std::optional<loom::LayoutSize> before;
  ASSERT_EQ(
      loom::defineExtension(
          "test.channel",
          [&](loom::Extension& ext) {
            ext.messageChannel("test.resize", [&](loom::NodeTree& tree, const loom::ChannelMessage& message) {
              component = tree.componentNameOf(message.tag).value_or("");
              children = tree.childrenOf(tree.rootTag());
              before = tree.layoutSizeOf(message.tag);
              loom::Props patch;
              patch.set(loom::Key::Width, message.words.at(0));
              tree.updateProps(message.tag, patch);
              tree.applyChanges();
            });
          }),
      "");
  ExtensionRenderer view;
  view.create(folly::dynamic::object("width", 40)("height", 10));
  auto surface = makeSurface(view);
  const auto channel = LoomExtensions::channelIndex("test.resize");
  ASSERT_GE(channel, 0);
  loom::ChannelMessage message;
  message.tag = 2;
  message.words = {75};
  LoomExtensions::deliver(channel, *surface, *view.renderer, message);
  EXPECT_EQ(component, "RCTView");
  EXPECT_EQ(children, std::vector<Tag>{2});
  ASSERT_TRUE(before.has_value());
  EXPECT_EQ(before->width, 40);
  EXPECT_EQ(view.frame.width, 75);
}

TEST_F(LoomExtensionsTest, ATreeLaysOutASubtreeOnItsOwn) {
  std::optional<loom::LayoutSize> size;
  ASSERT_EQ(
      loom::defineExtension(
          "test.subtree",
          [&](loom::Extension& ext) {
            ext.messageChannel("test.measure", [&](loom::NodeTree& tree, const loom::ChannelMessage& message) {
              size = tree.measureSubtree(message.tag, 120, false);
            });
          }),
      "");
  ExtensionRenderer view;
  view.create(folly::dynamic::object("height", 30));
  auto surface = makeSurface(view);
  loom::ChannelMessage message;
  message.tag = 2;
  LoomExtensions::deliver(LoomExtensions::channelIndex("test.measure"), *surface, *view.renderer, message);
  ASSERT_TRUE(size.has_value());
  EXPECT_EQ(size->width, 120);
  EXPECT_EQ(size->height, 30);
}

TEST_F(LoomExtensionsTest, SurfaceStateIsKeptAndAPosterComesBackToTheCommitThread) {
  int total = 0;
  loom::CommitThreadPoster poster;
  ASSERT_EQ(
      loom::defineExtension(
          "test.state",
          [&](loom::Extension& ext) {
            ext.messageChannel("test.count", [&](loom::NodeTree& tree, const loom::ChannelMessage& message) {
              tree.surfaceState<int>("count") += static_cast<int>(message.words.at(0));
              total = tree.surfaceState<int>("count");
              poster = tree.commitThreadPoster();
            });
          }),
      "");
  ExtensionRenderer view;
  auto surface = makeSurface(view);
  const auto channel = LoomExtensions::channelIndex("test.count");
  loom::ChannelMessage message;
  message.words = {2};
  LoomExtensions::deliver(channel, *surface, *view.renderer, message);
  LoomExtensions::deliver(channel, *surface, *view.renderer, message);
  EXPECT_EQ(total, 4);
  int later = 0;
  poster([&later](loom::NodeTree& tree) { later = tree.surfaceState<int>("count"); });
  EXPECT_EQ(later, 4);
  surface.reset();
  later = -1;
  poster([&later](loom::NodeTree&) { later = 0; });
  EXPECT_EQ(later, -1); // the surface is gone: nothing runs
}

TEST_F(LoomExtensionsTest, HooksRunAfterLayoutAndWhenNodesAreDeleted) {
  int layouts = 0;
  std::vector<Tag> deleted;
  ASSERT_EQ(
      loom::defineExtension(
          "test.hooks2",
          [&](loom::Extension& ext) {
            ext.afterEachLayout([&layouts](loom::NodeTree&) { ++layouts; });
            ext.onNodesDeleted([&deleted](loom::NodeTree&, const std::vector<Tag>& tags) { deleted = tags; });
          }),
      "");
  ExtensionRenderer view;
  auto surface = makeSurface(view);
  view.create(folly::dynamic::object("width", 10));
  const int afterCreate = layouts;
  EXPECT_GE(afterCreate, 1);
  view.update(folly::dynamic::object("width", 20));
  EXPECT_GT(layouts, afterCreate);
  LoomExtensions::nodesDeleted(*surface, *view.renderer, {2});
  EXPECT_EQ(deleted, std::vector<Tag>{2});
}

TEST_F(LoomExtensionsTest, JavaScriptCallsAFunction) {
  ASSERT_EQ(
      loom::defineExtension(
          "test.functions",
          [](loom::Extension& ext) {
            ext.callableFromJs("test.double", [](const std::vector<loom::PropValue>& args) {
              return loom::PropValue(args.at(0).asDouble() * 2);
            });
          }),
      "");
  loom::PropValue result;
  ASSERT_TRUE(LoomExtensions::callFunction("test.double", {loom::PropValue(21.0)}, result));
  EXPECT_EQ(result.asDouble(), 42);
  EXPECT_FALSE(LoomExtensions::callFunction("test.missing", {}, result));
}

TEST_F(LoomExtensionsTest, AChannelOrFunctionNameIsDefinedOnce) {
  ASSERT_EQ(
      loom::defineExtension(
          "test.once",
          [](loom::Extension& ext) {
            ext.messageChannel("test.shared", [](loom::NodeTree&, const loom::ChannelMessage&) {});
            ext.callableFromJs("test.sharedFn", [](const std::vector<loom::PropValue>&) { return loom::PropValue(); });
          }),
      "");
  EXPECT_NE(
      loom::defineExtension(
          "test.again", [](loom::Extension& ext) { ext.messageChannel("test.shared", [](loom::NodeTree&, const loom::ChannelMessage&) {}); })
          .find("test.once"),
      std::string::npos);
  EXPECT_NE(
      loom::defineExtension(
          "test.again2",
          [](loom::Extension& ext) {
            ext.callableFromJs("test.sharedFn", [](const std::vector<loom::PropValue>&) { return loom::PropValue(); });
          })
          .find("test.once"),
      std::string::npos);
}

TEST_F(LoomExtensionsTest, ConflictsAreRefusedNamingBothExtensions) {
  ASSERT_EQ(loom::defineExtension("test.first", [](loom::Extension& ext) { ext.defineProp("extShared"); }), "");
  const auto error = loom::defineExtension("test.second", [](loom::Extension& ext) { ext.defineProp("extShared"); });
  EXPECT_NE(error.find("test.first"), std::string::npos);
  EXPECT_NE(error.find("test.second"), std::string::npos);
  EXPECT_NE(error.find("extShared"), std::string::npos);
}

TEST_F(LoomExtensionsTest, ADefinitionThatReplacesTakesAPropOver) {
  defineBox();
  ASSERT_EQ(
      loom::defineExtension(
          "test.bigger",
          [](loom::Extension& ext) {
            ext.defineProp("extBox").takesOver().affectsLayout(true).expand(
                [](const loom::PropValue& side, const loom::Environment&, loom::ExpandedProps& emit) {
                  emit.set(loom::Key::Width, side.asDouble() * 2);
                });
          }),
      "");
  ExtensionRenderer view;
  view.create(folly::dynamic::object("extBox", 10));
  EXPECT_EQ(view.frame.width, 20);
}

TEST_F(LoomExtensionsTest, AReactNativePropCannotBeRedefined) {
  const auto error = loom::defineExtension("test.rn", [](loom::Extension& ext) { ext.defineProp("opacity"); });
  EXPECT_NE(error.find("React Native"), std::string::npos);
}

TEST_F(LoomExtensionsTest, ARequirementMustBeDefinedFirst) {
  const auto error = loom::defineExtension("test.needy", [](loom::Extension& ext) { ext.requireExtension("test.missing"); });
  EXPECT_NE(error.find("test.missing"), std::string::npos);
}

TEST_F(LoomExtensionsTest, DefinitionsAfterARendererStartedAreRefused) {
  ExtensionRenderer view;
  const auto error = loom::defineExtension("test.late", [](loom::Extension& ext) { ext.defineProp("extLate"); });
  EXPECT_NE(error.find("after Loom started"), std::string::npos);
}

} // namespace
} // namespace facebook::react
