/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// First-screen snapshots without @react-native-loom/startup. `loom materialize` replaces this file with the package's.

#include "LoomAndroidHost.h"

#if LOOM_RENDERER
namespace facebook::react {

void LoomAndroidHost::configureStartup(facebook::jni::alias_ref<jobject>) {}

void loomRegisterStartupNatives() {}

} // namespace facebook::react
#endif // LOOM_RENDERER
