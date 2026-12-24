/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <array>
#include <vector>

#include <react/renderer/components/view/ViewProps.h>

namespace facebook::react {

/**
 * `LoomListView`'s props: the ordinary View props plus what the list core writes as host commands (the `loom*` keys,
 * LoomListController.cpp `publishHostProps`) and the app's list settings. The interop host could read these through a
 * classic ViewManager; a Fabric component view needs its own props class to see them.
 */
class LoomListViewProps final : public ViewProps {
 public:
  LoomListViewProps() = default;
  LoomListViewProps(const PropsParserContext& context, const LoomListViewProps& sourceProps, const RawProps& rawProps);

  bool horizontal{false};
  bool scrollEnabled{true};
  bool showsIndicator{true};
  bool bounces{true};
  bool reorderable{false};
  // The ScrollView surface: snapping, paging, deceleration, insets and the keyboard.
  double snapToInterval{0};
  bool snapToItems{false};
  bool hasSnapToOffsets{false};
  std::vector<double> snapToOffsets;
  /** -1 disabled, 0 start, 1 centre, 2 end. */
  int snapToAlignment{-1};
  bool pagingEnabled{false};
  /** UIScrollView's normal rate (0.998). */
  double decelerationRate{0.998};
  bool keyboardDismissModePresent{false};
  std::string keyboardDismissMode{"none"};
  std::string keyboardShouldPersistTaps{"never"};
  bool hasContentInset{false};
  std::array<double, 4> contentInset{};
  bool hasScrollIndicatorInsets{false};
  std::array<double, 4> scrollIndicatorInsets{};
  bool contentInsetAdjustmentBehaviorPresent{false};
  std::string contentInsetAdjustmentBehavior{"never"};
  bool automaticallyAdjustContentInsetsPresent{false};
  bool automaticallyAdjustContentInsets{true};
  float scrollEventThrottle{0};
  bool scrollsToTop{true};

  // The static store and the core's commands. A JS commit rebuilds this props object from the
  // JS-side tree, where the core's writes never appear, so each `has*` flag records whether this update actually
  // carries the key: the host applies a loom field only when it is present, never from a reparsed default (the same
  // reason Android's view manager is only called for changed props).
  bool hold{true};
  bool hasHold{false};
  float contentSize{0};
  bool hasContentSize{false};
  bool hasMap{false};
  /** [x0, bias]. */
  std::array<double, 2> map{};
  bool hasOffset{false};
  /** [offset, sequence]. */
  std::array<double, 2> offset{};
  bool hasShift{false};
  /** [shift, sequence]. */
  std::array<double, 2> shift{};
  bool hasAnimateTo{false};
  /** [offset, sequence]. */
  std::array<double, 2> animateTo{};
  /** [present, tag, flowStart, size, nextStart]. */
  std::vector<double> sticky;
  bool hasSticky{false};
  /** Bench-only stale-frame check (LoomList `loomTestHooks`): [tag, key, start, size, contentVersion] per bound row. */
  bool hasRowChecks{false};
  std::vector<std::array<double, 5>> rowChecks;
  bool hasBlankPx{false};
  double blankPx{0};
  /** `refreshControl` from JS: the element's props, applied by the host's UIRefreshControl. */
  bool refresh{false};
  bool refreshing{false};
  bool hasRefreshStyle{false};
  SharedColor refreshTint;
  std::string refreshTitle;
  SharedColor refreshTitleColor;
};

} // namespace facebook::react
