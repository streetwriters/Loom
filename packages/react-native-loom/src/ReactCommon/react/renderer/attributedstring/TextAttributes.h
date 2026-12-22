/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <functional>
#include <limits>
#include <optional>
#include <vector>

#include <folly/dynamic.h>
#include <react/renderer/attributedstring/primitives.h>
#include <react/renderer/components/view/AccessibilityPrimitives.h>
#include <react/renderer/core/LayoutPrimitives.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/debug/DebugStringConvertible.h>
#include <react/renderer/graphics/Color.h>
#include <react/renderer/graphics/Float.h>
#include <react/renderer/graphics/Size.h>
#include <react/utils/hash_combine.h>

namespace facebook::react {

struct TextEffectInfo {
  std::string name;
  folly::dynamic props;
  bool operator==(const TextEffectInfo &) const = default;
};

struct TextBoxAttributes {
  std::optional<Float> borderRadius{};
  std::optional<Float> borderTopLeftRadius{};
  std::optional<Float> borderTopRightRadius{};
  std::optional<Float> borderBottomLeftRadius{};
  std::optional<Float> borderBottomRightRadius{};
  SharedColor borderColor{};
  SharedColor borderTopColor{};
  SharedColor borderRightColor{};
  SharedColor borderBottomColor{};
  SharedColor borderLeftColor{};
  std::optional<Float> borderWidth{};
  std::optional<Float> borderTopWidth{};
  std::optional<Float> borderRightWidth{};
  std::optional<Float> borderBottomWidth{};
  std::optional<Float> borderLeftWidth{};
  // Inner padding between the border and the text (resolved from
  // paddingLeft/paddingRight, falling back to paddingHorizontal).
  std::optional<Float> paddingLeft{};
  std::optional<Float> paddingRight{};
  bool operator==(const TextBoxAttributes &) const = default;
};

inline const TextBoxAttributes kEmptyTextBox{};

class TextAttributes;

using SharedTextAttributes = std::shared_ptr<const TextAttributes>;

class TextAttributes : public DebugStringConvertible {
 public:
  /*
   * Returns TextAttribute object which has actual default attribute values
   * (e.g. `foregroundColor = black`), in oppose to TextAttribute's default
   * constructor which creates an object with nulled attributes.
   */
  static TextAttributes defaultTextAttributes();

#pragma mark - Fields

  // Color
  SharedColor foregroundColor{};
  SharedColor backgroundColor{};
  Float opacity{std::numeric_limits<Float>::quiet_NaN()};
  // Border, radius and inner padding of nested text: held in one shared block that stays null for text that uses none of them.
  const TextBoxAttributes &box() const
  {
    return box_ ? *box_ : kEmptyTextBox;
  }

  // Sets one field of the block; a value the block already holds allocates nothing.
  template <typename T>
  void setBox(T TextBoxAttributes::*field, const T &value)
  {
    if (box().*field == value) {
      return;
    }
    if (!box_ || box_.use_count() > 1) {
      box_ = box_ ? std::make_shared<TextBoxAttributes>(*box_) : std::make_shared<TextBoxAttributes>();
    }
    (*box_).*field = value;
  }

  void clearBox()
  {
    box_.reset();
  }

  // The block when set; two attributes with an equal block may hold different objects.
  bool hasBoxContent() const
  {
    return box_ != nullptr && !(*box_ == kEmptyTextBox);
  }

  // Equal blocks by value; the same object, or two absent ones, skip the compare.
  bool sameBox(const TextAttributes &other) const
  {
    return box_ == other.box_ || box() == other.box();
  }

  // Takes the other's block when this has none, so nested text with the same border shares one object.
  void adoptBox(const TextAttributes &other)
  {
    box_ = other.box_;
  }

  // The fields that move layout: border widths and padding.
  bool sameBoxLayoutWise(const TextAttributes &other) const
  {
    if (box_ == other.box_) {
      return true;
    }
    const auto &a = box();
    const auto &b = other.box();
    return a.borderWidth == b.borderWidth && a.borderTopWidth == b.borderTopWidth &&
        a.borderRightWidth == b.borderRightWidth && a.borderBottomWidth == b.borderBottomWidth &&
        a.borderLeftWidth == b.borderLeftWidth && a.paddingLeft == b.paddingLeft && a.paddingRight == b.paddingRight;
  }

  bool hasBoxObject() const
  {
    return box_ != nullptr;
  }

  // Font
  std::string fontFamily{""};
  Float fontSize{std::numeric_limits<Float>::quiet_NaN()};
  Float fontSizeMultiplier{std::numeric_limits<Float>::quiet_NaN()};
  std::optional<FontWeight> fontWeight{};
  std::optional<FontStyle> fontStyle{};
  std::optional<FontVariant> fontVariant{};
  std::optional<std::string> fontVariationSettings{};
  std::optional<bool> allowFontScaling{};
  Float maxFontSizeMultiplier{std::numeric_limits<Float>::quiet_NaN()};
  std::optional<DynamicTypeRamp> dynamicTypeRamp{};
  Float letterSpacing{std::numeric_limits<Float>::quiet_NaN()};
  Float lineSpacing{std::numeric_limits<Float>::quiet_NaN()};
  std::optional<TextTransform> textTransform{};

  // Paragraph Styles
  Float lineHeight{std::numeric_limits<Float>::quiet_NaN()};
  std::optional<TextAlignment> alignment{};
  std::optional<WritingDirection> baseWritingDirection{};
  std::optional<LineBreakStrategy> lineBreakStrategy{};
  std::optional<LineBreakMode> lineBreakMode{};

  // Decoration
  SharedColor textDecorationColor{};
  std::optional<TextDecorationLineType> textDecorationLineType{};
  std::optional<TextDecorationStyle> textDecorationStyle{};

  // Shadow
  // TODO: Use `Point` type instead of `Size` for `textShadowOffset` attribute.
  std::optional<Size> textShadowOffset{};
  Float textShadowRadius{std::numeric_limits<Float>::quiet_NaN()};
  SharedColor textShadowColor{};

  // Special
  std::optional<bool> isHighlighted{};
  std::optional<bool> isPressable{};

  // TODO T59221129: document where this value comes from and how it is set.
  // It's not clear if this is being used properly, or if it's being set at all.
  // Currently, it is intentionally *not* being set as part of BaseTextProps
  // construction.
  std::optional<LayoutDirection> layoutDirection{};
  std::optional<AccessibilityRole> accessibilityRole{};
  std::optional<Role> role{};

  // Text Effects (ordered by nesting depth: index 0 = outermost = drawn first)
  std::vector<TextEffectInfo> textEffects{};

#pragma mark - Operations

  void apply(TextAttributes textAttributes);

#pragma mark - Operators

  bool operator==(const TextAttributes &rhs) const;

#pragma mark - DebugStringConvertible

#if RN_DEBUG_STRING_CONVERTIBLE
  SharedDebugStringConvertibleList getDebugProps() const override;
#endif

 private:
  std::shared_ptr<TextBoxAttributes> box_;
};

} // namespace facebook::react

namespace std {

template <>
struct hash<facebook::react::TextEffectInfo> {
  size_t operator()(const facebook::react::TextEffectInfo &info) const
  {
    return facebook::react::hash_combine(info.name, info.props);
  }
};

template <>
struct hash<facebook::react::TextAttributes> {
  size_t operator()(const facebook::react::TextAttributes &textAttributes) const
  {
    size_t textEffectsHash = 0;
    for (const auto &effect : textAttributes.textEffects) {
      facebook::react::hash_combine(textEffectsHash, effect);
    }
    // The optionals are folded into one presence mask rather than being chained individually, so
    // that the properties a given text run does not set stay off the hash's dependency chain.
    size_t seed = 0;
    facebook::react::hash_combine(
        seed,
        textAttributes.foregroundColor,
        textAttributes.backgroundColor,
        textAttributes.opacity,
        textAttributes.fontFamily,
        textAttributes.fontSize,
        textAttributes.maxFontSizeMultiplier,
        textAttributes.fontSizeMultiplier,
        textAttributes.letterSpacing,
        textAttributes.lineSpacing,
        textAttributes.lineHeight,
        textAttributes.textShadowRadius,
        textAttributes.textDecorationColor,
        textAttributes.textShadowColor,
        textEffectsHash);
    facebook::react::hash_combine_optionals(
        seed,
        textAttributes.fontWeight,
        textAttributes.fontStyle,
        textAttributes.fontVariant,
        textAttributes.fontVariationSettings,
        textAttributes.allowFontScaling,
        textAttributes.textTransform,
        textAttributes.alignment,
        textAttributes.baseWritingDirection,
        textAttributes.lineBreakStrategy,
        textAttributes.lineBreakMode,
        textAttributes.textDecorationLineType,
        textAttributes.textDecorationStyle,
        textAttributes.textShadowOffset,
        textAttributes.isHighlighted,
        textAttributes.isPressable,
        textAttributes.layoutDirection,
        textAttributes.accessibilityRole,
        textAttributes.role);
    if (textAttributes.hasBoxContent()) {
      const auto &box = textAttributes.box();
      facebook::react::hash_combine_optionals(
          seed,
          box.borderRadius,
          box.borderTopLeftRadius,
          box.borderTopRightRadius,
          box.borderBottomLeftRadius,
          box.borderBottomRightRadius,
          box.borderWidth,
          box.borderTopWidth,
          box.borderRightWidth,
          box.borderBottomWidth,
          box.borderLeftWidth,
          box.paddingLeft,
          box.paddingRight);
      facebook::react::hash_combine(
          seed, box.borderColor, box.borderTopColor, box.borderRightColor, box.borderBottomColor, box.borderLeftColor);
    }
    return seed;
  }
};
} // namespace std
