/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "JHermesInstance.h"

#include <fbjni/fbjni.h>
#include <sys/system_properties.h>

#include <cstdlib>

namespace facebook::react {

void LoomSetHermesInitialHeapSizeMB(uint32_t megabytes);

namespace {

// The manifest's `loom.initialHermesHeapSize`, overridden by `debug.loom.initial_hermes_heap_size`.
void setInitialHeapSizeMB(jni::alias_ref<jclass> /* unused */, jint configured) {
  char property[PROP_VALUE_MAX] = {0};
  if (__system_property_get("debug.loom.initial_hermes_heap_size", property) > 0) {
    configured = std::atoi(property);
  }
  if (configured > 0) {
    LoomSetHermesInitialHeapSizeMB(static_cast<uint32_t>(configured));
  }
}

} // namespace

jni::local_ref<JHermesInstance::jhybriddata> JHermesInstance::initHybrid(
    jni::alias_ref<jclass> /* unused */,
    bool allocInOldGenBeforeTTI) {
  return makeCxxInstance(allocInOldGenBeforeTTI);
}

void JHermesInstance::registerNatives() {
  registerHybrid({
      makeNativeMethod("initHybrid", JHermesInstance::initHybrid),
      makeNativeMethod("nativeSetInitialHeapSizeMB", setInitialHeapSizeMB),
  });
}

std::unique_ptr<JSRuntime> JHermesInstance::createJSRuntime(
    std::shared_ptr<MessageQueueThread> msgQueueThread) noexcept {
  return HermesInstance::createJSRuntime(
      nullptr, msgQueueThread, allocInOldGenBeforeTTI_);
}

} // namespace facebook::react
