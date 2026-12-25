/* Loom adapter for react-native-reanimated. See ../README.md. */

#pragma once

#include <jsi/jsi.h>
#include <reanimated/Compat/WorkletsApi.h>

#include <memory>

namespace reanimated::loom {

/**
 * Lets Loom follow shared values (`react-native-loom/reanimated`): a source linked to one listens to it on the UI runtime
 * while something reads the source.
 */
void connectSharedValues(
    facebook::jsi::Runtime &uiRuntime,
    const std::shared_ptr<worklets::UIScheduler> &uiScheduler);

} // namespace reanimated::loom
