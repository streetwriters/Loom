/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// First-screen snapshots on Android (@react-native-loom/startup): the store's configuration from Java, the bundled
// snapshots, the splash, and the native methods of `LoomStartup`.

#include "LoomAndroidHost.h"

#include <folly/json.h>
#include <react/renderer/loom/core/LoomMarks.h>
#include <react/renderer/loom/core/LoomSnapshot.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>

#include <fbjni/fbjni.h>

#include <climits>
#include <optional>

#if LOOM_RENDERER
namespace facebook::react {

namespace jni = facebook::jni;

namespace {
void loomPrefetchSnapshotNative(
    jni::alias_ref<jclass>,
    jni::alias_ref<jstring> config,
    jint manifestSnapshot) {
  LoomAndroidHost::prefetchSnapshot(config->toStdString(), manifestSnapshot);
}

// `LoomSnapshotEvents.clearAll`: the files are already gone; the store forgets its index.
void loomSnapshotClearAllNative(jni::alias_ref<jclass>) {
  LoomSnapshotStore::shared().clearAll();
}

// `LoomSnapshotEvents.setVariant` while the app runs: persisted for the next launch, and in effect
// now for a capture.
void loomSnapshotSetVariantNative(jni::alias_ref<jclass>, jni::alias_ref<jstring> variant) {
  LoomSnapshotStore::shared().setVariant(variant->toStdString());
  LoomSnapshotStore::shared().setNativeVariant(variant->toStdString());
}

// The JS bundle this process loads (before its script runs): re-enables a disabled route.
void loomSnapshotNoteBundleNative(jni::alias_ref<jclass>, jni::alias_ref<jstring> identity) {
  LoomSnapshotStore::shared().noteBundle(identity->toStdString());
}

// The first replayed frame is drawn (called from the mounting layer's frame callback).
void loomMarkFirstFrameNative(jni::alias_ref<jclass>) {
  LoomMarks::mark(LoomMarks::kFirstFrame);
}
} // namespace


void LoomAndroidHost::configureStartup(facebook::jni::alias_ref<jobject> javaUIManager) {
  // First-screen snapshots: where to store them, the launch environment and the launch key. All
  // from the Java side in one call; anything unreadable leaves the store unconfigured (a miss).
  // `prefetchSnapshot` normally ran earlier; the store ignores a repeated preload for the same key.
  try {
    static auto snapshotConfig = javaUIManager->getClass()->getMethod<jstring()>("loomSnapshotConfig");
    auto config = snapshotConfig(javaUIManager);
    if (config != nullptr) {
      // Bundled snapshots are looked up only when the app turned snapshots on.
      applySnapshotConfig(config->toStdString(), LoomSettings::get(LoomSettingId::Snapshot) != 0);
    }
  } catch (...) {
    // No store: every load is a miss and a launch is normal.
  }
}

void LoomAndroidHost::applySnapshotConfig(const std::string& json, bool readBundled) {
  const auto parsed = folly::parseJson(json);
  auto& store = LoomSnapshotStore::shared();
  if (const auto* directory = parsed.get_ptr("directory"); directory != nullptr && directory->isString()) {
    store.setDirectory(directory->getString());
  }
  LoomSnapshotEnv env;
  if (const auto* value = parsed.get_ptr("appVersion"); value != nullptr && value->isString()) {
    env.appVersion = value->getString();
  }
  if (const auto* value = parsed.get_ptr("buildNumber"); value != nullptr && value->isString()) {
    env.buildNumber = value->getString();
  }
  if (const auto* value = parsed.get_ptr("scheme"); value != nullptr && value->isString()) {
    env.scheme = value->getString();
  }
  // An app that draws its own theme: one snapshot for light and dark. The manifest value arrives in
  // the config; the debug property overrides it (as for every setting).
  bool ignoreScheme = false;
  if (const auto* value = parsed.get_ptr("ignoreSystemScheme"); value != nullptr && value->isBool()) {
    ignoreScheme = value->getBool();
  }
  int property = 0;
  if (loomReadProperty("debug.loom.snapshot_ignore_system_scheme", LoomSettingType::Bool, property)) {
    ignoreScheme = property != 0;
  }
  if (ignoreScheme) {
    env.scheme.clear();
  }
  if (const auto* value = parsed.get_ptr("locale"); value != nullptr && value->isString()) {
    env.locale = value->getString();
  }
  if (const auto* value = parsed.get_ptr("fontScale"); value != nullptr && value->isNumber()) {
    env.fontScale = static_cast<float>(value->asDouble());
  }
  if (const auto* value = parsed.get_ptr("osVersion"); value != nullptr && value->isString()) {
    env.osVersion = value->getString();
  }
  if (const auto* value = parsed.get_ptr("width"); value != nullptr && value->isNumber()) {
    env.width = static_cast<float>(value->asDouble());
  }
  if (const auto* value = parsed.get_ptr("height"); value != nullptr && value->isNumber()) {
    env.height = static_cast<float>(value->asDouble());
  }
  store.setEnv(std::move(env));
  if (const auto* value = parsed.get_ptr("variant"); value != nullptr && value->isString()) {
    store.setVariant(value->getString()); // saved for the next launch too
    store.setNativeVariant(value->getString());
  }
  if (readBundled) {
    applyBundledSnapshots();
  }
  // `<LoomSnapshotSplash>`: Java draws the splash view (it hops to the UI thread). Resolved here, on a Java-created
  // thread, where the app's class loader finds the class.
  try {
    static auto splash = facebook::jni::findClassStatic("com/facebook/react/fabric/LoomSplash");
    static auto capture = splash->getStaticMethod<void(jint, jstring)>("capture");
    store.setSplashCapturer([](Tag tag, const folly::dynamic& animation) {
      try {
        facebook::jni::ThreadScope scope;
        capture(splash, static_cast<jint>(tag), facebook::jni::make_jstring(folly::toJson(animation)).get());
      } catch (...) {
        // Not drawn: the next normal launch tries again.
      }
    });
  } catch (...) {
    // No splash support in this build.
  }
  if (const auto* value = parsed.get_ptr("launchKey"); value != nullptr && value->isString()) {
    store.setLaunchKey(value->getString());
  }
  // Read+parse off the critical path: the replay takes this instead of loading synchronously.
  store.preload(store.launchKey());
}

// The snapshots the build ships live in the APK's assets (`loom-snapshots/`); the store selects one
// and asks Java to read it, so the selection rules stay in one place (the store).
void LoomAndroidHost::applyBundledSnapshots() {
  try {
    // Resolved here, on a Java-created thread: the store reads files from its own preload thread, and a
    // plain native thread cannot find an app class by name.
    static auto cls = facebook::jni::findClassStatic("com/facebook/react/fabric/LoomSnapshotEvents");
    static auto method = cls->getStaticMethod<jstring(jstring)>("readBundledSnapshot");
    const auto read = [](const std::string& file) -> std::optional<std::string> {
      try {
        facebook::jni::ThreadScope scope; // the preload runs on a plain thread
        auto text = method(cls, facebook::jni::make_jstring(file).get());
        if (text == nullptr) {
          return std::nullopt;
        }
        return text->toStdString();
      } catch (...) {
        return std::nullopt;
      }
    };
    if (const auto manifest = read("manifest.json")) {
      LoomSnapshotStore::shared().setBundledManifest(*manifest, read);
    }
  } catch (...) {
    // No bundled snapshots: a normal launch.
  }
}

void LoomAndroidHost::prefetchSnapshot(const std::string& json, int manifestSnapshot) {
  // Before any renderer or settings load: the setting's manifest and property overrides are read here
  // the way `loadSettings` reads them, so a launch with snapshots off pays nothing.
  bool enabled = manifestSnapshot != INT_MIN && manifestSnapshot != 0;
  int property = 0;
  if (loomReadProperty("debug.loom.snapshot", LoomSettingType::Bool, property)) {
    enabled = property != 0;
  }
  if (!enabled) {
    return;
  }
  try {
    applySnapshotConfig(json, true);
  } catch (...) {
    // A launch without a prefetch loads normally.
  }
}

void loomRegisterStartupNatives() {
  jni::findClassStatic("com/facebook/react/fabric/LoomStartup")
      ->registerNatives({makeNativeMethod("loomPrefetchSnapshotNative", loomPrefetchSnapshotNative),
                         makeNativeMethod("loomSnapshotClearAllNative", loomSnapshotClearAllNative),
                         makeNativeMethod("loomSnapshotSetVariantNative", loomSnapshotSetVariantNative),
                         makeNativeMethod("loomSnapshotNoteBundleNative", loomSnapshotNoteBundleNative),
                         makeNativeMethod("loomMarkFirstFrameNative", loomMarkFirstFrameNative)});
}

} // namespace facebook::react
#endif // LOOM_RENDERER
