/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/*
 * Differential oracle: the layout frames of random View trees, laid out by Fabric's own `ViewShadowNode`
 * (Yoga through `LayoutableShadowNode::layoutTree`) and by `LoomRenderer`, must agree node for node. A second test
 * edits such a tree over several commits and applies Loom's mount batches to a model of the native views: after every
 * commit the mounted tree (views, order, frames) must be the tree Fabric lays out for the same edits.
 * The suite runs in both JavaScript thread modes (`LOOM_TEST_JS_THREAD`).
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <folly/json.h>
#include <gtest/gtest.h>
#include <yoga/node/LayoutResults.h>

#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/element/ComponentBuilder.h>
#include <react/renderer/element/Element.h>

#include <react/renderer/mounting/Differentiator.h>
#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/core/LoomViewClassification.h>
#include <react/renderer/loom/tests/LoomTestTraits.h>

#include "LoomOracleCommon.h"
#include "LoomOracleMount.h"

#include <yoga/event/event.h>

namespace facebook::yoga {
extern unsigned long gRoundedNodes;
}

namespace facebook::react {

using namespace oracle;

// Yoga's per-node layout events of the layout in progress: kLayout and kMeasure are work, the cached kinds are not.
static std::vector<std::pair<int, int>> gYogaEvents;
static void recordYogaEvents() {
  static bool subscribed = false;
  if (subscribed) return;
  subscribed = true;
  facebook::yoga::Event::subscribe([](YGNodeConstRef node, facebook::yoga::Event::Type type, facebook::yoga::Event::Data data) {
    if (type == facebook::yoga::Event::NodeLayout) {
      gYogaEvents.emplace_back(
          static_cast<int>(data.get<facebook::yoga::Event::NodeLayout>().layoutType), static_cast<int>(YGNodeGetChildCount(node)));
    }
  });
}

static int yogaWork(const std::vector<std::pair<int, int>>& events) {
  return static_cast<int>(std::count_if(events.begin(), events.end(), [](const auto& e) { return e.first == 0 || e.first == 1; }));
}

static std::string describeYogaEvents(const std::vector<std::pair<int, int>>& events) {
  std::string out;
  for (const auto& e : events) out += std::to_string(e.first) + ":" + std::to_string(e.second) + " ";
  return out;
}



// An animated `zIndex` between two whole numbers: Fabric's parser throws on it and the prop reads as unset. An exception
// that left the clone would stop the surface.
TEST(LoomLayoutOracleTest, APropTheParserThrowsOnReadsAsUnset) {
  const auto registry = fabricRegistry();
  const auto& descriptor = registry->at("View");
  const ContextContainer container;
  const PropsParserContext context{1, container};
  const auto props = descriptor.loomCloneProps(context, nullptr, [](const ComponentDescriptor::LoomPropFn& set) {
    set("zIndex", RawValue(folly::dynamic(3.27)));
    set("opacity", RawValue(folly::dynamic(0.5)));
  });
  ASSERT_NE(props, nullptr);
  const auto& view = static_cast<const ViewProps&>(*props);
  EXPECT_FALSE(view.zIndex.has_value());
  EXPECT_EQ(view.opacity, 0.5f);
}

TEST(LoomLayoutOracleTest, RandomViewTreesLayOutAsFabricDoes) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int mismatches = 0;
  for (unsigned seed = 1; seed <= 400 && mismatches < 5; ++seed) {
    Generator generator(seed);
    const Tree tree = generator.make(0);
    if (fabricBugShape(tree, seed)) continue;

    auto fabricRoot = buildFabric(builder, tree);
    LayoutContext context;
    context.pointScaleFactor = oracleScale();
    fabricRoot->layoutTree(context, LayoutConstraints{{0, 0}, {300, 400}, LayoutDirection::LeftToRight});
    std::vector<Frame> expected;
    collectFabric(*fabricRoot, 0, 0, expected);

    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
    renderer.setPointScaleFactor(oracleScale());
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    std::vector<Tag> order;
    const Tag top = createLoom(renderer, tree, next, order);
    renderer.completeRoot(1, {top});

    ASSERT_EQ(order.size(), expected.size());
    for (size_t index = 0; index < order.size(); ++index) {
      LoomRenderer::Metrics metrics;
      ASSERT_TRUE(renderer.metricsRelativeTo(order[index], 0, metrics, false));
      const auto& want = expected[index];
      if (!near(metrics.x, want.x) || !near(metrics.y, want.y) || !near(metrics.width, want.width) ||
          !near(metrics.height, want.height)) {
        ++mismatches;
        ADD_FAILURE() << "seed " << seed << " node " << index << ": Fabric (" << want.x << "," << want.y << " "
                      << want.width << "x" << want.height << ") Loom (" << metrics.x << "," << metrics.y << " "
                      << metrics.width << "x" << metrics.height << ")\n"
                      << jsonOf(tree);
        break;
      }
    }
  }
}



namespace {

/** Some childless nodes become measure leaves: no explicit size, the measure function decides it. */
Tree withMeasureLeaves(Tree tree, std::mt19937& random, bool isRoot = true) {
  if (tree.children.empty() && !isRoot && std::uniform_int_distribution<int>(0, 99)(random) < 35) {
    tree.props.erase("width");
    tree.props.erase("height");
    tree.props.erase("aspectRatio");
    // A resolved flex basis is cached by Yoga and Fabric does not reset it when a node only becomes dirty.
    tree.props.erase("flex");
    tree.props.erase("flexBasis");
    tree.props["measureLeaf"] = true;
    tree.props["nativeID"] = std::string(1 + std::uniform_int_distribution<int>(0, 25)(random), 'a');
  }
  for (auto& child : tree.children) {
    child = withMeasureLeaves(std::move(child), random, false);
  }
  return tree;
}

/** The frames Loom lays `tree` out to when it is mounted from scratch, in `listNodes` order. */
std::vector<Frame> loomFreshLayout(const Tree& tree) {
  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  std::shared_ptr<const ComponentDescriptorRegistry> compatRegistry;
  renderer.setCompat(oracleCompat(compatRegistry));
  renderer.setPointScaleFactor(oracleScale());
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  Tag next = 2;
  MountedTree root = createMounted(renderer, tree, next);
  renderer.completeRoot(1, {root.tag});
  std::vector<MountedTree*> nodes;
  listNodes(root, nodes);
  std::vector<Frame> frames;
  for (auto* node : nodes) {
    frames.push_back(mounted.absolute(node->tag));
  }
  return frames;
}

} // namespace

TEST(LoomLayoutOracleTest, EditedTreesMountAsFabricLaysThemOut) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int failures = 0;
  for (unsigned seed = 1; seed <= 150 && failures < 3; ++seed) {
    if (const char* only = std::getenv("ORACLE_SEED"); only != nullptr && seed != static_cast<unsigned>(std::atoi(only))) continue;
    std::mt19937 random(seed * 7919u);
    const auto pick = [&](size_t count) { return std::uniform_int_distribution<size_t>(0, count - 1)(random); };

    MountedViews mounted;
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
    std::shared_ptr<const ComponentDescriptorRegistry> compatRegistry;
    renderer.setCompat(oracleCompat(compatRegistry));
    renderer.setPointScaleFactor(oracleScale());
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    Generator generator(seed);
    MountedTree root = createMounted(renderer, withMeasureLeaves(generator.make(0), random), next);
    renderer.completeRoot(1, {root.tag});
    FabricMirror mirror(builder, root);
    recordYogaEvents();
    gYogaEvents.clear();
    mirror.layout();

    std::string editLog;
    for (int step = 0; step < 6 && failures < 3; ++step) {
      for (int edit = 0, edits = 1 + static_cast<int>(pick(3)); edit < edits; ++edit) {
        std::vector<MountedTree*> nodes;
        listNodes(root, nodes);
        auto& target = *nodes[pick(nodes.size())];
        const auto choice = pick(5);
        editLog += "[" + std::to_string(choice) + " on " + std::to_string(target.tag) + "] ";
        switch (choice) {
          case 0:
            if (&target != &root && !isMeasureLeaf(target.props)) {
              const double width = static_cast<double>(10 + pick(110));
              target.props["width"] = width;
              renderer.cloneNodeWithNewProps(target.tag, folly::dynamic::object("width", width));
              mirror.setProps(target.tag, target.props);
            }
            break;
          case 1:
            if (!target.children.empty()) {
              target.children.erase(target.children.begin() + pick(target.children.size()));
              renderer.setChildren(target.tag, tagsOf(target));
              mirror.setChildren(target);
            }
            break;
          case 2:
            if (target.children.size() < 4 && !isMeasureLeaf(target.props)) {
              Generator child(seed * 31 + step * 7 + edit);
              target.children.insert(
                  target.children.begin() + pick(target.children.size() + 1),
                  createMounted(renderer, child.make(2), next));
              renderer.setChildren(target.tag, tagsOf(target));
              mirror.setChildren(target);
            }
            break;
          case 4:
            if (isMeasureLeaf(target.props)) {
              const std::string text(1 + pick(30), 'b');
              target.props["nativeID"] = text;
              renderer.cloneNodeWithNewProps(target.tag, folly::dynamic::object("nativeID", text));
              mirror.setProps(target.tag, target.props);
            }
            break;
          default:
            if (target.children.size() > 1) {
              std::shuffle(target.children.begin(), target.children.end(), random);
              renderer.setChildren(target.tag, tagsOf(target));
              mirror.setChildren(target);
            }
        }
      }
      gYogaEvents.clear();
      renderer.completeRoot(1, {root.tag});
      auto loomEvents = gYogaEvents;
      // Loom lays out from its surface node, which Fabric's tree has no counterpart of: the last event is its own.
      if (!loomEvents.empty()) loomEvents.pop_back();
      gYogaEvents.clear();
      const auto incremental = mirror.layout();
      const auto fabricEvents = gYogaEvents;
      const std::vector<Frame> expected = mirror.fresh(root);
      if (fabricBugShape(plain(root), seed)) continue;
      std::vector<MountedTree*> nodes;
      listNodes(root, nodes);

      std::string problem;
      if (nodes.size() != expected.size() || mounted.views.size() != nodes.size() + 1) {
        problem = "mounted " + std::to_string(mounted.views.size()) + " views for " + std::to_string(nodes.size()) + " nodes";
      }
      for (size_t index = 0; problem.empty() && index < nodes.size(); ++index) {
        const auto it = mounted.views.find(nodes[index]->tag);
        if (it == mounted.views.end() || it->second.children != mountOrderOf(*nodes[index])) {
          problem = "tag " + std::to_string(nodes[index]->tag) + " has the wrong children";
          break;
        }
        const auto got = mounted.absolute(nodes[index]->tag);
        const auto& want = expected[index];
        // The tree's root is sized by its surface: Fabric leaves its own size unrounded after a layout Yoga served from its
        // cache, and never reads it.
        const bool sizeMatters = index != 0;
        // Where Fabric's own incremental layout is path dependent, Loom takes either it or the layout from scratch.
        const auto& inc = incremental[index];
        const bool matchesIncremental = near(got.x, inc.x) && near(got.y, inc.y) && (!sizeMatters || (near(got.width, inc.width) && near(got.height, inc.height)));
        if (!matchesIncremental && !(near(got.x, want.x) && near(got.y, want.y) && (!sizeMatters || (near(got.width, want.width) && near(got.height, want.height))))) {
          problem = "tag " + std::to_string(nodes[index]->tag) + " Fabric (" + std::to_string(want.x) + "," + std::to_string(want.y) +
              " " + std::to_string(want.width) + "x" + std::to_string(want.height) + ") mounted (" + std::to_string(got.x) + "," +
              std::to_string(got.y) + " " + std::to_string(got.width) + "x" + std::to_string(got.height) + ")";
        }
      }
      if (std::getenv("DIAG") != nullptr && !problem.empty()) {
        const auto loomFresh = loomFreshLayout(plain(root));
        std::string diverging;
        for (size_t index = 1; index < nodes.size(); ++index) {
          const auto got = mounted.absolute(nodes[index]->tag);
          const auto& want = loomFresh[index];
          if (!(near(got.x, want.x) && near(got.y, want.y) && near(got.width, want.width) && near(got.height, want.height))) {
            diverging += " " + std::to_string(nodes[index]->tag);
          }
        }
        problem += "\nLoom incremental differs from Loom fresh at tags:" + diverging + "\nedits " + editLog;
      }
      if (problem.empty() && yogaWork(loomEvents) > yogaWork(fabricEvents)) {
        problem = "Loom did " + std::to_string(yogaWork(loomEvents)) + " layout/measure passes, Fabric " + std::to_string(yogaWork(fabricEvents)) +
            "\nedits " + editLog + "\nloom   " + describeYogaEvents(loomEvents) + "\nfabric " + describeYogaEvents(fabricEvents);
      }
      if (!problem.empty()) {
        ++failures;
        ADD_FAILURE() << "seed " << seed << " step " << step << ": " << problem << "\n" << jsonOf(plain(root));
      }
    }
  }
}

namespace {

/** A tree whose views may be flattened: no `collapsable: false`, and a random subset of props that force a native view. */
Tree withFlattening(Tree tree, std::mt19937& random) {
  const auto chance = [&](int percent) { return std::uniform_int_distribution<int>(0, 99)(random) < percent; };
  tree.props.erase("collapsable");
  if (chance(25)) tree.props["backgroundColor"] = 4294901760.0;
  if (chance(8)) {
    tree.props["borderWidth"] = 2.0;
    tree.props["borderColor"] = 4278255360.0;
  }
  if (chance(8)) tree.props["opacity"] = 0.5;
  if (chance(6)) tree.props["zIndex"] = 1.0;
  if (chance(5)) tree.props["nativeID"] = "id";
  if (chance(5)) tree.props["collapsable"] = false;
  if (chance(5)) tree.props["collapsableChildren"] = false;
  for (auto& child : tree.children) {
    child = withFlattening(std::move(child), random);
  }
  return tree;
}

struct FabricMount {
  std::map<Tag, Tag> parent;
  std::map<Tag, std::map<int, Tag>> children;
  std::map<Tag, Frame> frames;
  std::map<Tag, LayoutMetrics> metrics;
};

/** The native views Fabric would mount for the tree: what `calculateShadowViewMutations` inserts under which parent. */
FabricMount fabricMount(const ComponentBuilder& builder, const Tree& tree, bool rtl) {
  Tag next = 2;
  struct Local {
    static std::shared_ptr<ViewShadowNode> build(const ComponentBuilder& builder, const Tree& tree, Tag& next) {
      const Tag tag = next++;
      std::vector<std::shared_ptr<ViewShadowNode>> children;
      for (const auto& child : tree.children) {
        children.push_back(build(builder, child, next));
      }
      auto props = std::make_shared<ViewProps>(loom_detail::parseViewProps(tree.props));
      auto node = builder.build(Element<ViewShadowNode>().tag(tag).surfaceId(1).props([props] { return props; }));
      for (const auto& child : children) {
        node->appendChild(child);
      }
      return node;
    }
  };
  auto top = Local::build(builder, tree, next);
  auto rootProps = std::make_shared<ViewProps>(
      loom_detail::parseViewProps(folly::dynamic::object("collapsable", false)("width", 300.0)("height", 400.0)));
  auto root = builder.build(Element<ViewShadowNode>().tag(1).surfaceId(1).props([rootProps] { return rootProps; }));
  root->appendChild(top);
  LayoutContext context;
  context.pointScaleFactor = oracleScale();
  root->layoutTree(
      context,
      LayoutConstraints{{0, 0}, {300, 400}, rtl ? LayoutDirection::RightToLeft : LayoutDirection::LeftToRight});
  auto empty = root->clone({.children = std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>()});

  FabricMount mount;
  for (const auto& mutation : calculateShadowViewMutations(*empty, *root)) {
    if (mutation.type == ShadowViewMutation::Insert) {
      const Tag tag = mutation.newChildShadowView.tag;
      mount.parent[tag] = mutation.parentTag;
      mount.children[mutation.parentTag][mutation.index] = tag;
      const auto& frame = mutation.newChildShadowView.layoutMetrics.frame;
      mount.frames[tag] = {frame.origin.x, frame.origin.y, frame.size.width, frame.size.height};
      mount.metrics[tag] = mutation.newChildShadowView.layoutMetrics;
    }
  }
  return mount;
}

} // namespace

TEST(LoomLayoutOracleTest, FlattenedTreesMountWithFabricsParentage) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int failures = 0;
  for (unsigned seed = 1; seed <= 300 && failures < 3; ++seed) {
    std::mt19937 random(seed * 104729u);
    Generator generator(seed);
    generator.contents = true;
    const Tree tree = withFlattening(generator.make(0), random);
    if (fabricBugShape(tree, seed)) continue;
    const FabricMount expected = fabricMount(builder, tree, false);

    MountedViews mounted;
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
    renderer.setPointScaleFactor(oracleScale());
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    std::vector<Tag> order;
    const Tag top = createLoom(renderer, tree, next, order);
    renderer.completeRoot(1, {top});

    std::string problem;
    size_t createdViews = 0;
    for (const auto& entry : mounted.views) createdViews += entry.second.created && entry.first != 1 ? 1 : 0;
    if (createdViews != expected.parent.size()) {
      problem = "Loom mounted " + std::to_string(createdViews) + " views, Fabric " + std::to_string(expected.parent.size());
      for (const auto& entry : mounted.views) {
        if (entry.second.created && entry.first != 1 && expected.parent.count(entry.first) == 0) problem += "; only Loom: " + std::to_string(entry.first);
      }
      for (const auto& entry : expected.parent) {
        if (mounted.views.count(entry.first) == 0 || !mounted.views.at(entry.first).created) problem += "; only Fabric: " + std::to_string(entry.first);
      }
    }
    for (const auto& [tag, parent] : expected.parent) {
      if (!problem.empty()) break;
      const auto it = mounted.views.find(tag);
      if (it == mounted.views.end()) {
        problem = "tag " + std::to_string(tag) + " is not mounted by Loom";
      } else if (it->second.parent != parent) {
        problem = "tag " + std::to_string(tag) + " is under " + std::to_string(it->second.parent) + ", Fabric mounts it under " + std::to_string(parent);
      } else {
        Frame want;
        for (Tag current = tag; expected.frames.count(current) != 0; current = expected.parent.at(current)) {
          const auto& frame = expected.frames.at(current);
          want.x += frame.x;
          want.y += frame.y;
          if (current == tag) {
            want.width = frame.width;
            want.height = frame.height;
          }
        }
        const auto got = mounted.absolute(tag);
        if (!(near(got.x, want.x) && near(got.y, want.y) && near(got.width, want.width) && near(got.height, want.height))) {
          problem = "tag " + std::to_string(tag) + " frame differs from Fabric's";
        }
        // The rest of the LayoutMetrics a view receives (Fabric fills them from Yoga).
        const auto& metrics = expected.metrics.at(tag);
        const auto& view = it->second;
        const auto edges = [](const EdgeInsets& e) { return std::array<float, 4>{e.left, e.top, e.right, e.bottom}; };
        const auto sameEdges = [](const std::array<float, 4>& a, const std::array<float, 4>& b) {
          for (size_t i = 0; i < 4; ++i) {
            if (!near(a[i], b[i])) return false;
          }
          return true;
        };
        if (problem.empty() && !sameEdges(view.contentInsets, edges(metrics.contentInsets))) {
          problem = "tag " + std::to_string(tag) + " content insets differ from Fabric's";
        }
        if (problem.empty() && !sameEdges(view.borderWidths, edges(metrics.borderWidth))) {
          problem = "tag " + std::to_string(tag) + " border widths differ from Fabric's";
        }
        if (problem.empty() && !sameEdges(view.overflowInsets, edges(metrics.overflowInset))) {
          problem = "tag " + std::to_string(tag) + " overflow insets differ from Fabric's";
        }
        if (problem.empty() && view.displayType != static_cast<int>(metrics.displayType)) {
          problem = "tag " + std::to_string(tag) + " display type differs from Fabric's";
        }
        if (problem.empty() && view.rightToLeft != (metrics.layoutDirection == LayoutDirection::RightToLeft)) {
          problem = "tag " + std::to_string(tag) + " layout direction differs from Fabric's";
        }
      }
    }
    for (const auto& [parent, byIndex] : expected.children) {
      if (!problem.empty()) break;
      std::vector<Tag> want;
      for (const auto& entry : byIndex) want.push_back(entry.second);
      if (mounted.views.at(parent).children != want) {
        problem = "children of " + std::to_string(parent) + " are ordered differently";
      }
    }
    if (!problem.empty()) {
      ++failures;
      ADD_FAILURE() << "seed " << seed << ": " << problem << "\n" << jsonOf(tree);
    }
  }
}

// Prop edits that turn views into native views and back across commits: parentage, order, frames and the number of
// mutations a host applies follow Fabric's `calculateShadowViewMutations` between consecutive trees.
TEST(LoomLayoutOracleTest, FlatteningEditsMountAsFabricsMutations) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int failures = 0;
  for (unsigned seed = 1; seed <= 150 && failures < 3; ++seed) {
    std::mt19937 random(seed * 15485863u);
    const auto pick = [&](size_t count) { return std::uniform_int_distribution<size_t>(0, count - 1)(random); };

    MountedViews mounted;
    std::map<int, int> loomCounts;
    std::string loomOps;
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [&](SurfaceId, LoomMountBatch batch) {
      for (const auto& operation : batch.operations) {
        std::visit(
            [&](const auto& op) {
              using T = std::decay_t<decltype(op)>;
              if constexpr (std::is_same_v<T, DirectCreateOperation>) ++loomCounts[ShadowViewMutation::Create];
              if constexpr (std::is_same_v<T, DirectDeleteOperation>) ++loomCounts[ShadowViewMutation::Delete];
              if constexpr (std::is_same_v<T, DirectInsertOperation>) { ++loomCounts[ShadowViewMutation::Insert]; loomOps += " I" + std::to_string(op.tag) + "@" + std::to_string(op.parentTag) + "[" + std::to_string(op.index) + "]"; }
              if constexpr (std::is_same_v<T, DirectRemoveOperation>) { ++loomCounts[ShadowViewMutation::Remove]; loomOps += " R" + std::to_string(op.tag) + "@" + std::to_string(op.parentTag); }
            },
            operation);
      }
      mounted.apply(batch);
    };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
    renderer.setPointScaleFactor(oracleScale());
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    Generator generator(seed);
    generator.contents = true;
    const Tree wrapper{folly::dynamic::object("collapsable", false)("width", 300)("height", 400), {withFlattening(generator.make(0), random)}};
    MountedTree root = createMounted(renderer, wrapper, next);
    renderer.completeRoot(1, {root.tag});
    FabricMirror mirror(builder, root);
    mirror.layout();

    FabricNative native;
    {
      auto top = std::static_pointer_cast<const ViewShadowNode>(mirror.root());
      auto empty = top->clone({.children = std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>()});
      native.apply(calculateShadowViewMutations(*empty, *top));
    }

    std::string editLog;
    for (int step = 0; step < 6 && failures < 3; ++step) {
      const auto before = std::static_pointer_cast<const ViewShadowNode>(mirror.root());
      for (int edit = 0, edits = 1 + static_cast<int>(pick(3)); edit < edits; ++edit) {
        std::vector<MountedTree*> nodes;
        listNodes(root, nodes);
        auto& target = *nodes[1 + pick(nodes.size() - 1)];
        const auto choice = pick(10);
        editLog += "[" + std::to_string(choice) + " on " + std::to_string(target.tag) + "] ";
        folly::dynamic change = folly::dynamic::object();
        const auto toggle = [&](const char* key, const folly::dynamic& on) {
          if (target.props.count(key) != 0) {
            target.props.erase(key);
            change[key] = nullptr;
          } else {
            target.props[key] = on;
            change[key] = on;
          }
        };
        switch (choice) {
          case 0: toggle("backgroundColor", 4294901760.0); break;
          case 1: toggle("opacity", 0.5); break;
          case 2: toggle("zIndex", 1.0); break;
          case 3: toggle("nativeID", "id"); break;
          case 4: toggle("collapsable", false); break;
          case 5:
            // Fabric keeps a flex child's cached flex basis when only its padding or border changes (its dirty flag
            // is set without resetting the basis), so the incremental layout goes stale; those nodes are left alone.
            if (target.props.count("flexBasis") == 0 && (target.props.count("flex") == 0 || target.props["flex"] == 0)) toggle("borderWidth", 2.0);
            break;
          case 6: toggle("collapsableChildren", false); break;
          case 7: toggle("display", "contents"); break;
          case 8:
          case 9: toggle("display", "none"); break;
          default: toggle("backgroundColor", 4278255360.0);
        }
        renderer.cloneNodeWithNewProps(target.tag, change);
        mirror.setProps(target.tag, target.props);
      }
      loomCounts.clear();
      loomOps.clear();
      renderer.completeRoot(1, {root.tag});
      mirror.layout();
      const auto after = std::static_pointer_cast<const ViewShadowNode>(mirror.root());
      FabricNative previous = native;
      const auto mutations = calculateShadowViewMutations(*before, *after);
      native.counts.clear();
      native.apply(mutations);
      if (fabricBugShape(plain(root), seed)) continue;

      std::vector<MountedTree*> nodes;
      listNodes(root, nodes);
      // Fabric's incremental frames are the reference; where its cached subtrees kept an earlier rounding, a layout from
      // scratch is the other frame Loom may take.
      std::map<Tag, Frame> freshFrames;
      {
        const auto frames = mirror.fresh(root);
        for (size_t index = 0; index < nodes.size() && index < frames.size(); ++index) freshFrames[nodes[index]->tag] = frames[index];
      }
      std::string problem;
      size_t loomViews = 0;
      for (const auto& entry : mounted.views) loomViews += entry.second.created && entry.first > 2 ? 1 : 0;
      if (loomViews != native.local.size()) {
        problem = "Loom holds " + std::to_string(loomViews) + " views, Fabric " + std::to_string(native.local.size());
        for (const auto& entry : mounted.views) {
          if (entry.second.created && entry.first > 2 && native.local.count(entry.first) == 0) problem += "; only Loom: " + std::to_string(entry.first);
        }
        for (const auto& entry : native.local) {
          if (mounted.views.count(entry.first) == 0 || !mounted.views.at(entry.first).created) problem += "; only Fabric: " + std::to_string(entry.first);
        }
      }
      for (const auto& [tag, parentTag] : native.parent) {
        if (!problem.empty()) break;
        const auto it = mounted.views.find(tag);
        if (it == mounted.views.end() || !it->second.created) {
          problem = "tag " + std::to_string(tag) + " is not mounted by Loom";
        } else if (it->second.parent != parentTag) {
          problem = "tag " + std::to_string(tag) + " is under " + std::to_string(it->second.parent) + ", Fabric mounts it under " + std::to_string(parentTag);
        } else {
          const Frame want = native.absolute(tag);
          const Frame got = mounted.absolute(tag);
          const auto fresh = freshFrames.find(tag);
          const bool matchesFresh = fresh != freshFrames.end() && near(got.x, fresh->second.x) && near(got.y, fresh->second.y) &&
              near(got.width, fresh->second.width) && near(got.height, fresh->second.height);
          if (!matchesFresh && !(near(got.x, want.x) && near(got.y, want.y) && near(got.width, want.width) && near(got.height, want.height))) {
            problem = "tag " + std::to_string(tag) + " frame differs from Fabric's: Fabric " + std::to_string(want.x) + "," + std::to_string(want.y) + " " +
                std::to_string(want.width) + "x" + std::to_string(want.height) + " Loom " + std::to_string(got.x) + "," + std::to_string(got.y) + " " +
                std::to_string(got.width) + "x" + std::to_string(got.height);
          }
        }
      }
      for (const auto& [parentTag, list] : native.children) {
        if (!problem.empty()) break;
        if (!list.empty() && mounted.views.at(parentTag).children != list) {
          problem = "children of " + std::to_string(parentTag) + " are ordered differently";
        }
      }
      if (problem.empty()) {
        const auto count = [](const std::map<int, int>& counts, int type) { return counts.count(type) != 0 ? counts.at(type) : 0; };
        const int fabricMoves = count(native.counts, ShadowViewMutation::Insert) + count(native.counts, ShadowViewMutation::Remove);
        const int loomMoves = count(loomCounts, ShadowViewMutation::Insert) + count(loomCounts, ShadowViewMutation::Remove);
        if (count(loomCounts, ShadowViewMutation::Create) != count(native.counts, ShadowViewMutation::Create) ||
            count(loomCounts, ShadowViewMutation::Delete) != count(native.counts, ShadowViewMutation::Delete) || loomMoves > fabricMoves) {
          problem = "mutations: Loom create " + std::to_string(count(loomCounts, ShadowViewMutation::Create)) + " delete " +
              std::to_string(count(loomCounts, ShadowViewMutation::Delete)) + " insert+remove " + std::to_string(loomMoves) + ", Fabric create " +
              std::to_string(count(native.counts, ShadowViewMutation::Create)) + " delete " + std::to_string(count(native.counts, ShadowViewMutation::Delete)) +
              " insert+remove " + std::to_string(fabricMoves) + "\nLoom ops" + loomOps + "\nFabric:";
          for (const auto& m : mutations) {
            if (m.type == ShadowViewMutation::Insert) problem += " I" + std::to_string(m.newChildShadowView.tag) + "@" + std::to_string(m.parentTag) + "[" + std::to_string(m.index) + "]";
            if (m.type == ShadowViewMutation::Remove) problem += " R" + std::to_string(m.oldChildShadowView.tag) + "@" + std::to_string(m.parentTag) + "[" + std::to_string(m.index) + "]";
          }
        }
      }
      if (!problem.empty()) {
        ++failures;
        ADD_FAILURE() << "seed " << seed << " step " << step << ": " << problem << "\nedits " << editLog << "\n" << jsonOf(plain(root));
      }
    }
  }
}


namespace {

Tree withDirection(Tree tree, std::mt19937& random, bool isRoot = true) {
  const auto pick = [&](int high) { return std::uniform_int_distribution<int>(0, high)(random); };
  if (pick(3) == 0) tree.props["direction"] = pick(1) == 0 ? "rtl" : "ltr";
  if (pick(4) == 0) tree.props["flexDirection"] = "row";
  if (pick(5) == 0) tree.props["paddingStart"] = static_cast<double>(pick(20));
  if (!isRoot && pick(5) == 0) tree.props["marginEnd"] = static_cast<double>(pick(20));
  if (pick(6) == 0) tree.props["borderStartWidth"] = static_cast<double>(pick(4));
  if (tree.props.count("position") != 0 && tree.props["position"] == "absolute" && pick(2) == 0) {
    tree.props["start"] = static_cast<double>(pick(40));
  }
  for (auto& child : tree.children) {
    child = withDirection(std::move(child), random, false);
  }
  return tree;
}

} // namespace

TEST(LoomLayoutOracleTest, DirectionsResolveAsFabricResolvesThem) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int mismatches = 0;
  for (const bool rtl : {false, true}) {
    for (unsigned seed = 1; seed <= 250 && mismatches < 5; ++seed) {
      std::mt19937 random(seed * 15485863u);
      Generator generator(seed);
      const Tree tree = withDirection(generator.make(0), random);
      if (fabricBugShape(tree, seed)) continue;

      auto fabricRoot = buildFabric(builder, tree);
      LayoutContext context;
      context.pointScaleFactor = oracleScale();
      fabricRoot->layoutTree(
          context,
          LayoutConstraints{{0, 0}, {300, 400}, rtl ? LayoutDirection::RightToLeft : LayoutDirection::LeftToRight});
      std::vector<Frame> expected;
      collectFabric(*fabricRoot, 0, 0, expected);

      LoomRenderer::NativeOperations operations;
      operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
      operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
      operations.unregisterEventTarget = [](SurfaceId, Tag) {};
      LoomRenderer renderer(1, operations);
      renderer.setPointScaleFactor(oracleScale());
      renderer.setConstraints(300, 400, 300, 400, rtl);
      renderer.createNode(1, "Root", folly::dynamic::object());
      Tag next = 2;
      std::vector<Tag> order;
      const Tag top = createLoom(renderer, tree, next, order);
      renderer.completeRoot(1, {top});

      ASSERT_EQ(order.size(), expected.size());
      for (size_t index = 0; index < order.size(); ++index) {
        LoomRenderer::Metrics metrics;
        ASSERT_TRUE(renderer.metricsRelativeTo(order[index], 0, metrics, false));
        const auto& want = expected[index];
        if (!near(metrics.x, want.x) || !near(metrics.y, want.y) || !near(metrics.width, want.width) ||
            !near(metrics.height, want.height)) {
          ++mismatches;
          ADD_FAILURE() << (rtl ? "RTL app" : "LTR app") << ", seed " << seed << " node " << index << ": Fabric (" << want.x << ","
                        << want.y << " " << want.width << "x" << want.height << ") Loom (" << metrics.x << "," << metrics.y << " "
                        << metrics.width << "x" << metrics.height << ")\n"
                        << jsonOf(tree);
          break;
        }
      }
    }
  }
}


// Yoga divides the free space by the number of in-flow children for `space-around`; with only absolute children that
// is 0/0, and Fabric hands the host whatever frame results. Loom must hand the host the same, and measure the same.
// Host frames, transformed metrics and `measure`'s own origin of every node, against Fabric's.
static void expectMatchesFabric(const Tree& wrap, float width = 300, float height = 400) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  auto fabricRoot = buildFabric(builder, wrap);
  LayoutContext context;
  context.pointScaleFactor = oracleScale();
  fabricRoot->layoutTree(context, LayoutConstraints{{0, 0}, {width, height}, LayoutDirection::LeftToRight});
  std::vector<Frame> expected;
  collectFabric(*fabricRoot, 0, 0, expected);

  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  renderer.setPointScaleFactor(oracleScale());
  renderer.setConstraints(width, height, width, height);
  renderer.createNode(1, "Root", folly::dynamic::object());
  Tag next = 2;
  std::vector<Tag> order;
  const Tag top = createLoom(renderer, wrap, next, order);
  renderer.completeRoot(1, {top});

  ASSERT_EQ(order.size(), expected.size());
  std::vector<const ShadowNode*> nodes;
  std::function<void(const ShadowNode&)> list = [&](const ShadowNode& node) {
    nodes.push_back(&node);
    for (const auto& child : node.getChildren()) {
      list(*child);
    }
  };
  list(*fabricRoot);
  const auto same = [](float a, float b) {
    return (std::isnan(a) && std::isnan(b)) || a == b || std::abs(a - b) < 0.01f;
  };
  for (size_t index = 0; index < order.size(); ++index) {
    const auto& view = mounted.views.at(order[index]);
    const auto& want = expected[index];
    EXPECT_TRUE(same(view.width, want.width) && same(view.height, want.height))
        << "node " << index << ": host frame " << view.width << "x" << view.height << ", Fabric " << want.width << "x"
        << want.height;
    LoomRenderer::Metrics metrics;
    ASSERT_TRUE(renderer.metricsRelativeTo(order[index], 0, metrics));
    const auto fabric = LayoutableShadowNode::computeRelativeLayoutMetrics(
        nodes[index]->getFamily(), *fabricRoot, {.includeTransform = true}).frame;
    EXPECT_TRUE(
        same(metrics.x, fabric.origin.x) && same(metrics.y, fabric.origin.y) && same(metrics.width, fabric.size.width) &&
        same(metrics.height, fabric.size.height))
        << "node " << index << ": measure " << metrics.x << "," << metrics.y << " " << metrics.width << "x"
        << metrics.height << ", Fabric " << fabric.origin.x << "," << fabric.origin.y << " " << fabric.size.width << "x"
        << fabric.size.height;
    // `measure` reports the node's own layout origin in its parent: no transform, no scroll.
    LoomRenderer::Metrics local;
    ASSERT_TRUE(renderer.metricsRelativeTo(order[index], renderer.parentOf(order[index]), local, false, false));
    const auto origin = dynamic_cast<const LayoutableShadowNode&>(*nodes[index]).getLayoutMetrics().frame.origin;
    EXPECT_TRUE(same(local.x, origin.x) && same(local.y, origin.y))
        << "node " << index << ": own origin " << local.x << "," << local.y << ", Fabric " << origin.x << ","
        << origin.y;
  }
}

TEST(LoomLayoutOracleTest, TransformsMeasureAsFabricMeasuresThem) {
  const auto scale = folly::dynamic::array(folly::dynamic::object("scale", 1.5));
  const auto rotate = folly::dynamic::array(folly::dynamic::object("rotate", "30deg"), folly::dynamic::object("translateX", 7));
  Tree root;
  root.props = folly::dynamic::object("width", 300)("height", 400)("padding", 10)("collapsable", false);
  Tree centred;
  centred.props = folly::dynamic::object("width", 80)("height", 60)("margin", 12)("collapsable", false)("transform", scale);
  Tree withOrigin;
  withOrigin.props = folly::dynamic::object("width", 80)("height", 60)("marginLeft", 30)("collapsable", false)(
      "transform", rotate)("transformOrigin", folly::dynamic::array("0%", "100%", 0));
  Tree child;
  child.props = folly::dynamic::object("width", 20)("height", 20)("left", 4)("top", 3)("collapsable", false);
  Tree nested;
  nested.props = folly::dynamic::object("width", 100)("height", 70)("margin", 5)("collapsable", false)("transform", scale)(
      "transformOrigin", folly::dynamic::array(10, 20, 0));
  nested.children = {child};
  centred.children = {child};
  root.children = {centred, withOrigin, nested};
  expectMatchesFabric(root);
}

// A percentage translation is a fraction of the view's own size, around the centre or an explicit origin.
TEST(LoomLayoutOracleTest, PercentageTranslationsMeasureAsFabricMeasuresThem) {
  const auto shift = folly::dynamic::array(folly::dynamic::object("translateX", "50%"), folly::dynamic::object("translateY", "-25%"));
  const auto turn = folly::dynamic::array(folly::dynamic::object("rotate", "20deg"), folly::dynamic::object("translateX", "30%"));
  Tree root;
  root.props = folly::dynamic::object("width", 300)("height", 400)("padding", 10)("collapsable", false);
  Tree child;
  child.props = folly::dynamic::object("width", 20)("height", 20)("left", 4)("top", 3)("collapsable", false);
  Tree centred;
  centred.props = folly::dynamic::object("width", 80)("height", 60)("margin", 12)("collapsable", false)("transform", shift);
  centred.children = {child};
  Tree withOrigin;
  withOrigin.props = folly::dynamic::object("width", 120)("height", 50)("marginLeft", 30)("collapsable", false)("transform", turn)(
      "transformOrigin", folly::dynamic::array("25%", "100%", 0));
  withOrigin.children = {child};
  root.children = {centred, withOrigin};
  expectMatchesFabric(root);
}

// A length given as a string is a CSS number or a percentage, as Fabric reads it; any other string is no length.
TEST(LoomLayoutOracleTest, StringLengthsResolveAsFabricResolvesThem) {
  Tree root;
  root.props = folly::dynamic::object("width", 300)("height", 400)("collapsable", false);
  Tree row;
  row.props = folly::dynamic::object("flexDirection", "row")("gap", "10")("padding", "4")("collapsable", false);
  for (const char* width : {"50", "20%", "30px", "1e1", "+7.5", " 12 "}) {
    Tree child;
    child.props = folly::dynamic::object("width", width)("height", "25")("margin", "3")("collapsable", false);
    row.children.push_back(child);
  }
  root.children = {row};
  expectMatchesFabric(root);
}

// Fabric's relative layout metrics move a descendant by every ancestor's content origin, which for a ScrollView is its
// content offset carried through its own transform (an inverted list), plus nested scrolled ScrollViews.
TEST(LoomLayoutOracleTest, ScrolledScrollViewsMeasureAsFabricMeasuresThem) {
  const auto flip = folly::dynamic::array(folly::dynamic::object("scaleY", -1));
  const auto scale = folly::dynamic::array(folly::dynamic::object("scale", 1.5));
  const auto shift = folly::dynamic::array(folly::dynamic::object("translateX", 9));
  const auto leaf = [](double w, double h) {
    Tree tree;
    tree.props = folly::dynamic::object("width", w)("height", h)("collapsable", false);
    return tree;
  };
  const auto content = [&](std::vector<Tree> rows) {
    Tree tree;
    tree.props = folly::dynamic::object("collapsable", false);
    tree.children = std::move(rows);
    return tree;
  };
  const auto scroller = [&](folly::dynamic extra, double x, double y, std::vector<Tree> rows) {
    Tree tree;
    tree.props = folly::dynamic::object("width", 200)("height", 120)("collapsable", false)("oracleScroll", folly::dynamic::array(x, y));
    for (const auto& [key, value] : extra.items()) tree.props[key] = value;
    tree.children = {content(std::move(rows))};
    return tree;
  };
  const auto rows = [&]() { return std::vector<Tree>{leaf(180, 50), leaf(180, 60), leaf(90, 40)}; };

  const std::vector<folly::dynamic> variants{
      folly::dynamic::object(), folly::dynamic::object("transform", flip), folly::dynamic::object("transform", scale), folly::dynamic::object("transform", shift),
      folly::dynamic::object("transform", shift)("transformOrigin", folly::dynamic::array(30, 10, 0))};
  for (const auto& extra : variants) {
    Tree root;
    root.props = folly::dynamic::object("width", 300)("height", 400)("collapsable", false);
    root.children = {scroller(extra, 0, 35, rows())};
    expectMatchesFabric(root);
    // Nested: a horizontal scroller inside a scrolled one, both offset.
    Tree inner = scroller(folly::dynamic(folly::dynamic::object()), 12, 0, rows());
    inner.props["width"] = 150;
    Tree outer = scroller(extra, 0, 20, {leaf(100, 30), inner});
    Tree nested;
    nested.props = folly::dynamic::object("width", 300)("height", 400)("padding", 8)("collapsable", false);
    nested.children = {outer};
    expectMatchesFabric(nested);
  }
}

namespace {
bool sameFrame(const std::array<float, 4>& a, const std::array<float, 4>& b) {
  for (size_t i = 0; i < 4; ++i) {
    if (std::abs(a[i] - b[i]) > 0.001f) return false;
  }
  return true;
}

/** Each node's frame in its parent, from the absolute frames in pre-order. */
void relativeFrames(const MountedTree& tree, const std::vector<Frame>& absolute, size_t& index, float parentX, float parentY, std::map<Tag, std::array<float, 4>>& out) {
  const auto& frame = absolute[index++];
  out[tree.tag] = {frame.x - parentX, frame.y - parentY, frame.width, frame.height};
  for (const auto& child : tree.children) relativeFrames(child, absolute, index, frame.x, frame.y, out);
}

Tree withOnLayout(Tree tree) {
  tree.props["onLayout"] = true;
  for (auto& child : tree.children) child = withOnLayout(std::move(child));
  return tree;
}

} // namespace

// Fabric delivers `onLayout` for a node whose frame in its parent differs from the last one it dispatched, and only
// then: a change of anything else in the layout metrics (direction, display, insets) sends nothing. The frames are
// Loom's own layout (its parity with Fabric is checked by the tests above).
TEST(LoomLayoutOracleTest, LayoutEventsFollowTheFramesFabricWouldDispatch) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int failures = 0;
  for (unsigned seed = 1; seed <= 80 && failures < 3; ++seed) {
    std::mt19937 random(seed * 104729u);
    const auto pick = [&](size_t count) { return std::uniform_int_distribution<size_t>(0, count - 1)(random); };
    std::map<Tag, std::array<float, 4>> delivered;
    std::map<Tag, int> events;
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    operations.dispatchEvent = [&](SurfaceId, Tag tag, const std::string& name, folly::dynamic payload, RawEvent::Category, bool) {
      if (name != "topLayout") return;
      const auto& layout = payload["layout"];
      delivered[tag] = {static_cast<float>(layout["x"].asDouble()), static_cast<float>(layout["y"].asDouble()),
                        static_cast<float>(layout["width"].asDouble()), static_cast<float>(layout["height"].asDouble())};
      ++events[tag];
    };
    LoomRenderer renderer(1, operations);
    renderer.setPointScaleFactor(oracleScale());
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    Generator generator(seed);
    MountedTree root = createMounted(renderer, withOnLayout(generator.make(0)), next);
    FabricMirror mirror(builder, root);
    std::map<Tag, std::array<float, 4>> last;
    std::set<Tag> pathDependent;
    // Every edit is committed on its own: each commit leaves a different set of subtrees to layout's caches.
    const auto commitAndCheck = [&](int step) {
      events.clear();
      renderer.completeRoot(1, {root.tag});
      const auto incrementalAbsolute = mirror.layout();
      const auto absolute = mirror.fresh(root);
      const bool bugShape = fabricBugShape(plain(root), seed);
      std::map<Tag, std::array<float, 4>> relative;
      size_t index = 0;
      relativeFrames(root, absolute, index, 0, 0, relative);
      // Where Fabric's incremental layout departs from a layout from scratch, its events follow neither reliably.
      std::map<Tag, std::array<float, 4>> incrementalRelative;
      index = 0;
      relativeFrames(root, incrementalAbsolute, index, 0, 0, incrementalRelative);
      for (const auto& [tag, frame] : relative) {
        if (incrementalRelative.count(tag) != 0 && !sameFrame(incrementalRelative[tag], frame)) pathDependent.insert(tag);
      }
      {
        // A node under one whose frame differs is placed from it.
        std::vector<MountedTree*> all;
        listNodes(root, all);
        const std::function<void(const MountedTree&, bool)> spread = [&](const MountedTree& node, bool under) {
          under = under || pathDependent.count(node.tag) != 0;
          if (under) pathDependent.insert(node.tag);
          for (const auto& child : node.children) spread(child, under);
        };
        spread(root, false);
      }
      std::string problem;
      for (const auto& [tag, frame] : relative) {
        if (tag == root.tag || pathDependent.count(tag) != 0) continue;
        const auto before = last.find(tag);
        const bool expectEvent = before == last.end() || !sameFrame(before->second, frame);
        const int got = events.count(tag) != 0 ? events[tag] : 0;
        if (got != (expectEvent ? 1 : 0)) {
          problem = "tag " + std::to_string(tag) + ": " + std::to_string(got) + " layout events, Fabric would send " + (expectEvent ? "1" : "none");
          break;
        }
        if (expectEvent && !sameFrame(delivered[tag], frame)) {
          problem = "tag " + std::to_string(tag) + " event frame (" + std::to_string(delivered[tag][0]) + "," + std::to_string(delivered[tag][1]) + " " + std::to_string(delivered[tag][2]) + "x" + std::to_string(delivered[tag][3]) + ") Fabric (" + std::to_string(frame[0]) + "," + std::to_string(frame[1]) + " " + std::to_string(frame[2]) + "x" + std::to_string(frame[3]) + ")";
          break;
        }
      }
      last = relative;
      if (bugShape) problem.clear();
      if (!problem.empty()) {
        ++failures;
        ADD_FAILURE() << "seed " << seed << " step " << step << ": " << problem << "\n" << jsonOf(plain(root));
      }
    };
    commitAndCheck(0);
    for (int step = 1; step <= 12 && failures < 3; ++step) {
      std::vector<MountedTree*> nodes;
      listNodes(root, nodes);
      auto& target = *nodes[pick(nodes.size())];
      switch (pick(4)) {
        case 0:
          if (&target != &root) {
            const double width = static_cast<double>(10 + pick(110));
            target.props["width"] = width;
            renderer.cloneNodeWithNewProps(target.tag, folly::dynamic::object("width", width));
            mirror.setProps(target.tag, target.props);
          }
          break;
        case 1:
          if (!target.children.empty()) {
            target.children.erase(target.children.begin() + pick(target.children.size()));
            renderer.setChildren(target.tag, tagsOf(target));
            mirror.setChildren(target);
          }
          break;
        case 2:
          if (target.children.size() < 4) {
            Generator child(seed * 31 + step * 7);
            target.children.insert(
                target.children.begin() + pick(target.children.size() + 1),
                createMounted(renderer, withOnLayout(child.make(2)), next));
            renderer.setChildren(target.tag, tagsOf(target));
            mirror.setChildren(target);
          }
          break;
        default:
          if (target.children.size() > 1) {
            std::shuffle(target.children.begin(), target.children.end(), random);
            renderer.setChildren(target.tag, tagsOf(target));
            mirror.setChildren(target);
          }
      }
      commitAndCheck(step);
    }
  }
}

// A node that moves to another parent keeps its layout caches whichever parent Loom syncs first, and no layout is lost.
TEST(LoomLayoutOracleTest, MovedNodesKeepTheirLayoutCaches) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  recordYogaEvents();
  for (const bool forward : {true, false}) {
    const auto leaf = [](double width) { return Tree{folly::dynamic::object("width", width)("height", 30)("collapsable", false), {}}; };
    const auto box = [](std::vector<Tree> children) {
      return Tree{folly::dynamic::object("flexDirection", "row")("width", 200)("height", 60)("collapsable", false), std::move(children)};
    };
    const Tree tree{
        folly::dynamic::object("flexDirection", "column")("width", 300)("height", 400)("collapsable", false),
        {box({leaf(30), leaf(40), leaf(50)}), box({leaf(60), leaf(70)})}};
    MountedViews mounted;
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
    renderer.setPointScaleFactor(oracleScale());
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    MountedTree root = createMounted(renderer, tree, next);
    renderer.completeRoot(1, {root.tag});
    FabricMirror mirror(builder, root);
    mirror.layout();

    // Moves the second child of one box to the end of the other: the box that loses it comes before or after the one
    // that gains it in the tree, which is the order Loom syncs them in.
    auto& source = root.children[forward ? 0 : 1];
    auto& destination = root.children[forward ? 1 : 0];
    const MountedTree moved = source.children[1];
    source.children.erase(source.children.begin() + 1);
    destination.children.push_back(moved);
    renderer.setChildren(source.tag, tagsOf(source));
    renderer.setChildren(destination.tag, tagsOf(destination));
    mirror.setChildren(destination);
    mirror.setChildren(source);

    gYogaEvents.clear();
    renderer.completeRoot(1, {root.tag});
    auto loomEvents = gYogaEvents;
    if (!loomEvents.empty()) loomEvents.pop_back();
    gYogaEvents.clear();
    mirror.layout();
    const auto fabricEvents = gYogaEvents;
    const auto expected = mirror.fresh(root);
    EXPECT_LE(yogaWork(loomEvents), yogaWork(fabricEvents))
        << (forward ? "forward" : "backward") << "\nloom   " << describeYogaEvents(loomEvents) << "\nfabric " << describeYogaEvents(fabricEvents);
    std::vector<MountedTree*> nodes;
    listNodes(root, nodes);
    for (size_t index = 1; index < nodes.size(); ++index) {
      const auto got = mounted.absolute(nodes[index]->tag);
      EXPECT_TRUE(near(got.x, expected[index].x) && near(got.y, expected[index].y) && near(got.width, expected[index].width) && near(got.height, expected[index].height))
          << "tag " << nodes[index]->tag;
    }
  }
}

// A long child list changed in one place does the work Fabric does, and moves a whole subtree between parents.
TEST(LoomLayoutOracleTest, LongListsAndMovedSubtreesDoNoMoreWorkThanFabric) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  recordYogaEvents();
  const auto leaf = [](double width) { return Tree{folly::dynamic::object("width", width)("height", 20)("collapsable", false), {}}; };
  std::vector<Tree> rows;
  for (int i = 0; i < 1000; ++i) rows.push_back(leaf(10 + i % 50));
  const Tree tree{
      folly::dynamic::object("flexDirection", "column")("width", 300)("height", 400)("collapsable", false),
      {Tree{folly::dynamic::object("flexDirection", "column")("collapsable", false), rows},
       Tree{folly::dynamic::object("flexDirection", "row")("height", 40)("collapsable", false), {leaf(30), Tree{folly::dynamic::object("flexDirection", "row")("collapsable", false), {leaf(5), leaf(6)}}}}}};
  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  renderer.setPointScaleFactor(oracleScale());
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  Tag next = 2;
  MountedTree root = createMounted(renderer, tree, next);
  renderer.completeRoot(1, {root.tag});
  FabricMirror mirror(builder, root);
  mirror.layout();

  const auto commit = [&](const char* what, std::vector<MountedTree*> changed) {
    for (auto* parent : changed) {
      renderer.setChildren(parent->tag, tagsOf(*parent));
      mirror.setChildren(*parent);
    }
    gYogaEvents.clear();
    renderer.completeRoot(1, {root.tag});
    auto loomEvents = gYogaEvents;
    if (!loomEvents.empty()) loomEvents.pop_back();
    gYogaEvents.clear();
    mirror.layout();
    const auto fabricEvents = gYogaEvents;
    const auto expected = mirror.fresh(root);
    EXPECT_LE(yogaWork(loomEvents), yogaWork(fabricEvents)) << what;
    std::vector<MountedTree*> nodes;
    listNodes(root, nodes);
    for (size_t index = 1; index < nodes.size(); ++index) {
      const auto got = mounted.absolute(nodes[index]->tag);
      if (!(near(got.x, expected[index].x) && near(got.y, expected[index].y) && near(got.width, expected[index].width) && near(got.height, expected[index].height))) {
        ADD_FAILURE() << what << ": tag " << nodes[index]->tag;
        break;
      }
    }
  };

  auto& list = root.children[0];
  list.children.insert(list.children.begin() + 500, createMounted(renderer, leaf(77), next));
  commit("insert in the middle of 1000", {&list});
  list.children.erase(list.children.begin() + 10);
  commit("remove from 1000", {&list});
  std::swap(list.children[3], list.children[900]);
  commit("swap two of 1000", {&list});

  // The nested row moves out of its parent and into the list's head.
  auto& bar = root.children[1];
  const MountedTree nested = bar.children[1];
  bar.children.pop_back();
  list.children.insert(list.children.begin(), nested);
  commit("move a subtree", {&list, &bar});
}


TEST(LoomLayoutOracleTest, LoomRoundsOnlyWhatMovedOnALongList) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  const float savedScale = oracleScaleRef();
  oracleScaleRef() = 2.75f;
  const auto row = [](double width) { return Tree{folly::dynamic::object("width", width)("height", 20.3)("collapsable", false), {}}; };
  std::vector<Tree> rows;
  for (int i = 0; i < 1000; ++i) rows.push_back(row(10 + i % 50));
  const Tree tree{
      folly::dynamic::object("flexDirection", "column")("width", 300)("height", 400)("collapsable", false),
      {Tree{folly::dynamic::object("flexDirection", "column")("collapsable", false), rows}}};
  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  renderer.setPointScaleFactor(oracleScale());
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  Tag next = 2;
  MountedTree root = createMounted(renderer, tree, next);
  renderer.completeRoot(1, {root.tag});
  FabricMirror mirror(builder, root);
  mirror.layout();

  // Fabric rounds every node of the laid-out clone; Loom rounds the surface root, the ancestors of the change and the nodes that moved
  // or changed size.
  const auto commit = [&](const char* what, MountedTree& list, unsigned long allowed) {
    renderer.setChildren(list.tag, tagsOf(list));
    mirror.setChildren(list);
    ::facebook::yoga::gRoundedNodes = 0;
    renderer.completeRoot(1, {root.tag});
    const auto loomRounded = ::facebook::yoga::gRoundedNodes;
    ::facebook::yoga::gRoundedNodes = 0;
    mirror.layout();
    const auto fabricRounded = ::facebook::yoga::gRoundedNodes;
    std::printf("[rounded] %s: Loom %lu, Fabric %lu\n", what, loomRounded, fabricRounded);
    EXPECT_LE(loomRounded, allowed) << what;
    EXPECT_LE(loomRounded, fabricRounded + 1) << what;
    const auto expected = mirror.fresh(root);
    std::vector<MountedTree*> nodes;
    listNodes(root, nodes);
    for (size_t index = 1; index < nodes.size(); ++index) {
      const auto got = mounted.absolute(nodes[index]->tag);
      if (!(near(got.x, expected[index].x) && near(got.y, expected[index].y) && near(got.width, expected[index].width) && near(got.height, expected[index].height))) {
        ADD_FAILURE() << what << ": tag " << nodes[index]->tag;
        break;
      }
    }
  };
  auto& list = root.children[0];
  const auto setRow = [&](size_t index, const char* prop, double value) {
    list.children[index].props[prop] = value;
    renderer.cloneNodeWithNewProps(list.children[index].tag, folly::dynamic::object(prop, value));
    mirror.setProps(list.children[index].tag, list.children[index].props);
  };
  setRow(400, "width", 123);
  commit("one row of 1000 changes width", list, 4);
  setRow(400, "height", 33.7);
  commit("one row of 1000 changes height", list, 4 + 600);
  list.children.insert(list.children.begin(), createMounted(renderer, row(77), next));
  commit("one row inserted at the top of 1000", list, 4 + 1001);
  oracleScaleRef() = savedScale;
}

namespace {

std::map<Tag, Frame> measureLeafLayout(double containerWidth, double widthBefore) {
  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  std::shared_ptr<const ComponentDescriptorRegistry> compatRegistry;
  renderer.setCompat(oracleCompat(compatRegistry));
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  Tag next = 2;
  const auto view = [](folly::dynamic props) {
    props["collapsable"] = false;
    return props;
  };
  const Tree leaf{view(folly::dynamic::object("nativeID", "aaaaaaaaaaaaaa")("measureLeaf", true)("marginHorizontal", 16)("padding", 1)), {}};
  const Tree row{view(folly::dynamic::object("flexDirection", "row-reverse")("margin", 11)("alignSelf", "center")("height", 84)), {leaf}};
  const Tree container{
      view(folly::dynamic::object("width", widthBefore)("position", "absolute")("flex", 1)), {row}};
  const Tree tree{view(folly::dynamic::object("flexDirection", "row")("height", 400)("width", 300)), {container}};
  MountedTree root = createMounted(renderer, tree, next);
  renderer.completeRoot(1, {root.tag});
  if (containerWidth != widthBefore) {
    renderer.cloneNodeWithNewProps(root.children[0].tag, folly::dynamic::object("width", containerWidth));
    renderer.completeRoot(1, {root.tag});
  }
  std::map<Tag, Frame> frames;
  std::vector<MountedTree*> nodes;
  listNodes(root, nodes);
  for (auto* node : nodes) {
    frames[node->tag] = mounted.absolute(node->tag);
  }
  return frames;
}

} // namespace

// A measure leaf with a horizontal margin keeps the cached measurement of a smaller container only when the margin is
// taken off both sides of the comparison.
TEST(LoomLayoutOracleTest, AMeasureLeafWithAMarginFollowsAGrowingContainer) {
  for (double before = 30; before <= 60; before += 5) {
    for (double after = before + 5; after <= 120; after += 5) {
      const auto grown = measureLeafLayout(after, before);
      const auto fresh = measureLeafLayout(after, after);
      for (const auto& [tag, frame] : grown) {
        const auto& want = fresh.at(tag);
        ASSERT_TRUE(near(frame.x, want.x) && near(frame.y, want.y) && near(frame.width, want.width) && near(frame.height, want.height))
            << "container " << before << " -> " << after << ", tag " << tag;
      }
    }
  }
}

namespace {

std::map<Tag, Frame> layoutOf(const Tree& tree, double edited = -1, const char* editedProp = nullptr, size_t editedChild = 0) {
  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  std::shared_ptr<const ComponentDescriptorRegistry> compatRegistry;
  renderer.setCompat(oracleCompat(compatRegistry));
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  Tag next = 2;
  MountedTree root = createMounted(renderer, tree, next);
  renderer.completeRoot(1, {root.tag});
  if (editedProp != nullptr) {
    renderer.cloneNodeWithNewProps(root.children[editedChild].tag, folly::dynamic::object(editedProp, edited));
    renderer.completeRoot(1, {root.tag});
  }
  std::map<Tag, Frame> frames;
  std::vector<MountedTree*> nodes;
  listNodes(root, nodes);
  for (auto* node : nodes) {
    frames[node->tag] = mounted.absolute(node->tag);
  }
  return frames;
}

Tree plainView(folly::dynamic props, std::vector<Tree> children = {}) {
  props["collapsable"] = false;
  return Tree{props, std::move(children)};
}

} // namespace

// Fabric bug, Loom correct: justifyContent space-around over children that are all absolute divides the free space by
// zero items, and Yoga reports an infinite height. Loom lays the container out with the free space unused.
TEST(LoomLayoutOracleTest, SpaceAroundWithOnlyAbsoluteChildrenStaysFinite) {
  const Tree absolute = plainView(folly::dynamic::object("position", "absolute")("width", 10)("height", 10));
  const Tree container = plainView(folly::dynamic::object("justifyContent", "space-around")("padding", 5)("width", 100), {absolute});
  const auto frames = layoutOf(plainView(folly::dynamic::object("width", 300)("height", 400), {container}));
  bool found = false;
  for (const auto& [tag, frame] : frames) {
    ASSERT_TRUE(std::isfinite(frame.height) && std::isfinite(frame.y)) << "tag " << tag;
    if (frame.width == 100) {
      found = true;
      EXPECT_NEAR(frame.height, 10, 0.01);
    }
  }
  EXPECT_TRUE(found);
}

// Fabric bug, Loom correct: a baseline-aligned child whose own baseline sits below padding counts that padding when the
// container is measured. A measure pass never positions the child's children, so Yoga read their position as 0 (fresh)
// or as the previous pass's (edited) and sized the container 100 instead of 75.
TEST(LoomLayoutOracleTest, ABaselineChildCountsItsOwnHeightInAMeasurePass) {
  const Tree short_ = plainView(folly::dynamic::object("height", 30)("width", 20));
  const Tree inner = plainView(folly::dynamic::object("height", 5)("width", 20));
  const Tree padded = plainView(folly::dynamic::object("paddingTop", 70)("width", 20), {inner});
  const Tree row = plainView(folly::dynamic::object("flexDirection", "row")("alignItems", "baseline")("position", "absolute"), {short_, padded});
  const auto fresh = layoutOf(plainView(folly::dynamic::object("width", 300)("height", 400), {row}));
  const auto edited = layoutOf(plainView(folly::dynamic::object("width", 300)("height", 400), {row}), 40, "width");
  for (const auto* frames : {&fresh, &edited}) {
    bool found = false;
    for (const auto& [tag, frame] : *frames) {
      if (frame.height == 75 && frame.width >= 40) found = true;
    }
    EXPECT_TRUE(found) << "the row is 75 high";
  }
}

// A direction change that leaves a frame where it was changes the layout metrics, not the frame: no event.
TEST(LoomLayoutOracleTest, ADirectionChangeThatKeepsTheFrameSendsNoLayoutEvent) {
  std::map<Tag, int> events;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  operations.dispatchEvent = [&](SurfaceId, Tag tag, const std::string& name, folly::dynamic, RawEvent::Category, bool) {
    if (name == "topLayout") ++events[tag];
  };
  LoomRenderer renderer(1, operations);
  renderer.setPointScaleFactor(oracleScale());
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  renderer.createNode(2, "RCTView", folly::dynamic::object("width", 300)("height", 50)("onLayout", true)("collapsable", false));
  renderer.setChildren(2, {});
  renderer.completeRoot(1, {2});
  ASSERT_EQ(events[2], 1);
  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("direction", "rtl"));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(events[2], 1) << "the frame did not change";
}

// A node that turns into `display: contents` after its children were laid out lays them out as its parent's.
TEST(LoomLayoutOracleTest, ANodeThatTurnsIntoContentsLaysItsChildrenOutInItsParent) {
  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  renderer.setPointScaleFactor(oracleScale());
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  renderer.createNode(2, "RCTView", folly::dynamic::object("width", 300)("height", 400)("collapsable", false));
  renderer.createNode(3, "RCTView", folly::dynamic::object("width", 300)("height", 400)("flexDirection", "row-reverse")("collapsable", false));
  renderer.createNode(4, "RCTView", folly::dynamic::object("flexGrow", 2)("height", 3)("width", 56)("margin", 14)("collapsable", false));
  renderer.setChildren(4, {});
  renderer.setChildren(3, {4});
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  EXPECT_NEAR(mounted.absolute(4).height, 3, 0.25);
  EXPECT_NEAR(mounted.absolute(4).width, 272, 0.25);
  renderer.cloneNodeWithNewProps(3, folly::dynamic::object("display", "contents"));
  renderer.completeRoot(1, {2});
  EXPECT_NEAR(mounted.absolute(4).height, 372, 0.25);
  EXPECT_NEAR(mounted.absolute(4).width, 56, 0.25);
  renderer.cloneNodeWithNewProps(3, folly::dynamic::object("display", nullptr));
  renderer.completeRoot(1, {2});
  EXPECT_NEAR(mounted.absolute(4).height, 3, 0.25);
  EXPECT_NEAR(mounted.absolute(4).width, 272, 0.25);
}

// A prop that was set and then reset behaves exactly like a prop that was never set: layout, hit testing and the host's
// views match a node built without it.
TEST(LoomLayoutOracleTest, AResetPropBehavesLikeOneNeverSet) {
  struct Case {
    const char* key;
    folly::dynamic value;
    folly::dynamic base = folly::dynamic::object();
  };
  const std::vector<Case> cases = {
      {"flexGrow", 2}, {"flexShrink", 0}, {"flexBasis", 120},
      {"zIndex", 3, folly::dynamic::object("position", "sticky")("top", 0)},
  };
  const auto build = [](MountedViews& mounted, const folly::dynamic& base, const folly::dynamic* before, bool reset) {
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    auto renderer = std::make_unique<LoomRenderer>(1, operations);
    renderer->setPointScaleFactor(oracleScale());
    renderer->setConstraints(300, 400, 300, 400);
    renderer->createNode(1, "Root", folly::dynamic::object());
    renderer->createNode(2, "RCTView", folly::dynamic::object("width", 300)("height", 400)("collapsable", false));
    renderer->createNode(3, "RCTView", folly::dynamic::object("width", 300)("height", 100)("flexDirection", "row")("collapsable", false));
    folly::dynamic props = folly::dynamic::object("collapsable", false)("marginRight", -40);
    for (const auto& entry : base.items()) props[entry.first] = entry.second;
    if (before != nullptr) {
      for (const auto& entry : before->items()) props[entry.first] = entry.second;
    }
    renderer->createNode(4, "RCTView", props);
    renderer->createNode(5, "RCTView", folly::dynamic::object("flexGrow", 1)("height", 50)("collapsable", false));
    renderer->createNode(6, "RCTView", folly::dynamic::object("width", 500)("height", 20)("collapsable", false));
    renderer->setChildren(4, {6});
    renderer->setChildren(5, {});
    renderer->setChildren(6, {});
    renderer->setChildren(3, {4, 5});
    renderer->setChildren(2, {3});
    renderer->completeRoot(1, {2});
    if (reset) {
      folly::dynamic clear = folly::dynamic::object();
      for (const auto& entry : before->items()) clear[entry.first] = nullptr;
      renderer->cloneNodeWithNewProps(4, clear);
      renderer->completeRoot(1, {2});
    }
    return renderer;
  };
  for (const auto& c : cases) {
    const folly::dynamic set = folly::dynamic::object(c.key, c.value);
    MountedViews resetViews;
    MountedViews freshViews;
    const auto resetRenderer = build(resetViews, c.base, &set, true);
    const auto freshRenderer = build(freshViews, c.base, nullptr, false);
    SCOPED_TRACE(c.key);
    for (Tag tag : {Tag(3), Tag(4), Tag(5), Tag(6)}) {
      LoomRenderer::Metrics a;
      LoomRenderer::Metrics b;
      ASSERT_TRUE(resetRenderer->metricsRelativeTo(tag, 0, a, false));
      ASSERT_TRUE(freshRenderer->metricsRelativeTo(tag, 0, b, false));
      EXPECT_NEAR(a.x, b.x, 0.01) << "tag " << tag;
      EXPECT_NEAR(a.y, b.y, 0.01) << "tag " << tag;
      EXPECT_NEAR(a.width, b.width, 0.01) << "tag " << tag;
      EXPECT_NEAR(a.height, b.height, 0.01) << "tag " << tag;
    }
    for (float x = -20; x < 340; x += 7) {
      for (float y = -20; y < 140; y += 7) {
        EXPECT_EQ(resetRenderer->findNodeAtPoint(2, x, y), freshRenderer->findNodeAtPoint(2, x, y)) << x << "," << y;
      }
    }
    for (Tag tag : {Tag(3), Tag(4), Tag(5), Tag(6)}) {
      EXPECT_EQ(resetViews.views.count(tag), freshViews.views.count(tag)) << "tag " << tag;
      if (resetViews.views.count(tag) != 0 && freshViews.views.count(tag) != 0) {
        EXPECT_EQ(resetViews.views.at(tag).parent, freshViews.views.at(tag).parent) << "tag " << tag;
        EXPECT_EQ(resetViews.views.at(tag).children, freshViews.views.at(tag).children) << "tag " << tag;
      }
    }
  }
}

// A structured prop (filter, box shadow, background image) that arrives in an animation frame is normalized once.
TEST(LoomLayoutOracleTest, AnAnimationFrameCarryingAFilterMergesOnce) {
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  renderer.setPointScaleFactor(oracleScale());
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());
  renderer.createNode(2, "RCTView", folly::dynamic::object("width", 100)("height", 100)("collapsable", false));
  renderer.setChildren(2, {});
  renderer.completeRoot(1, {2});
  const folly::dynamic filter = folly::dynamic::object("filter", folly::dynamic::array(folly::dynamic::object("blur", 4)));
  renderer.createNode(3, "RCTView", folly::dynamic::object("width", 100)("height", 100)("collapsable", false)("filter", filter["filter"]));
  renderer.setChildren(3, {});
  renderer.completeRoot(1, {2, 3});
  renderer.applyAnimationFrame({{2, LoomProps::fromDynamic(filter)}}, {});
  renderer.completeRoot(1, {2, 3});
  const auto* animated = renderer.propsOf(2)->get(LoomKey::Filter);
  const auto* created = renderer.propsOf(3)->get(LoomKey::Filter);
  ASSERT_NE(animated, nullptr);
  ASSERT_NE(created, nullptr);
  EXPECT_EQ(animated->toDynamic(), created->toDynamic());
}

TEST(LoomLayoutOracleTest, LayoutResultsCompareWithAndWithoutOverflowMeasurements) {
  yoga::LayoutResults a;
  yoga::LayoutResults b;
  EXPECT_TRUE(a == b);
  for (size_t i = 0; i < 5; ++i) {
    a.cachedMeasurements[i].availableWidth = static_cast<float>(i + 1);
  }
  a.nextCachedMeasurementsIndex = 5;
  EXPECT_FALSE(a == b);
  b.nextCachedMeasurementsIndex = 5;
  EXPECT_FALSE(a == b);
  for (size_t i = 0; i < 5; ++i) {
    b.cachedMeasurements[i].availableWidth = static_cast<float>(i + 1);
  }
  EXPECT_TRUE(a == b);
  yoga::LayoutResults copy = a;
  EXPECT_TRUE(copy == a);
}

} // namespace facebook::react
