/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "LoomListViewProps.h"

#include <folly/dynamic.h>
#include <react/renderer/core/RawProps.h>

namespace facebook::react {

LoomListViewProps::LoomListViewProps(
    const PropsParserContext& context,
    const LoomListViewProps& sourceProps,
    const RawProps& rawProps)
    : ViewProps(context, sourceProps, rawProps),
      // A props update carries only the changed keys (LoomHost.h): everything else is inherited, as ViewProps does.
      // Without this a commit that does not mention `reorderable`, or the core's loom-only patch, resets the field.
      horizontal(sourceProps.horizontal),
      scrollEnabled(sourceProps.scrollEnabled),
      showsIndicator(sourceProps.showsIndicator),
      bounces(sourceProps.bounces),
      reorderable(sourceProps.reorderable),
      snapToInterval(sourceProps.snapToInterval),
      snapToItems(sourceProps.snapToItems),
      snapToOffsets(sourceProps.snapToOffsets),
      snapToAlignment(sourceProps.snapToAlignment),
      pagingEnabled(sourceProps.pagingEnabled),
      decelerationRate(sourceProps.decelerationRate),
      keyboardDismissMode(sourceProps.keyboardDismissMode),
      keyboardShouldPersistTaps(sourceProps.keyboardShouldPersistTaps),
      contentInset(sourceProps.contentInset),
      scrollIndicatorInsets(sourceProps.scrollIndicatorInsets),
      contentInsetAdjustmentBehavior(sourceProps.contentInsetAdjustmentBehavior),
      automaticallyAdjustContentInsets(sourceProps.automaticallyAdjustContentInsets),
      scrollEventThrottle(sourceProps.scrollEventThrottle),
      hold(sourceProps.hold),
      scrollsToTop(sourceProps.scrollsToTop),
      contentSize(sourceProps.contentSize),
      map(sourceProps.map),
      offset(sourceProps.offset),
      shift(sourceProps.shift),
      animateTo(sourceProps.animateTo),
      sticky(sourceProps.sticky),
      rowChecks(sourceProps.rowChecks),
      blankPx(sourceProps.blankPx),
      refresh(sourceProps.refresh),
      refreshing(sourceProps.refreshing),
      refreshTint(sourceProps.refreshTint),
      refreshTitle(sourceProps.refreshTitle),
      refreshTitleColor(sourceProps.refreshTitleColor)
{
  // The `has*` flags are per-update, not inherited: they say whether this update carries a core-written key, so the
  // host applies a one-way write exactly once instead of re-asserting a default (LoomListViewProps.h).
  const auto raw = rawProps.toDynamic();
  if (!raw.isObject()) {
    return;
  }
  const auto boolOf = [&](const char* key, bool fallback) {
    const auto* value = raw.get_ptr(key);
    return value != nullptr && value->isBool() ? value->asBool() : fallback;
  };
  const auto numberOf = [&](const char* key, double fallback) {
    const auto* value = raw.get_ptr(key);
    return value != nullptr && value->isNumber() ? value->asDouble() : fallback;
  };
  const auto arrayOf2 = [&](const char* key, std::array<double, 2>& into) {
    const auto* value = raw.get_ptr(key);
    if (value == nullptr || !value->isArray() || value->size() < 2) {
      return false;
    }
    into[0] = (*value)[0].asDouble();
    into[1] = (*value)[1].asDouble();
    return true;
  };

  horizontal = boolOf("horizontal", horizontal, false);
  scrollEnabled = boolOf("scrollEnabled", scrollEnabled, true);
  showsIndicator = boolOf("showsIndicator", showsIndicator, true);
  bounces = boolOf("bounces", bounces, true);
  reorderable = boolOf("reorderable", reorderable, false);
  snapToInterval = numberOf("snapToInterval", snapToInterval, 0);
  snapToItems = boolOf("snapToItems", snapToItems, false);
  pagingEnabled = boolOf("pagingEnabled", pagingEnabled, false);
  decelerationRate = numberOf("decelerationRate", decelerationRate, 0.998);
  scrollEventThrottle = static_cast<float>(numberOf("scrollEventThrottle", scrollEventThrottle, 0));
  scrollsToTop = boolOf("scrollsToTop", scrollsToTop, true);

  if (const auto* value = raw.get_ptr("snapToOffsets"); value != nullptr && value->isArray()) {
    hasSnapToOffsets = true;
    snapToOffsets.clear();
    snapToOffsets.reserve(value->size());
    for (const auto& item : *value) {
      snapToOffsets.push_back(item.asDouble());
    }
  }
  if (const auto* value = raw.get_ptr("snapToAlignment"); value != nullptr && value->isString()) {
    const auto& word = value->getString();
    snapToAlignment = word == "center" ? 1 : word == "end" ? 2 : word == "start" ? 0 : -1;
  }
  if (const auto* value = raw.get_ptr("keyboardDismissMode"); value != nullptr && value->isString()) {
    keyboardDismissMode = value->getString();
    keyboardDismissModePresent = true;
  }
  if (const auto* value = raw.get_ptr("keyboardShouldPersistTaps"); value != nullptr && value->isString()) {
    keyboardShouldPersistTaps = value->getString();
  }
  const auto insetsOf = [&](const char* key, std::array<double, 4>& into) {
    const auto* value = raw.get_ptr(key);
    if (value == nullptr || !value->isObject()) {
      return false;
    }
    const auto read = [&](const char* edge, size_t index) {
      if (const auto* number = value->get_ptr(edge); number != nullptr && number->isNumber()) {
        into[index] = number->asDouble();
      }
    };
    read("top", 0);
    read("left", 1);
    read("bottom", 2);
    read("right", 3);
    return true;
  };
  hasContentInset = insetsOf("contentInset", contentInset);
  hasScrollIndicatorInsets = insetsOf("scrollIndicatorInsets", scrollIndicatorInsets);
  if (const auto* value = raw.get_ptr("contentInsetAdjustmentBehavior");
      value != nullptr && value->isString()) {
    contentInsetAdjustmentBehavior = value->getString();
    contentInsetAdjustmentBehaviorPresent = true;
  }
  if (const auto* value = raw.get_ptr("automaticallyAdjustContentInsets");
      value != nullptr && value->isBool()) {
    automaticallyAdjustContentInsets = value->asBool();
    automaticallyAdjustContentInsetsPresent = true;
  }

  if (raw.get_ptr("loomHold") != nullptr) {
    hold = boolOf("loomHold", hold);
    hasHold = true;
  }
  if (raw.get_ptr("loomContentSize") != nullptr) {
    contentSize = static_cast<float>(numberOf("loomContentSize", contentSize));
    hasContentSize = true;
  }
  hasMap = arrayOf2("loomMap", map);
  hasOffset = arrayOf2("loomOffset", offset);
  hasShift = arrayOf2("loomShift", shift);
  hasAnimateTo = arrayOf2("loomAnimateTo", animateTo);
  if (const auto* value = raw.get_ptr("loomSticky"); value != nullptr && value->isArray()) {
    hasSticky = true;
    sticky.clear();
    sticky.reserve(value->size());
    for (const auto& item : *value) {
      sticky.push_back(item.asDouble());
    }
  }
  if (const auto* value = raw.get_ptr("loomRows"); value != nullptr && value->isArray()) {
    hasRowChecks = true;
    rowChecks.clear();
    rowChecks.reserve(value->size());
    for (const auto& item : *value) {
      if (!item.isArray() || item.size() < 5) {
        continue;
      }
      rowChecks.push_back(
          {item[0].asDouble(), item[1].asDouble(), item[2].asDouble(), item[3].asDouble(), item[4].asDouble()});
    }
  }
  if (const auto* value = raw.get_ptr("loomBlank"); value != nullptr && value->isNumber()) {
    hasBlankPx = true;
    blankPx = value->asDouble();
  }
  refresh = boolOf("loomRefresh", refresh);
  refreshing = boolOf("loomRefreshing", refreshing);
  if (const auto* value = raw.get_ptr("loomRefreshTint"); value != nullptr && value->isString()) {
    refreshTint = value->getString();
  }
  if (const auto* value = raw.get_ptr("loomRefreshTitle"); value != nullptr && value->isString()) {
    refreshTitle = value->getString();
  }
  if (const auto* value = raw.get_ptr("loomRefreshTitleColor"); value != nullptr && value->isString()) {
    refreshTitleColor = value->getString();
  }
}

} // namespace facebook::react
