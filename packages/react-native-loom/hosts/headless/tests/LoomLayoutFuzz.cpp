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

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "LoomOracleCommon.h"

// The headless folly build omits SanitizeLeak.cpp, which an ASan build of folly headers references.
namespace folly::detail {
void annotate_object_collected_impl(void const*) {}
} // namespace folly::detail

namespace facebook::react {

namespace {

// Feeds the generator from the fuzz input; an exhausted input yields zeros, which keeps every tree finite.
class ByteEngine {
 public:
  using result_type = uint32_t;
  ByteEngine(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  static constexpr result_type min() { return 0; }
  static constexpr result_type max() { return UINT32_MAX; }
  result_type operator()() {
    result_type value = 0;
    for (int i = 0; i < 4; ++i) {
      value = (value << 8) | (position_ < size_ ? data_[position_++] : 0);
    }
    return value;
  }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t position_{0};
};

} // namespace

} // namespace facebook::react

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  using namespace facebook::react;
  using namespace facebook::react::oracle;
  static const auto registry = fabricRegistry();
  static const ComponentBuilder builder{registry};

  const Tree tree = GeneratorT<ByteEngine>(data, size).make(0);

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
    if (!near(metrics.x, want.x) || !near(metrics.y, want.y) || !near(metrics.width, want.width) ||
        !near(metrics.height, want.height)) {
      std::fprintf(stderr, "node %zu: Fabric (%g,%g %gx%g) Loom (%g,%g %gx%g)\n%s\n", index, want.x, want.y, want.width,
                   want.height, metrics.x, metrics.y, metrics.width, metrics.height, jsonOf(tree).c_str());
      std::abort();
    }
  }
  return 0;
}
