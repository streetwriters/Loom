/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// LoomRenderer: props and style. The style table and Yoga style parsing, prop merging,
// role flags, and the animated-prop classification.

#include <react/renderer/css/CSSColor.h>
#include <react/renderer/loom/core/LoomFunction.h>
#include <react/renderer/css/CSSValueParser.h>
#include <react/renderer/graphics/HostPlatformColor.h>
#include "LoomRendererShared.h"
#include "LoomSignalTable.h"
#include "LoomSources.h"
#include "LoomStyleMath.h"
#include "LoomViewClassification.h"

#include <react/renderer/components/view/HostPlatformViewTraitsInitializer.h>
#include <react/renderer/components/view/BackgroundImagePropsConversions.h>
#include <react/renderer/components/view/BoxShadowPropsConversions.h>
#include <react/renderer/components/view/FilterPropsConversions.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawProps.h>
#include <react/renderer/core/RawPropsParser.h>
#include <react/renderer/css/CSSNumber.h>
#include <react/renderer/css/CSSPercentage.h>
#include <react/renderer/css/CSSValueParser.h>
#include <react/utils/ContextContainer.h>
#include <yoga/enums/YogaEnums.h>

#include <glog/logging.h>

#include <cmath>
#include <cstring>
#include <optional>
#include <cstdlib>

#if LOOM_RENDERER
namespace facebook::react {

using loom_detail::formsStackingContext;
using loom_detail::formsView;
using loom_detail::isLayoutOnlyView;
using loom_detail::parseViewProps;

namespace {

#pragma mark - Style values

/**
 * React expresses a Yoga length in one of three ways: a number in DIP, a
 * percentage string, or `auto`.
 */
struct LengthValue {
  float value{0};
  bool percent{false};
  bool isAuto{false};
  bool ok{false};
};

LengthValue parseLength(const LoomValue& value) {
  LengthValue result;
  if (value.isNumber()) {
    result.value = static_cast<float>(value.asDouble());
    result.ok = true;
    return result;
  }
  if (value.isString()) {
    const auto& string = value.getString();
    if (string == "auto") {
      result.isAuto = true;
      result.ok = true;
      return result;
    }
    // `12`, `-3.5`, `50%`: plain decimals are read directly; anything else (units, exponents, calc) goes to the CSS parser.
    const char* begin = string.c_str();
    const char* cursor = begin;
    if (*cursor == '-') {
      ++cursor;
    }
    const char* digits = cursor;
    while (*cursor >= '0' && *cursor <= '9') {
      ++cursor;
    }
    bool plain = cursor > digits;
    if (plain && *cursor == '.') {
      const char* fraction = ++cursor;
      while (*cursor >= '0' && *cursor <= '9') {
        ++cursor;
      }
      plain = cursor > fraction;
    }
    if (plain && (*cursor == '\0' || (*cursor == '%' && cursor[1] == '\0'))) {
      result.value = static_cast<float>(std::strtod(begin, nullptr));
      result.percent = *cursor == '%';
      result.ok = true;
      return result;
    }
    const auto parsed = parseCSSProperty<CSSNumber, CSSPercentage>(string);
    if (std::holds_alternative<CSSPercentage>(parsed)) {
      result.value = std::get<CSSPercentage>(parsed).value;
      result.percent = true;
      result.ok = true;
    } else if (std::holds_alternative<CSSNumber>(parsed)) {
      result.value = std::get<CSSNumber>(parsed).value;
      result.ok = true;
    }
  }
  return result;
}

/** One style prop name and the Yoga edge slot it feeds. */
struct StylePropEntry {
  const char* name;
  LoomStyleKey key;
};

/**
 * Every style prop this renderer understands, in the order of their fixed key ids
 * (`LoomKey::Width` ..< `LoomKey::InsetBlockEnd`, see LoomPropKeyTable.h): entry `i` is key
 * `LoomKey::Width + i`. Base props come first and logical-property aliases after them, so an alias
 * wins when both are present - the same precedence React Native's own props parser uses.
 */
constexpr std::array<StylePropEntry, 67> kStyleProps = {{
    {"width", LoomStyleKey::Width},
    {"height", LoomStyleKey::Height},
    {"minWidth", LoomStyleKey::MinWidth},
    {"minHeight", LoomStyleKey::MinHeight},
    {"maxWidth", LoomStyleKey::MaxWidth},
    {"maxHeight", LoomStyleKey::MaxHeight},
    {"flexBasis", LoomStyleKey::FlexBasis},
    {"flex", LoomStyleKey::Flex},
    {"flexGrow", LoomStyleKey::FlexGrow},
    {"flexShrink", LoomStyleKey::FlexShrink},
    {"aspectRatio", LoomStyleKey::AspectRatio},
    {"gap", LoomStyleKey::GapAll},
    {"rowGap", LoomStyleKey::GapRow},
    {"columnGap", LoomStyleKey::GapColumn},
    {"margin", LoomStyleKey::MarginAll},
    {"marginHorizontal", LoomStyleKey::MarginHorizontal},
    {"marginVertical", LoomStyleKey::MarginVertical},
    {"marginStart", LoomStyleKey::MarginStart},
    {"marginEnd", LoomStyleKey::MarginEnd},
    {"marginTop", LoomStyleKey::MarginTop},
    {"marginRight", LoomStyleKey::MarginRight},
    {"marginBottom", LoomStyleKey::MarginBottom},
    {"marginLeft", LoomStyleKey::MarginLeft},
    {"padding", LoomStyleKey::PaddingAll},
    {"paddingHorizontal", LoomStyleKey::PaddingHorizontal},
    {"paddingVertical", LoomStyleKey::PaddingVertical},
    {"paddingStart", LoomStyleKey::PaddingStart},
    {"paddingEnd", LoomStyleKey::PaddingEnd},
    {"paddingTop", LoomStyleKey::PaddingTop},
    {"paddingRight", LoomStyleKey::PaddingRight},
    {"paddingBottom", LoomStyleKey::PaddingBottom},
    {"paddingLeft", LoomStyleKey::PaddingLeft},
    {"border", LoomStyleKey::BorderAll},
    {"borderWidth", LoomStyleKey::BorderAll},
    {"borderHorizontalWidth", LoomStyleKey::BorderHorizontal},
    {"borderVerticalWidth", LoomStyleKey::BorderVertical},
    {"borderStartWidth", LoomStyleKey::BorderStart},
    {"borderEndWidth", LoomStyleKey::BorderEnd},
    {"borderTopWidth", LoomStyleKey::BorderTop},
    {"borderRightWidth", LoomStyleKey::BorderRight},
    {"borderBottomWidth", LoomStyleKey::BorderBottom},
    {"borderLeftWidth", LoomStyleKey::BorderLeft},
    {"inset", LoomStyleKey::PositionAll},
    {"insetInline", LoomStyleKey::PositionHorizontal},
    {"insetBlock", LoomStyleKey::PositionVertical},
    {"start", LoomStyleKey::PositionStart},
    {"end", LoomStyleKey::PositionEnd},
    {"top", LoomStyleKey::PositionTop},
    {"right", LoomStyleKey::PositionRight},
    {"bottom", LoomStyleKey::PositionBottom},
    {"left", LoomStyleKey::PositionLeft},
    // Aliases.
    {"marginInline", LoomStyleKey::MarginHorizontal},
    {"marginInlineStart", LoomStyleKey::MarginStart},
    {"marginInlineEnd", LoomStyleKey::MarginEnd},
    {"marginBlock", LoomStyleKey::MarginVertical},
    {"marginBlockStart", LoomStyleKey::MarginTop},
    {"marginBlockEnd", LoomStyleKey::MarginBottom},
    {"paddingInline", LoomStyleKey::PaddingHorizontal},
    {"paddingInlineStart", LoomStyleKey::PaddingStart},
    {"paddingInlineEnd", LoomStyleKey::PaddingEnd},
    {"paddingBlock", LoomStyleKey::PaddingVertical},
    {"paddingBlockStart", LoomStyleKey::PaddingTop},
    {"paddingBlockEnd", LoomStyleKey::PaddingBottom},
    {"insetInlineStart", LoomStyleKey::PositionStart},
    {"insetInlineEnd", LoomStyleKey::PositionEnd},
    {"insetBlockStart", LoomStyleKey::PositionTop},
    {"insetBlockEnd", LoomStyleKey::PositionBottom},
}};
static_assert(
    LoomKey::InsetBlockEnd - LoomKey::Width + 1 == kStyleProps.size(),
    "kStyleProps and the Yoga keys of LoomPropKeyTable.h are out of step");

bool isYogaStyleKey(LoomPropKey key) {
  return LoomProps::isYogaStyleKey(key);
}

} // namespace

namespace loom::internal {

LoomProps hoistedProps(const folly::dynamic& props) {
  return LoomProps::hoisted(props);
}

LoomProps hoistedProps(jsi::Runtime& runtime, const jsi::Value& value) {
  return LoomProps::hoisted(runtime, value);
}

bool isConservativePaintOnlyPatch(const LoomProps& patch) {
  for (const auto& entry : patch) {
    if (!LoomPropKeys::has(entry.key, kLoomKeyPaintLane)) {
      return false;
    }
    // Whether the patch may flatten the view (a null or `opacity: 1`) depends on
    // the node: see `LoomRenderer::paintPatchMayFlatten`.
  }
  return true;
}

} // namespace loom::internal

namespace {

/** Fabric's `orderIndex`: `zIndex` is only defined for views that are not `position: static`. */
float orderIndexOf(const LoomProps& props, const LoomStyleEnums& enums) {
  if (enums.position == loom_enum::Position_Static) {
    return 0;
  }
  return numberProp(props, LoomKey::ZIndex).value_or(0);
}


/** The identity value of one transform operation key (`scale`, `translateX`, `rotate`...), or false. */
bool isIdentityTransformOperation(const LoomValue& operation) {
  const auto* object = operation.object();
  if (object == nullptr || object->items.size() != 1) {
    return false;
  }
  const auto& [name, value] = object->items.front();
  const bool isScale = name.rfind("scale", 0) == 0;
  if (value.isNumber()) {
    const double expected = isScale ? 1.0 : 0.0;
    return name != "perspective" && value.asDouble() == expected;
  }
  if (value.isString() && !isScale) {
    // "0deg", "0rad", "0px": a zero angle or length.
    return std::atof(value.getString().c_str()) == 0.0 && name != "perspective";
  }
  return false;
}

/**
 * True when `value` is a transform that leaves the view untransformed: empty, the identity matrix, or
 * only identity operations. A view that existed only for its transform may then flatten.
 */
bool isIdentityTransformValue(const LoomValue& value) {
  if (const auto* transform = value.transform()) {
    return transform->isIdentity();
  }
  const auto* array = value.array();
  if (array == nullptr) {
    return false;
  }
  const auto& items = array->items;
  if (items.size() == 16 && items[0].isNumber()) {
    for (size_t index = 0; index < 16; ++index) {
      const double expected = index % 5 == 0 ? 1.0 : 0.0;
      if (!items[index].isNumber() || items[index].asDouble() != expected) {
        return false;
      }
    }
    return true;
  }
  for (const auto& operation : items) {
    if (!isIdentityTransformOperation(operation)) {
      return false;
    }
  }
  return true;
}

/** A processed colour with alpha 0: invisible, so it keeps no view alive. */
bool isTransparentColorValue(const LoomValue& value) {
  return value.isNumber() &&
      ((static_cast<uint64_t>(value.asInt()) >> 24) & 0xFFu) == 0;
}

/**
 * Whether setting `key` to `value` could take away what keeps a view in the mounted tree: a null (a
 * reset), `opacity: 1`, an identity transform, a transparent background or shadow colour. The
 * paint-only lane leaves such a patch to the full commit, where flattening is decided.
 */
bool patchValueMayDropView(LoomPropKey key, const LoomValue& value) {
  if (value.isNull()) {
    return true;
  }
  switch (key) {
    case LoomKey::Opacity:
      return value.isNumber() && value.asDouble() == 1.0;
    case LoomKey::Transform:
      return isIdentityTransformValue(value);
    case LoomKey::BackgroundColor:
    case LoomKey::ShadowColor:
      return isTransparentColorValue(value);
    default:
      return false;
  }
}

/** What one prop does to `FormsView`, read straight from its value (no `ViewProps` parse). */
enum class ViewTerm { None, Forms, Unknown };

/** Reads `value` as a bool: a handler prop is `true` when set. */
ViewTerm boolTerm(const LoomValue& value) {
  return value.isNull() ? ViewTerm::None
                        : (value.isBool() ? (value.asBool() ? ViewTerm::Forms : ViewTerm::None) : ViewTerm::Unknown);
}

/**
 * What one prop does to `FormsStackingContext`, read straight from its value. `Unknown` is a value this does not
 * understand (a malformed or rare one): the caller then parses the props with Fabric's own parser, so the answer is
 * always Fabric's. A key `FormsStackingContext` does not read is `None`.
 */
ViewTerm stackingTerm(LoomPropKey key, const LoomValue& value, const LoomProps& props) {
  if (value.isNull()) {
    return ViewTerm::None;
  }
  const auto text = [&](std::string_view a, std::string_view b, std::string_view c) {
    if (!value.isString()) {
      return ViewTerm::Unknown;
    }
    const auto& mode = value.getString();
    return mode == a ? ViewTerm::None : (mode == b || mode == c ? ViewTerm::Forms : ViewTerm::Unknown);
  };
  switch (key) {
    case LoomKey::Collapsable:
      return value.isBool() ? (value.asBool() ? ViewTerm::None : ViewTerm::Forms) : ViewTerm::Unknown;
    case LoomKey::PointerEvents: {
      if (!value.isString()) {
        return ViewTerm::Unknown;
      }
      const auto& mode = value.getString();
      if (mode == "auto" || mode == "box-none") {
        return ViewTerm::None;
      }
      return mode == "box-only" || mode == "none" ? ViewTerm::Forms : ViewTerm::Unknown;
    }
    case LoomKey::NativeID:
      return value.isString() ? (value.getString().empty() ? ViewTerm::None : ViewTerm::Forms) : ViewTerm::Unknown;
    case LoomKey::Accessible:
    case LoomKey::AccessibilityElementsHidden:
    case LoomKey::AccessibilityViewIsModal:
    case LoomKey::RemoveClippedSubviews:
      return boolTerm(value);
    case LoomKey::Opacity:
      return value.isNumber() ? (value.asDouble() == 1.0 ? ViewTerm::None : ViewTerm::Forms) : ViewTerm::Unknown;
    case LoomKey::Transform:
      if (value.isTransform()) {
        return value.transform()->operations.empty() ? ViewTerm::None : ViewTerm::Forms;
      }
      return ViewTerm::Unknown;
    case LoomKey::ZIndex: {
      if (!value.isNumber()) {
        return ViewTerm::Unknown;
      }
      const auto* position = props.get(LoomKey::Position);
      if (position == nullptr || position->isNull()) {
        return ViewTerm::Forms; // Yoga's default position type is relative.
      }
      return position->isString() ? (position->getString() == "static" ? ViewTerm::None : ViewTerm::Forms)
                                  : ViewTerm::Unknown;
    }
    case LoomKey::Display:
      return text("flex", "none", "none");
    case LoomKey::Overflow:
      return text("visible", "hidden", "scroll");
    case LoomKey::ShadowColor:
      return value.isNumber() ? (isTransparentColorValue(value) ? ViewTerm::None : ViewTerm::Forms) : ViewTerm::Unknown;
    case LoomKey::ImportantForAccessibility:
      return value.isString() && value.getString() == "auto"
          ? ViewTerm::None
          : (value.isString() && (value.getString() == "yes" || value.getString() == "no" ||
                                  value.getString() == "no-hide-descendants")
                 ? ViewTerm::Forms
                 : ViewTerm::Unknown);
    case LoomKey::Isolation:
      return text("auto", "isolate", "isolate");
    case LoomKey::MixBlendMode:
      return value.isString() && value.getString() == "normal" ? ViewTerm::None : ViewTerm::Unknown;
    case LoomKey::Cursor:
      return value.isString() && value.getString() == "auto" ? ViewTerm::None : ViewTerm::Unknown;
    case LoomKey::Elevation:
      return value.isNumber() && value.asDouble() == 0 ? ViewTerm::None : ViewTerm::Unknown;
    case LoomKey::Filter:
      return value.isArray() && value.array()->items.empty() ? ViewTerm::None : ViewTerm::Unknown;
    default:
      break;
  }
  const auto flags = LoomPropKeys::flagsOf(key);
  if ((flags & kLoomKeyViewEvent) != 0) {
    return boolTerm(value);
  }
  if ((flags & kLoomKeyViewTerm) != 0 && key != LoomKey::TestID && key != LoomKey::BackgroundColor &&
      key != LoomKey::BoxShadow && key != LoomKey::BackgroundImage && key != LoomKey::OutlineWidth &&
      key != LoomKey::Focusable && key != LoomKey::NeedsOffscreenAlphaCompositing &&
      key != LoomKey::RenderToHardwareTextureAndroid && key != LoomKey::Position) {
    return ViewTerm::Unknown; // a stacking-context key this does not read by value (accessibilityOrder, safe-area).
  }
  return ViewTerm::None;
}

/**
 * What one prop does to `FormsView` beyond the stacking terms: a testID, a meaningful background, a border, a box
 * shadow, a background image, an outline, the platform's own terms. Same `Unknown` rule as [stackingTerm].
 */
ViewTerm viewOnlyTerm(LoomPropKey key, const LoomValue& value) {
  if (value.isNull()) {
    return ViewTerm::None;
  }
  switch (key) {
    case LoomKey::TestID:
      return value.isString() ? (value.getString().empty() ? ViewTerm::None : ViewTerm::Forms) : ViewTerm::Unknown;
    case LoomKey::BackgroundColor:
      // A processed colour: meaningful unless its alpha is 0 (Fabric's isColorMeaningful).
      return value.isNumber() ? (isTransparentColorValue(value) ? ViewTerm::None : ViewTerm::Forms) : ViewTerm::Unknown;
    case LoomKey::FlexDirection:
    case LoomKey::FlexWrap:
    case LoomKey::AlignItems:
    case LoomKey::AlignSelf:
    case LoomKey::AlignContent:
    case LoomKey::JustifyContent:
    case LoomKey::Position:
      return ViewTerm::None; // Yoga inputs that no view term reads.
    case LoomKey::BoxShadow:
    case LoomKey::BackgroundImage:
      return value.isArray() && value.array()->items.empty() ? ViewTerm::None : ViewTerm::Unknown;
    case LoomKey::OutlineWidth:
      return value.isNumber() ? (value.asDouble() > 0 ? ViewTerm::Forms : ViewTerm::None) : ViewTerm::Unknown;
    case LoomKey::Focusable:
    case LoomKey::NeedsOffscreenAlphaCompositing:
    case LoomKey::RenderToHardwareTextureAndroid:
      return value.isBool() && !value.asBool() ? ViewTerm::None : ViewTerm::Unknown;
    default:
      break;
  }
  // Any defined border width keeps a view (`hasBorder`).
  if (LoomPropKeys::has(key, kLoomKeyBorderWidth) && value.isNumber() && std::isfinite(value.asDouble())) {
    return ViewTerm::Forms;
  }
  if ((LoomPropKeys::flagsOf(key) & kLoomKeyViewTerm) != 0 || key == LoomKey::Border) {
    return ViewTerm::Unknown; // nativeBackgroundAndroid, screenReaderFocusable and the like
  }
  return ViewTerm::None;
}

ViewTerm directViewTerm(LoomPropKey key, const LoomValue& value, const LoomProps& props) {
  const auto stacking = stackingTerm(key, value, props);
  return stacking != ViewTerm::None ? stacking : viewOnlyTerm(key, value);
}

} // namespace

namespace loom_detail {

/** The props as ViewShadowNode sees them, parsed from the merged map (React Native's own parser). */
ViewProps parseViewProps(const LoomProps& props) {
  static const RawPropsParser parser = [] {
    RawPropsParser prepared;
    prepared.prepare<ViewProps>();
    return prepared;
  }();
  static const ContextContainer contextContainer;
  RawProps rawProps(props.toDynamic());
  rawProps.parse(parser);
  return ViewProps(
      PropsParserContext{-1, contextContainer}, ViewProps{}, rawProps);
}

bool formsView(const ViewProps& viewProps);

bool isLayoutOnlyView(bool isBox, const LoomProps& props) {
  if (!isBox) {
    return false;
  }
  const auto* collapsable = props.get(LoomKey::Collapsable);
  if (collapsable != nullptr && collapsable->isBool() && !collapsable->asBool()) {
    return false;
  }
  // A node with a prop a library acts on through its view keeps the view, however its props reached here.
  if (LoomLibraries::active()) {
    for (const auto& entry : props) {
      if (!entry.value.isNull() && LoomPropKeys::has(entry.key, kLoomKeyKeepsView)) {
        return false;
      }
    }
  }
  // Fast path: a props map with only layout and paint keys that can never form a view needs no parse.
  bool needsParse = false;
  for (const auto& entry : props) {
    if (entry.value.isNull()) {
      continue;
    }
    const auto key = entry.key;
    const auto flags = LoomPropKeys::flagsOf(key);
    if (key == LoomKey::OnLayout || key == LoomKey::Collapsable ||
        key == LoomKey::CollapsableChildren || key == LoomKey::Direction ||
        key == LoomKey::BoxSizing ||
        ((flags & kLoomKeyYogaStyle) != 0 && (flags & kLoomKeyBorderWidth) == 0 &&
         key != LoomKey::Border) ||
        (flags & kLoomKeyPaintWithoutView) != 0) {
      continue;
    }
    // A key neither `FormsView` nor `FormsStackingContext` reads decides nothing, whatever its value.
    if ((flags & (kLoomKeyViewTerm | kLoomKeyBorderWidth)) == 0 && key != LoomKey::Border) {
      continue;
    }
    // A key that can form a view or a stacking context: Fabric's rule, value by value
    // (`pointerEvents: "auto"`, `accessible: false`, `importantForAccessibility: "auto"` and the
    // other defaults keep no view). The common keys are read directly; the terms are an OR, so
    // one that forms a view decides at once, and only an unknown key needs the full parse.
    switch (directViewTerm(key, entry.value, props)) {
      case ViewTerm::Forms:
        return false;
      case ViewTerm::None:
        break;
      case ViewTerm::Unknown:
        needsParse = true;
        break;
    }
  }
  return needsParse ? !formsView(parseViewProps(props)) : true;
}

/**
 * ViewShadowNode::initialize's FormsStackingContext, term for term, over the
 * same parsed ViewProps. Keep the two in step when upstream adds a term.
 */
bool formsStackingContext(const ViewProps& viewProps) {
  return !viewProps.collapsable ||
      viewProps.pointerEvents == PointerEventsMode::BoxOnly ||
      viewProps.pointerEvents == PointerEventsMode::None ||
      !viewProps.nativeId.empty() || viewProps.accessible ||
      viewProps.opacity != 1.0 || viewProps.transform != Transform{} ||
      (viewProps.zIndex.has_value() &&
       viewProps.yogaStyle.positionType() != yoga::PositionType::Static) ||
      viewProps.yogaStyle.display() == yoga::Display::None ||
      viewProps.getClipsContentToBounds() || viewProps.events.bits.any() ||
      isColorMeaningful(viewProps.shadowColor) ||
      viewProps.accessibilityElementsHidden ||
      viewProps.accessibilityViewIsModal ||
      viewProps.importantForAccessibility != ImportantForAccessibility::Auto ||
      viewProps.removeClippedSubviews || viewProps.cursor != Cursor::Auto ||
      !viewProps.filter.empty() ||
      viewProps.mixBlendMode != BlendMode::Normal ||
      viewProps.isolation == Isolation::Isolate ||
      HostPlatformViewTraitsInitializer::formsStackingContext(viewProps) ||
      !viewProps.accessibilityOrder.empty();
}

/**
 * ViewShadowNode::initialize's FormsView, term for term (0.88): a stacking context, a meaningful
 * background, any border, a testID, a box shadow, a background image, the platform's own answer, or
 * an outline. `collapsableChildren` is not a term here: in Fabric it only changes whether the
 * children form a stacking context (`ChildrenFormStackingContext`), not whether this node is a view.
 */
bool formsView(const ViewProps& viewProps) {
  const auto hasBorder = [&] {
    for (auto edge : yoga::ordinals<yoga::Edge>()) {
      if (viewProps.yogaStyle.border(edge).isDefined()) {
        return true;
      }
    }
    return false;
  };
  return formsStackingContext(viewProps) ||
      isColorMeaningful(viewProps.backgroundColor) || hasBorder() ||
      !viewProps.testId.empty() || !viewProps.boxShadow.empty() ||
      !viewProps.backgroundImage.empty() ||
      HostPlatformViewTraitsInitializer::formsView(viewProps) ||
      viewProps.outlineWidth > 0;
}

bool formsStackingContextOfProps(const LoomProps& props) {
  // The platform's own answer may not depend on the props (a desktop host keeps every view's children inside it).
  static const bool always = formsStackingContext(ViewProps{});
  if (always) {
    return true;
  }
  bool needsParse = false;
  for (const auto& entry : props) {
    const auto flags = LoomPropKeys::flagsOf(entry.key);
    if ((flags & kLoomKeyKeepsView) != 0 && !entry.value.isNull()) {
      // What a library draws or bends through the view includes the view's children.
      return true;
    }
    if ((flags & kLoomKeyViewTerm) == 0) {
      continue;
    }
    switch (stackingTerm(entry.key, entry.value, props)) {
      case ViewTerm::Forms:
        return true;
      case ViewTerm::Unknown:
        needsParse = true;
        break;
      case ViewTerm::None:
        break;
    }
  }
  // A value this does not understand: Fabric's own parse answers, so the result is always Fabric's.
  return needsParse && formsStackingContext(parseViewProps(props));
}

} // namespace loom_detail

/**
 * The animation fast lane's key table (design §3.2). It decides per key, not
 * per patch: `{transform, width}` splits into a paint key and a layout key.
 *
 * Nothing listed as paint is read by Yoga, so folding such a key into the
 * merged props without a style rebuild is exact — in Fabric, too, a transform
 * never triggers layout. The one derived value that depends on it, the mount
 * diff's overflow inset, is recomputed on the next real commit.
 *
 * The rules are evaluated once per key, into its flags (`LoomPropKeys`).
 */
AnimatedPropClass classifyAnimatedPropKey(LoomPropKey key) {
  const auto flags = LoomPropKeys::flagsOf(key);
  if ((flags & kLoomKeyAnimPaint) != 0) {
    return AnimatedPropClass::Paint;
  }
  if ((flags & kLoomKeyAnimText) != 0) {
    return AnimatedPropClass::Text;
  }
  // `borderWidth*` is layout because it changes the box. `zIndex` also takes the layout path because
  // child reordering requires a mounting diff. Anything not recognised is layout.
  return AnimatedPropClass::Layout;
}

AnimatedPropClass classifyAnimatedPropKey(const std::string& key) {
  return classifyAnimatedPropKey(LoomPropKeys::idOf(key));
}

ClassifiedAnimatedProps classifyAnimatedProps(const LoomProps& props) {
  ClassifiedAnimatedProps classified;
  // Props are hoisted, so the classes are decided on the same keys the host sees. A payload of one
  // class (the common case) is shared whole, not copied.
  bool allPaint = true;
  bool anyPaint = false;
  for (const auto& entry : props) {
    const auto cls = classifyAnimatedPropKey(entry.key);
    if (cls == AnimatedPropClass::Text) {
      classified.text = true;
    }
    if (cls == AnimatedPropClass::Paint) {
      anyPaint = true;
    } else {
      allPaint = false;
    }
  }
  if (allPaint) {
    classified.paint = props;
    return classified;
  }
  if (!anyPaint) {
    classified.layout = props;
    return classified;
  }
  for (const auto& entry : props) {
    // A text payload is routed through the normal commit path whole by the caller, so the split
    // itself does not have to be exact there.
    if (classifyAnimatedPropKey(entry.key) == AnimatedPropClass::Paint) {
      classified.paint.append(entry.key, entry.value);
    } else {
      classified.layout.append(entry.key, entry.value);
    }
  }
  return classified;
}

void LoomRenderer::mergeProps(Node& node, const LoomProps& patch) {
  if (patch.empty()) {
    return;
  }
  if ((node.query != nullptr || loomQueryKeysUsed()) && !queryWrite_ && !nativeWrite_ &&
      mergeQueryProps(node, patch)) {
    return;
  }
  mergePropsNow(node, patch);
}

namespace {
/**
 * The ARGB value of a `PlatformColor` object (`resource_paths`, then its `fallback` as a CSS colour), or nothing when the
 * object is not one, as the signed number JavaScript sends for a colour on Android. A colour no path and no fallback gives
 * is transparent.
 */
std::optional<int64_t> platformColorValue(
    Tag tag,
    const LoomObject& object,
    SurfaceId surfaceId,
    const LoomFunction<std::optional<int32_t>(SurfaceId, const std::vector<std::string>&)>& resolve) {
  const auto* paths = object.get("resource_paths");
  if (paths == nullptr || !paths->isArray()) {
    return std::nullopt;
  }
  std::vector<std::string> names;
  for (const auto& item : paths->array()->items) {
    if (item.isString()) {
      names.push_back(item.getString());
    }
  }
  if (!names.empty()) {
    if (const auto color = resolve(surfaceId, names)) {
      return static_cast<int64_t>(*color);
    }
  }
  if (const auto* fallback = object.get("fallback"); fallback != nullptr && fallback->isString()) {
    const auto parsed = parseCSSProperty<CSSColor>(fallback->getString());
    if (std::holds_alternative<CSSColor>(parsed)) {
      const auto& css = std::get<CSSColor>(parsed);
      return static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(hostPlatformColorFromRGBA(css.r, css.g, css.b, css.a))));
    }
  }
  if (!names.empty()) {
    std::string joined;
    for (const auto& name : names) {
      joined += (joined.empty() ? "" : ", ") + name;
    }
    loom_diagnostics::reportViewProblem(
        tag,
        "None of the paths in the `resource_paths` array resolved to a color resource (" + joined +
            "). Fabric throws here; Loom draws it transparent.",
        true);
  }
  return 0;
}
} // namespace

namespace {
using PlatformColorResolver = LoomFunction<std::optional<int32_t>(SurfaceId, const std::vector<std::string>&)>;

/** `value` with every platform colour object inside it (a shadow's colour, a gradient stop's) replaced; empty when it has none. */
std::optional<LoomValue> withResolvedColors(Tag tag, const LoomValue& value, SurfaceId surfaceId, const PlatformColorResolver& resolve) {
  if (const auto* array = value.array()) {
    std::optional<LoomValue> result;
    for (size_t index = 0; index < array->items.size(); ++index) {
      if (auto inner = withResolvedColors(tag, array->items[index], surfaceId, resolve)) {
        if (!result) {
          auto* copy = new LoomArray();
          copy->items = array->items;
          result = LoomValue::adopt(copy);
        }
        const_cast<LoomArray*>(result->array())->items[index] = std::move(*inner);
      }
    }
    return result;
  }
  if (const auto* object = value.object()) {
    if (const auto color = platformColorValue(tag, *object, surfaceId, resolve)) {
      return LoomValue(*color);
    }
    std::optional<LoomValue> result;
    for (size_t index = 0; index < object->items.size(); ++index) {
      if (auto inner = withResolvedColors(tag, object->items[index].second, surfaceId, resolve)) {
        if (!result) {
          auto* copy = new LoomObject();
          copy->items = object->items;
          result = LoomValue::adopt(copy);
        }
        const_cast<LoomObject*>(result->object())->items[index].second = std::move(*inner);
      }
    }
    return result;
  }
  return std::nullopt;
}

/** Whether Fabric's parser reads `value` of the structured prop `key` as nothing: the prop then resets, as it does in Fabric. */
bool parsesToNothing(LoomPropKey key, const LoomValue& value) {
  static const ContextContainer contextContainer;
  const PropsParserContext context{-1, contextContainer};
  const RawValue raw(value.toDynamic());
  try {
    if (key == LoomKey::BoxShadow) {
      std::vector<BoxShadow> parsed;
      fromRawValue(context, raw, parsed);
      return parsed.empty();
    }
    if (key == LoomKey::Filter) {
      std::vector<FilterFunction> parsed;
      fromRawValue(context, raw, parsed);
      return parsed.empty();
    }
    std::vector<BackgroundImage> parsed;
    fromRawValue(context, raw, parsed);
    return parsed.empty();
  } catch (const std::exception&) {
    return true;
  }
}

/** Whether `entry` holds something the boundary rewrites: a platform colour, or a value of a type Fabric cannot parse. */
bool needsNormalizing(const LoomPropEntry& entry, bool resolvesColors) {
  const auto& value = entry.value;
  if (value.isNull()) {
    return false;
  }
  if (LoomPropKeys::has(entry.key, kLoomKeyNumber)) {
    return !value.isNumber();
  }
  if (LoomPropKeys::has(entry.key, kLoomKeyBool)) {
    return !value.isBool();
  }
  if (LoomPropKeys::has(entry.key, kLoomKeyNestedColors)) {
    return true;
  }
  return resolvesColors && value.isObject() && LoomPropKeys::has(entry.key, kLoomKeyColor);
}
} // namespace

std::optional<LoomProps> LoomRenderer::resolvedPlatformColors(Tag tag, const LoomProps& props) const {
  const bool resolvesColors = static_cast<bool>(operations_.resolvePlatformColor);
  bool any = false;
  for (const auto& entry : props) {
    if (needsNormalizing(entry, resolvesColors)) {
      any = true;
      break;
    }
  }
  if (!any) {
    return std::nullopt;
  }
  LoomProps resolved;
  for (const auto& entry : props) {
    if (!needsNormalizing(entry, resolvesColors)) {
      resolved.set(entry.key, entry.value);
    } else if (LoomPropKeys::has(entry.key, kLoomKeyNumber) || LoomPropKeys::has(entry.key, kLoomKeyBool)) {
      resolved.set(entry.key, LoomValue()); // a value Fabric cannot parse resets the prop
    } else if (LoomPropKeys::has(entry.key, kLoomKeyNestedColors)) {
      auto inner = operations_.resolvePlatformColor
          ? withResolvedColors(tag, entry.value, surfaceId_, operations_.resolvePlatformColor)
          : std::nullopt;
      const LoomValue& structured = inner ? *inner : entry.value;
      const bool emptyList = structured.isArray() && structured.array()->items.empty();
      resolved.set(entry.key, emptyList || !parsesToNothing(entry.key, structured) ? structured : LoomValue());
    } else if (const auto color = platformColorValue(tag, *entry.value.object(), surfaceId_, operations_.resolvePlatformColor)) {
      resolved.set(entry.key, LoomValue(*color));
    } else {
      resolved.set(entry.key, entry.value);
    }
  }
  return resolved;
}

void LoomRenderer::mergePropsNow(Node& node, const LoomProps& incoming) {
  if (incoming.empty()) {
    return;
  }
  // Normalized once: a structured prop stays structured after it, so merging the result again would never end.
  const auto resolved = resolvedPlatformColors(node.tag, incoming);
  const LoomProps& patch = resolved ? *resolved : incoming;
  // The delta is a second copy of every changed key; only
  // components that ship diffs ever read it.
  LoomProps* delta = node.collectPropsDelta ? &propsDeltas_[node.tag] : nullptr;
  bool keepRoleFlags = node.roleFlagsValid && !node.roleIsLayoutOnlyView;
  for (const auto& entry : patch) {
    const auto key = entry.key;
    const auto& value = entry.value;
    // A colour that arrives unprocessed (a string) has not been read for transparency here.
    if (keepRoleFlags &&
        (!LoomPropKeys::has(key, kLoomKeyPaintLane) || patchValueMayDropView(key, value) ||
         (value.isString() &&
          (key == LoomKey::BackgroundColor || key == LoomKey::ShadowColor)))) {
      keepRoleFlags = false;
    }
    if (key == LoomKey::Style) {
      // Only the `style: null` reset marker survives hoisting.
      if (value.isNull()) {
        // Copies props still shared with the version that created the node.
        LoomProps cleared = node.props;
        cleared.resetYogaStyleKeys();
        mergedLayoutShape_ = true;
        node.props = std::move(cleared);
        node.enums.assign(node.props);
        if (delta != nullptr) {
          for (const auto& existing : node.props) {
            if (isYogaStyleKey(existing.key)) {
              delta->set(existing.key, nullptr);
            }
          }
        }
      }
      ++node.propsGeneration;
      continue;
    }
    // A null value resets the prop to its default: the key leaves the props below, and the host's next update
    // carries it as a null (`resetKeys`), because a prop that is merely absent would never reach the host.
    if (nativeWrite_) {
      // First non-React write of this key: remember what React had (null: it never set it).
      auto& baseline = node.ensureCold().reactBaseline;
      if (baseline.get(key) == nullptr) {
        const auto* existing = node.props.get(key);
        baseline.set(key, existing == nullptr ? LoomValue() : *existing);
      }
    } else if (node.cold != nullptr && !node.cold->reactBaseline.empty()) {
      node.cold->reactBaseline.erase(key); // React owns the key again
    }
    if (delta != nullptr) {
      delta->set(key, value);
    }
    // Yoga reads its enum inputs (flexDirection, justifyContent, position, ...) from the props only when the style
    // is dirty, and `refreshStyle` compares lengths alone: a change to one of them has to mark it here.
    if (LoomPropKeys::has(key, kLoomKeyLayoutShape)) {
      node.styleDirty = true;
      mergedLayoutShape_ = true;
    }
    ++node.propsGeneration;
  }
  // One merged walk for the whole patch (copies props still shared with the version that created
  // the node). The style marker is not a prop.
  if (patch.get(LoomKey::Style) == nullptr) {
    node.props.merge(patch);
  } else {
    for (const auto& entry : patch) {
      if (entry.key != LoomKey::Style) {
        node.props.set(entry.key, entry.value);
      }
    }
  }
  // A reset is not kept as a null in the props: no reader sees a prop that is reset as set. The host's next update
  // carries it as a null (`emitUpdateProps`).
  for (const auto& entry : patch) {
    if (entry.key != LoomKey::Style && entry.value.isNull()) {
      node.props.erase(entry.key);
      node.ensureCold().resetKeys.push_back(entry.key);
    }
  }
  for (const auto& entry : patch) {
    node.enums.apply(entry.key, entry.value);
  }
  node.propsDirty = true;
  // The role flags stay valid when every merged key is a paint key that cannot change the answer:
  // a view (not layout-only) stays one when a paint value is set to something that does not reset
  // it (`paintPatchMayFlatten`'s rule). Anything else, including a style merge, recomputes them.
  // The stacking role reads the paint keys themselves, so it always goes stale.
  // `PaintPatchCannotLeaveLayoutOnlyNodeUnmaterialized` proves the invalidation that remains.
  if (!keepRoleFlags) {
    node.roleFlagsValid = false;
  }
  node.roleStackingValid = false;
  markNeedsPrepare(node);
}


/**
 * Rebuilds the Yoga style from the node's merged props.
 *
 * Always derived from the full prop set, never from a diff, so a key that a
 * previous patch happened to set cannot linger in the Yoga node.
 */
/**
 * Style math (`'50vw'`, `'max(env(safe-area-inset-bottom), 12)'`, `'clamp(200, 50%, 600)'`) for `key` into `next`.
 * Returns what it reads. A percent with bounds maps to Yoga's own min/max keys, so only width and height take one.
 */
uint8_t LoomRenderer::resolveMath(
    const Node& node,
    LoomStyleKey key,
    const char* name,
    const std::string& text,
    LayoutStyle& next) {
  const auto parsed = loom_style_math::parse(text);
  std::string error = parsed->error;
  const bool width = key == LoomStyleKey::Width;
  const bool height = key == LoomStyleKey::Height;
  if (error.empty() && parsed->percent && (parsed->lower != nullptr || parsed->upper != nullptr) && !width && !height) {
    error = std::string("Loom: ") + name + ": '" + text +
        "' bounds a percentage, which only width and height can (as their min and max). Use a plain percentage, or "
        "set min" + name + " / max" + name + " separately.";
  }
  if (!error.empty()) {
    loom_diagnostics::reportViewProblem(node.tag, error, true);
    return 0;
  }
  const double viewportWidth = maxWidth_ > 0 ? maxWidth_ : minWidth_;
  const double viewportHeight = maxHeight_ > 0 ? maxHeight_ : minHeight_;
  const auto set = [&next](LoomStyleKey slot, float value, StyleValue::Unit unit) {
    StyleValue styleValue;
    styleValue.value = value;
    styleValue.unit = unit;
    next.values[size_t(slot)] = styleValue;
    next.autoFlags[size_t(slot)] = false;
  };
  if (parsed->percent) {
    set(key, parsed->percentValue, StyleValue::Unit::Percent);
    // Set before any explicit min/max of the style: those come later in key order and win.
    if (parsed->lower != nullptr) {
      set(width ? LoomStyleKey::MinWidth : LoomStyleKey::MinHeight,
          static_cast<float>(loom_style_math::resolve(*parsed->lower, viewportWidth, viewportHeight)),
          StyleValue::Unit::Point);
    }
    if (parsed->upper != nullptr) {
      set(width ? LoomStyleKey::MaxWidth : LoomStyleKey::MaxHeight,
          static_cast<float>(loom_style_math::resolve(*parsed->upper, viewportWidth, viewportHeight)),
          StyleValue::Unit::Point);
    }
  } else {
    set(key,
        static_cast<float>(loom_style_math::resolve(*parsed->expression, viewportWidth, viewportHeight)),
        StyleValue::Unit::Point);
  }
  return parsed->dependencies;
}

bool LoomRenderer::restyleEnv(uint8_t changed) {
  bool any = false;
  for (const Tag tag : envNodes_) {
    auto* node = find(tag);
    if (node == nullptr || (node->envDependencies & changed) == 0) {
      continue;
    }
    refreshStyle(*node);
    if (node->styleDirty) {
      markNeedsPrepare(*node);
      any = true;
    }
  }
  return any;
}

void LoomRenderer::refreshEnv(uint8_t changed) {
  if (!envNodes_.empty() && restyleEnv(changed)) {
    commit();
  }
}

void LoomRenderer::applySourceLayout(const std::vector<std::pair<Tag, LoomProps>>& patches) {
  bool patched = false;
  for (const auto& [tag, patch] : patches) {
    if (auto* node = find(tag); node != nullptr) {
      patchProps(*node, patch);
      patched = true;
    }
  }
  if (patched) {
    commit();
  }
}

std::shared_ptr<const LoomRenderer::LayoutStyle> LoomRenderer::sharedStyle(LayoutStyle&& style) {
  for (const auto& recent : recentStyles_) {
    if (recent != nullptr && *recent == style) {
      return recent;
    }
  }
  auto& slot = recentStyles_[nextRecentStyle_++ % recentStyles_.size()];
  slot = std::make_shared<const LayoutStyle>(std::move(style));
  return slot;
}

void LoomRenderer::refreshStyle(Node& node) {
  static_assert(
      size_t(LoomStyleKey::Count) == 50,
      "Style key table and enum are out of sync");
  static_assert(
      kStyleProps.size() == 67,
      "Style prop table and LoomStyleKey are out of sync");

  LayoutStyle next;
  uint8_t envDependencies = 0;
  // Props are sorted by key, and the Yoga keys are one contiguous id range in `kStyleProps` order,
  // so an alias still comes after its base prop and wins.
  for (const auto& prop : node.props) {
    if (!isYogaStyleKey(prop.key)) {
      if (prop.key > LoomKey::InsetBlockEnd) {
        break;
      }
      continue;
    }
    const auto& entry = kStyleProps[prop.key - LoomKey::Width];
    const auto parsed = parseLength(prop.value);
    if (!parsed.ok) {
      if (prop.value.isString() && loom_style_math::looksLikeMath(prop.value.getString())) {
        envDependencies |= resolveMath(node, entry.key, entry.name, prop.value.getString(), next);
      }
      continue;
    }
    StyleValue styleValue;
    styleValue.value = parsed.value;
    styleValue.unit =
        parsed.percent ? StyleValue::Unit::Percent : StyleValue::Unit::Point;
    next.values[size_t(entry.key)] = styleValue;
    next.autoFlags[size_t(entry.key)] = parsed.isAuto;
  }
  if (node.cold != nullptr && node.cold->measured.has_value()) {
    // The host measured these axes: they replace the style's, whatever React sends.
    const auto measure = [&next](LoomStyleKey key, const std::optional<float>& value) {
      if (!value.has_value()) {
        return;
      }
      StyleValue styleValue;
      styleValue.value = *value;
      styleValue.unit = StyleValue::Unit::Point;
      next.values[size_t(key)] = styleValue;
      next.autoFlags[size_t(key)] = false;
    };
    measure(LoomStyleKey::Width, node.cold->measured->width);
    measure(LoomStyleKey::Height, node.cold->measured->height);
    measure(LoomStyleKey::MinWidth, node.cold->measured->minWidth);
  }
  if (envDependencies != node.envDependencies) {
    node.envDependencies = envDependencies;
    if (envDependencies != 0) {
      envNodes_.insert(node.tag);
    } else {
      envNodes_.erase(node.tag);
    }
  }
  if (envDependencies != 0) {
    node.shape.reset(); // a shape's cached Yoga style holds values resolved for another viewport or env
  }
  if (*node.style != next) {
    node.style = next == *emptyLayoutStyle() ? emptyLayoutStyle() : sharedStyle(std::move(next));
    node.styleDirty = true;
  }
  auto nextDirection = YGDirectionInherit;
  if (node.enums.direction == loom_enum::Direction_Ltr) {
    nextDirection = YGDirectionLTR;
  } else if (node.enums.direction == loom_enum::Direction_Rtl) {
    nextDirection = YGDirectionRTL;
  }
  if (node.direction != nextDirection) {
    node.direction = nextDirection;
    node.styleDirty = true;
  }
  auto nextBoxSizing = YGBoxSizingBorderBox;
  if (node.enums.boxSizing == loom_enum::BoxSizing_ContentBox) {
    nextBoxSizing = YGBoxSizingContentBox;
  }
  if (node.boxSizing != nextBoxSizing) {
    node.boxSizing = nextBoxSizing;
    node.styleDirty = true;
  }
  // Yoga takes `display` from the node's style, which is only copied over when it is dirty:
  // a toggle (a tab view showing one scene and hiding the others) has to mark it, as every
  // other style change above does, or the layout never changes.
  const bool styleNone = node.enums.display == loom_enum::Display_None;
  const bool nextDisplayNone = node.offscreenHidden || styleNone;
  const bool nextDisplayContents = node.enums.display == loom_enum::Display_Contents && givesUpItsBox(node);
  if (node.displayContents != nextDisplayContents) {
    node.displayContents = nextDisplayContents;
    node.styleDirty = true;
  }
  const bool nextStyleNone = styleNone;
  const bool becameHiddenByStyle = nextStyleNone && !node.styleDisplayNone;
  node.styleDisplayNone = nextStyleNone;
  anyStyleHidden_ = anyStyleHidden_ || nextStyleNone;
  if (node.displayNone != nextDisplayNone) {
    node.displayNone = nextDisplayNone;
    node.styleDirty = true;
    // A flattened node's children carry its visibility in their own layout (see `emitLayout`),
    // so they are re-reported even where their frames did not change.
    node.hoistFlipped = true;
    if (!nextDisplayNone) {
      revealDeferred(node);
    }
  }
  if (becameHiddenByStyle && unmountsHidden()) {
    // The views go in the next commit, if the node is still hidden by then (a hide undone in the same batch is no change).
    markNeedsPrepare(node);
  }
}

namespace {

/** A scalar's hash for the layout shape cache (only scalars take part in a shape). */
uint64_t scalarHash(const LoomValue& value) {
  switch (value.type()) {
    case LoomValue::Type::String:
      return std::hash<std::string>{}(value.getString());
    case LoomValue::Type::Null:
      return 0x51ed270b27;
    default: {
      // Ints and doubles that are equal must hash alike (they compare equal).
      const double number = value.asDouble();
      uint64_t bits = 0;
      std::memcpy(&bits, &number, sizeof(bits));
      return bits + (value.isBool() ? 0x9e37 : 0);
    }
  }
}

constexpr size_t kLayoutShapeCacheLimit = 256;

} // namespace

/**
 * [LoomPerf item 2] `refreshStyle` for a freshly created node. Rows are
 * near-identical, so the parse is looked up by a structural hash of the
 * layout-relevant props and verified entry by entry on a hit; a node whose
 * props cannot be summarised cheaply falls back to the plain path.
 */
void LoomRenderer::refreshStyleCached(Node& node) {
  if (node.hostOwned || (node.cold != nullptr && node.cold->measured.has_value())) {
    // A measured size makes the style node-specific, so it cannot share a layout shape.
    node.shape.reset();
    refreshStyle(node);
    return;
  }
  auto& picked = scratchPicked_;
  picked.clear();
  bool hasOtherKeys = false;
  uint64_t entriesHash = 0;
  for (const auto& item : node.props) {
    if (!LoomPropKeys::has(item.key, kLoomKeyLayoutShape)) {
      hasOtherKeys = true;
      continue;
    }
    const auto& value = item.value;
    if (value.isObject() || value.isArray() || value.isTransform()) {
      refreshStyle(node);
      return;
    }
    picked.push_back(&item);
    entriesHash = entriesHash * 0x9E3779B97F4A7C15ull +
        (static_cast<uint64_t>(item.key) * 0xC2B2AE3D27D4EB4Full ^ scalarHash(value));
  }
  const uint64_t hash = entriesHash * 31 +
      std::hash<std::string>{}(node.componentName) + (hasOtherKeys ? 7 : 0) +
      picked.size();

  // Both lists are in key order, so a match is a pairwise compare.
  const auto matches = [&](const LayoutShape& shape) {
    if (shape.hasOtherKeys != hasOtherKeys ||
        shape.entries.size() != picked.size() ||
        shape.componentName != node.componentName) {
      return false;
    }
    for (size_t i = 0; i < picked.size(); ++i) {
      const auto& cached = shape.entries[i];
      if (cached.key != picked[i]->key || cached.value.type() != picked[i]->value.type() ||
          !(cached.value == picked[i]->value)) {
        return false;
      }
    }
    return true;
  };

  auto cached = shapeCache_.find(hash);
  if (cached != shapeCache_.end() && matches(*cached->second)) {
    const auto& shape = *cached->second;
    node.style = shape.style;
    node.direction = shape.direction;
    node.boxSizing = shape.boxSizing;
    node.displayNone = shape.displayNone || node.offscreenHidden;
    node.styleDisplayNone = shape.displayNone;
    anyStyleHidden_ = anyStyleHidden_ || shape.displayNone;
    node.displayContents = shape.displayContents;
    node.styleDirty = true;
    node.shape = cached->second;
    node.shapeGeneration = node.propsGeneration;
    return;
  }

  refreshStyle(node);
  auto shape = std::make_shared<LayoutShape>();
  shape->entries.reserve(picked.size());
  for (const auto* entry : picked) {
    shape->entries.push_back(*entry);
  }
  shape->componentName = node.componentName;
  shape->hasOtherKeys = hasOtherKeys;
  shape->style = node.style;
  shape->direction = node.direction;
  shape->boxSizing = node.boxSizing;
  shape->displayNone = node.enums.display == loom_enum::Display_None;
  shape->displayContents = node.displayContents;
  shape->layoutOnly = isLayoutOnlyView(
      node.componentRoles.has(LoomComponentTable::Box), node.props);
  shape->zIndex = orderIndexOf(node.props, node.enums);
  if (const auto* overflow = node.props.get(LoomKey::Overflow);
      overflow != nullptr && overflow->isString()) {
    const auto& value = overflow->getString();
    shape->clipsOverflow = value == "hidden" || value == "scroll";
  }
  if (cached == shapeCache_.end()) {
    // The oldest shape makes room.
    if (shapeOrder_.size() < kLayoutShapeCacheLimit) {
      shapeOrder_.push_back(hash);
    } else {
      auto& oldest = shapeOrder_[nextEvictedShape_++ % kLayoutShapeCacheLimit];
      shapeCache_.erase(oldest);
      oldest = hash;
    }
    shapeCache_.emplace(hash, shape);
  }
  node.shape = std::move(shape);
  node.shapeGeneration = node.propsGeneration;
}

void LoomRenderer::applyYogaProps(Node& node) {
  const auto yogaNode = node.yogaNode;
  if (yogaNode == nullptr) {
    return;
  }
  const auto& style = *node.style;

  const auto at = [&style](LoomStyleKey key) {
    const auto index = size_t(key);
    return std::pair<const StyleValue*, bool>{
        style.values[index].has_value() ? &*style.values[index] : nullptr,
        style.autoFlags[index]};
  };

  /** Writes a length, or resets the slot when this revision does not set it. */
  const auto setLength = [](YGNodeRef yogaNode,
                            const StyleValue* value,
                            bool isAuto,
                            void (*setPoint)(YGNodeRef, float),
                            void (*setPercent)(YGNodeRef, float),
                            void (*setAuto)(YGNodeRef)) {
    if (value == nullptr) {
      setPoint(yogaNode, YGUndefined);
    } else if (isAuto && setAuto != nullptr) {
      setAuto(yogaNode);
    } else if (value->unit == StyleValue::Unit::Percent) {
      setPercent(yogaNode, value->value);
    } else {
      setPoint(yogaNode, value->value);
    }
  };

  const bool sticky = node.enums.position == loom_enum::Position_Sticky;
  const auto setEdge = [&](LoomStyleKey key, YGEdge edge, int kind) {
    const auto [value, isAuto] = at(key);
    const auto percent =
        value != nullptr && value->unit == StyleValue::Unit::Percent;
    switch (kind) {
      case 0:
        if (value == nullptr) {
          YGNodeStyleSetMargin(yogaNode, edge, YGUndefined);
        } else if (isAuto) {
          YGNodeStyleSetMarginAuto(yogaNode, edge);
        } else if (percent) {
          YGNodeStyleSetMarginPercent(yogaNode, edge, value->value);
        } else {
          YGNodeStyleSetMargin(yogaNode, edge, value->value);
        }
        break;
      case 1:
        if (value == nullptr) {
          YGNodeStyleSetPadding(yogaNode, edge, YGUndefined);
        } else if (percent) {
          YGNodeStyleSetPaddingPercent(yogaNode, edge, value->value);
        } else {
          YGNodeStyleSetPadding(yogaNode, edge, value->value);
        }
        break;
      case 2:
        // Yoga has no percent borders.
        YGNodeStyleSetBorder(
            yogaNode, edge, value == nullptr ? YGUndefined : value->value);
        break;
      default:
        if (value == nullptr || sticky) {
          // A sticky view's insets are where it pins while scrolling (LoomSources), not a layout offset.
          YGNodeStyleSetPosition(yogaNode, edge, YGUndefined);
        } else if (isAuto) {
          YGNodeStyleSetPositionAuto(yogaNode, edge);
        } else if (percent) {
          YGNodeStyleSetPositionPercent(yogaNode, edge, value->value);
        } else {
          YGNodeStyleSetPosition(yogaNode, edge, value->value);
        }
        break;
    }
  };

  {
    const auto [value, isAuto] = at(LoomStyleKey::Width);
    setLength(
        yogaNode,
        value,
        isAuto,
        YGNodeStyleSetWidth,
        YGNodeStyleSetWidthPercent,
        YGNodeStyleSetWidthAuto);
  }
  {
    const auto [value, isAuto] = at(LoomStyleKey::Height);
    setLength(
        yogaNode,
        value,
        isAuto,
        YGNodeStyleSetHeight,
        YGNodeStyleSetHeightPercent,
        YGNodeStyleSetHeightAuto);
  }
  {
    const auto [value, isAuto] = at(LoomStyleKey::MinWidth);
    (void)isAuto;
    setLength(
        yogaNode,
        value,
        false,
        YGNodeStyleSetMinWidth,
        YGNodeStyleSetMinWidthPercent,
        nullptr);
  }
  {
    const auto [value, isAuto] = at(LoomStyleKey::MinHeight);
    (void)isAuto;
    setLength(
        yogaNode,
        value,
        false,
        YGNodeStyleSetMinHeight,
        YGNodeStyleSetMinHeightPercent,
        nullptr);
  }
  {
    const auto [value, isAuto] = at(LoomStyleKey::MaxWidth);
    (void)isAuto;
    setLength(
        yogaNode,
        value,
        false,
        YGNodeStyleSetMaxWidth,
        YGNodeStyleSetMaxWidthPercent,
        nullptr);
  }
  {
    const auto [value, isAuto] = at(LoomStyleKey::MaxHeight);
    (void)isAuto;
    setLength(
        yogaNode,
        value,
        false,
        YGNodeStyleSetMaxHeight,
        YGNodeStyleSetMaxHeightPercent,
        nullptr);
  }
  // Keep `flex` as Yoga's shorthand. With the Fabric-compatible config Yoga
  // resolves positive flex to grow/zero-basis and negative flex to shrink.
  // Explicit longhands retain Yoga's normal precedence over the shorthand.
  if (auto flex = numberProp(node.props, LoomKey::Flex); flex.has_value()) {
    YGNodeStyleSetFlex(yogaNode, *flex);
  } else {
    YGNodeStyleSetFlex(yogaNode, YGUndefined);
  }

  if (node.props.get(LoomKey::FlexBasis) != nullptr) {
    const auto [value, isAuto] = at(LoomStyleKey::FlexBasis);
    setLength(
        yogaNode,
        value,
        isAuto,
        YGNodeStyleSetFlexBasis,
        YGNodeStyleSetFlexBasisPercent,
        YGNodeStyleSetFlexBasisAuto);
  } else {
    YGNodeStyleSetFlexBasis(yogaNode, YGUndefined);
  }

  const auto setNumber = [&](LoomPropKey name,
                             void (*setter)(YGNodeRef, float)) {
    if (auto value = numberProp(node.props, name)) {
      setter(yogaNode, *value);
    } else {
      setter(yogaNode, YGUndefined);
    }
  };
  if (node.props.get(LoomKey::FlexGrow) != nullptr) {
    setNumber(LoomKey::FlexGrow, YGNodeStyleSetFlexGrow);
  } else {
    YGNodeStyleSetFlexGrow(yogaNode, YGUndefined);
  }
  if (node.props.get(LoomKey::FlexShrink) != nullptr) {
    setNumber(LoomKey::FlexShrink, YGNodeStyleSetFlexShrink);
  } else {
    YGNodeStyleSetFlexShrink(yogaNode, YGUndefined);
  }
  // `aspectRatio` also accepts a CSS ratio string ("16/9") under the same
  // feature flag Fabric's `convertAspectRatio` uses, and a degenerate ratio
  // (a zero denominator) is ignored there too, so it is ignored here.
  if (const auto* aspectRatio = node.props.get(LoomKey::AspectRatio);
      aspectRatio != nullptr && aspectRatio->isString() &&
      ReactNativeFeatureFlags::enableNativeCSSParsing()) {
    const auto& text = aspectRatio->getString();
    const auto slash = text.find('/');
    if (slash != std::string::npos) {
      const auto numerator = std::strtof(text.c_str(), nullptr);
      const auto denominator = std::strtof(text.c_str() + slash + 1, nullptr);
      if (denominator != 0.0f && std::isfinite(numerator) &&
          std::isfinite(denominator)) {
        YGNodeStyleSetAspectRatio(yogaNode, numerator / denominator);
      } else {
        YGNodeStyleSetAspectRatio(yogaNode, YGUndefined);
      }
    } else {
      // A bare number written as a string still behaves as a number.
      setNumber(LoomKey::AspectRatio, YGNodeStyleSetAspectRatio);
    }
  } else {
    setNumber(LoomKey::AspectRatio, YGNodeStyleSetAspectRatio);
  }

  // Edges.
  setEdge(LoomStyleKey::MarginAll, YGEdgeAll, 0);
  setEdge(LoomStyleKey::MarginHorizontal, YGEdgeHorizontal, 0);
  setEdge(LoomStyleKey::MarginVertical, YGEdgeVertical, 0);
  setEdge(LoomStyleKey::MarginStart, YGEdgeStart, 0);
  setEdge(LoomStyleKey::MarginEnd, YGEdgeEnd, 0);
  setEdge(LoomStyleKey::MarginTop, YGEdgeTop, 0);
  setEdge(LoomStyleKey::MarginRight, YGEdgeRight, 0);
  setEdge(LoomStyleKey::MarginBottom, YGEdgeBottom, 0);
  setEdge(LoomStyleKey::MarginLeft, YGEdgeLeft, 0);

  setEdge(LoomStyleKey::PaddingAll, YGEdgeAll, 1);
  setEdge(LoomStyleKey::PaddingHorizontal, YGEdgeHorizontal, 1);
  setEdge(LoomStyleKey::PaddingVertical, YGEdgeVertical, 1);
  setEdge(LoomStyleKey::PaddingStart, YGEdgeStart, 1);
  setEdge(LoomStyleKey::PaddingEnd, YGEdgeEnd, 1);
  setEdge(LoomStyleKey::PaddingTop, YGEdgeTop, 1);
  setEdge(LoomStyleKey::PaddingRight, YGEdgeRight, 1);
  setEdge(LoomStyleKey::PaddingBottom, YGEdgeBottom, 1);
  setEdge(LoomStyleKey::PaddingLeft, YGEdgeLeft, 1);
  if (node.roleIsTextInput && operations_.textInputThemePadding) {
    // Fabric's AndroidTextInputComponentDescriptor::adopt: a TextInput's own padding replaces the theme's per edge.
    if (!textInputThemePadding_) {
      textInputThemePadding_ = operations_.textInputThemePadding(surfaceId_);
    }
    if (textInputThemePadding_) {
      const auto has = [&](LoomStyleKey key) { return at(key).first != nullptr; };
      const bool all = has(LoomStyleKey::PaddingAll);
      const bool horizontal = has(LoomStyleKey::PaddingHorizontal);
      const bool vertical = has(LoomStyleKey::PaddingVertical);
      const auto& theme = *textInputThemePadding_;
      if (!all && !horizontal && !has(LoomStyleKey::PaddingStart) && !has(LoomStyleKey::PaddingLeft)) {
        YGNodeStyleSetPadding(yogaNode, YGEdgeStart, theme[0]);
      }
      if (!all && !horizontal && !has(LoomStyleKey::PaddingEnd) && !has(LoomStyleKey::PaddingRight)) {
        YGNodeStyleSetPadding(yogaNode, YGEdgeEnd, theme[1]);
      }
      if (!all && !vertical && !has(LoomStyleKey::PaddingTop)) {
        YGNodeStyleSetPadding(yogaNode, YGEdgeTop, theme[2]);
      }
      if (!all && !vertical && !has(LoomStyleKey::PaddingBottom)) {
        YGNodeStyleSetPadding(yogaNode, YGEdgeBottom, theme[3]);
      }
    }
  }

  setEdge(LoomStyleKey::BorderAll, YGEdgeAll, 2);
  setEdge(LoomStyleKey::BorderHorizontal, YGEdgeHorizontal, 2);
  setEdge(LoomStyleKey::BorderVertical, YGEdgeVertical, 2);
  setEdge(LoomStyleKey::BorderStart, YGEdgeStart, 2);
  setEdge(LoomStyleKey::BorderEnd, YGEdgeEnd, 2);
  setEdge(LoomStyleKey::BorderTop, YGEdgeTop, 2);
  setEdge(LoomStyleKey::BorderRight, YGEdgeRight, 2);
  setEdge(LoomStyleKey::BorderBottom, YGEdgeBottom, 2);
  setEdge(LoomStyleKey::BorderLeft, YGEdgeLeft, 2);

  setEdge(LoomStyleKey::PositionAll, YGEdgeAll, 3);
  setEdge(LoomStyleKey::PositionHorizontal, YGEdgeHorizontal, 3);
  setEdge(LoomStyleKey::PositionVertical, YGEdgeVertical, 3);
  setEdge(LoomStyleKey::PositionStart, YGEdgeStart, 3);
  setEdge(LoomStyleKey::PositionEnd, YGEdgeEnd, 3);
  setEdge(LoomStyleKey::PositionTop, YGEdgeTop, 3);
  setEdge(LoomStyleKey::PositionRight, YGEdgeRight, 3);
  setEdge(LoomStyleKey::PositionBottom, YGEdgeBottom, 3);
  setEdge(LoomStyleKey::PositionLeft, YGEdgeLeft, 3);

  const auto setGap = [&](LoomStyleKey key, YGGutter gutter) {
    const auto [value, isAuto] = at(key);
    (void)isAuto;
    if (value == nullptr) {
      YGNodeStyleSetGap(yogaNode, gutter, YGUndefined);
    } else if (value->unit == StyleValue::Unit::Percent) {
      YGNodeStyleSetGapPercent(yogaNode, gutter, value->value);
    } else {
      YGNodeStyleSetGap(yogaNode, gutter, value->value);
    }
  };
  setGap(LoomStyleKey::GapAll, YGGutterAll);
  setGap(LoomStyleKey::GapRow, YGGutterRow);
  setGap(LoomStyleKey::GapColumn, YGGutterColumn);

  // Enumerated styles. Yoga's C API has no "unset" for these, so an absent prop
  // is written back as React Native's default.
  const auto& enums = node.enums;
  switch (enums.flexDirection) {
    case loom_enum::FlexDirection_Row:
      YGNodeStyleSetFlexDirection(yogaNode, YGFlexDirectionRow);
      break;
    case loom_enum::FlexDirection_RowReverse:
      YGNodeStyleSetFlexDirection(yogaNode, YGFlexDirectionRowReverse);
      break;
    case loom_enum::FlexDirection_ColumnReverse:
      YGNodeStyleSetFlexDirection(yogaNode, YGFlexDirectionColumnReverse);
      break;
    default: // column, absent, or invalid: an explicit reset to RN's default
      YGNodeStyleSetFlexDirection(yogaNode, YGFlexDirectionColumn);
      break;
  }

  YGNodeStyleSetFlexWrap(
      yogaNode,
      enums.flexWrap == loom_enum::FlexWrap_Wrap ? YGWrapWrap
          : enums.flexWrap == loom_enum::FlexWrap_WrapReverse ? YGWrapWrapReverse
                                                              : YGWrapNoWrap);

  YGJustify justify = YGJustifyFlexStart;
  switch (enums.justify) {
    case loom_enum::Justify_Center:
      justify = YGJustifyCenter;
      break;
    case loom_enum::Justify_FlexEnd:
      justify = YGJustifyFlexEnd;
      break;
    case loom_enum::Justify_SpaceBetween:
      justify = YGJustifySpaceBetween;
      break;
    case loom_enum::Justify_SpaceAround:
      justify = YGJustifySpaceAround;
      break;
    case loom_enum::Justify_SpaceEvenly:
      justify = YGJustifySpaceEvenly;
      break;
    default:
      break;
  }
  YGNodeStyleSetJustifyContent(yogaNode, justify);

  // An unknown or `auto` value reads as stretch; an absent one is the prop's own default.
  const auto alignOf = [](uint8_t id) {
    switch (id) {
      case loom_enum::Align_FlexStart:
        return YGAlignFlexStart;
      case loom_enum::Align_Center:
        return YGAlignCenter;
      case loom_enum::Align_FlexEnd:
        return YGAlignFlexEnd;
      case loom_enum::Align_SpaceBetween:
        return YGAlignSpaceBetween;
      case loom_enum::Align_SpaceAround:
        return YGAlignSpaceAround;
      case loom_enum::Align_SpaceEvenly:
        return YGAlignSpaceEvenly;
      case loom_enum::Align_Baseline:
        return YGAlignBaseline;
      default:
        return YGAlignStretch;
    }
  };
  YGNodeStyleSetAlignItems(yogaNode, enums.alignItems == loom_enum::kUnset ? YGAlignStretch : alignOf(enums.alignItems));
  YGNodeStyleSetAlignContent(
      yogaNode, enums.alignContent == loom_enum::kUnset ? YGAlignFlexStart : alignOf(enums.alignContent));
  const bool hasExplicitAlignSelf = enums.alignSelf != loom_enum::kUnset && enums.alignSelf != loom_enum::Align_Auto;
  YGNodeStyleSetAlignSelf(yogaNode, hasExplicitAlignSelf ? alignOf(enums.alignSelf) : YGAlignAuto);
  YGNodeStyleSetBoxSizing(yogaNode, node.boxSizing);

  switch (enums.effectivePosition()) {
    case loom_enum::Position_Absolute:
      YGNodeStyleSetPositionType(yogaNode, YGPositionTypeAbsolute);
      break;
    case loom_enum::Position_Static:
      YGNodeStyleSetPositionType(yogaNode, YGPositionTypeStatic);
      break;
    default:
      YGNodeStyleSetPositionType(yogaNode, YGPositionTypeRelative);
      break;
  }

  YGNodeStyleSetDisplay(yogaNode, yogaDisplay(node));

  YGNodeStyleSetOverflow(
      yogaNode,
      enums.overflow == loom_enum::Overflow_Hidden ? YGOverflowHidden
          : enums.overflow == loom_enum::Overflow_Scroll ? YGOverflowScroll
                                                         : YGOverflowVisible);

  node.styleDirty = false;
}

#pragma mark - Commit

void LoomRenderer::refreshRoleFlags(Node& node) {
  const auto& roles = node.componentRoles;
  node.roleIsText = roles.isText();
  node.roleIsParagraph = roles.isParagraph();
  node.roleIsTextInput = roles.textInput;
  node.roleWantsTextLayout = false;
  if (node.roleIsParagraph) {
    static const auto kOnTextLayout = LoomPropKeys::idOf("onTextLayout");
    const auto* wanted = node.props.get(kOnTextLayout);
    node.roleWantsTextLayout = wanted != nullptr && wanted->isBool() && wanted->asBool();
  }
  node.roleStateKind = roles.stateKind;
  node.roleRequiresIntrinsicMeasurement =
      roles.has(LoomComponentTable::IntrinsicMeasurement);
  node.roleRequiresGenericStateWrapper =
      roles.has(LoomComponentTable::GenericStateWrapper);
  // The expensive one: see the field comment. Computed once per props version
  // rather than once per commit per node.
  const bool useShape = shapeValid(node);
  // The shape is shared by every props map with the same layout keys, so its
  // `layoutOnly` holds only for a map that has no other keys: a background, a
  // nativeID, or one of them reset to null, does not change the shape but does
  // change whether the node keeps a view.
  node.roleIsLayoutOnlyView = useShape && !node.shape->hasOtherKeys
      ? node.shape->layoutOnly
      : isLayoutOnlyView(roles.has(LoomComponentTable::Box), node.props);
  refreshChildrenStackingContext(node);
  // `display: contents` boxes no view of its own: Fabric force-flattens it
  // (ShadowNodeTraits::ForceFlattenView), and a host view for it would be a 0x0 parent that
  // Android routes no touches through. A component whose ShadowNode clears that trait keeps its
  // view, framed around its children as Fabric lays it out (gesture-handler's detector).
  node.roleContentsBox = false;
  node.roleForceFlattened = false;
  node.roleRootNodeKind = false;
  bool compatLeaf = false;
  if (const auto* compat = node.compatNode(); compat != nullptr) {
    // Fabric mounts a component by its own ShadowNode's traits (sliceChildShadowNodeViewPairs),
    // which a hand-written ShadowNode may set from its props.
    const auto traits = compat->shadowNode().getTraits();
    node.roleRootNodeKind = traits.check(ShadowNodeTraits::Trait::RootNodeKind);
    compatLeaf = traits.check(ShadowNodeTraits::Trait::LeafYogaNode);
    node.roleForceFlattened = traits.check(ShadowNodeTraits::Trait::ForceFlattenView);
    if (node.roleForceFlattened || !traits.check(ShadowNodeTraits::Trait::FormsView)) {
      node.roleIsLayoutOnlyView = true;
    } else if (const auto* display = node.props.get(LoomKey::Display);
               display != nullptr && display->isString() && display->getString() == "contents") {
      node.roleContentsBox = true;
    }
  } else {
    if (const auto* display = node.props.get(LoomKey::Display);
        display != nullptr && display->isString() &&
        display->getString() == "contents") {
      if (!node.roleIsLayoutOnlyView && compat_ != nullptr && !node.hostOwned &&
          compat_->keepsViewWithDisplayContents(node.componentName)) {
        node.roleContentsBox = true;
      } else {
        node.roleIsLayoutOnlyView = true;
        node.roleForceFlattened = true;
      }
    }
  }
  refreshCustomLayout(node);
  if (compatLeaf != node.roleCompatLeaf) {
    node.roleCompatLeaf = compatLeaf;
    node.childrenDirty = true;
    if (compatLeaf) {
      compatLeafHosts_.insert(node.tag);
    } else {
      compatLeafHosts_.erase(node.tag);
    }
  }
  const auto previousZIndex = node.roleZIndex;
  node.roleZIndex = useShape ? node.shape->zIndex : orderIndexOf(node.props, node.enums);
  node.rolePositionStatic = node.enums.position == loom_enum::Position_Static;
  // Registered here, not in applyYogaProps: views sharing a shape copy its Yoga template and skip that.
  if (const auto* position = node.props.get(LoomKey::Position); position != nullptr && position->isString() &&
      position->getString() == "sticky") {
    stickyNodes_.insert(node.tag);
    if (node.props.get(LoomKey::ZIndex) == nullptr) {
      node.roleZIndex = 1; // a pinned view stays over the content scrolling under it, as a sticky header does
    }
  } else if (!stickyNodes_.empty() && stickyNodes_.erase(node.tag) != 0) {
    LoomSources::shared().clearSticky(node.tag);
  }
  if (node.roleZIndex != previousZIndex) {
    // The host list this node is mounted in is ordered by it. The parent is
    // that host, or a flattened or hoisting node that dirties its host.
    if (auto* parent = find(node.parent); parent != nullptr) {
      parent->childrenDirty = true;
    }
  }
  node.roleElevated = numberProp(node.props, LoomKey::Elevation).value_or(0) != 0;
  {
    const auto* blend = node.props.get(LoomKey::MixBlendMode);
    node.roleBlends = blend != nullptr && blend->isString() && !blend->getString().empty() &&
        blend->getString() != "normal";
  }
  node.roleStackingValid = false;
  node.roleSendsPropDiffs = node.collectPropsDelta;
  if (useShape) {
    node.roleClipsOverflow = node.shape->clipsOverflow;
  } else if (const auto* overflow = node.props.get(LoomKey::Overflow);
             overflow != nullptr && overflow->isString()) {
    const auto& value = overflow->getString();
    node.roleClipsOverflow = value == "hidden" || value == "scroll";
  } else {
    node.roleClipsOverflow = false;
  }
  node.roleFlagsValid = true;
}

bool LoomRenderer::paintPatchMayFlatten(
    const Node& node,
    const LoomProps& patch) const {
  bool resets = false;
  for (const auto& entry : patch) {
    if (patchValueMayDropView(entry.key, entry.value)) {
      resets = true;
      break;
    }
  }
  // Only a reset can take away what keeps the view; then the merged props
  // decide, so a view kept by anything else stays on the paint-only lane.
  if (!resets) {
    return false;
  }
  LoomProps merged = node.props;
  merged.merge(patch);
  return isLayoutOnlyView(node.componentRoles.has(LoomComponentTable::Box), merged);
}

void LoomRenderer::refreshStackingRoles(Node& node) {
  if (!node.roleFlagsValid) {
    refreshRoleFlags(node);
  }
  if (node.roleStackingValid) {
    return;
  }
  if (node.hostOwned) {
    node.roleFormsStackingContext = true;
  } else if (const auto* compat = node.compatNode(); compat != nullptr) {
    node.roleFormsStackingContext =
        compat->shadowNode().getTraits().check(ShadowNodeTraits::Trait::FormsStackingContext);
  } else {
    node.roleFormsStackingContext = loom_detail::formsStackingContextOfProps(node.props);
  }
  node.roleStackingValid = true;
}

void LoomRenderer::refreshChildrenStackingContext(Node& node) {
  // Fabric's ChildrenFormStackingContext. A component with its own ShadowNode sets it as it likes
  // (Expo's views from `collapsableChildren` being true); a View sets it for `collapsableChildren={false}`,
  // read with one lookup, no ViewProps parse: this runs for every node on every props change.
  bool keeps = false;
  if (const auto* compat = node.compatNode(); compat != nullptr) {
    keeps = compat->shadowNode().getTraits().check(ShadowNodeTraits::Trait::ChildrenFormStackingContext);
  } else if (const auto* collapsableChildren = node.props.get(LoomKey::CollapsableChildren);
             collapsableChildren != nullptr && collapsableChildren->isBool()) {
    keeps = !collapsableChildren->asBool();
  }
  if (keeps != node.roleCollapsableChildrenFalse) {
    node.roleCollapsableChildrenFalse = keeps;
    node.roleCollapsableChildrenFlipped = true;
    node.childrenDirty = true;
    if (auto* parent = find(node.parent); parent != nullptr) {
      parent->childrenDirty = true;
    }
  }
}

bool LoomRenderer::hoistsChildrenUnder(Node& parent, Node& child) {
  if (child.textRoot) {
    // ParagraphShadowNode (Android) forms no stacking context, whatever its props.
    return LoomPlatformTraits::current().paragraphHoistsAttachments;
  }
  if (child.layoutOnlyNode || child.virtualNode ||
      child.hostOwned ||
      (!child.componentRoles.has(LoomComponentTable::Box) && child.compatNode() == nullptr)) {
    return false;
  }
  // sliceChildShadowNodeViewPairs: a child of a ChildrenFormStackingContext
  // parent keeps its children; otherwise they are flattened unless the child
  // forms a stacking context itself. Only the parent's role flags are read, not its stacking role.
  if (!parent.roleFlagsValid) {
    refreshRoleFlags(parent);
  }
  if (parent.roleCollapsableChildrenFalse) {
    return false;
  }
  refreshStackingRoles(child);
  return !child.roleFormsStackingContext;
}

} // namespace facebook::react
#endif // LOOM_RENDERER
