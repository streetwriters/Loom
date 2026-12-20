/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// Private to the LoomRenderer*.cpp files: the includes they share and the few helpers
// that more than one of them uses. Defined in LoomRendererProps.cpp unless inline here.

#include "LoomEventPayloads.h"
#include "LoomRenderer.h"
#include "LoomRendererInternals.h"
#include "../worker/LoomWorkerProfile.h"

#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/renderer/core/DynamicEventPayload.h>
#include <chrono>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <functional>
#include <limits>
#include <tuple>
#include <utility>




#if LOOM_RENDERER
namespace facebook::react {
namespace loom::internal {

/** `display: none` and visibility, matching `DisplayType` in the shadow tree.
 */
constexpr int kDisplayNone = 0;
constexpr int kDisplayFlex = 1;

/** `LayoutDirection` values as Android's `updateLayout` expects them. */
constexpr int kLayoutDirectionLTR = 1;
constexpr int kLayoutDirectionRTL = 2;

inline uint64_t childPairKey(Tag parent, Tag child) {
  return (static_cast<uint64_t>(static_cast<uint32_t>(parent)) << 32) |
      static_cast<uint32_t>(child);
}

/**
 * The host-ready shape of a props payload: typed and flat, with any nested `style` hoisted into it.
 * A `style: null` stays as the reset marker `mergeProps` reads.
 */
LoomProps hoistedProps(const folly::dynamic& props);
LoomProps hoistedProps(jsi::Runtime& runtime, const jsi::Value& props);

/** True when every key of the patch is one the paint-only lane takes. */
bool isConservativePaintOnlyPatch(const LoomProps& patch);

// Which components take only the changed keys on update (see `Node::roleSendsPropDiffs`).
// Depends on the component name alone, so `createNode` evaluates it once and `mergeProps`
// builds the delta only for nodes that will ship it.
inline bool componentSendsPropDiffs(const std::string& name) {
  const auto policy = LoomPlatformTraits::current().sendsPropDiffs;
  return (policy != nullptr && policy(name)) || LoomLibraries::takesPropDiffs(name);
}

} // namespace loom::internal

using loom::findProp;
using loom::numberProp;
using loom::propsFromValue;
using loom::requireArguments;
using loom::stringProp;
using loom::internal::childPairKey;
using loom::internal::componentSendsPropDiffs;
using loom::internal::hoistedProps;
using loom::internal::isConservativePaintOnlyPatch;
using loom::internal::kDisplayFlex;
using loom::internal::kDisplayNone;
using loom::internal::kLayoutDirectionLTR;
using loom::internal::kLayoutDirectionRTL;

} // namespace facebook::react
#endif // LOOM_RENDERER
