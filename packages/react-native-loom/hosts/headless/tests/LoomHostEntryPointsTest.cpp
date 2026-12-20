/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// Every Loom function the platform hosts (the Android JNI layer, RCTSurfacePresenter and the iOS appliers) reference by name.
// Taking their addresses makes a declaration without a definition fail the headless link here, not a device build.

#include <gtest/gtest.h>

#include <tuple>

#include <react/renderer/loom/binding/LoomBinding.h>
#include <react/renderer/loom/binding/LoomEventManager.h>
#include <react/renderer/loom/core/LoomMarks.h>
#include <react/renderer/loom/core/LoomSnapshot.h>
#include <react/renderer/loom/core/LoomSources.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>

namespace facebook::react {

namespace {
// Keeps the optimiser from dropping the reference.
template <typename T>
void use(T entry) {
  asm volatile("" : : "r"(&entry) : "memory");
}
} // namespace

TEST(LoomHostEntryPointsTest, EveryFunctionTheHostsReferenceIsDefined) {
  use(&LoomBinding::applyResultsUntil);
  use(&LoomBinding::flushAnimationFrames);
  use(&LoomBinding::inputSent);
  use(&LoomBinding::recordMeasuredSize);
  use(static_cast<void (*)(Tag, folly::dynamic)>(&LoomBinding::recordNativePaintProps));
  use(static_cast<void (*)(Tag, LoomProps)>(&LoomBinding::recordNativePaintProps));
  use(static_cast<void (*)(Tag, folly::dynamic)>(&LoomBinding::recordNativeProps));
  use(static_cast<void (*)(Tag, LoomProps)>(&LoomBinding::recordNativeProps));
  use(&LoomBinding::recordNativeTextInput);
  use(&LoomBinding::releaseSurface);
  use(&LoomBinding::reportModalSize);
  use(&LoomBinding::setModalSeedSizeProvider);
  use(&LoomBinding::setModalSizeObserver);
  use(&LoomBinding::setPointScaleFactor);
  use(&LoomBinding::setSurfaceConstraints);
  use(&LoomBinding::shutdownWorkerForUIManager);
  use(&LoomBinding::startSnapshotReplay);
  use(&LoomBinding::synchronizeWorkerForUIManager);
  use(&LoomBinding::waitForInputResponse);
  use(&LoomBinding::waitForInputResponseUntil);
  use(&LoomEventManager::touchEmitter);
  use(&LoomMarks::mark);
  use(&LoomMarks::trace);
  use(&LoomSettings::applies);
  use(&LoomSettings::configurePlatform);
  use(&LoomSettings::enabled);
  use(&LoomSettings::get);
  use(&LoomSettings::info);
  use(&LoomSettings::set);
  use(&LoomSnapshotStore::shared);
  use(&LoomSources::setSpringDriver);
  use(&LoomSources::shared);
  use(&LoomSources::used);
  SUCCEED();
}

} // namespace facebook::react
