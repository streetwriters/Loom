/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/*
 * libFuzzer target: the input bytes drive a random tree and a sequence of edits through LoomRenderer and Fabric's shadow tree
 * edited in place, in one of two modes: iOS slicing (a `display: none` subtree is left
 * out) or Android's with `useTraitHiddenOnAndroid` off (it stays mounted: the mirror's views ignore the Hidden trait, which is the
 * one Android-specific branch of the slicer). Edits: flattening, contents and display toggles, width, child insert, removal and
 * reorder. After every commit the mounted views, their parentage, frames and the creates and deletes of the commit equal what
 * Fabric's `calculateShadowViewMutations` yields. One input in four mounts enough copies of the tree for its creates to be sent
 * ahead of the commit (`earlyCreate`, on by default on both platforms). The renderer must not crash, hang or trip a sanitizer on
 * any sequence.
 */

#include <cstdint>
#include <functional>
#include <set>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>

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

} // namespace

namespace {

struct HiddenMode {
  explicit HiddenMode(bool unmounted) { facebook::react::LoomRenderer::overrideUnmountsHiddenForTesting(unmounted ? 1 : 0); }
  ~HiddenMode() { facebook::react::LoomRenderer::overrideUnmountsHiddenForTesting(-1); }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  using namespace facebook::react;
  using namespace facebook::react::oracle;
  static const auto registry = fabricRegistry();
  static const ComponentBuilder builder{registry};

  ByteEngine bytes(data, size);
  const auto pick = [&](size_t count) { return static_cast<size_t>(bytes()) % count; };
  const bool ios = pick(2) == 0;
  HiddenMode mode(ios);

  MountedViews mounted;
  std::map<int, int> loomCounts;
  LoomRenderer::NativeOperations operations;
  bool sentEarly = false;
  operations.applyBatch = [&](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      std::visit(
          [&](const auto& op) {
            using T = std::decay_t<decltype(op)>;
            if constexpr (std::is_same_v<T, DirectCreateOperation>) ++loomCounts[ShadowViewMutation::Create];
            if constexpr (std::is_same_v<T, DirectDeleteOperation>) ++loomCounts[ShadowViewMutation::Delete];
            if constexpr (std::is_same_v<T, DirectInsertOperation>) ++loomCounts[ShadowViewMutation::Insert];
            if constexpr (std::is_same_v<T, DirectRemoveOperation>) ++loomCounts[ShadowViewMutation::Remove];
          },
          operation);
    }
    mounted.apply(batch);
  };
  operations.applyBatchEarly = [&](SurfaceId surface, LoomMountBatch batch) {
    sentEarly = true;
    operations.applyBatch(surface, std::move(batch));
  };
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
  GeneratorT<ByteEngine> generator(seed, sizeof(seed));
  generator.contents = true;
  Tree top = generator.make(0);
  const std::function<void(Tree&, bool)> shape = [&](Tree& tree, bool isRoot) {
    tree.props.erase("collapsable");
    if (pick(100) < 25) tree.props["backgroundColor"] = 4294901760.0;
    if (pick(100) < 8) {
      tree.props["borderWidth"] = 2.0;
      tree.props["borderColor"] = 4278255360.0;
    }
    if (pick(100) < 8) tree.props["opacity"] = 0.5;
    if (pick(100) < 6) tree.props["zIndex"] = 1.0;
    if (pick(100) < 5) tree.props["nativeID"] = "id";
    if (pick(100) < 5) tree.props["collapsable"] = false;
    if (pick(100) < 5) tree.props["collapsableChildren"] = false;
    if (pick(100) < 5) tree.props["display"] = "none";
    (void)isRoot;
    for (auto& child : tree.children) shape(child, false);
  };
  shape(top, true);
  Tree wrapper{folly::dynamic::object("collapsable", false)("width", 300)("height", 400), {top}};
  const bool early = pick(4) == 0;
  LoomSettings::set(LoomSettingId::EarlyCreate, early ? 1 : 0);
  if (early) {
    const std::function<size_t(const Tree&)> sizeOf = [&](const Tree& tree) {
      size_t size = 1;
      for (const auto& child : tree.children) size += sizeOf(child);
      return size;
    };
    for (size_t copies = 64 / sizeOf(top); copies > 0; --copies) wrapper.children.push_back(top);
  }

  Tag next = 2;
  MountedTree root = createMounted(renderer, wrapper, next);
  renderer.completeRoot(1, {root.tag});
  if (sentEarly && !early) fail("creates were sent early with the setting off", wrapper);
  FabricMirror mirror(builder, root, !ios);
  mirror.layout();
  FabricNative native;
  {
    auto first = mirror.root();
    auto empty = first->clone({.children = std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>()});
    native.apply(calculateShadowViewMutations(*empty, *first));
  }

  for (int step = 0; step < 6; ++step) {
    const auto before = mirror.root();
    for (int edit = 0, edits = 1 + static_cast<int>(pick(3)); edit < edits; ++edit) {
      std::vector<MountedTree*> nodes;
      listNodes(root, nodes);
      auto& target = *nodes[1 + pick(nodes.size() - 1)];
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
      const auto choice = pick(15);
      switch (choice) {
        case 0: toggle("backgroundColor", 4294901760.0); break;
        case 1: toggle("opacity", 0.5); break;
        case 2: toggle("zIndex", 1.0); break;
        case 3: toggle("nativeID", "id"); break;
        case 4: toggle("collapsable", false); break;
        case 5: toggle("collapsableChildren", false); break;
        case 6: toggle("display", "contents"); break;
        case 7:
        case 8:
        case 9: toggle("display", "none"); break;
        case 10: toggle("backgroundColor", 4278255360.0); break;
        case 11:
          target.props["width"] = static_cast<double>(10 + pick(110));
          change["width"] = target.props["width"];
          break;
        default: {
          // Structural edits go through setChildren, not a prop update.
          if (choice == 12 && !target.children.empty()) {
            target.children.erase(target.children.begin() + pick(target.children.size()));
          } else if (choice == 13 && target.children.size() < 4) {
            for (auto& byte : seed) byte = static_cast<uint8_t>(bytes());
            target.children.insert(
                target.children.begin() + pick(target.children.size() + 1),
                createMounted(renderer, GeneratorT<ByteEngine>(seed, sizeof(seed)).make(2), next));
          } else if (choice == 14 && target.children.size() > 1) {
            for (size_t i = target.children.size() - 1; i > 0; --i) {
              std::swap(target.children[i], target.children[pick(i + 1)]);
            }
          } else {
            continue;
          }
          renderer.setChildren(target.tag, tagsOf(target));
          mirror.setChildren(target);
          continue;
        }
      }
      renderer.cloneNodeWithNewProps(target.tag, change);
      mirror.setProps(target.tag, target.props);
    }
    loomCounts.clear();
    renderer.completeRoot(1, {root.tag});
    const auto incremental = mirror.layout();
    const auto after = mirror.root();
    const auto mutations = calculateShadowViewMutations(*before, *after);
    native.counts.clear();
    native.apply(mutations);
    if (fabricBugShape(plain(root), 0)) continue;
    const auto expected = mirror.fresh(root);
    std::vector<MountedTree*> nodes;
    listNodes(root, nodes);

    std::map<Tag, Frame> freshFrames;
    for (size_t index = 0; index < nodes.size() && index < expected.size(); ++index) freshFrames[nodes[index]->tag] = expected[index];
    size_t loomViews = 0;
    for (const auto& entry : mounted.views) loomViews += entry.second.created && entry.first > 2 ? 1 : 0;
    if (loomViews != native.local.size()) {
      fail("Loom holds " + std::to_string(loomViews) + " views, Fabric " + std::to_string(native.local.size()), plain(root));
    }
    // Below a hidden view too, a frame that is not a number may only come from Yoga, so Fabric has it as well.
    for (const auto& [tag, frame] : native.local) {
      const auto it = mounted.views.find(tag);
      const auto finite = [](const auto& f) {
        return std::isfinite(f.x) && std::isfinite(f.y) && std::isfinite(f.width) && std::isfinite(f.height);
      };
      if (it != mounted.views.end() && finite(frame) && !finite(it->second)) {
        fail("tag " + std::to_string(tag) + " is mounted with a frame that is not a number", plain(root));
      }
    }
    // Below a hidden view the native frames are not compared: nothing draws or measures them, and Loom reads them all again
    // when the view is shown (a later step then compares them).
    std::set<Tag> belowHidden;
    const std::function<void(const MountedTree&, bool)> collectHidden = [&](const MountedTree& tree, bool hidden) {
      if (hidden) belowHidden.insert(tree.tag);
      for (const auto& child : tree.children) collectHidden(child, hidden || tree.props.getDefault("display", "flex") == "none");
    };
    collectHidden(root, false);
    for (const auto& [tag, parentTag] : native.parent) {
      const auto it = mounted.views.find(tag);
      if (it == mounted.views.end() || !it->second.created) fail("tag " + std::to_string(tag) + " is not mounted by Loom", plain(root));
      if (it->second.parent != parentTag) {
        fail("tag " + std::to_string(tag) + " is under " + std::to_string(it->second.parent) + ", Fabric mounts it under " + std::to_string(parentTag), plain(root));
      }
      if (belowHidden.count(tag) != 0) continue;
      const Frame want = native.absolute(tag);
      const Frame got = mounted.absolute(tag);
      const auto fresh = freshFrames.find(tag);
      const bool matchesFresh = fresh != freshFrames.end() && near(got.x, fresh->second.x) && near(got.y, fresh->second.y) &&
          near(got.width, fresh->second.width) && near(got.height, fresh->second.height);
      if (!matchesFresh && !(near(got.x, want.x) && near(got.y, want.y) && near(got.width, want.width) && near(got.height, want.height))) {
        fail("tag " + std::to_string(tag) + " frame differs from Fabric's", plain(root));
      }
    }
    for (const auto& [parentTag, list] : native.children) {
      // Fabric learns that a child is `position: static`, which sorts first, when it lays it out: below a hidden view, once shown.
      if (!list.empty() && belowHidden.count(list.front()) != 0) continue;
      if (!list.empty() && mounted.views.at(parentTag).children != list) fail("children of " + std::to_string(parentTag) + " are ordered differently", plain(root));
    }
    const auto count = [](const std::map<int, int>& counts, int type) { return counts.count(type) != 0 ? counts.at(type) : 0; };
    const int fabricMoves = count(native.counts, ShadowViewMutation::Insert) + count(native.counts, ShadowViewMutation::Remove);
    const int loomMoves = count(loomCounts, ShadowViewMutation::Insert) + count(loomCounts, ShadowViewMutation::Remove);
    if (count(loomCounts, ShadowViewMutation::Create) != count(native.counts, ShadowViewMutation::Create) ||
        count(loomCounts, ShadowViewMutation::Delete) != count(native.counts, ShadowViewMutation::Delete) || loomMoves > fabricMoves) {
      fail("Loom creates " + std::to_string(count(loomCounts, ShadowViewMutation::Create)) + " deletes " +
               std::to_string(count(loomCounts, ShadowViewMutation::Delete)) + " moves " + std::to_string(loomMoves) + ", Fabric creates " +
               std::to_string(count(native.counts, ShadowViewMutation::Create)) + " deletes " + std::to_string(count(native.counts, ShadowViewMutation::Delete)) +
               " moves " + std::to_string(fabricMoves),
           plain(root));
    }
  }
  return 0;
}
