/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/** The renderer on a platform whose views always keep their children (tests/platform). */

#include <map>

#include <gtest/gtest.h>

#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/core/LoomViewClassification.h>
#include <react/renderer/loom/tests/LoomTestTraits.h>

namespace facebook::react {

TEST(LoomPlatformTraitsTest, AViewKeepsItsChildrenWhateverItsProps) {
  EXPECT_TRUE(loom_detail::formsStackingContextOfProps(LoomProps{}));

  std::map<Tag, Tag> parents;
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [&parents](SurfaceId, LoomMountBatch batch) {
    for (const auto& operation : batch.operations) {
      if (const auto* insert = std::get_if<DirectInsertOperation>(&operation)) {
        parents[insert->tag] = insert->parentTag;
      }
    }
  };
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};

  LoomRenderer renderer(1, std::move(operations));
  renderer.setConstraints(200, 200, 200, 200);
  renderer.createNode(1, "Root", folly::dynamic::object());
  // A background gives the view a host view, but no stacking context of its own.
  const folly::dynamic box = folly::dynamic::object("width", 50)("height", 50)("backgroundColor", static_cast<int64_t>(0xff112233));
  renderer.createNode(2, "RCTView", box);
  renderer.createNode(3, "RCTView", box);
  renderer.setChildren(2, {3});
  renderer.completeRoot(1, {2});
  EXPECT_EQ(parents[2], 1);
  EXPECT_EQ(parents[3], 2);

  // It stays so when a prop that would form one goes away.
  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("opacity", 0.5));
  renderer.completeRoot(1, {2});
  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("opacity", nullptr));
  renderer.completeRoot(1, {2});
  EXPECT_EQ(parents[3], 2);
}

} // namespace facebook::react
