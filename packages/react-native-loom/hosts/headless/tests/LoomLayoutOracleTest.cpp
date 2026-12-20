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
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <folly/json.h>
#include <gtest/gtest.h>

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

namespace facebook::react {

namespace {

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

class Generator {
 public:
  explicit Generator(unsigned seed) : random_(seed) {}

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

  std::mt19937 random_;
};

std::string jsonOf(const Tree& tree) {
  folly::dynamic value = folly::dynamic::object("props", tree.props);
  auto children = folly::dynamic::array();
  for (const auto& child : tree.children) {
    children.push_back(folly::parseJson(jsonOf(child)));
  }
  value["children"] = std::move(children);
  return folly::toJson(value);
}

std::shared_ptr<const ComponentDescriptorRegistry> fabricRegistry() {
  ComponentDescriptorProviderRegistry providers;
  providers.add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
  return providers.createComponentDescriptorRegistry(ComponentDescriptorParameters{
      .eventDispatcher = EventDispatcher::Shared{}, .contextContainer = nullptr, .flavor = nullptr});
}

std::shared_ptr<ViewShadowNode> buildFabric(const ComponentBuilder& builder, const Tree& tree) {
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

void collectFabric(const ShadowNode& node, float originX, float originY, std::vector<Frame>& out) {
  const auto* layoutable = dynamic_cast<const LayoutableShadowNode*>(&node);
  const auto frame = layoutable->getLayoutMetrics().frame;
  out.push_back({originX + frame.origin.x, originY + frame.origin.y, frame.size.width, frame.size.height});
  for (const auto& child : node.getChildren()) {
    collectFabric(*child, originX + frame.origin.x, originY + frame.origin.y, out);
  }
}

Tag createLoom(LoomRenderer& renderer, const Tree& tree, Tag& next, std::vector<Tag>& order) {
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

bool near(float a, float b) {
  return std::fabs(a - b) <= 0.01f;
}

} // namespace

TEST(LoomLayoutOracleTest, RandomViewTreesLayOutAsFabricDoes) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int mismatches = 0;
  for (unsigned seed = 1; seed <= 400 && mismatches < 5; ++seed) {
    Generator generator(seed);
    const Tree tree = generator.make(0);

    auto fabricRoot = buildFabric(builder, tree);
    LayoutContext context;
    context.pointScaleFactor = 1;
    fabricRoot->layoutTree(context, LayoutConstraints{{0, 0}, {300, 400}, LayoutDirection::LeftToRight});
    std::vector<Frame> expected;
    collectFabric(*fabricRoot, 0, 0, expected);

    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    std::vector<Tag> order;
    const Tag top = createLoom(renderer, tree, next, order);
    renderer.completeRoot(1, {top});

    ASSERT_EQ(order.size(), expected.size());
    for (size_t index = 0; index < order.size(); ++index) {
      LoomRenderer::Metrics metrics;
      ASSERT_TRUE(renderer.metricsRelativeTo(order[index], 0, metrics));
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

struct MountedTree {
  Tag tag;
  folly::dynamic props;
  std::vector<MountedTree> children;
};

Tree plain(const MountedTree& tree) {
  Tree out;
  out.props = tree.props;
  for (const auto& child : tree.children) {
    out.children.push_back(plain(child));
  }
  return out;
}

MountedTree createMounted(LoomRenderer& renderer, const Tree& tree, Tag& next) {
  MountedTree out{next++, tree.props, {}};
  renderer.createNode(out.tag, "RCTView", tree.props);
  std::vector<Tag> tags;
  for (const auto& child : tree.children) {
    out.children.push_back(createMounted(renderer, child, next));
    tags.push_back(out.children.back().tag);
  }
  renderer.setChildren(out.tag, tags);
  return out;
}

std::vector<Tag> tagsOf(const MountedTree& tree) {
  std::vector<Tag> tags;
  for (const auto& child : tree.children) {
    tags.push_back(child.tag);
  }
  return tags;
}

void listNodes(MountedTree& tree, std::vector<MountedTree*>& out) {
  out.push_back(&tree);
  for (auto& child : tree.children) {
    listNodes(child, out);
  }
}

/** The native views a host would hold after applying Loom's batches in phase order. */
struct MountedViews {
  struct View {
    Tag parent{0};
    std::vector<Tag> children;
    float x{0}, y{0}, width{0}, height{0};
    bool created{false};
  };
  std::map<Tag, View> views;

  void apply(const LoomMountBatch& batch) {
    for (const auto& phase : batch.phaseOperationIndexes) {
      for (const auto index : phase) {
        std::visit(
            [this](const auto& operation) {
              using T = std::decay_t<decltype(operation)>;
              if constexpr (std::is_same_v<T, DirectCreateOperation>) {
                views[operation.tag] = View{};
                views[operation.tag].created = true;
              } else if constexpr (std::is_same_v<T, DirectInsertOperation>) {
                auto& parent = views[operation.parentTag].children;
                parent.insert(parent.begin() + std::min(operation.index, parent.size()), operation.tag);
                views[operation.tag].parent = operation.parentTag;
              } else if constexpr (std::is_same_v<T, DirectRemoveOperation>) {
                auto& parent = views[operation.parentTag].children;
                parent.erase(std::remove(parent.begin(), parent.end(), operation.tag), parent.end());
                views[operation.tag].parent = 0;
              } else if constexpr (std::is_same_v<T, DirectLayoutOperation>) {
                auto& view = views[operation.tag];
                view.x = operation.x;
                view.y = operation.y;
                view.width = operation.width;
                view.height = operation.height;
              } else if constexpr (std::is_same_v<T, DirectDeleteOperation>) {
                views.erase(operation.tag);
              }
            },
            batch.operations[index]);
      }
    }
  }

  Frame absolute(Tag tag) const {
    Frame frame;
    for (Tag current = tag; current != 0 && views.count(current) != 0; current = views.at(current).parent) {
      frame.x += views.at(current).x;
      frame.y += views.at(current).y;
      if (current == tag) {
        frame.width = views.at(current).width;
        frame.height = views.at(current).height;
      }
    }
    return frame;
  }
};


/** Fabric's side of the edits: the shadow tree cloned in place (`cloneTree`) the way a commit does, never rebuilt. */
class FabricMirror {
 public:
  FabricMirror(const ComponentBuilder& builder, const MountedTree& tree) : builder_(builder) {
    root_ = build(tree);
  }

  void setProps(Tag tag, const folly::dynamic& props) {
    const auto family = families_.at(tag);
    const auto clone = [&](const ShadowNode& old) {
      auto parsed = std::make_shared<ViewProps>(loom_detail::parseViewProps(props));
      return old.clone({.props = parsed});
    };
    root_ = family == &root_->getFamily() ? clone(*root_) : root_->cloneTree(*family, clone);
  }

  void setChildren(const MountedTree& parent) {
    const auto family = families_.at(parent.tag);
    auto children = std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>();
    const auto current = currentNodes();
    for (const auto& child : parent.children) {
      const auto it = current.find(child.tag);
      children->push_back(it != current.end() ? it->second : std::shared_ptr<const ShadowNode>(build(child)));
    }
    const auto clone = [&](const ShadowNode& old) { return old.clone({.children = children}); };
    root_ = family == &root_->getFamily() ? clone(*root_) : root_->cloneTree(*family, clone);
  }

  std::vector<Frame> layout() {
    LayoutContext context;
    context.pointScaleFactor = 1;
    std::static_pointer_cast<ViewShadowNode>(root_)->layoutTree(
        context, LayoutConstraints{{0, 0}, {300, 400}, LayoutDirection::LeftToRight});
    std::vector<Frame> frames;
    collectFabric(*root_, 0, 0, frames);
    return frames;
  }

 private:
  std::shared_ptr<ShadowNode> build(const MountedTree& tree) {
    std::vector<std::shared_ptr<const ShadowNode>> children;
    for (const auto& child : tree.children) {
      children.push_back(build(child));
    }
    auto props = std::make_shared<ViewProps>(loom_detail::parseViewProps(tree.props));
    auto node = builder_.build(Element<ViewShadowNode>().tag(tree.tag).surfaceId(1).props([props] { return props; }));
    for (const auto& child : children) {
      node->appendChild(child);
    }
    families_[tree.tag] = &node->getFamily();
    return node;
  }

  void collect(const std::shared_ptr<const ShadowNode>& node, std::map<Tag, std::shared_ptr<const ShadowNode>>& out) const {
    for (const auto& [tag, family] : families_) {
      if (family == &node->getFamily()) {
        out[tag] = node;
        break;
      }
    }
    for (const auto& child : node->getChildren()) {
      collect(child, out);
    }
  }

  std::map<Tag, std::shared_ptr<const ShadowNode>> currentNodes() const {
    std::map<Tag, std::shared_ptr<const ShadowNode>> out;
    collect(root_, out);
    return out;
  }

  const ComponentBuilder& builder_;
  std::shared_ptr<ShadowNode> root_;
  std::map<Tag, const ShadowNodeFamily*> families_;
};

} // namespace

TEST(LoomLayoutOracleTest, EditedTreesMountAsFabricLaysThemOut) {
  const auto registry = fabricRegistry();
  const ComponentBuilder builder{registry};
  int failures = 0;
  for (unsigned seed = 1; seed <= 150 && failures < 3; ++seed) {
    std::mt19937 random(seed * 7919u);
    const auto pick = [&](size_t count) { return std::uniform_int_distribution<size_t>(0, count - 1)(random); };

    MountedViews mounted;
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
    renderer.setConstraints(300, 400, 300, 400);
    renderer.createNode(1, "Root", folly::dynamic::object());
    Tag next = 2;
    Generator generator(seed);
    MountedTree root = createMounted(renderer, generator.make(0), next);
    renderer.completeRoot(1, {root.tag});
    FabricMirror mirror(builder, root);

    for (int step = 0; step < 6 && failures < 3; ++step) {
      for (int edit = 0, edits = 1 + static_cast<int>(pick(3)); edit < edits; ++edit) {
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
              Generator child(seed * 31 + step * 7 + edit);
              target.children.insert(
                  target.children.begin() + pick(target.children.size() + 1),
                  createMounted(renderer, child.make(2), next));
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
      }
      renderer.completeRoot(1, {root.tag});

      const std::vector<Frame> expected = mirror.layout();
      std::vector<MountedTree*> nodes;
      listNodes(root, nodes);

      std::string problem;
      if (nodes.size() != expected.size() || mounted.views.size() != nodes.size() + 1) {
        problem = "mounted " + std::to_string(mounted.views.size()) + " views for " + std::to_string(nodes.size()) + " nodes";
      }
      for (size_t index = 0; problem.empty() && index < nodes.size(); ++index) {
        const auto it = mounted.views.find(nodes[index]->tag);
        if (it == mounted.views.end() || it->second.children != tagsOf(*nodes[index])) {
          problem = "tag " + std::to_string(nodes[index]->tag) + " has the wrong children";
          break;
        }
        const auto got = mounted.absolute(nodes[index]->tag);
        const auto& want = expected[index];
        if (!(near(got.x, want.x) && near(got.y, want.y) && near(got.width, want.width) && near(got.height, want.height))) {
          problem = "tag " + std::to_string(nodes[index]->tag) + " Fabric (" + std::to_string(want.x) + "," + std::to_string(want.y) +
              " " + std::to_string(want.width) + "x" + std::to_string(want.height) + ") mounted (" + std::to_string(got.x) + "," +
              std::to_string(got.y) + " " + std::to_string(got.width) + "x" + std::to_string(got.height) + ")";
        }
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
  context.pointScaleFactor = 1;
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
    const Tree tree = withFlattening(generator.make(0), random);
    const FabricMount expected = fabricMount(builder, tree, false);

    MountedViews mounted;
    LoomRenderer::NativeOperations operations;
    operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
    operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
    operations.unregisterEventTarget = [](SurfaceId, Tag) {};
    LoomRenderer renderer(1, operations);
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

      auto fabricRoot = buildFabric(builder, tree);
      LayoutContext context;
      context.pointScaleFactor = 1;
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
      renderer.setConstraints(300, 400, 300, 400, rtl);
      renderer.createNode(1, "Root", folly::dynamic::object());
      Tag next = 2;
      std::vector<Tag> order;
      const Tag top = createLoom(renderer, tree, next, order);
      renderer.completeRoot(1, {top});

      ASSERT_EQ(order.size(), expected.size());
      for (size_t index = 0; index < order.size(); ++index) {
        LoomRenderer::Metrics metrics;
        ASSERT_TRUE(renderer.metricsRelativeTo(order[index], 0, metrics));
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

} // namespace facebook::react
