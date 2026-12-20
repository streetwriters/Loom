/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <yoga/Yoga.h>
#include <yoga/node/Node.h>

namespace facebook::yoga {

// Round a point value to the nearest physical pixel based on DPI
// (pointScaleFactor)
float roundValueToPixelGrid(
    double value,
    double pointScaleFactor,
    bool forceCeil,
    bool forceFloor);

#ifdef LOOM_YOGA_COUNTERS
// Nodes whose layout was rounded (not skipped as unchanged) since the counter was last cleared.
extern unsigned long gRoundedNodes;
#endif

// Round the layout results of a node and its subtree to the pixel grid.
// Returns whether a live tree's node, or one below it, that Yoga did not visit has a different rounded layout, which it
// then reports as a new layout.
bool roundLayoutResultsToPixelGrid(
    yoga::Node* node,
    double absoluteLeft,
    double absoluteTop);

} // namespace facebook::yoga
