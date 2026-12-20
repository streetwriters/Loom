/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <folly/dynamic.h>
#include <react/renderer/loom/props/LoomProps.h>

#include <react/renderer/components/view/ViewProps.h>

namespace facebook::react::loom_detail {

/**
 * The props as `ViewShadowNode` sees them, parsed from Loom's merged prop map.
 * Exposed for the headless differential test against Fabric's own `ViewShadowNode`.
 */
ViewProps parseViewProps(const LoomProps& props);
inline ViewProps parseViewProps(const folly::dynamic& props) {
  return parseViewProps(LoomProps::fromDynamic(props));
}

/** `ViewShadowNode::initialize`'s FormsStackingContext, term for term. */
bool formsStackingContext(const ViewProps& viewProps);

/** FormsStackingContext of a View's props, read from the typed values; Fabric's parse only answers a value it does not understand. */
bool formsStackingContextOfProps(const LoomProps& props);

/** `ViewShadowNode::initialize`'s FormsView, term for term (0.89). */
bool formsView(const ViewProps& viewProps);

/**
 * Whether a `Box` component needs no host view: Fabric flattens it. This is the rule the renderer
 * classifies `layoutOnlyNode` with; it is Fabric's `!formsView(parsed props)`, with a fast path for
 * prop maps that cannot form a view.
 *
 * Note: this uses the cxx `HostPlatformViewTraitsInitializer`. Android-only terms (elevation,
 * nativeBackground, focusable, nextFocus*, …) are covered by the device view-count check, not by the
 * headless test.
 */
bool isLayoutOnlyView(bool isBox, const LoomProps& props);
inline bool isLayoutOnlyView(bool isBox, const folly::dynamic& props) {
  return isLayoutOnlyView(isBox, LoomProps::fromDynamic(props));
}

} // namespace facebook::react::loom_detail
