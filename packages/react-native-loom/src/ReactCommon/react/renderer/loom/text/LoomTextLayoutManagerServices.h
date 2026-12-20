/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <type_traits>

#include <atomic>
#include <memory>

#include <limits>
#include <react/renderer/attributedstring/conversions.h>
#include <react/renderer/componentregistry/componentNameByReactViewName.h>
#include <react/renderer/components/text/BaseTextProps.h>
#include <react/renderer/components/text/ParagraphProps.h>
#include <react/renderer/components/text/TextProps.h>
#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawProps.h>
#include <react/renderer/core/PropsMacros.h>
#include <react/renderer/graphics/Color.h>
#include <react/renderer/textlayoutmanager/TextLayoutManager.h>
#include <react/renderer/loom/text/LoomTextServices.h>
#include <react/utils/ContextContainer.h>

namespace facebook::react {

/**
 * `LoomTextServices` for a host that has React Native's `TextLayoutManager`
 * (any of `textlayoutmanager/platform/{ios,android,cxx}`) and nothing else.
 *
 *   - `measureText` is `TextLayoutManager::measure`, with the point scale
 *     factor the host last gave `setPointScaleFactor`.
 *   - `parseTextAttributes` is React Native's own props classes: a Paragraph's
 *     props are parsed as `ParagraphProps`, a nested Text's as `TextProps`
 *     (`BaseTextProps` converts the raw props into `TextAttributes`), applied
 *     on top of the inherited attributes. This is exactly what the shadow-tree
 *     path builds, because the React name goes through the same
 *     `componentNameByReactViewName` the component registry uses. Raw text and
 *     every other component carry no attributes of their own.
 *   - No prepared layout.
 *   - Off-UI measurement is a constructor option: `TextLayoutManager::measure`
 *     is safe on any thread for the iOS and cxx implementations, which
 *     synchronize their caches; an Android-style manager that calls into the
 *     UI runtime is not.
 *
 * This header pulls in the text component and text layout modules, so it is
 * included by hosts, never by the core.
 */
class LoomTextLayoutManagerServices : public LoomTextServices {
 public:
  LoomTextLayoutManagerServices(
      std::shared_ptr<const ContextContainer> contextContainer,
      std::shared_ptr<const TextLayoutManager> layoutManager,
      bool measurableOnWorker)
      : contextContainer_(std::move(contextContainer)),
        layoutManager_(std::move(layoutManager)),
        measurableOnWorker_(measurableOnWorker) {}

  /** Call with the value given to `LoomBinding::setPointScaleFactor`. */
  void setPointScaleFactor(float pointScaleFactor) {
    pointScaleFactor_.store(pointScaleFactor, std::memory_order_relaxed);
  }

  std::optional<Size> measureText(
      SurfaceId surfaceId,
      const AttributedString& attributedString,
      const ParagraphAttributes& paragraphAttributes,
      const Size& minimumSize,
      const Size& maximumSize) override {
    TextLayoutContext layoutContext;
    layoutContext.surfaceId = surfaceId;
    layoutContext.pointScaleFactor =
        pointScaleFactor_.load(std::memory_order_relaxed);
    LayoutConstraints constraints;
    constraints.minimumSize = minimumSize;
    constraints.maximumSize = maximumSize;
    return layoutManager_
        ->measure(
            AttributedStringBox{attributedString},
            paragraphAttributes,
            layoutContext,
            constraints)
        .size;
  }

  std::optional<Size> measureNativeContent(
      SurfaceId surfaceId,
      int64_t contentId,
      const AttributedStringBox* box,
      const ParagraphAttributes& paragraphAttributes,
      const Size& minimumSize,
      const Size& maximumSize) override {
    TextLayoutContext layoutContext;
    layoutContext.surfaceId = surfaceId;
    layoutContext.pointScaleFactor = pointScaleFactor_.load(std::memory_order_relaxed);
    LayoutConstraints constraints;
    constraints.minimumSize = minimumSize;
    constraints.maximumSize = maximumSize;
    if (box != nullptr) {
      return layoutManager_->measure(*box, paragraphAttributes, layoutContext, constraints).size;
    }
#if defined(__ANDROID__)
    return layoutManager_->measureCachedSpannableById(contentId, paragraphAttributes, layoutContext, constraints).size;
#else
    return std::nullopt;
#endif
  }

  std::optional<Size> measureTextWithAttachments(
      SurfaceId surfaceId,
      const AttributedString& attributedString,
      const ParagraphAttributes& paragraphAttributes,
      const Size& minimumSize,
      const Size& maximumSize,
      LoomTextAttachments& outAttachments) override {
    TextLayoutContext layoutContext;
    layoutContext.surfaceId = surfaceId;
    layoutContext.pointScaleFactor =
        pointScaleFactor_.load(std::memory_order_relaxed);
    LayoutConstraints constraints;
    constraints.minimumSize = minimumSize;
    constraints.maximumSize = maximumSize;
    auto measurement = layoutManager_->measure(
        AttributedStringBox{attributedString},
        paragraphAttributes,
        layoutContext,
        constraints);
    outAttachments = loomAttachmentsFrom(measurement.attachments);
    return measurement.size;
  }

  /**
   * The platform layout's attachment frames in the core's form. Shared by the hosts' measurement paths; here
   * rather than in the core because it needs RN's text layout types.
   */
  static LoomTextAttachments loomAttachmentsFrom(
      const TextMeasurement::Attachments& attachments) {
    if (attachments.empty()) {
      return nullptr;
    }
    auto result = std::make_shared<std::vector<LoomTextAttachment>>();
    result->reserve(attachments.size());
    for (const auto& attachment : attachments) {
      // RN's `Float` is double on iOS; the core's frame is float.
      result->push_back(LoomTextAttachment{
          .x = static_cast<float>(attachment.frame.origin.x),
          .y = static_cast<float>(attachment.frame.origin.y),
          .width = static_cast<float>(attachment.frame.size.width),
          .height = static_cast<float>(attachment.frame.size.height),
          .clipped = attachment.isClipped});
    }
    return result;
  }

  std::optional<LoomTextLines> measureLines(
      SurfaceId,
      const AttributedString& attributedString,
      const ParagraphAttributes& paragraphAttributes,
      const Size& size) override {
    return layoutManager_ == nullptr
        ? std::nullopt
        : linesFrom(*layoutManager_, attributedString, paragraphAttributes, size);
  }

  /** React Native's own line measurement (and its cache), where the platform's text layout manager has one. */
  template <typename Manager>
  static std::optional<LoomTextLines> linesFrom(
      const Manager& manager,
      const AttributedString& attributedString,
      const ParagraphAttributes& paragraphAttributes,
      const Size& size) {
    if constexpr (requires {
                    manager.measureLines(AttributedStringBox{attributedString}, paragraphAttributes, size);
                  }) {
      const auto measured = manager.measureLines(AttributedStringBox{attributedString}, paragraphAttributes, size);
      LoomTextLines lines;
      lines.reserve(measured.size());
      for (const auto& line : measured) {
        lines.push_back(LoomTextLine{
            .text = line.text,
            .x = line.frame.origin.x,
            .y = line.frame.origin.y,
            .width = line.frame.size.width,
            .height = line.frame.size.height,
            .descender = line.descender,
            .capHeight = line.capHeight,
            .ascender = line.ascender,
            .xHeight = line.xHeight});
      }
      return lines;
    } else {
      return std::nullopt;
    }
  }

  bool canMeasureOnWorker() override {
    return measurableOnWorker_;
  }

  TextAttributes parseTextAttributes(
      SurfaceId surfaceId,
      const std::string& componentName,
      const LoomProps& props,
      const TextAttributes& inherited,
      ParagraphAttributes& outParagraphAttributes) override {
    auto attributes = inherited;
    const auto unifiedName = componentNameByReactViewName(componentName);
    const bool textInput = unifiedName == "TextInput" || unifiedName == "AndroidTextInput";
    // A selectable text (`RCTSelectableText`) is a paragraph too: its own style is its text's base style.
    const bool isParagraph = unifiedName == "Paragraph" || unifiedName == "SelectableParagraph";
    if (!isParagraph && unifiedName != "Text" && !textInput) {
      return attributes;
    }
    PropsParserContext context{surfaceId, *contextContainer_};
    BaseTextProps text;
    ParagraphAttributes paragraph;
    setTextProps(context, props, text, unifiedName == "Text" ? nullptr : &paragraph);
    if (textInput) {
      // A TextInput's text is styled by its own props, on top of the defaults rather than inherited
      // ones: `BaseTextInputProps::getEffectiveTextAttributes`, which Fabric measures it with. Without
      // this it was measured in the default font and laid out too short for its own (drawn) font.
      auto effective = TextAttributes::defaultTextAttributes();
      effective.fontSizeMultiplier = inherited.fontSizeMultiplier;
      effective.apply(text.textAttributes);
      // As `getEffectiveTextAttributes`: these apply to the view, not the text.
      effective.backgroundColor = clearColor();
      effective.opacity = 1;
      clearViewBox(effective);
      outParagraphAttributes = paragraph;
      return effective;
    }
    if (isParagraph) {
      // As `BaseParagraphProps`: these apply to the view, not the text.
      text.textAttributes.opacity = std::numeric_limits<Float>::quiet_NaN();
      text.textAttributes.backgroundColor = {};
      clearViewBox(text.textAttributes);
      attributes.apply(text.textAttributes);
      outParagraphAttributes = paragraph;
    } else {
      attributes.apply(text.textAttributes);
    }
    return attributes;
  }

 private:
  /** The border and padding of a paragraph or a TextInput belong to its view; only a nested span draws them as text. */
  static void clearViewBox(TextAttributes& attributes) {
    attributes.borderRadius = attributes.borderTopLeftRadius = attributes.borderTopRightRadius = {};
    attributes.borderBottomLeftRadius = attributes.borderBottomRightRadius = {};
    attributes.borderWidth = attributes.borderTopWidth = attributes.borderRightWidth = {};
    attributes.borderBottomWidth = attributes.borderLeftWidth = {};
    attributes.borderColor = attributes.borderTopColor = attributes.borderRightColor = {};
    attributes.borderBottomColor = attributes.borderLeftColor = {};
    attributes.paddingLeft = attributes.paddingRight = {};
  }

  /**
   * `BaseTextProps` (and `ParagraphAttributes` when `paragraph` is given) from typed props, as React
   * Native's per-key setters would set them: the common keys are read from their typed values; any
   * other key, or a value of another type (a platform color, say), goes through React Native's
   * setter for that one key.
   */
  static void setTextProps(
      const PropsParserContext& context,
      const LoomProps& props,
      BaseTextProps& text,
      ParagraphAttributes* paragraph) {
    static const TextAttributes defaults{};
    static const ParagraphAttributes paDefaults{};
    auto& attributes = text.textAttributes;
    for (const auto& entry : props) {
      const auto& value = entry.value;
      const bool null = value.isNull();
      switch (entry.key) {
        case LoomKey::Style:
          continue;
        case LoomKey::Color:
          if (null || value.isInt()) {
            attributes.foregroundColor = null ? defaults.foregroundColor : colorOf(value.asInt());
            continue;
          }
          break;
        case LoomKey::BackgroundColor:
          if (null || value.isInt()) {
            attributes.backgroundColor = null ? defaults.backgroundColor : colorOf(value.asInt());
            continue;
          }
          break;
        case LoomKey::FontSize:
          if (null || value.isNumber()) {
            attributes.fontSize = null ? defaults.fontSize : static_cast<Float>(value.asDouble());
            continue;
          }
          break;
        case LoomKey::LineHeight:
          if (null || value.isNumber()) {
            attributes.lineHeight = null ? defaults.lineHeight : static_cast<Float>(value.asDouble());
            continue;
          }
          break;
        case LoomKey::LetterSpacing:
          if (null || value.isNumber()) {
            attributes.letterSpacing = null ? defaults.letterSpacing : static_cast<Float>(value.asDouble());
            continue;
          }
          break;
        case LoomKey::Opacity:
          if (null || value.isNumber()) {
            attributes.opacity = null ? defaults.opacity : static_cast<Float>(value.asDouble());
            continue;
          }
          break;
        case LoomKey::FontFamily:
          if (null || value.isString()) {
            attributes.fontFamily = null ? defaults.fontFamily : value.getString();
            continue;
          }
          break;
        case LoomKey::AllowFontScaling:
          if (null || value.isBool()) {
            attributes.allowFontScaling = null ? defaults.allowFontScaling : std::optional<bool>(value.asBool());
            continue;
          }
          break;
        case LoomKey::NumberOfLines:
          if (paragraph == nullptr) {
            continue;
          }
          if (null || value.isInt()) {
            paragraph->maximumNumberOfLines =
                null ? paDefaults.maximumNumberOfLines : static_cast<int>(value.asInt());
            continue;
          }
          break;
        default:
          break;
      }
      const auto& name = LoomPropKeys::nameOf(entry.key);
      const RawValue raw(value.toDynamic());
      const auto hash = RAW_PROPS_KEY_HASH(name);
      text.setProp(context, hash, name.c_str(), raw);
      if (paragraph != nullptr) {
        setParagraphProp(context, hash, raw, *paragraph);
      }
    }
  }

  /** An `int` color as `fromRawValue` reads it (ARGB). */
  static SharedColor colorOf(int64_t argb) {
    constexpr float ratio = 255.f;
    return colorFromComponents(ColorComponents{
        .red = ((argb >> 16) & 0xFF) / ratio,
        .green = ((argb >> 8) & 0xFF) / ratio,
        .blue = (argb & 0xFF) / ratio,
        .alpha = ((argb >> 24) & 0xFF) / ratio});
  }

  /** `BaseParagraphProps::setProp`'s `ParagraphAttributes` part. */
  static void setParagraphProp(
      const PropsParserContext& context,
      RawPropsPropNameHash hash,
      const RawValue& value,
      ParagraphAttributes& paragraphAttributes) {
    static const ParagraphAttributes paDefaults{};
    switch (hash) {
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, maximumNumberOfLines, "numberOfLines");
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, ellipsizeMode, "ellipsizeMode");
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, textBreakStrategy, "textBreakStrategy");
      case CONSTEXPR_RAW_PROPS_KEY_HASH("experimental_textWidthMode"):
        // Newer React Native only.
        [&](auto& attributes) {
          if constexpr (requires { attributes.textWidthMode; }) {
            if (value.hasValue()) {
              try {
                fromRawValue(context, value, attributes.textWidthMode);
              } catch (const std::exception& e) {
                LOG(ERROR) << "Error while converting prop '" << "experimental_textWidthMode" << "': " << e.what();
                attributes.textWidthMode = std::remove_cvref_t<decltype(attributes)>{}.textWidthMode;
              }
            } else {
              attributes.textWidthMode = std::remove_cvref_t<decltype(attributes)>{}.textWidthMode;
            }
          }
        }(paragraphAttributes);
        break;
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, adjustsFontSizeToFit, "adjustsFontSizeToFit");
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, minimumFontScale, "minimumFontScale");
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, minimumFontSize, "minimumFontSize");
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, includeFontPadding, "includeFontPadding");
      REBUILD_FIELD_SWITCH_CASE(
          paDefaults, value, paragraphAttributes, android_hyphenationFrequency, "android_hyphenationFrequency");
      case CONSTEXPR_RAW_PROPS_KEY_HASH("lineBreak"):
        // Newer React Native only.
        [&](auto& attributes) {
          if constexpr (requires { attributes.lineBreak; }) {
            if (value.hasValue()) {
              try {
                fromRawValue(context, value, attributes.lineBreak);
              } catch (const std::exception& e) {
                LOG(ERROR) << "Error while converting prop '" << "lineBreak" << "': " << e.what();
                attributes.lineBreak = std::remove_cvref_t<decltype(attributes)>{}.lineBreak;
              }
            } else {
              attributes.lineBreak = std::remove_cvref_t<decltype(attributes)>{}.lineBreak;
            }
          }
        }(paragraphAttributes);
        break;
      case CONSTEXPR_RAW_PROPS_KEY_HASH("wordBreak"):
        // Newer React Native only.
        [&](auto& attributes) {
          if constexpr (requires { attributes.wordBreak; }) {
            if (value.hasValue()) {
              try {
                fromRawValue(context, value, attributes.wordBreak);
              } catch (const std::exception& e) {
                LOG(ERROR) << "Error while converting prop '" << "wordBreak" << "': " << e.what();
                attributes.wordBreak = std::remove_cvref_t<decltype(attributes)>{}.wordBreak;
              }
            } else {
              attributes.wordBreak = std::remove_cvref_t<decltype(attributes)>{}.wordBreak;
            }
          }
        }(paragraphAttributes);
        break;
      REBUILD_FIELD_SWITCH_CASE(paDefaults, value, paragraphAttributes, textAlignVertical, "textAlignVertical");
      default:
        break;
    }
  }

  std::shared_ptr<const ContextContainer> contextContainer_;
  std::shared_ptr<const TextLayoutManager> layoutManager_;
  const bool measurableOnWorker_;
  std::atomic<float> pointScaleFactor_{1.0f};
};

} // namespace facebook::react
