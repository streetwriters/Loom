/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <react/renderer/loom/mounting/LoomTextContent.h>
#include <react/renderer/loom/props/LoomProps.h>
#include <react/renderer/core/Props.h>
#include <react/renderer/core/State.h>
#include <react/renderer/core/ReactPrimitives.h>

namespace facebook::react {

enum class LoomOpcode : int {
  Create = 0,
  UpdateProps = 1,
  Insert = 2,
  Remove = 3,
  Layout = 4,
  Delete = 5,
  Padding = 6,
  OverflowInset = 7,
  /** An insert that also carries the view's first frame (`DirectInsertOperation::hasLayout`). */
  InsertWithLayout = 8,
};

static_assert(static_cast<int>(LoomOpcode::Create) == 0);
static_assert(static_cast<int>(LoomOpcode::UpdateProps) == 1);
static_assert(static_cast<int>(LoomOpcode::Insert) == 2);
static_assert(static_cast<int>(LoomOpcode::Remove) == 3);
static_assert(static_cast<int>(LoomOpcode::Layout) == 4);
static_assert(static_cast<int>(LoomOpcode::Delete) == 5);
static_assert(static_cast<int>(LoomOpcode::Padding) == 6);
static_assert(static_cast<int>(LoomOpcode::OverflowInset) == 7);
static_assert(static_cast<int>(LoomOpcode::InsertWithLayout) == 8);

struct DirectCreateOperation {
  Tag tag;
  bool layoutable;
  std::string componentName;
  /**
   * The node's full merged props, shared with the renderer rather than copied (`LoomProps` is
   * immutable once shared). `props.toDynamic()` gives a host the map form.
   */
  LoomProps props;
  /**
   * For a component with its own descriptor: the props that descriptor parsed
   * from the JSI value. A host that builds Props objects uses these instead of
   * re-parsing `props`, which cannot carry JS-only values.
   */
  std::shared_ptr<const Props> parsedProps{};
  /**
   * For a component with its own descriptor: its state when the view is created. As with Fabric's
   * create mutation, a host applies it before the view's first `finalizeUpdates`.
   */
  std::shared_ptr<const State> state{};
};

struct DirectUpdatePropsOperation {
  Tag tag;
  /** The merged props, or only the changed keys for a component that takes diffs (`sendsPropDiffs`). */
  LoomProps props;
  std::shared_ptr<const Props> parsedProps{};
  /**
   * What a layout animation shows (a frame, or a view it hides and shows again), not React's props: `parsedProps` is
   * then set for every component and is all the view shows, until the next update without this flag. `props` may leave
   * out what `parsedProps` changed. Unlike `LoomMountBatch::animationFrame`, it can be in a commit's batch.
   */
  bool animationFrame{false};
};

struct DirectInsertOperation {
  Tag parentTag;
  Tag tag;
  size_t index;
  /**
   * Only for a host with `LoomPlatformTraits::insertsCarryInitialLayout`: the
   * inserted view was created in this batch and this is its first frame, as a
   * `DirectLayoutOperation` would carry it (relative to `parentTag`). No Layout
   * operation follows for the tag in this batch. Always false otherwise.
   */
  bool hasLayout{false};
  int displayType{1};
  int layoutDirection{1};
  float x{0};
  float y{0};
  float width{0};
  float height{0};
};

struct DirectRemoveOperation {
  Tag parentTag;
  Tag tag;
  size_t index;
};

struct DirectLayoutOperation {
  Tag tag;
  Tag parentTag;
  int displayType;
  int layoutDirection;
  float x;
  float y;
  float width;
  float height;
};

struct DirectDeleteOperation {
  Tag tag;
};

struct DirectPaddingOperation {
  Tag tag;
  /** Border plus padding: left, top, right, bottom. */
  std::array<float, 4> insets;
  /** The border part of `insets` (Fabric's `LayoutMetrics::borderWidth`). */
  std::array<float, 4> borderWidths{};
};

struct DirectOverflowInsetOperation {
  Tag tag;
  std::array<float, 4> insets;
};

using DirectMountOperation = std::variant<
    DirectCreateOperation,
    DirectUpdatePropsOperation,
    DirectInsertOperation,
    DirectRemoveOperation,
    DirectLayoutOperation,
    DirectDeleteOperation,
    DirectPaddingOperation,
    DirectOverflowInsetOperation>;

/** Typed, ordered operations for one Loom renderer commit. */
struct LoomMountBatch {
  enum Phase : size_t {
    CreateAndProps = 0,
    Removes = 1,
    Inserts = 2,
    Padding = 3,
    Layout = 4,
    Deletes = 5,
    PhaseCount = 6,
  };

  std::vector<DirectMountOperation> operations;
  std::array<std::vector<size_t>, PhaseCount> phaseOperationIndexes;
  size_t instructionCount{0};
  size_t objectCount{0};
  /**
   * Deprecated, always false. A view replaced under the same tag is now retired by the batch
   * itself: its removes and delete come before the create in `CreateAndProps`, so no host needs
   * a pre-pass. Kept so hosts written against it still compile.
   */
  bool requiresTagReplacement{false};
  /**
   * The batch is a frame of an animation (Loom's animation lane, a layout
   * animation driver), not a React commit. Text resized by it is drawn in the
   * same frame; text resized by a commit can be drawn in the background.
   */
  bool animationFrame{false};
  /**
   * What paragraphs draw from this batch on, in place of what the renderer published for them (a text size that
   * animates). The last entry of a tag holds.
   */
  std::vector<std::pair<Tag, LoomSharedTextContent>> texts;
  /**
   * What the paragraphs drew whose text sizes this commit changed (`loomTextSizesWatched`). With the batch, because
   * the renderer may be computing a later commit by the time it mounts.
   */
  std::unordered_map<Tag, LoomSharedTextContent> previousTexts;

  /**
   * Appends to the operation's own phase, or to `phaseOverride`: the core puts the removes and
   * delete that retire a view replaced under the same tag into `CreateAndProps`, ahead of the
   * create that reuses the tag, so a host applies them in plain batch order.
   */
  void append(DirectMountOperation operation, size_t phaseOverride = PhaseCount) {
    const auto operationIndex = operations.size();
    const auto phase = phaseOverride != PhaseCount ? phaseOverride : std::visit(
        [](const auto& typed) -> size_t {
          using T = std::decay_t<decltype(typed)>;
          if constexpr (std::is_same_v<T, DirectRemoveOperation>) {
            return Removes;
          } else if constexpr (std::is_same_v<T, DirectInsertOperation>) {
            return Inserts;
          } else if constexpr (
              std::is_same_v<T, DirectPaddingOperation> ||
              std::is_same_v<T, DirectOverflowInsetOperation>) {
            return Padding;
          } else if constexpr (std::is_same_v<T, DirectLayoutOperation>) {
            return Layout;
          } else if constexpr (std::is_same_v<T, DirectDeleteOperation>) {
            return Deletes;
          } else {
            return CreateAndProps;
          }
        },
        operation);
    std::visit(
        [this](const auto& typed) {
          using T = std::decay_t<decltype(typed)>;
          if constexpr (std::is_same_v<T, DirectCreateOperation>) {
            instructionCount += 3;
            objectCount += 2;
          } else if constexpr (std::is_same_v<T, DirectUpdatePropsOperation>) {
            instructionCount += 2;
            objectCount += 1;
          } else if constexpr (std::is_same_v<T, DirectInsertOperation>) {
            instructionCount += typed.hasLayout ? 10 : 4;
          } else if constexpr (std::is_same_v<T, DirectRemoveOperation>) {
            instructionCount += 4;
          } else if constexpr (std::is_same_v<T, DirectLayoutOperation>) {
            instructionCount += 9;
          } else if constexpr (std::is_same_v<T, DirectDeleteOperation>) {
            instructionCount += 2;
          } else {
            instructionCount += 6;
          }
        },
        operation);
    operations.push_back(std::move(operation));
    phaseOperationIndexes[phase].push_back(operationIndex);
  }

  /** Room for a commit that creates `creates` views, so that the vectors are not grown one doubling at a time. */
  void reserve(size_t creates) {
    operations.reserve(operations.size() + creates * 2);
    phaseOperationIndexes[CreateAndProps].reserve(creates);
    phaseOperationIndexes[Inserts].reserve(creates);
  }

  /**
   * The phase each operation was appended to, by operation index. A host that rebuilds a batch
   * appends each operation back with its phase, or a retired view's removes and delete fall
   * behind the create that reuses its tag.
   */
  std::vector<size_t> operationPhases() const {
    std::vector<size_t> phases(operations.size(), CreateAndProps);
    for (size_t phase = 0; phase < PhaseCount; ++phase) {
      for (const auto index : phaseOperationIndexes[phase]) {
        phases[index] = phase;
      }
    }
    return phases;
  }

  /** Appends every operation of `other` with the phase it has there. */
  void appendAll(LoomMountBatch&& other) {
    const auto phases = other.operationPhases();
    for (size_t index = 0; index < other.operations.size(); ++index) {
      append(std::move(other.operations[index]), phases[index]);
    }
    texts.insert(texts.end(), other.texts.begin(), other.texts.end());
  }

  void clear() {
    operations.clear();
    texts.clear();
    previousTexts.clear();
    for (auto& phase : phaseOperationIndexes)
      phase.clear();
    instructionCount = 0;
    objectCount = 0;
    requiresTagReplacement = false;
    animationFrame = false;
  }
};

} // namespace facebook::react
