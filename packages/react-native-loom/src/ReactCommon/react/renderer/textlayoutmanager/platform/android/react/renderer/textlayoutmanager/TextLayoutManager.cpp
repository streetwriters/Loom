/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <span>
#include <utility>

#if LOOM_PROFILE && defined(__ANDROID__)
#include <android/log.h>
#include <chrono>
#endif

#include <react/common/mapbuffer/JReadableMapBuffer.h>
#include <react/debug/react_native_assert.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/jni/NativeArray.h>
#include <algorithm>
#include <react/renderer/attributedstring/conversions.h>
#include <react/renderer/core/conversions.h>
#include <react/renderer/mapbuffer/MapBuffer.h>
#include <react/renderer/mapbuffer/MapBufferBuilder.h>
#include <react/renderer/telemetry/TransactionTelemetry.h>
#include <react/renderer/textlayoutmanager/TextLayoutManager.h>
#include <react/renderer/textlayoutmanager/LoomTextWarm.h>
#include <react/renderer/textlayoutmanager/TextLayoutManagerExtended.h>

namespace facebook::react {

static_assert(TextLayoutManagerExtended::supportsLineMeasurement());
static_assert(TextLayoutManagerExtended::supportsPreparedTextLayout());

namespace {

int countAttachments(const AttributedString& attributedString) {
  int count = 0;

  for (const auto& fragment : attributedString.getFragments()) {
    if (fragment.isAttachment()) {
      count++;
    }
  }

  return count;
}

Size measureText(
    const std::shared_ptr<const ContextContainer>& contextContainer,
    MapBuffer attributedString,
    MapBuffer paragraphAttributes,
    float minWidth,
    float maxWidth,
    float minHeight,
    float maxHeight,
    jfloatArray attachmentPositions) {
  const jni::global_ref<jobject>& fabricUIManager =
      contextContainer->at<jni::global_ref<jobject>>("FabricUIManager");

  static auto measure =
      jni::findClassStatic("com/facebook/react/fabric/FabricUIManager")
          ->getMethod<jlong(
              JReadableMapBuffer::javaobject,
              JReadableMapBuffer::javaobject,
              jfloat,
              jfloat,
              jfloat,
              jfloat,
              jfloatArray)>("measureText");

  auto attributedStringBuffer =
      JReadableMapBuffer::createWithContents(std::move(attributedString));
  auto paragraphAttributesBuffer =
      JReadableMapBuffer::createWithContents(std::move(paragraphAttributes));

  return yogaMeassureToSize(measure(
      fabricUIManager,
      attributedStringBuffer.get(),
      paragraphAttributesBuffer.get(),
      minWidth,
      maxWidth,
      minHeight,
      maxHeight,
      attachmentPositions));
}

TextMeasurement doMeasure(
    const std::shared_ptr<const ContextContainer>& contextContainer,
    const AttributedString& attributedString,
    const ParagraphAttributes& paragraphAttributes,
    const TextLayoutContext& layoutContext,
    const LayoutConstraints& layoutConstraints) {
  const int attachmentCount = countAttachments(attributedString);
  auto env = jni::Environment::current();
  auto attachmentPositions = env->NewFloatArray(attachmentCount * 2);

  auto minimumSize = layoutConstraints.minimumSize;
  auto maximumSize = layoutConstraints.maximumSize;

  // We assume max height will have no effect on measurement, so we override it
  // with a constant value with no constraints, to enable cache reuse later down
  // in the stack.
  // TODO: This is suss, and not at the right layer
  maximumSize.height = std::numeric_limits<Float>::infinity();

  auto attributedStringMap = toMapBuffer(attributedString);
  auto paragraphAttributesMap = toMapBuffer(paragraphAttributes);

  auto size = measureText(
      contextContainer,
      std::move(attributedStringMap),
      std::move(paragraphAttributesMap),
      minimumSize.width,
      maximumSize.width,
      minimumSize.height,
      maximumSize.height,
      attachmentPositions);

  jfloat* attachmentDataElements =
      env->GetFloatArrayElements(attachmentPositions, nullptr /*isCopy*/);
  std::span<float> attachmentData{
      attachmentDataElements, static_cast<size_t>(attachmentCount * 2)};

  auto attachments = TextMeasurement::Attachments{};
  if (attachmentCount > 0) {
    for (const auto& fragment : attributedString.getFragments()) {
      if (fragment.isAttachment()) {
        float top = attachmentData[attachments.size() * 2];
        float left = attachmentData[attachments.size() * 2 + 1];
        if (std::isnan(top) || std::isnan(left)) {
          attachments.push_back(
              TextMeasurement::Attachment{.frame = Rect{}, .isClipped = true});
        } else {
          float width =
              fragment.parentShadowView.layoutMetrics.frame.size.width;
          float height =
              fragment.parentShadowView.layoutMetrics.frame.size.height;

          auto rect = facebook::react::Rect{
              .origin = {.x = left, .y = top},
              .size = facebook::react::Size{.width = width, .height = height}};
          attachments.push_back(
              TextMeasurement::Attachment{.frame = rect, .isClipped = false});
        }
      }
    }
  }

  // Clean up allocated ref
  env->ReleaseFloatArrayElements(
      attachmentPositions, attachmentDataElements, JNI_ABORT);
  env->DeleteLocalRef(attachmentPositions);

  return TextMeasurement{.size = size, .attachments = attachments};
}

} // namespace

TextLayoutManager::TextLayoutManager(
    const std::shared_ptr<const ContextContainer>& contextContainer)
    : contextContainer_(std::move(contextContainer)),
      textMeasureCache_(kSimpleThreadSafeCacheSizeCap),
      lineMeasureCache_(kSimpleThreadSafeCacheSizeCap),
      preparedTextCache_(
          static_cast<size_t>(
              ReactNativeFeatureFlags::preparedTextCacheSize())) {}

TextMeasurement TextLayoutManager::measure(
    const AttributedStringBox& attributedStringBox,
    const ParagraphAttributes& paragraphAttributes,
    const TextLayoutContext& layoutContext,
    const LayoutConstraints& layoutConstraints) const {
  auto& attributedString = attributedStringBox.getValue();

  auto measureText = [&]() {
    auto telemetry = TransactionTelemetry::threadLocalTelemetry();
    if (telemetry != nullptr) {
      telemetry->willMeasureText();
    }

    auto measurement = doMeasure(
        contextContainer_,
        attributedString,
        paragraphAttributes,
        layoutContext,
        layoutConstraints);

    if (telemetry != nullptr) {
      telemetry->didMeasureText();
    }

    return measurement;
  };

  auto measurement =
      (ReactNativeFeatureFlags::disableTextLayoutManagerCacheAndroid() ||
       ReactNativeFeatureFlags::enablePreparedTextLayout())
      ? measureText()
      : textMeasureCache_.get(
            {.attributedString = attributedString,
             .paragraphAttributes = paragraphAttributes,
             .layoutConstraints = layoutConstraints,
             .pointScaleFactor = layoutContext.pointScaleFactor},
            std::move(measureText));

  measurement.size = layoutConstraints.clamp(measurement.size);
  return measurement;
}

TextMeasurement TextLayoutManager::measureCachedSpannableById(
    int64_t cacheId,
    const ParagraphAttributes& paragraphAttributes,
    const TextLayoutContext& layoutContext,
    const LayoutConstraints& layoutConstraints) const {
  auto env = jni::Environment::current();
  auto attachmentPositions = env->NewFloatArray(0);
  auto minimumSize = layoutConstraints.minimumSize;
  auto maximumSize = layoutConstraints.maximumSize;

  auto localDataBuilder = MapBufferBuilder();

  // TODO: this is always sourced from an int, and Java expects an int
  localDataBuilder.putInt(AS_KEY_CACHE_ID, static_cast<int32_t>(cacheId));

  auto size = measureText(
      contextContainer_,
      localDataBuilder.build(),
      toMapBuffer(paragraphAttributes),
      minimumSize.width,
      maximumSize.width,
      minimumSize.height,
      maximumSize.height,
      attachmentPositions);

  // Clean up allocated ref - it still takes up space in the JNI ref table even
  // though it's 0 length
  env->DeleteLocalRef(attachmentPositions);

  // TODO: currently we do not support attachments for cached IDs - should we?
  auto attachments = TextMeasurement::Attachments{};

  return TextMeasurement{.size = size, .attachments = attachments};
}

LinesMeasurements TextLayoutManager::measureLines(
    const AttributedStringBox& attributedStringBox,
    const ParagraphAttributes& paragraphAttributes,
    const Size& size) const {
  react_native_assert(
      attributedStringBox.getMode() == AttributedStringBox::Mode::Value);
  const auto& attributedString = attributedStringBox.getValue();

  auto doMeasureLines = [&]() {
    const jni::global_ref<jobject>& fabricUIManager =
        contextContainer_->at<jni::global_ref<jobject>>("FabricUIManager");
    static auto measureLines =
        jni::findClassStatic("com/facebook/react/fabric/FabricUIManager")
            ->getMethod<NativeArray::javaobject(
                JReadableMapBuffer::javaobject,
                JReadableMapBuffer::javaobject,
                jfloat,
                jfloat)>("measureLines");

    auto attributedStringMB =
        JReadableMapBuffer::createWithContents(toMapBuffer(attributedString));
    auto paragraphAttributesMB = JReadableMapBuffer::createWithContents(
        toMapBuffer(paragraphAttributes));

    auto array = measureLines(
        fabricUIManager,
        attributedStringMB.get(),
        paragraphAttributesMB.get(),
        size.width,
        size.height);

    auto dynamicArray = cthis(array)->consume();
    LinesMeasurements lineMeasurements;
    lineMeasurements.reserve(dynamicArray.size());

    for (const auto& data : dynamicArray) {
      lineMeasurements.emplace_back(data);
    }

    // Explicitly release smart pointers to free up space faster in JNI
    // tables
    attributedStringMB.reset();
    paragraphAttributesMB.reset();

    return lineMeasurements;
  };

  return ReactNativeFeatureFlags::disableTextLayoutManagerCacheAndroid()
      ? doMeasureLines()
      : lineMeasureCache_.get(
            {.attributedString = attributedString,
             .paragraphAttributes = paragraphAttributes,
             .size = size},
            std::move(doMeasureLines));
}

TextLayoutManager::PreparedTextLayout TextLayoutManager::prepareLayout(
    const AttributedString& attributedString,
    const ParagraphAttributes& paragraphAttributes,
    const TextLayoutContext& layoutContext,
    const LayoutConstraints& layoutConstraints) const {
  return prepareLayout(
      attributedString,
      paragraphAttributes,
      layoutContext,
      layoutConstraints,
      nullptr);
}

TextLayoutManager::PreparedTextLayout TextLayoutManager::prepareLayout(
    const AttributedString& attributedString,
    const ParagraphAttributes& paragraphAttributes,
    const TextLayoutContext& layoutContext,
    const LayoutConstraints& layoutConstraints,
    TextLayoutManagerProfile* profile) const {
  static auto prepareTextLayout =
      jni::findClassStatic("com/facebook/react/fabric/FabricUIManager")
          ->getMethod<JPreparedLayout::javaobject(
              JReadableMapBuffer::javaobject,
              JReadableMapBuffer::javaobject,
              jfloat,
              jfloat,
              jfloat,
              jfloat,
              jboolean)>("prepareTextLayout");

  static auto reusePreparedLayoutWithNewReactTags =
      jni::findClassStatic("com/facebook/react/fabric/FabricUIManager")
          ->getMethod<JPreparedLayout::javaobject(
              JPreparedLayout::javaobject, jintArray)>(
              "reusePreparedLayoutWithNewReactTags");

  bool createdPreparedLayout = false;
  const PreparedTextCacheKey cacheKey{
      .attributedString = attributedString,
      .paragraphAttributes = paragraphAttributes,
      .layoutConstraints = layoutConstraints,
      .pointScaleFactor = layoutContext.pointScaleFactor};
  const auto [key, preparedText] = preparedTextCache_.getWithKey(
      cacheKey,
      [&]() {
        createdPreparedLayout = true;
        // Serialised only where it is read: a plain template needs neither.
        std::optional<MapBuffer> paragraphAttributesBuffer;
        if (LoomTextWarm::active()) {
          paragraphAttributesBuffer.emplace(toMapBuffer(paragraphAttributes));
        }
        const auto& fabricUIManager =
            contextContainer_->at<jni::global_ref<jobject>>("FabricUIManager");
        if (auto replayed = paragraphAttributesBuffer
                ? LoomTextWarm::take(cacheKey, *paragraphAttributesBuffer)
                : LoomTextWarm::Taken{};
            replayed.layout) {
          PreparedTextLayout layout;
          if (!replayed.hasReactTags) {
            layout = PreparedTextLayout{std::move(replayed.layout), false};
          } else {
            // The replayed layout lists the tags of the node it was recorded for; give it this node's, as the
            // platform fills them (no component: View.NO_ID).
            const auto& fragments = attributedString.getFragments();
            std::vector<int> tags(fragments.size());
            for (size_t i = 0; i < tags.size(); i++) {
              tags[i] = fragments[i].parentShadowView.componentHandle != 0 ? fragments[i].parentShadowView.tag : -1;
            }
            auto javaTags = jni::JArrayInt::newArray(tags.size());
            javaTags->setRegion(0, static_cast<jsize>(tags.size()), tags.data());
            layout = PreparedTextLayout{jni::make_global(reusePreparedLayoutWithNewReactTags(
                fabricUIManager, replayed.layout.get(), javaTags.get()))};
          }
          if (replayed.size) {
            layout.storeMeasuredSize(cacheKey.layoutConstraints, replayed.sizeEpoch, *replayed.size);
          }
          return layout;
        }
        const auto& fragments = attributedString.getFragments();
        const bool plainCandidate = fragments.size() == 1 && !fragments[0].isAttachment() &&
            fragments[0].textAttributes == attributedString.getBaseTextAttributes();
        if (plainCandidate) {
          PreparedTextLayout source;
          {
            std::lock_guard lock(plainTemplatesMutex_);
            for (const auto& entry : plainTemplates_) {
              if (entry.plain && entry.pointScaleFactor == layoutContext.pointScaleFactor &&
                  entry.attributes == attributedString.getBaseTextAttributes() &&
                  entry.paragraph == paragraphAttributes) {
                source = entry.layout;
                break;
              }
            }
          }
          if (source) {
            static auto prepareTextLayoutWithText =
                jni::findClassStatic("com/facebook/react/fabric/FabricUIManager")
                    ->getMethod<JPreparedLayout::javaobject(
                        JPreparedLayout::javaobject, jni::JString::javaobject, jint, jfloat, jfloat, jfloat, jfloat)>(
                        "prepareTextLayoutWithText");
            auto text = jni::make_jstring(fragments[0].string);
            auto fromText = prepareTextLayoutWithText(
                fabricUIManager,
                source.get(),
                text.get(),
                static_cast<jint>(fragments[0].parentShadowView.tag),
                layoutConstraints.minimumSize.width,
                layoutConstraints.maximumSize.width,
                layoutConstraints.minimumSize.height,
                layoutConstraints.maximumSize.height);
            if (fromText) {
              return PreparedTextLayout{jni::make_global(std::move(fromText)), source.hasReactTags()};
            }
            std::lock_guard lock(plainTemplatesMutex_);
            for (auto& entry : plainTemplates_) {
              if (entry.layout.get() == source.get()) {
                entry.plain = false;
              }
            }
          }
        }
        auto attributedStringBuffer = toMapBuffer(attributedString);
        if (!paragraphAttributesBuffer) {
          paragraphAttributesBuffer.emplace(toMapBuffer(paragraphAttributes));
        }
        auto recording =
            LoomTextWarm::begin(cacheKey, attributedStringBuffer, *paragraphAttributesBuffer);
        auto attributedStringMB = JReadableMapBuffer::createWithContents(
            std::move(attributedStringBuffer));
        auto paragraphAttributesMB = JReadableMapBuffer::createWithContents(
            std::move(*paragraphAttributesBuffer));

        auto minimumSize = layoutConstraints.minimumSize;
        auto maximumSize = layoutConstraints.maximumSize;

        auto result = prepareTextLayout(
            fabricUIManager,
            attributedStringMB.get(),
            paragraphAttributesMB.get(),
            minimumSize.width,
            maximumSize.width,
            minimumSize.height,
            maximumSize.height,
            profile != nullptr);
        LoomTextWarm::commit(std::move(recording));
        const bool hasReactTags = LoomTextWarm::hasReactTags(result.get());
        PreparedTextLayout created{jni::make_global(std::move(result)), hasReactTags};
        if (plainCandidate) {
          std::lock_guard lock(plainTemplatesMutex_);
          constexpr size_t kPlainTemplateLimit = 16;
          const bool known = std::any_of(plainTemplates_.begin(), plainTemplates_.end(), [&](const PlainTemplate& entry) {
            return entry.pointScaleFactor == layoutContext.pointScaleFactor &&
                entry.attributes == attributedString.getBaseTextAttributes() && entry.paragraph == paragraphAttributes;
          });
          if (known) {
            return created;
          }
          if (plainTemplates_.size() >= kPlainTemplateLimit) {
            plainTemplates_.erase(plainTemplates_.begin());
          }
          plainTemplates_.push_back(
              {attributedString.getBaseTextAttributes(),
               paragraphAttributes,
               layoutContext.pointScaleFactor,
               created,
               true});
        }
        return created;
      });

  if (profile != nullptr) {
    auto env = jni::Environment::current();
    static auto profileClass = jni::findClassStatic("com/facebook/react/views/text/PreparedLayoutTimings");
    static const auto profileField = env->GetFieldID(
        JPreparedLayout::javaClassStatic().get(), "profile", "Lcom/facebook/react/views/text/PreparedLayoutTimings;");
    auto layoutObject = jni::adopt_local(env->GetObjectField(preparedText->get(), profileField));
    static auto spannableBuildField = profileClass->getField<jlong>("spannableBuildNanos");
    static auto paintSetupField = profileClass->getField<jlong>("paintSetupNanos");
    static auto layoutCreateField = profileClass->getField<jlong>("layoutCreateNanos");
    static auto isBoringField = profileClass->getField<jlong>("isBoringNanos");
    static auto boringMakeField = profileClass->getField<jlong>("boringMakeNanos");
    static auto layoutKindField =
        profileClass->getField<jint>("layoutKind");
    static auto simpleTextField = profileClass->getField<jboolean>("simplePlainTextFastPath");
    if (!layoutObject) {
      // Cached from a preparation that was not profiled.
    } else if (createdPreparedLayout) {
      profile->spannableBuildNanos = static_cast<uint64_t>(
          env->GetLongField(layoutObject.get(), spannableBuildField.getId()));
      profile->paintSetupNanos = static_cast<uint64_t>(
          env->GetLongField(layoutObject.get(), paintSetupField.getId()));
      profile->layoutCreateNanos = static_cast<uint64_t>(
          env->GetLongField(layoutObject.get(), layoutCreateField.getId()));
      profile->isBoringNanos = static_cast<uint64_t>(
          env->GetLongField(layoutObject.get(), isBoringField.getId()));
      profile->boringMakeNanos = static_cast<uint64_t>(
          env->GetLongField(layoutObject.get(), boringMakeField.getId()));
    }
    if (layoutObject) {
      profile->layoutKind = env->GetIntField(layoutObject.get(), layoutKindField.getId());
      profile->simplePlainTextFastPath =
          env->GetBooleanField(layoutObject.get(), simpleTextField.getId());
    }
  }

  // PreparedTextCacheKey allows equality of layouts which are the same
  // display-wise, but ShadowView fragments (and thus react tags) may have
  // changed.
  const auto& fragments = attributedString.getFragments();
  const auto& cacheKeyFragments = key->attributedString.getFragments();
  bool needsNewReactTags = [&] {
    for (size_t i = 0; i < fragments.size(); i++) {
      if (fragments[i].parentShadowView.tag !=
          cacheKeyFragments[i].parentShadowView.tag) {
        return true;
      }
    }
    return false;
  }();

  // Loom: a layout without fragment tags (the plain-text path) is the same for every node.
  if (needsNewReactTags && preparedText->hasReactTags()) {
    std::vector<int> reactTags(fragments.size());
    for (size_t i = 0; i < reactTags.size(); i++) {
      reactTags[i] = fragments[i].parentShadowView.tag;
    }

    auto javaReactTags = jni::JArrayInt::newArray(fragments.size());
    javaReactTags->setRegion(
        0, static_cast<jsize>(reactTags.size()), reactTags.data());

    const auto& fabricUIManager =
            contextContainer_->at<jni::global_ref<jobject>>("FabricUIManager");
    PreparedTextLayout retagged{jni::make_global(reusePreparedLayoutWithNewReactTags(
        fabricUIManager, preparedText->get(), javaReactTags.get()))};
    // The same Android layout, so the same size.
    const auto epoch = LoomTextWarm::metricsEpoch();
    if (auto size = preparedText->measuredSize(layoutConstraints, epoch)) {
      retagged.storeMeasuredSize(layoutConstraints, epoch, *size);
    }
    return retagged;
  } else {
    return PreparedTextLayout{*preparedText};
  }
}

TextMeasurement TextLayoutManager::measurePreparedLayout(
    const PreparedTextLayout& preparedLayout,
    const TextLayoutContext& /*layoutContext*/,
    const LayoutConstraints& layoutConstraints) const {
  const auto& fabricUIManager =
      contextContainer_->at<jni::global_ref<jobject>>("FabricUIManager");

  static auto measurePreparedLayout =
      jni::findClassStatic("com/facebook/react/fabric/FabricUIManager")
          ->getMethod<jni::JArrayFloat(
              JPreparedLayout::javaobject, jfloat, jfloat, jfloat, jfloat)>(
              "measurePreparedLayout");

  auto minimumSize = layoutConstraints.minimumSize;
  auto maximumSize = layoutConstraints.maximumSize;

  auto measurementsArr = measurePreparedLayout(
      fabricUIManager,
      preparedLayout.get(),
      minimumSize.width,
      maximumSize.width,
      minimumSize.height,
      maximumSize.height);
  auto measurements = measurementsArr->getRegion(
      0, static_cast<jsize>(measurementsArr->size()));

  react_native_assert(measurementsArr->size() >= 2);
  react_native_assert((measurementsArr->size() - 2) % 4 == 0);

  TextMeasurement textMeasurement;

  textMeasurement.size.width = measurements[0];
  textMeasurement.size.height = measurements[1];

  if (measurementsArr->size() > 2) {
    textMeasurement.attachments.reserve((measurementsArr->size() - 2) / 4);
    for (size_t i = 2; i < measurementsArr->size(); i += 4) {
      auto top = measurements[i];
      auto left = measurements[i + 1];
      auto width = measurements[i + 2];
      auto height = measurements[i + 3];

      if (std::isnan(top) || std::isnan(left)) {
        textMeasurement.attachments.push_back(
            TextMeasurement::Attachment{.frame = Rect{}, .isClipped = true});
      } else {
        textMeasurement.attachments.push_back(
            TextMeasurement::Attachment{
                .frame =
                    {.origin = {.x = left, .y = top},
                     .size = {.width = width, .height = height}},
                .isClipped = false});
      }
    }
  }

  return textMeasurement;
}

TextMeasurement TextLayoutManager::measurePreparedLayoutSize(
    const PreparedTextLayout& preparedLayout,
    const TextLayoutContext& /*layoutContext*/,
    const LayoutConstraints& layoutConstraints,
    TextLayoutManagerProfile* profile) const {
  const auto& fabricUIManager =
      contextContainer_->at<jni::global_ref<jobject>>("FabricUIManager");

  static auto measurePreparedLayoutSize =
      jni::findClassStatic("com/facebook/react/fabric/FabricUIManager")
          ->getMethod<jlong(
              JPreparedLayout::javaobject, jfloat, jfloat, jfloat, jfloat)>(
              "measurePreparedLayoutSize");

  // Loom: a prepared layout is measured under the constraints it was laid out for, so the size is the same every
  // time; a reused layout answers from memory instead of asking the platform again.
  const auto epoch = LoomTextWarm::metricsEpoch();
  if (profile == nullptr) {
    if (auto size = preparedLayout.measuredSize(layoutConstraints, epoch)) {
      TextMeasurement cached;
      cached.size = *size;
      return cached;
    }
  }
  const auto& minimumSize = layoutConstraints.minimumSize;
  const auto& maximumSize = layoutConstraints.maximumSize;
  TextMeasurement result;
  result.size = yogaMeassureToSize(measurePreparedLayoutSize(
      fabricUIManager,
      preparedLayout.get(),
      minimumSize.width,
      maximumSize.width,
      minimumSize.height,
      maximumSize.height));

  preparedLayout.storeMeasuredSize(layoutConstraints, epoch, result.size);
  if (profile != nullptr) {
    auto env = jni::Environment::current();
    static auto measurementResultField =
        JPreparedLayout::javaClassStatic()->getField<jlong>(
            "profileMeasurementResultNanos");
    const auto layoutObject = preparedLayout.get();
    profile->measurementResultNanos = static_cast<uint64_t>(
        env->GetLongField(layoutObject, measurementResultField.getId()));
  }
  return result;
}

} // namespace facebook::react
