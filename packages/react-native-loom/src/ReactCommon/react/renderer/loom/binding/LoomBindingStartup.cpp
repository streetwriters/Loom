/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// First-screen snapshots without @react-native-loom/startup: a surface starts as a normal launch. `loom materialize`
// replaces this file with the package's.

#include "LoomBinding.h"

#if LOOM_RENDERER
namespace facebook::react {

void LoomBinding::startSnapshotReplay(UIManager&, SurfaceId, std::string) {}

void LoomBinding::forgetPendingSnapshotReplay(SurfaceId) {}

void LoomBinding::clearSnapshotReplay(SurfaceId) {}

void LoomBinding::disableSnapshotRoute(SurfaceId, const std::string&) {}

std::pair<size_t, uint64_t> LoomBinding::snapshotStoredSize() {
  return {0, 0};
}

std::optional<jsi::Value> LoomBinding::startupHostMethod(jsi::Runtime&, const jsi::PropNameID&, const std::string&) {
  return std::nullopt;
}

} // namespace facebook::react
#endif // LOOM_RENDERER
