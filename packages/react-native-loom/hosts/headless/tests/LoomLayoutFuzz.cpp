/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/*
 * libFuzzer target: the input bytes drive the random View tree generator of the layout oracle; Loom's frames must equal
 * Fabric's, and the renderer must not crash, hang or trip a sanitizer on any tree.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <cstdio>
#include <cstdlib>

#include "LoomOracleCommon.h"
#include "LoomOracleMount.h"

// The headless folly build omits SanitizeLeak.cpp, which an ASan build of folly headers references.
namespace folly::detail {
void annotate_object_collected_impl(void const*) {}
} // namespace folly::detail

namespace facebook::react {

} // namespace facebook::react

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  using namespace facebook::react;
  using namespace facebook::react::oracle;
  static const auto registry = fabricRegistry();
  static const ComponentBuilder builder{registry};

  const Tree tree = GeneratorT<ByteEngine>(data, size).make(0);
  // Shapes that hit a Yoga bug Fabric has and Loom fixes: space-around over no in-flow children divides by zero (Fabric's frames
  // are infinite or off by the free space). The expectation is Fabric's layout of the same tree with that node at flex-start,
  // which is what there is to distribute. Yoga places the absolute children of such a node by its centering rule, which the
  // reference does not reproduce, so their subtrees are compared to a pixel (rounding follows the position) and the named
  // tests hold their positions. Where no such tree exists (a baseline over a nested child) Loom's frames must be finite.
  Tree reference = tree;
  bool baselineBug = false;
  std::vector<bool> positionExempt;
  std::function<void(Tree&, bool)> correct = [&](Tree& node, bool exempt) {
    positionExempt.push_back(exempt);
    const bool anyInFlow = std::any_of(node.children.begin(), node.children.end(), [](const Tree& child) { return !isAbsolutePositioned(child); });
    const bool spaceAround = node.props.getDefault("justifyContent", "flex-start") == "space-around" && !anyInFlow;
    if (spaceAround) node.props["justifyContent"] = "flex-start";
    const auto direction = node.props.getDefault("flexDirection", "column");
    if ((direction == "row" || direction == "row-reverse") && node.props.getDefault("alignItems", "stretch") == "baseline") {
      for (const auto& child : node.children) baselineBug |= !isAbsolutePositioned(child) && !child.children.empty();
    }
    for (auto& child : node.children) correct(child, exempt || (spaceAround && isAbsolutePositioned(child)));
  };
  correct(reference, false);

  const auto layoutFabric = [&](const Tree& source) {
    auto root = buildFabric(builder, source);
    LayoutContext context;
    context.pointScaleFactor = 1;
    root->layoutTree(context, LayoutConstraints{{0, 0}, {300, 400}, LayoutDirection::LeftToRight});
    std::vector<Frame> frames;
    collectFabric(*root, 0, 0, frames);
    return frames;
  };
  const auto expected = layoutFabric(reference);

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

  if (order.size() != expected.size()) {
    std::fprintf(stderr, "node count: Fabric %zu Loom %zu\n%s\n", expected.size(), order.size(), jsonOf(tree).c_str());
    std::abort();
  }
  for (size_t index = 0; index < order.size(); ++index) {
    LoomRenderer::Metrics metrics;
    if (!renderer.metricsRelativeTo(order[index], 0, metrics, false)) {
      std::fprintf(stderr, "no metrics for node %zu\n%s\n", index, jsonOf(tree).c_str());
      std::abort();
    }
    const auto& want = expected[index];
    if (baselineBug) {
      if (!std::isfinite(metrics.x) || !std::isfinite(metrics.y) || !std::isfinite(metrics.width) || !std::isfinite(metrics.height) ||
          metrics.width < 0 || metrics.height < 0) {
        std::fprintf(stderr, "node %zu: Loom (%g,%g %gx%g) is not finite\n%s\n", index, metrics.x, metrics.y, metrics.width, metrics.height, jsonOf(tree).c_str());
        std::abort();
      }
      continue;
    }
    const bool exempt = positionExempt[index];
    const auto sizeNear = [&](double got, double expect) { return exempt ? std::abs(got - expect) <= 1.0 + 1e-3 : near(got, expect); };
    if ((!exempt && (!near(metrics.x, want.x) || !near(metrics.y, want.y))) || !sizeNear(metrics.width, want.width) ||
        !sizeNear(metrics.height, want.height)) {
      for (size_t other = 0; other < order.size(); ++other) {
        LoomRenderer::Metrics m;
        renderer.metricsRelativeTo(order[other], 0, m, false);
        std::fprintf(stderr, "  node %zu: Fabric (%g,%g %gx%g) Loom (%g,%g %gx%g)\n", other, expected[other].x, expected[other].y,
                     expected[other].width, expected[other].height, m.x, m.y, m.width, m.height);
      }
      std::fprintf(stderr, "node %zu: Fabric (%g,%g %gx%g) Loom (%g,%g %gx%g)\n%s\n", index, want.x, want.y, want.width,
                   want.height, metrics.x, metrics.y, metrics.width, metrics.height, jsonOf(tree).c_str());
      std::abort();
    }
  }
  return 0;
}
