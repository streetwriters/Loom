/* Loom adapter for react-native-reanimated. See ../README.md. */

#pragma once

#include <jsi/jsi.h>
#include <reanimated/Compat/WorkletsApi.h>

#include <functional>
#include <memory>

namespace reanimated::loom {

/**
 * Lets Loom follow shared values (`react-native-loom/reanimated`): a source linked to one listens to it on the UI runtime
 * while something reads the source.
 */
void connectSharedValues(
    facebook::jsi::Runtime &uiRuntime,
    const std::shared_ptr<worklets::UIScheduler> &uiScheduler);

/**
 * Lets shared values follow Loom's native values (`toShared`): `__loomSourceReader(spec)` on the UI runtime reads one, and
 * `__loomSourcesChanged([id, value, ...])` there, defined by reanimated.js, gets the changes of those that are followed.
 * `flush` runs the change it is given on the UI thread, then writes the animated styles it produced in the same frame.
 */
void connectNativeValues(
    facebook::jsi::Runtime &uiRuntime,
    const std::shared_ptr<worklets::UIScheduler> &uiScheduler,
    std::function<void(const std::function<void()> &change)> flush);

} // namespace reanimated::loom
