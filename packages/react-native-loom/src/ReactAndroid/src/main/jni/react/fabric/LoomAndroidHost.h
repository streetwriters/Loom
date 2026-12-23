/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <fbjni/fbjni.h>
#include <atomic>
#include <memory>

#include <react/renderer/loom/core/LoomFunction.h>
#include <react/renderer/loom/host/LoomHost.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>
#include <react/renderer/loom/text/LoomTextLayoutManagerServices.h>

namespace facebook::react {

class FabricUIManagerBinding;

/**
 * Android's text engine: Java `StaticLayout` through `TextLayoutManager`, with
 * a prepared layout the view draws from. Attribute parsing is React Native's
 * own (`LoomTextLayoutManagerServices`).
 */
class LoomAndroidTextServices final : public LoomTextLayoutManagerServices {
 public:
  LoomAndroidTextServices(
      FabricUIManagerBinding* binding,
      std::shared_ptr<const ContextContainer> contextContainer);

  void invalidate();

  /** The system's text size is part of the attributes, as on Fabric, so that no cache returns a size measured at another. */
  TextAttributes parseTextAttributes(
      SurfaceId,
      const std::string& componentName,
      const LoomProps&,
      const TextAttributes& inherited,
      ParagraphAttributes& outParagraphAttributes) override;
  std::optional<Size> measureText(
      SurfaceId,
      const AttributedString&,
      const ParagraphAttributes&,
      const Size& minimumSize,
      const Size& maximumSize) override;
  std::optional<Size> measureNativeContent(
      SurfaceId,
      int64_t contentId,
      const AttributedStringBox*,
      const ParagraphAttributes&,
      const Size& minimumSize,
      const Size& maximumSize) override;
  /**
   * Android's prepared-layout path (`prepareText`) carries the inline-view frames; this fallback, used only when
   * preparation fails, measures sizes through the binding and reports no attachments.
   */
  std::optional<Size> measureTextWithAttachments(
      SurfaceId surfaceId,
      const AttributedString& attributedString,
      const ParagraphAttributes& paragraphAttributes,
      const Size& minimumSize,
      const Size& maximumSize,
      LoomTextAttachments& outAttachments) override;
  std::optional<LoomTextLines> measureLines(
      SurfaceId,
      const AttributedString&,
      const ParagraphAttributes&,
      const Size& size) override;
  bool canMeasureOnWorker() override;
  LoomTextMeasurement prepareText(
      SurfaceId,
      const AttributedString&,
      const ParagraphAttributes&,
      const Size& minimumSize,
      const Size& maximumSize) override;
  LoomTextMeasurement prepareTextForMount(
      SurfaceId,
      const AttributedString&,
      const ParagraphAttributes&,
      const Size& minimumSize,
      const Size& maximumSize) override;

 private:
  std::atomic<FabricUIManagerBinding*> binding_;
};

/**
 * The Android `LoomHost`. It forwards to the Fabric binding, which owns the
 * mounting manager, the event manager and the JNI state; after `invalidate()`
 * (the binding was uninstalled) every call is a no-op.
 */
class LoomAndroidHost final : public LoomHost {
 public:
  LoomAndroidHost(
      FabricUIManagerBinding* binding,
      std::shared_ptr<const ContextContainer> contextContainer);

  void invalidate();

  /** What the core reads about Android. Also installed at library load. */
  static LoomPlatformTraits platformTraits();
  /**
   * Resolves the runtime settings (see LoomSettings.h) before any surface
   * starts: defaults, manifest meta-data read through `javaUIManager`, then the
   * `debug.loom.*` system properties.
   */
  static void loadSettings(facebook::jni::alias_ref<jobject> javaUIManager);
  /** Brings up the text measurement threads before the first surface measures. */
  static void warmUpTextPool();
  /** Background text-stack warm-up (fonts/ICU for emoji and RTL), off the launch path. */
  static void warmTextAtInstall(jni::alias_ref<jobject> javaUIManager);
  /** Reads the first-screen snapshot config from Java at install; nothing without the startup package. */
  static void configureStartup(facebook::jni::alias_ref<jobject> javaUIManager);
  /** Parses the snapshot config JSON into the store and starts the preload (idempotent per key). */
  static void applySnapshotConfig(const std::string& json, bool readBundled);
  static void applyBundledSnapshots();
  /**
   * Starts the snapshot read+parse before the runtime or the Fabric binding exist. A no-op unless the
   * setting is on (`manifestSnapshot` is the manifest value, INT_MIN when absent).
   */
  static void prefetchSnapshot(const std::string& json, int manifestSnapshot);

  LoomPlatformTraits traits() const override {
    return platformTraits();
  }
  LoomFunction<void(LoomFunction<void()>)> uiExecutor() override;
  std::optional<std::array<float, 4>> textInputThemePadding(SurfaceId) override;
  bool resolvesPlatformColors() const override {
    return true;
  }
  std::optional<int32_t> resolvePlatformColor(SurfaceId, const std::vector<std::string>& resourcePaths) override;
  void applyBatch(SurfaceId, LoomMountBatch) override;
  void failSurface(SurfaceId, const std::string& reason) override;
  void updateViewProps(Tag, const LoomProps& props) override;
  void updateViewPropsBatch(const std::vector<std::pair<Tag, LoomProps>>& updates) override;
  void registerEventTarget(SurfaceId, Tag, InstanceHandle::Shared) override;
  void unregisterEventTarget(SurfaceId, Tag) override;
  void dispatchPayload(SurfaceId, Tag, const std::string& eventName, SharedEventPayload, RawEvent::Category, bool unique)
      override;
  void dispatchEvent(
      SurfaceId,
      Tag,
      const std::string& eventName,
      folly::dynamic payload,
      RawEvent::Category,
      bool unique) override;
  void updateComponentState(
      SurfaceId,
      Tag,
      const std::shared_ptr<const State>&) override;
  void updateTextState(const LoomTextStateUpdate&) override;
  void dispatchCommand(
      SurfaceId,
      Tag,
      const std::string& commandName,
      const folly::dynamic& args) override;
  void sendAccessibilityEvent(
      SurfaceId,
      Tag,
      const std::string& eventType) override;
  void setIsJSResponder(SurfaceId, Tag, bool, bool) override;
  std::pair<float, float> getScrollOffset(SurfaceId, Tag) override;
  size_t pooledViewCount() override;
  LoomLiveReads getLiveReads(
      SurfaceId,
      const std::vector<Tag>& scrollTags,
      Tag locationTag) override;
  std::optional<std::pair<float, float>> getViewLocationInSurface(
      SurfaceId,
      Tag) override;
  LoomTextServices* textServices() override {
    return &text_;
  }

 private:
  std::atomic<FabricUIManagerBinding*> binding_;
  LoomAndroidTextServices text_;
};

/** `adb shell setprop debug.loom.<name> <value>`: a legacy override of a setting; false when unset. */
bool loomReadProperty(const char* name, LoomSettingType type, int& out);

/** Registers the native methods of Java's `LoomStartup`; nothing without the startup package. */
void loomRegisterStartupNatives();

} // namespace facebook::react
