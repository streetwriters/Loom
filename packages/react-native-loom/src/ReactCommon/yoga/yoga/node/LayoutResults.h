/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include <yoga/debug/AssertFatal.h>
#include <yoga/enums/Dimension.h>
#include <yoga/enums/Direction.h>
#include <yoga/enums/Edge.h>
#include <yoga/enums/PhysicalEdge.h>
#include <yoga/node/CachedMeasurement.h>
#include <yoga/numeric/FloatOptional.h>

namespace facebook::yoga {

// The measurement cache of a node: the first InlineCount entries live in the node, the rest are allocated the first time
// a node needs them. Most nodes record fewer than InlineCount distinct measurements.
template <int32_t Max, int32_t InlineCount>
class MeasurementCache {
 public:
  MeasurementCache() = default;
  MeasurementCache(const MeasurementCache& other) : inline_(other.inline_) {
    if (other.overflow_) {
      overflow_ = std::make_unique<Overflow>(*other.overflow_);
    }
  }
  MeasurementCache& operator=(const MeasurementCache& other) {
    if (this != &other) {
      inline_ = other.inline_;
      overflow_ = other.overflow_ ? std::make_unique<Overflow>(*other.overflow_) : nullptr;
    }
    return *this;
  }
  MeasurementCache(MeasurementCache&&) noexcept = default;
  MeasurementCache& operator=(MeasurementCache&&) noexcept = default;

  const CachedMeasurement& operator[](size_t i) const {
    if (i < InlineCount) {
      return inline_[i];
    }
    static const CachedMeasurement kEmpty{};
    return overflow_ ? (*overflow_)[i - InlineCount] : kEmpty;
  }

  CachedMeasurement& operator[](size_t i) {
    if (i < InlineCount) {
      return inline_[i];
    }
    if (!overflow_) {
      overflow_ = std::make_unique<Overflow>();
    }
    return (*overflow_)[i - InlineCount];
  }

 private:
  using Overflow = std::array<CachedMeasurement, Max - InlineCount>;
  std::array<CachedMeasurement, InlineCount> inline_ = {};
  std::unique_ptr<Overflow> overflow_;
};

// Aligned to 4 bytes, as the rest of `LayoutResults`.
#pragma pack(push, 4)
struct RoundedOrigin {
  double left = YGUndefined;
  double top = YGUndefined;
};
#pragma pack(pop)

struct LayoutResults {
  // This value was chosen based on empirical data:
  // 98% of analyzed layouts require less than 8 entries.
  static constexpr int32_t MaxCachedMeasurements = 8;

  uint32_t computedFlexBasisGeneration = 0;
  FloatOptional computedFlexBasis = {};

  // Per-flex-item floor along the main axis derived from CSS Flexbox §4.5
  // automatic minimum sizing. Set by `resolveFlexibleLength` when the parent's
  // config does NOT carry the `MinSizeUndefinedInsteadOfAuto` errata and the
  // item has no explicit main-axis `min-{width,height}`. Read by the
  // shrink/bound machinery to keep items at least this large. `Undefined`
  // means "no auto-min applies."
  FloatOptional computedAutoMinMainSize = {};

  // Memoized min-content sizes for §4.5, indexed by dimension and valid only
  // during layout generation `minContentGeneration`. A leaf stores its measured
  // min-content without padding and border, which doesn't depend on the owner.
  // A container stores its full min-content, which depends on
  // `minContentOwnerWidth` through percentage padding and margins.
  std::array<uint32_t, 2> minContentGeneration = {};
  std::array<float, 2> minContentOwnerWidth = {{YGUndefined, YGUndefined}};
  std::array<float, 2> minContent = {{YGUndefined, YGUndefined}};

  // Instead of recomputing the entire layout every single time, we cache some
  // information to break early when nothing changed
  uint32_t generationCount = 0;
  uint32_t configVersion = 0;
  Direction lastOwnerDirection = Direction::Inherit;

  uint32_t nextCachedMeasurementsIndex = 0;

  // From here to `cachedLayout` the fields take the place of React Native's eight inline measurements: libraries built
  // against React Native's headers hold a `yoga::Node` and read the fields after it, so its layout must not change.

  // Left and top as layout set them, before pixel-grid rounding: a live tree rounds a node it did not visit from these.
  std::array<float, 2> rawPosition = {};

  // Whether Yoga computed this node (rather than restoring it from its cache) since it was last rounded.
  bool recomputed = false;

  // Layout was written to this node or one below it since the pixel grid last rounded it. A live-tree rounding pass skips
  // the children of a restored node that have none.
  bool touched = false;

  // The absolute origin the layout was last rounded at, to skip a subtree that did not move.
  RoundedOrigin roundedOrigin;

  // The unrounded left, top, width and height the layout was last rounded from, and what it was rounded to: a node Yoga
  // restored with the same values is not rounded again.
  std::array<float, 4> roundedInputs = {{YGUndefined, YGUndefined, YGUndefined, YGUndefined}};
  std::array<float, 4> roundedOutputs = {};

  // Entries past `InlineCachedMeasurements` are allocated, for the nodes of a live tree only: a library's own nodes are
  // destroyed by code that does not know of the allocation.
  static constexpr int32_t InlineCachedMeasurements = 5;
  MeasurementCache<MaxCachedMeasurements, InlineCachedMeasurements> cachedMeasurements;
  std::array<uint8_t, 36 - sizeof(void*)> reserved = {};

  CachedMeasurement cachedLayout{};

  Direction direction() const {
    return direction_;
  }

  void setDirection(Direction direction) {
    direction_ = direction;
  }

  bool hadOverflow() const {
    return hadOverflow_;
  }

  void setHadOverflow(bool hadOverflow) {
    hadOverflow_ = hadOverflow;
  }

  float dimension(Dimension axis) const {
    return dimensions_[yoga::to_underlying(axis)];
  }

  void setDimension(Dimension axis, float dimension) {
    dimensions_[yoga::to_underlying(axis)] = dimension;
  }

  float measuredDimension(Dimension axis) const {
    return measuredDimensions_[yoga::to_underlying(axis)];
  }

  float rawDimension(Dimension axis) const {
    return rawDimensions_[yoga::to_underlying(axis)];
  }

  void setMeasuredDimension(Dimension axis, float dimension) {
    measuredDimensions_[yoga::to_underlying(axis)] = dimension;
  }

  void setRawDimension(Dimension axis, float dimension) {
    rawDimensions_[yoga::to_underlying(axis)] = dimension;
  }

  float position(PhysicalEdge physicalEdge) const {
    return position_[yoga::to_underlying(physicalEdge)];
  }

  void setPosition(PhysicalEdge physicalEdge, float dimension) {
    position_[yoga::to_underlying(physicalEdge)] = dimension;
    if (physicalEdge == PhysicalEdge::Left) {
      rawPosition[0] = dimension;
    } else if (physicalEdge == PhysicalEdge::Top) {
      rawPosition[1] = dimension;
    }
  }

  void setRoundedPosition(PhysicalEdge physicalEdge, float dimension) {
    position_[yoga::to_underlying(physicalEdge)] = dimension;
  }

  float margin(PhysicalEdge physicalEdge) const {
    return margin_[yoga::to_underlying(physicalEdge)];
  }

  void setMargin(PhysicalEdge physicalEdge, float dimension) {
    margin_[yoga::to_underlying(physicalEdge)] = dimension;
  }

  float border(PhysicalEdge physicalEdge) const {
    return border_[yoga::to_underlying(physicalEdge)];
  }

  void setBorder(PhysicalEdge physicalEdge, float dimension) {
    border_[yoga::to_underlying(physicalEdge)] = dimension;
  }

  float padding(PhysicalEdge physicalEdge) const {
    return padding_[yoga::to_underlying(physicalEdge)];
  }

  void setPadding(PhysicalEdge physicalEdge, float dimension) {
    padding_[yoga::to_underlying(physicalEdge)] = dimension;
  }

  bool operator==(LayoutResults layout) const;

 private:
  Direction direction_ : bitCount<Direction>() = Direction::Inherit;
  bool hadOverflow_ : 1 = false;

  std::array<float, 2> dimensions_ = {{YGUndefined, YGUndefined}};
  std::array<float, 2> measuredDimensions_ = {{YGUndefined, YGUndefined}};
  std::array<float, 2> rawDimensions_ = {{YGUndefined, YGUndefined}};
  std::array<float, 4> position_ = {};
  std::array<float, 4> margin_ = {};
  std::array<float, 4> border_ = {};
  std::array<float, 4> padding_ = {};
};

// React Native's size; Node.cpp checks the offsets.
static_assert(sizeof(LayoutResults) == 432);

} // namespace facebook::yoga
