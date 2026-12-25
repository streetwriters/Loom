/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <yoga/Yoga.h>

#include <yoga/algorithm/PixelGrid.h>
#include <yoga/numeric/Comparison.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace facebook::yoga {

#ifdef LOOM_YOGA_COUNTERS
unsigned long gRoundedNodes = 0;
#endif

namespace {

double roundValueToPixelGridDouble(
    const double value,
    const double pointScaleFactor,
    const bool forceCeil,
    const bool forceFloor) {
  double scaledValue = value * pointScaleFactor;
  // We want to calculate `fractional` such that `floor(scaledValue) =
  // scaledValue
  // - fractional`.
  //
  // `copysign(x - trunc(x), x)` is bit-identical to `fmod(x, 1.0)` for every
  // double (including -0.0, infinities and NaN) but avoids the libm `fmod`
  // loop, which is slow on some platforms (e.g. Android's bionic). This
  // function runs six times per node on every layout pass.
  double fractional =
      std::copysign(scaledValue - std::trunc(scaledValue), scaledValue);
  if (fractional < 0) {
    // This branch is for handling negative numbers for `value`.
    //
    // Regarding `floor` and `ceil`. Note that for a number x, `floor(x) <= x <=
    // ceil(x)` even for negative numbers. Here are a couple of examples:
    //   - x =  2.2: floor( 2.2) =  2, ceil( 2.2) =  3
    //   - x = -2.2: floor(-2.2) = -3, ceil(-2.2) = -2
    //
    // Regarding `fmodf`. For fractional negative numbers, `fmodf` returns a
    // negative number. For example, `fmodf(-2.2) = -0.2`. However, we want
    // `fractional` to be the number such that subtracting it from `value` will
    // give us `floor(value)`. In the case of negative numbers, adding 1 to
    // `fmodf(value)` gives us this. Let's continue the example from above:
    //   - fractional = fmodf(-2.2) = -0.2
    //   - Add 1 to the fraction: fractional2 = fractional + 1 = -0.2 + 1 = 0.8
    //   - Finding the `floor`: -2.2 - fractional2 = -2.2 - 0.8 = -3
    ++fractional;
  }
  if (yoga::inexactEquals(fractional, 0)) {
    // First we check if the value is already rounded
    scaledValue = scaledValue - fractional;
  } else if (yoga::inexactEquals(fractional, 1.0)) {
    scaledValue = scaledValue - fractional + 1.0;
  } else if (forceCeil) {
    // Next we check if we need to use forced rounding
    scaledValue = scaledValue - fractional + 1.0;
  } else if (forceFloor) {
    scaledValue = scaledValue - fractional;
  } else {
    // Finally we just round the value
    scaledValue = scaledValue - fractional +
        (!std::isnan(fractional) &&
                 (fractional > 0.5 || yoga::inexactEquals(fractional, 0.5))
             ? 1.0
             : 0.0);
  }
  return (std::isnan(scaledValue) || std::isnan(pointScaleFactor))
      ? YGUndefined
      : scaledValue / pointScaleFactor;
}

} // namespace

float roundValueToPixelGrid(
    const double value,
    const double pointScaleFactor,
    const bool forceCeil,
    const bool forceFloor) {
  return static_cast<float>(roundValueToPixelGridDouble(
      value, pointScaleFactor, forceCeil, forceFloor));
}

#ifdef LOOM_YOGA_VERIFY_SKIP
// The children a rounding pass skipped must already hold the layout it would give them.
void verifyRestored(yoga::Node* const node, const double parentLeft, const double parentTop) {
  const auto& layout = node->getLayout();
  const auto same = [](double x, double y) { return x == y || (std::isnan(x) && std::isnan(y)); };
  const bool fine = !layout.recomputed && same(layout.roundedOrigin.left, parentLeft) &&
      same(layout.roundedOrigin.top, parentTop) && same(layout.roundedInputs[0], layout.rawPosition[0]) &&
      same(layout.roundedInputs[1], layout.rawPosition[1]) &&
      same(layout.roundedInputs[2], layout.rawDimension(Dimension::Width)) &&
      same(layout.roundedInputs[3], layout.rawDimension(Dimension::Height)) &&
      same(layout.position(PhysicalEdge::Left), layout.roundedOutputs[0]) &&
      same(layout.position(PhysicalEdge::Top), layout.roundedOutputs[1]) &&
      same(layout.dimension(Dimension::Width), layout.roundedOutputs[2]) &&
      same(layout.dimension(Dimension::Height), layout.roundedOutputs[3]);
  if (!fine) {
    std::fprintf(
        stderr,
        "pixel grid skipped a stale subtree: recomputed=%d origin=(%g,%g) want=(%g,%g) raw=(%g,%g %gx%g) pos=(%g,%g %gx%g) out=(%g,%g %gx%g)\n",
        layout.recomputed, layout.roundedOrigin.left, layout.roundedOrigin.top, parentLeft, parentTop, layout.rawPosition[0],
        layout.rawPosition[1], layout.rawDimension(Dimension::Width), layout.rawDimension(Dimension::Height),
        layout.position(PhysicalEdge::Left), layout.position(PhysicalEdge::Top), layout.dimension(Dimension::Width),
        layout.dimension(Dimension::Height), layout.roundedOutputs[0], layout.roundedOutputs[1], layout.roundedOutputs[2],
        layout.roundedOutputs[3]);
    std::abort();
  }
  // Yoga leaves the nodes below a hidden one dirty, so a node added there gets its first layout when it is shown.
  if (node->style().display() == Display::None) {
    return;
  }
  for (yoga::Node* child : node->getChildren()) {
    if (child->getOwner() == node) {
      verifyRestored(child, parentLeft + layout.rawPosition[0], parentTop + layout.rawPosition[1]);
    }
  }
}
#endif

bool roundLayoutResultsToPixelGrid(
    yoga::Node* const node,
    const double absoluteLeft,
    const double absoluteTop) {
  const auto pointScaleFactor =
      static_cast<double>(node->getConfig()->getPointScaleFactor());

  // A node of a live tree Yoga did not visit in this pass still holds its rounded layout: it is rounded again from the
  // unrounded values, as a node Fabric clones for the pass is.
  const bool liveTree = node->getConfig()->liveTree();
  auto& layout = node->getLayout();
  const bool watchRounded = liveTree && !node->getHasNewLayout();
  if (liveTree && !layout.recomputed && layout.roundedOrigin.left == absoluteLeft &&
      layout.roundedOrigin.top == absoluteTop &&
      layout.roundedInputs[0] == layout.rawPosition[0] &&
      layout.roundedInputs[1] == layout.rawPosition[1] &&
      layout.roundedInputs[2] == layout.rawDimension(Dimension::Width) &&
      layout.roundedInputs[3] == layout.rawDimension(Dimension::Height)) {
    // Yoga restored it from its cache and it did not move or change size: it keeps the rounded layout it had, and only what
    // Yoga computed below it is rounded.
    layout.setRoundedPosition(PhysicalEdge::Left, layout.roundedOutputs[0]);
    layout.setRoundedPosition(PhysicalEdge::Top, layout.roundedOutputs[1]);
    layout.setDimension(Dimension::Width, layout.roundedOutputs[2]);
    layout.setDimension(Dimension::Height, layout.roundedOutputs[3]);
    bool changed = false;
    for (yoga::Node* child : node->getChildren()) {
      if (child->getOwner() != node) {
        continue;
      }
      // Nothing was written to this child or below it since they were rounded: they already hold what rounding gives.
      if (!child->getLayout().touched) {
#ifdef LOOM_YOGA_VERIFY_SKIP
        verifyRestored(child, absoluteLeft + layout.rawPosition[0], absoluteTop + layout.rawPosition[1]);
#endif
        continue;
      }
      changed |= roundLayoutResultsToPixelGrid(
          child,
          absoluteLeft + layout.rawPosition[0],
          absoluteTop + layout.rawPosition[1]);
    }
    layout.touched = false;
    if (changed) {
      node->setHasNewLayout(true);
    }
    return changed;
  }
#ifdef LOOM_YOGA_COUNTERS
  ++gRoundedNodes;
#endif
  if (liveTree) {
    layout.roundedOrigin = {absoluteLeft, absoluteTop};
  }
  const std::array<float, 4> roundedBefore = watchRounded
      ? std::array<float, 4>{
            layout.position(PhysicalEdge::Left),
            layout.position(PhysicalEdge::Top),
            layout.dimension(Dimension::Width),
            layout.dimension(Dimension::Height)}
      : std::array<float, 4>{};

  const double nodeLeft =
      liveTree ? layout.rawPosition[0] : layout.position(PhysicalEdge::Left);
  const double nodeTop =
      liveTree ? layout.rawPosition[1] : layout.position(PhysicalEdge::Top);

  const double nodeWidth = liveTree ? layout.rawDimension(Dimension::Width)
                                    : layout.dimension(Dimension::Width);
  const double nodeHeight = liveTree ? layout.rawDimension(Dimension::Height)
                                     : layout.dimension(Dimension::Height);

  const double absoluteNodeLeft = absoluteLeft + nodeLeft;
  const double absoluteNodeTop = absoluteTop + nodeTop;

  const double absoluteNodeRight = absoluteNodeLeft + nodeWidth;
  const double absoluteNodeBottom = absoluteNodeTop + nodeHeight;

  if (pointScaleFactor != 0.0) {
    // If a node has a custom measure function we never want to round down its
    // size as this could lead to unwanted text truncation.
    const bool textRounding = node->getNodeType() == NodeType::Text;

    layout.setRoundedPosition(
        PhysicalEdge::Left,
        roundValueToPixelGrid(nodeLeft, pointScaleFactor, false, textRounding));

    layout.setRoundedPosition(
        PhysicalEdge::Top,
        roundValueToPixelGrid(nodeTop, pointScaleFactor, false, textRounding));

    // We multiply dimension by scale factor and if the result is close to the
    // whole number, we don't have any fraction To verify if the result is close
    // to whole number we want to check both floor and ceil numbers

    const double scaledNodeWidth = nodeWidth * pointScaleFactor;
    const bool hasFractionalWidth =
        !yoga::inexactEquals(round(scaledNodeWidth), scaledNodeWidth);

    const double scaledNodeHeight = nodeHeight * pointScaleFactor;
    const bool hasFractionalHeight =
        !yoga::inexactEquals(round(scaledNodeHeight), scaledNodeHeight);

    node->getLayout().setDimension(
        Dimension::Width,
        textRounding && !hasFractionalWidth
            ? static_cast<float>(round(scaledNodeWidth) / pointScaleFactor)
            : static_cast<float>(
                  roundValueToPixelGridDouble(
                      absoluteNodeRight,
                      pointScaleFactor,
                      textRounding,
                      false) -
                  roundValueToPixelGridDouble(
                      absoluteNodeLeft,
                      pointScaleFactor,
                      false,
                      textRounding)));

    node->getLayout().setDimension(
        Dimension::Height,
        textRounding && !hasFractionalHeight
            ? static_cast<float>(round(scaledNodeHeight) / pointScaleFactor)
            : static_cast<float>(
                  roundValueToPixelGridDouble(
                      absoluteNodeBottom,
                      pointScaleFactor,
                      textRounding,
                      false) -
                  roundValueToPixelGridDouble(
                      absoluteNodeTop, pointScaleFactor, false, textRounding)));
  }

  if (liveTree) {
    layout.roundedInputs = {
        layout.rawPosition[0],
        layout.rawPosition[1],
        layout.rawDimension(Dimension::Width),
        layout.rawDimension(Dimension::Height)};
    layout.roundedOutputs = {
        layout.position(PhysicalEdge::Left),
        layout.position(PhysicalEdge::Top),
        layout.dimension(Dimension::Width),
        layout.dimension(Dimension::Height)};
    layout.recomputed = false;
    layout.touched = false;
  }
  bool changed = watchRounded &&
      (roundedBefore[0] != layout.position(PhysicalEdge::Left) ||
       roundedBefore[1] != layout.position(PhysicalEdge::Top) ||
       roundedBefore[2] != layout.dimension(Dimension::Width) ||
       roundedBefore[3] != layout.dimension(Dimension::Height));
  for (yoga::Node* child : node->getChildren()) {
    if (child->getOwner() != node) {
      continue;
    }
    changed |= roundLayoutResultsToPixelGrid(child, absoluteNodeLeft, absoluteNodeTop);
  }
  if (changed && liveTree) {
    node->setHasNewLayout(true);
  }
  return changed;
}

} // namespace facebook::yoga
