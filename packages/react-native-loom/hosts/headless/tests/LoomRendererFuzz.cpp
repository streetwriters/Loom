/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/*
 * libFuzzer target: the input bytes drive a random tree and a sequence of edits (prop updates, child inserts, removals,
 * reorders, measure text changes, display toggles) through LoomRenderer and Fabric's shadow tree edited in place. After every
 * commit the views Loom mounted must hold Fabric's parentage and frames, and the renderer must not crash, hang or trip a
 * sanitizer on any sequence.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <react/renderer/loom/core/LoomRenderer.h>

#include "LoomOracleCommon.h"
#include "LoomOracleMount.h"

// The headless folly build omits SanitizeLeak.cpp, which an ASan build of folly headers references.
namespace folly::detail {
void annotate_object_collected_impl(void const*) {}
} // namespace folly::detail

namespace {

[[noreturn]] void fail(const std::string& what, const facebook::react::oracle::Tree& tree) {
  std::fprintf(stderr, "renderer fuzz: %s\n%s\n", what.c_str(), facebook::react::oracle::jsonOf(tree).c_str());
  std::abort();
}

bool anyHidden(const facebook::react::MountedTree& tree) {
  if (tree.props.getDefault("display", "flex") == "none") return true;
  for (const auto& child : tree.children) {
    if (anyHidden(child)) return true;
  }
  return false;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  using namespace facebook::react;
  using namespace facebook::react::oracle;
  static const auto registry = fabricRegistry();
  static const ComponentBuilder builder{registry};

  ByteEngine bytes(data, size);
  const auto pick = [&](size_t count) { return static_cast<size_t>(bytes()) % count; };

  MountedViews mounted;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&mounted](SurfaceId, LoomMountBatch batch) { mounted.apply(batch); };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  LoomRenderer renderer(1, operations);
  std::shared_ptr<const ComponentDescriptorRegistry> compatRegistry;
  renderer.setCompat(oracleCompat(compatRegistry));
  renderer.setPointScaleFactor(1);
  renderer.setConstraints(300, 400, 300, 400);
  renderer.createNode(1, "Root", folly::dynamic::object());

  uint8_t seed[64];
  for (auto& byte : seed) byte = static_cast<uint8_t>(bytes());
  Tree initial = GeneratorT<ByteEngine>(seed, sizeof(seed)).make(0);
  const std::function<void(Tree&, bool)> leaves = [&](Tree& tree, bool isRoot) {
    if (tree.children.empty() && !isRoot && pick(100) < 35) {
      tree.props.erase("width");
      tree.props.erase("height");
      tree.props.erase("aspectRatio");
      tree.props.erase("flex");
      tree.props.erase("flexBasis");
      tree.props["measureLeaf"] = true;
      tree.props["nativeID"] = std::string(1 + pick(26), 'a');
    }
    for (auto& child : tree.children) leaves(child, false);
  };
  leaves(initial, true);

  Tag next = 2;
  MountedTree root = createMounted(renderer, initial, next);
  renderer.completeRoot(1, {root.tag});
  FabricMirror mirror(builder, root);
  mirror.layout();

  for (int step = 0; step < 6; ++step) {
    for (int edit = 0, edits = 1 + static_cast<int>(pick(3)); edit < edits; ++edit) {
      std::vector<MountedTree*> nodes;
      listNodes(root, nodes);
      auto& target = *nodes[pick(nodes.size())];
      switch (pick(6)) {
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
            for (auto& byte : seed) byte = static_cast<uint8_t>(bytes());
            target.children.insert(
                target.children.begin() + pick(target.children.size() + 1),
                createMounted(renderer, GeneratorT<ByteEngine>(seed, sizeof(seed)).make(2), next));
            renderer.setChildren(target.tag, tagsOf(target));
            mirror.setChildren(target);
          }
          break;
        case 3:
          if (isMeasureLeaf(target.props)) {
            const std::string text(1 + pick(30), 'b');
            target.props["nativeID"] = text;
            renderer.cloneNodeWithNewProps(target.tag, folly::dynamic::object("nativeID", text));
            mirror.setProps(target.tag, target.props);
          }
          break;
        case 4:
          if (target.children.size() > 1) {
            for (size_t i = target.children.size() - 1; i > 0; --i) {
              std::swap(target.children[i], target.children[pick(i + 1)]);
            }
            renderer.setChildren(target.tag, tagsOf(target));
            mirror.setChildren(target);
          }
          break;
        default:
          if (&target != &root) {
            const bool hide = target.props.getDefault("display", "flex") != "none";
            target.props["display"] = hide ? "none" : "flex";
            renderer.cloneNodeWithNewProps(target.tag, folly::dynamic::object("display", target.props["display"]));
            mirror.setProps(target.tag, target.props);
          }
      }
    }
    renderer.completeRoot(1, {root.tag});
    const auto incremental = mirror.layout();
    const auto expected = mirror.fresh(root);
    if (fabricBugShape(plain(root), 0) || anyHidden(root)) continue;
    std::vector<MountedTree*> nodes;
    listNodes(root, nodes);
    if (nodes.size() != expected.size() || mounted.views.size() != nodes.size() + 1) {
      fail("mounted " + std::to_string(mounted.views.size()) + " views for " + std::to_string(nodes.size()) + " nodes", plain(root));
    }
    for (size_t index = 0; index < nodes.size(); ++index) {
      const auto it = mounted.views.find(nodes[index]->tag);
      if (it == mounted.views.end() || it->second.children != mountOrderOf(*nodes[index])) {
        fail("tag " + std::to_string(nodes[index]->tag) + " has the wrong children", plain(root));
      }
      const auto got = mounted.absolute(nodes[index]->tag);
      const auto& want = expected[index];
      const auto& inc = incremental[index];
      const bool sizeMatters = index != 0;
      const auto agrees = [&](const Frame& frame) {
        return near(got.x, frame.x) && near(got.y, frame.y) && (!sizeMatters || (near(got.width, frame.width) && near(got.height, frame.height)));
      };
      if (!agrees(inc) && !agrees(want)) {
        fail("tag " + std::to_string(nodes[index]->tag) + " is mounted away from Fabric's frame", plain(root));
      }
    }
  }
  return 0;
}
