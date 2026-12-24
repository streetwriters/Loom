/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "LoomMarks.h"
#include "LoomRenderer.h"
#include "LoomRendererInternals.h"
#include "../binding/LoomCommitProfile.h"

#include <algorithm>
#include <cmath>
#include <limits>

#if LOOM_RENDERER
namespace facebook::react {
namespace {

using loom::findProp;
using loom::numberProp;
using loom::propsFromValue;
using loom::requireArguments;
using loom::stringProp;


TextAttributes textMeasurementAttributes(TextAttributes attributes) {
  // These affect drawing, not glyph metrics or line breaking. Keep all
  // unlisted attributes in the key so new/custom text behavior is conservative.
  attributes.foregroundColor = SharedColor{};
  attributes.backgroundColor = SharedColor{};
  attributes.opacity = std::numeric_limits<Float>::quiet_NaN();
  attributes.textDecorationColor = SharedColor{};
  attributes.textDecorationLineType.reset();
  attributes.textDecorationStyle.reset();
  attributes.textShadowOffset.reset();
  attributes.textShadowRadius = std::numeric_limits<Float>::quiet_NaN();
  attributes.textShadowColor = SharedColor{};
  return attributes;
}

LoomRenderer::TextMeasurement estimateTextMeasurement(
    const TextAttributes& attributes,
    const AttributedString& attributedString,
    float maxWidth,
    bool widthBounded) {
  const auto text = attributedString.getString();
  const float fontSize =
      std::isnan(attributes.fontSize) || attributes.fontSize <= 0
      ? 14.0f
      : attributes.fontSize;
  const float lineHeight =
      std::isnan(attributes.lineHeight) || attributes.lineHeight <= 0
      ? fontSize * 1.2f
      : attributes.lineHeight;
  // Roboto's average advance for mixed-case Latin text sits near 0.5em.
  const float charWidth = fontSize * 0.55f;

  const float available = widthBounded && maxWidth > 0
      ? maxWidth
      : std::numeric_limits<float>::max();
  float widest = 0;
  float lineWidth = 0;
  float wordWidth = 0;
  int lines = 1;
  for (size_t index = 0; index <= text.size(); ++index) {
    const bool atBreak =
        index == text.size() || text[index] == ' ' || text[index] == '\n';
    if (!atBreak) {
      wordWidth += charWidth;
      continue;
    }
    if (lineWidth > 0 && lineWidth + wordWidth > available) {
      widest = std::max(widest, lineWidth);
      lines += 1;
      lineWidth = wordWidth;
    } else {
      lineWidth += wordWidth;
    }
    wordWidth = 0;
    if (index != text.size() && text[index] == '\n') {
      widest = std::max(widest, lineWidth);
      lines += 1;
      lineWidth = 0;
    } else if (index != text.size()) {
      lineWidth += charWidth;
    }
  }
  widest = std::max(widest, lineWidth);

  LoomRenderer::TextMeasurement measurement;
  measurement.valid = true;
  measurement.width = widthBounded ? std::min(widest, available) : widest;
  measurement.height = lineHeight * static_cast<float>(lines);
  if (!std::isnan(attributes.lineSpacing) && attributes.lineSpacing > 0) {
    measurement.height += attributes.lineSpacing * static_cast<float>(lines - 1);
  }
  return measurement;
}

} // namespace

bool LoomRenderer::sameTextMeasurementContent(
    const AttributedString& left,
    const AttributedString& right) {
  const auto& leftFragments = left.getFragments();
  const auto& rightFragments = right.getFragments();
  if (leftFragments.size() != rightFragments.size()) {
    return false;
  }
  for (size_t index = 0; index < leftFragments.size(); ++index) {
    if (leftFragments[index].string != rightFragments[index].string ||
        leftFragments[index].parentShadowView.tag != rightFragments[index].parentShadowView.tag) {
      return false;
    }
  }
  // Equal attributes, the common case, need no copies without the paint fields.
  const auto sameMetrics = [](const TextAttributes& a, const TextAttributes& b) {
    return a == b || textMeasurementAttributes(a) == textMeasurementAttributes(b);
  };
  if (!sameMetrics(left.getBaseTextAttributes(), right.getBaseTextAttributes())) {
    return false;
  }
  for (size_t index = 0; index < leftFragments.size(); ++index) {
    if (!sameMetrics(leftFragments[index].textAttributes, rightFragments[index].textAttributes)) {
      return false;
    }
  }
  return true;
}

#pragma mark - Text

/**
 * A text root's content is rebuilt from its subtree whenever any node under it
 * changes. Android renders text exclusively from the paragraph state, so this
 * attributed string - not the props - is what decides how the text looks.
 */
void LoomRenderer::markTextDirty(Tag tag) {
  for (Tag current = tag; current != 0;) {
    if (const auto* leaf = findRawText(current); leaf != nullptr) {
      current = leaf->parent;
      continue;
    }
    auto* node = find(current);
    if (node == nullptr) {
      return;
    }
    if (node->textRoot) {
      node->textDirty = true;
      markNeedsPrepare(*node);
      return;
    }
    if (!node->textLike) {
      return;
    }
    current = node->parent;
  }
}

namespace {
constexpr size_t kTextAttributesCacheLimit = 256;
} // namespace

std::shared_ptr<const TextAttributes> LoomRenderer::internTextAttributes(
    const TextAttributes& attributes) {
  const auto hash = std::hash<TextAttributes>{}(attributes);
  const auto [first, last] = textAttributesCache_.equal_range(hash);
  for (auto entry = first; entry != last; ++entry) {
    if (*entry->second == attributes) {
      return entry->second;
    }
  }
  if (textAttributesCache_.size() >= kTextAttributesCacheLimit) {
    textAttributesCache_.clear();
  }
  auto shared = std::make_shared<const TextAttributes>(attributes);
  textAttributesCache_.emplace(hash, shared);
  return shared;
}

std::shared_ptr<const TextAttributes> LoomRenderer::attributesFor(
    Node& node,
    const TextAttributes& inherited) {
  const bool isParagraph = node.textRoot;
  auto& text = node.ensureText();
  auto& cached = text.parsedTextAttributes;
  // The parse depends only on these three, so a match means the previous answer
  // is still exact. That matters because a text root rebuilds its whole subtree
  // and each node in it would otherwise cross the bridge again, even the ones
  // whose props did not change.
  if (cached.valid && cached.propsGeneration == node.propsGeneration &&
      cached.textRoot == isParagraph && *cached.inherited == inherited) {
    return cached.attributes;
  }

  ParagraphAttributes paragraphAttributes;
  auto attributes = operations_.parseTextAttributes
      ? operations_.parseTextAttributes(
            surfaceId_,
            node.componentName,
            node.props,
            inherited,
            isParagraph ? &paragraphAttributes : nullptr)
      : inherited;
  if (isParagraph) {
    if (!(text.paragraphAttributes == paragraphAttributes)) {
      ++text.paragraphGeneration;
    }
    text.paragraphAttributes = std::move(paragraphAttributes);
  }
  cached.valid = true;
  cached.propsGeneration = node.propsGeneration;
  cached.textRoot = isParagraph;
  cached.inherited = internTextAttributes(inherited);
  cached.attributes = internTextAttributes(attributes);
  return cached.attributes;
}

void LoomRenderer::appendTextContent(
    Node& node,
    const TextAttributes& inherited,
    AttributedString& out) {
  bool lastFragmentWasRawText = false;
  for (const Tag childTag : node.children) {
    if (const auto* rawText = findRawText(childTag); rawText != nullptr) {
      if (lastFragmentWasRawText && !out.isEmpty()) {
        out.appendToLastFragment(rawText->text);
      } else {
        auto fragment = AttributedString::Fragment{};
        fragment.string = rawText->text;
        fragment.textAttributes = inherited;
        fragment.parentShadowView = shadowView(node.tag);
        out.appendFragment(std::move(fragment));
        lastFragmentWasRawText = true;
      }
      continue;
    }
    auto* child = find(childTag);
    if (child == nullptr) {
      continue;
    }

    lastFragmentWasRawText = false;

    if (child->textLike) {
      // Nested text applies its own attributes on top of what it inherits,
      // so that an unset attribute keeps the enclosing span's value.
      auto childAttributes = attributesFor(*child, inherited);
      child->text->textAttributes = childAttributes;
      appendTextContent(*child, *childAttributes, out);
      continue;
    }

    // Anything else is an inline view: a placeholder fragment (U+FFFC) that the platform text layout reserves
    // space for, as Fabric's `BaseTextShadowNode::buildAttributedString` does. Its size is filled in when the
    // paragraph is measured (`measureAttachments`), and the layout answers where it goes.
    auto fragment = AttributedString::Fragment{};
    fragment.string = AttributedString::Fragment::AttachmentCharacter();
    fragment.textAttributes = inherited;
    fragment.parentShadowView = shadowView(child->tag);
    out.appendFragment(std::move(fragment));
    buildingAttachmentTags_.push_back(childTag);
    buildingAttachmentFragments_.push_back(static_cast<uint32_t>(std::as_const(out).getFragments().size() - 1));
  }
}

void LoomRenderer::buildTextContent(Node& root) {
  auto textAttributes =
      *attributesFor(root, TextAttributes::defaultTextAttributes());
  auto& text = root.ensureText();
  const bool textInput = root.componentRoles.textInput;
  // As in Fabric, only a paragraph's text carries the direction: on iOS it brings a paragraph style, and a single-line
  // field wraps text that has one.
  if (!textInput) {
    const bool rtl = text.resolvedDirection >= 0 ? text.resolvedDirection == 1 : isRTL_;
    textAttributes.layoutDirection = rtl ? LayoutDirection::RightToLeft : LayoutDirection::LeftToRight;
  }
  if (*text.textAttributes != textAttributes) {
    text.textAttributes = internTextAttributes(textAttributes);
  }

  auto attributedString = AttributedString{};
  static const auto kValue = LoomPropKeys::idOf("value");
  static const auto kDefaultValue = LoomPropKeys::idOf("defaultValue");
  static const auto kPlaceholder = LoomPropKeys::idOf("placeholder");
  const auto* controlledValue = textInput ? findProp(root.props, kValue) : nullptr;
  // React Native's TextInput hands its first content to the host as `text` (`value` and `defaultValue` stay in JS).
  const auto* initialDefaultValue = textInput ? findProp(root.props, kDefaultValue) : nullptr;
  if (initialDefaultValue == nullptr && textInput && !root.hostCreated) {
    initialDefaultValue = findProp(root.props, LoomKey::Text);
  }
  const bool animatedInput = textInput && root.animatedInputPending;
  root.animatedInputPending = false;
  // An uncontrolled input styled through children (a composer that highlights mentions) holds its
  // text there, as Fabric's `getAttributedString` reads it.
  const bool contentInChildren = textInput && controlledValue == nullptr && !animatedInput &&
      !root.children.empty();
  const bool publishTextState = !textInput || controlledValue != nullptr || animatedInput ||
      contentInChildren || (!root.hostCreated && initialDefaultValue != nullptr);
  if (contentInChildren) {
    buildingAttachmentTags_.clear();
    buildingAttachmentFragments_.clear();
    appendTextContent(root, textAttributes, attributedString);
    // Fabric prepends the `text` prop to what the children hold.
    const auto* prefix = root.hostCreated ? nullptr : findProp(root.props, LoomKey::Text);
    if (prefix != nullptr && prefix->isString() && !prefix->getString().empty()) {
      auto fragment = AttributedString::Fragment{};
      fragment.string = prefix->getString();
      fragment.textAttributes = textAttributes;
      fragment.textAttributes.backgroundColor = clearColor();
      fragment.parentShadowView = shadowView(root.tag);
      attributedString.prependFragment(std::move(fragment));
    }
  } else if (textInput) {
    // TextInput's displayed content is a host prop, not a React child. Reading
    // only its children publishes an empty AndroidTextInputState on every
    // rerender and erases the character just typed into a controlled input.
    const auto* value = controlledValue != nullptr
        ? controlledValue
        : (!root.hostCreated ? initialDefaultValue : nullptr);
    const std::string* content = nullptr;
    if (animatedInput) {
      content = &root.ensureCold().animatedInputText;
    } else if (value != nullptr && value->isString()) {
      content = &value->getString();
    }
    if (content != nullptr && !content->empty()) {
      auto fragment = AttributedString::Fragment{};
      fragment.string = *content;
      fragment.textAttributes = textAttributes;
      fragment.parentShadowView = shadowView(root.tag);
      attributedString.appendFragment(std::move(fragment));
    }
  } else {
    buildingAttachmentTags_.clear();
    buildingAttachmentFragments_.clear();
    appendTextContent(root, textAttributes, attributedString);
  }
  attributedString.setBaseTextAttributes(textAttributes);
  // The one allocation and the one copy of this change's string; everything
  // below shares it.
  const std::shared_ptr<const AttributedString> built =
      std::make_shared<const AttributedString>(std::move(attributedString));
  const auto previousReactContent = std::move(text.attributedString);
  const auto previousMeasurement = text.measurementAttributedString;
  text.attributedString = built;
  if (loomTextSizesWatched().load(std::memory_order_relaxed) && !textInput && root.hasMountedLayout &&
      previousReactContent && loomTextSizesDiffer(*previousReactContent, *built)) {
    auto previous = std::make_shared<LoomTextContent>();
    previous->kind = root.roleStateKind;
    previous->string = previousReactContent;
    previous->paragraphAttributes = text.paragraphAttributes;
    const auto& insets = root.mountedInsets().content;
    previous->box = Size{
        std::max(0.0f, root.mountedWidth - insets[0] - insets[2]),
        std::max(0.0f, root.mountedHeight - insets[1] - insets[3])};
    previousTexts_.emplace(root.tag, std::move(previous));
  }
  if (buildingAttachmentTags_.empty()) {
    text.attachments.reset();
  } else {
    if (!text.attachments) {
      text.attachments = std::make_unique<Node::TextData::AttachmentData>();
    }
    text.attachments->tags = std::move(buildingAttachmentTags_);
    text.attachments->fragments = std::move(buildingAttachmentFragments_);
    // Unmeasured: the next measurement fills the fragments' sizes in.
    text.attachments->sizes.assign(text.attachments->tags.size(), Size{-1, -1});
  }
  buildingAttachmentTags_.clear();
  buildingAttachmentFragments_.clear();
  if (text.attachments) {
    for (size_t index = 0; index < text.attachments->tags.size(); ++index) {
      if (auto* attachment = find(text.attachments->tags[index]);
          attachment != nullptr) {
        attachment->ensureCold().attachmentParagraph = root.tag;
        attachment->ensureCold().attachmentFragmentIndex = static_cast<uint32_t>(index);
        attachment->attachmentClipped = false;
      }
    }
    // Persistent: `layoutTree` and `layoutAttachments` walk this set, never the tree. Never cleared per commit, so
    // a paragraph whose text did not change is still checked for dirty attachments.
    attachmentParagraphs_.insert(root.tag);
  } else {
    attachmentParagraphs_.erase(root.tag);
  }
  // What Yoga measures. For an empty input with a hint this is the hint, which
  // is what keeps an auto-height `TextInput` from collapsing to zero height;
  // `attributedString` above stays the real content so the state we publish is
  // the user's text and the host draws its own placeholder. Mirrors Fabric's
  // `attributedStringBoxToMeasure` / `getPlaceholderAttributedString` split.
  // The React tree published different content: it wins over what the field held.
  if (text.nativeContentId != 0 && !sameTextMeasurementContent(previousReactContent, built)) {
    text.nativeContentId = 0;
    text.nativeContentBox = nullptr;
  }
  // The field's own text, still the one it holds, stays what is measured.
  text.measurementAttributedString = text.nativeContentId != 0 && previousMeasurement ? previousMeasurement : built;
  if (textInput && built->isEmpty()) {
    // A mounted field owns its text, so nothing is published for it above; `text` is what JavaScript last saw in it.
    const auto* shown = publishTextState ? nullptr : findProp(root.props, LoomKey::Text);
    if (shown == nullptr || !shown->isString() || shown->getString().empty()) {
      shown = findProp(root.props, kPlaceholder);
    }
    if (shown != nullptr && shown->isString() && !shown->getString().empty()) {
      auto measured = std::make_shared<AttributedString>(*built);
      auto fragment = AttributedString::Fragment{};
      fragment.string = shown->getString();
      fragment.textAttributes = built->getBaseTextAttributes();
      fragment.parentShadowView = shadowView(root.tag);
      measured->appendFragment(std::move(fragment));
      text.measurementAttributedString = std::move(measured);
    }
  }
  const bool measurementInputsChanged = !text.hasTextMeasurementCache ||
      !sameTextMeasurementContent(text.measuredAttributedString, text.measurementAttributedString) ||
      text.measuredParagraphGeneration != text.paragraphGeneration;
  root.textDirty = false;
  if (publishTextState) {
    root.needsState = true;
    stateUpdates_.push_back(root.tag);
  }
  if (measurementInputsChanged) {
    // Every cached measurement was taken for the previous content.
    ++text.measurementContentGeneration;
    if (root.yogaNode != nullptr) {
      YGNodeMarkDirty(root.yogaNode);
    }
  }
}

bool LoomRenderer::measureAttachments(
    Node& paragraph,
    const Size& maximumSize) {
  // Plain text pays one pointer check and one empty-vector check.
  if (!paragraph.text || !paragraph.text->attachments) {
    return false;
  }
  auto& text = *paragraph.text;
  auto& attached = *text.attachments;
  ++attached.measureStamp;
  const float scale = pointScaleFactor_ > 0 ? pointScaleFactor_ : 1.0f;
  // Fabric's rounding: bias by 0.01 so a size that landed a hair below the pixel grid still fills its line, then
  // round up to the nearest pixel.
  const auto roundUp = [scale](float value) {
    return std::ceil((std::max(0.0f, value) + 0.01f) * scale) / scale;
  };
  if (attached.sizes.size() != attached.tags.size()) {
    attached.sizes.assign(attached.tags.size(), Size{-1, -1});
  }
  bool changed = false;
  for (size_t index = 0; index < attached.tags.size(); ++index) {
    auto* attachment = find(attached.tags[index]);
    if (attachment == nullptr || attachment->yogaNode == nullptr) {
      continue;
    }
    // The paragraph's constraint is the attachment's sizing constraint, exactly as Fabric measures an attachment
    // (min 0, max = the paragraph's). The estimating pass of `speculateTextMeasurements` runs this too, serially,
    // which is what gives the parallel measurements already-sized fragments.
    calculateAttachmentLayout(
        *attachment, Size{0, 0}, maximumSize);
    const auto size = Size{
        roundUp(YGNodeLayoutGetWidth(attachment->yogaNode)),
        roundUp(YGNodeLayoutGetHeight(attachment->yogaNode))};
    if (!(attached.sizes[index] == size)) {
      attached.sizes[index] = size;
      changed = true;
    }
    attachment->ensureCold().attachmentParagraph = paragraph.tag;
    attachment->ensureCold().attachmentFragmentIndex = static_cast<uint32_t>(index);
  }
  if (!changed) {
    return false;
  }
  // The placeholder sizes live in the attributed string, so the platform layout, its caches and the drawable all
  // see a resized child as new content.
  auto sized = std::make_shared<AttributedString>(
      Node::TextData::stringOf(text.measurementAttributedString));
  for (size_t index = 0; index < attached.tags.size(); ++index) {
    if (index >= attached.fragments.size()) {
      break;
    }
    sized->setFragmentFrameSize(attached.fragments[index], attached.sizes[index]);
  }
  text.attributedString = sized;
  text.measurementAttributedString = std::move(sized);
  ++text.measurementContentGeneration;
  return true;
}

namespace {
/** Constraint equality with unconstrained (NaN) sides equal to each other: Yoga passes YGUndefined. */
bool sameConstraint(float left, float right) {
  if (std::isnan(left) && std::isnan(right)) {
    return true;
  }
  return left == right;
}
bool sameConstraints(const Size& left, const Size& right) {
  return sameConstraint(left.width, right.width) && sameConstraint(left.height, right.height);
}
} // namespace

LoomRenderer::TextMeasurement LoomRenderer::measureTextNode(
    const Node& node,
    const Size& minimumSize,
    const Size& maximumSize) const {
  // Content and attributes must match before any entry below can be trusted;
  // they are shared by every constraint pair measured for this text.
  // The content compare runs once, when the text is rebuilt, and moves the
  // generation on a change; Yoga can call this several times per layout, so
  // each call checks one integer instead of comparing every fragment again.
  const auto& text = node.textOrEmpty();
  const bool cacheableContent = text.hasTextMeasurementCache &&
      text.measuredContentGeneration == text.measurementContentGeneration;
  if (cacheableContent) {
    for (size_t index = 0; index < text.recentTextMeasurementCount_; ++index) {
      const auto& entry = text.recentTextMeasurements_[index];
      if (sameConstraints(entry.minimumSize, minimumSize) &&
          sameConstraints(entry.maximumSize, maximumSize) &&
          std::abs(entry.pointScaleFactor - pointScaleFactor_) <= 0.0001f) {
#if LOOM_PROFILE
        ++profileTextMeasureCacheHits_;
#endif
        return entry.measurement();
      }
    }
  }
  if (speculativeTextRequests_ != nullptr) {
    // Estimating pass of `speculateTextMeasurements`: remember what Yoga asks
    // for and answer with an estimate; nothing is cached.
    speculativeTextRequests_->push_back({&node, minimumSize, maximumSize});
  } else if (operations_.prepareText || operations_.measureText) {
    auto measurement = measureTextWithPlatform(node, minimumSize, maximumSize);
    if (measurement.valid) {
      storeTextMeasurement(node, minimumSize, maximumSize, measurement);
      return measurement;
    }
  }
  const bool bounded =
      std::isfinite(maximumSize.width) && maximumSize.width > 0;
  auto estimate = estimateTextMeasurement(
      *text.textAttributes,
      Node::TextData::stringOf(text.measurementAttributedString),
      maximumSize.width,
      bounded);
  if (!Node::TextData::stringOf(text.measurementAttributedString)
           .getString()
           .empty() &&
      estimate.height <= 0) {
    const auto fontSize = std::isnan(text.textAttributes->fontSize) ||
            text.textAttributes->fontSize <= 0
        ? 14.0f
        : text.textAttributes->fontSize;
    estimate.height = fontSize * 1.2f;
  }
  return estimate;
}

LoomRenderer::TextMeasurement LoomRenderer::measureTextWithPlatform(
    const Node& node,
    const Size& minimumSize,
    const Size& maximumSize) const {
  LOOM_TRACE("loomText.platform");
  const auto& text = node.textOrEmpty();
  TextMeasurement measurement;
  if (!operations_.prepareText && !operations_.measureText) {
    return measurement;
  }
#if LOOM_PROFILE
  const auto measureStart = std::chrono::steady_clock::now();
#endif
  if (text.nativeContentId != 0 && operations_.measureNativeContent) {
    measurement = operations_.measureNativeContent(
        surfaceId_, text.nativeContentId, text.nativeContentBox.get(), text.paragraphAttributes, minimumSize, maximumSize);
    if (measurement.valid) {
      return measurement;
    }
  }
  if (operations_.prepareText) {
    measurement.prepared = operations_.prepareText(
        surfaceId_,
        Node::TextData::stringOf(text.measurementAttributedString),
        text.paragraphAttributes,
        minimumSize,
        maximumSize);
    if (measurement.prepared.valid) {
#if LOOM_PROFILE
      const auto& profile = measurement.prepared.profile;
      profileTextSpannableBuildNanos_ += profile.spannableBuildNanos;
      profileTextPaintSetupNanos_ += profile.paintSetupNanos;
      profileTextLayoutCreateNanos_ += profile.layoutCreateNanos;
      profileTextIsBoringNanos_ += profile.isBoringNanos;
      profileTextBoringMakeNanos_ += profile.boringMakeNanos;
      profileTextMeasurementResultNanos_ += profile.measurementResultNanos;
      profileSimplePlainTextLayouts_ += profile.simplePlainTextFastPath ? 1 : 0;
      profileTextBoringLayouts_ += profile.layoutKind == 1 ? 1 : 0;
      profileTextStaticLayouts_ += profile.layoutKind == 2 ? 1 : 0;
#endif
      measurement.width = measurement.prepared.size.width;
      measurement.height = measurement.prepared.size.height;
      measurement.valid = true;
      // The prepared layout measured the run, so it already knows where the inline views go.
      measurement.attachments = measurement.prepared.attachments;
    }
  }
  if (!measurement.valid && operations_.measureText) {
    measurement = operations_.measureText(
        surfaceId_,
        Node::TextData::stringOf(text.measurementAttributedString),
        text.paragraphAttributes,
        minimumSize,
        maximumSize);
  }
#if LOOM_PROFILE
  profileTextMeasureNanoseconds_ += static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now() - measureStart)
          .count());
  ++profileTextMeasureCalls_;
#endif
  return measurement;
}

void LoomRenderer::storeTextMeasurement(
    const Node& node,
    const Size& minimumSize,
    const Size& maximumSize,
    const TextMeasurement& measurement) const {
  if (!node.text) {
    return;
  }
  auto& text = *node.text;
  if (text.measuredContentGeneration != text.measurementContentGeneration) {
    // The entries were taken for the previous content: one at the same constraints must not answer for this one.
    for (size_t index = 0; index < text.recentTextMeasurementCount_; ++index) {
      text.recentTextMeasurements_[index].preparedLayout.reset();
    }
    text.recentTextMeasurementCount_ = 0;
  }
  text.measuredAttributedString = text.measurementAttributedString;
  text.measuredParagraphGeneration = text.paragraphGeneration;
  text.hasTextMeasurementCache = true;
  text.measuredContentGeneration = text.measurementContentGeneration;
  text.preparedAttributedString = text.measurementAttributedString;
  text.preparedParagraphGeneration = text.paragraphGeneration;
  // Remember this constraint pair too, so the next pass that asks for it
  // again does not rebuild the platform layout.
  const auto slot = text.recentTextMeasurementCount_ <
          Node::TextData::kTextMeasurementCacheEntries
      ? text.recentTextMeasurementCount_++
      : Node::TextData::kTextMeasurementCacheEntries - 1;
  auto& entry = text.recentTextMeasurements_[slot];
  entry.minimumSize = minimumSize;
  entry.maximumSize = maximumSize;
  entry.pointScaleFactor = pointScaleFactor_;
  entry.setMeasurement(measurement);
  text.latestTextMeasurement_ = static_cast<uint8_t>(slot);
}

YGSize LoomRenderer::measureText(
    YGNodeConstRef yogaNode,
    float width,
    YGMeasureMode widthMode,
    float height,
    YGMeasureMode heightMode) {
  auto* node = static_cast<Node*>(YGNodeGetContext(yogaNode));
  auto* owner = node != nullptr ? rendererOf(yogaNode) : nullptr;
  if (owner == nullptr) {
    return YGSize{0, 0};
  }

  // Mirror `YogaLayoutableShadowNode`'s measurement connector: an exact mode
  // is a min == max clamp, "at most" only bounds the maximum, and an
  // undefined mode leaves the axis unbounded.
  auto minimumSize = Size{0, 0};
  auto maximumSize = Size{
      std::numeric_limits<Float>::infinity(),
      std::numeric_limits<Float>::infinity()};
  if (widthMode == YGMeasureModeExactly) {
    minimumSize.width = width;
    maximumSize.width = width;
  } else if (widthMode == YGMeasureModeAtMost) {
    maximumSize.width = width;
  }
  if (heightMode == YGMeasureModeExactly) {
    minimumSize.height = height;
    maximumSize.height = height;
  } else if (heightMode == YGMeasureModeAtMost) {
    maximumSize.height = height;
  }

  // The paragraph's own direction (a `direction` style on it or an ancestor) is part of its text, as in Fabric.
  if (const auto resolved = static_cast<int8_t>(YGNodeLayoutGetDirection(yogaNode) == YGDirectionRTL ? 1 : 0);
      node->text && node->textRoot && node->text->resolvedDirection != resolved) {
    const bool changes = node->text->resolvedDirection >= 0 || resolved != (owner->isRTL_ ? 1 : 0);
    node->text->resolvedDirection = resolved;
    if (changes) {
      owner->buildTextContent(*node);
    }
  }

  // The inline views have to be sized before the paragraph measures: their placeholders' sizes are part of the
  // text the platform lays out. Fabric orders it the same way (`getContentWithMeasuredAttachments`).
  owner->measureAttachments(*node, maximumSize);
  auto textMaximumSize = maximumSize;
  const bool singleLineTextInput = [&] {
    if (!node->roleIsTextInput) {
      return false;
    }
    if (node->componentName == "RCTMultilineTextInputView" ||
        node->componentName == "MultilineTextInputView") {
      return false;
    }
    static const auto kMultiline = LoomPropKeys::idOf("multiline");
    const auto* multiline = findProp(node->props, kMultiline);
    return !(multiline != nullptr && multiline->isBool() && multiline->asBool());
  }();
  if (singleLineTextInput) {
    // Fabric's `BaseTextInputShadowNode::getTextConstraints`: a single-line TextInput
    // scrolls horizontally rather than wrapping, so measure with unbounded width and clamp
    // the measured size back to Yoga's constraints.
    textMaximumSize.width = std::numeric_limits<Float>::infinity();
  }
  auto measurement =
      owner->measureTextNode(*node, minimumSize, textMaximumSize);
  if (!measurement.valid) {
    return YGSize{0, 0};
  }
  auto measuredWidth = std::max<Float>(0, measurement.width);
  auto measuredHeight = std::max<Float>(0, measurement.height);
  if (singleLineTextInput) {
    measuredWidth =
        std::max(minimumSize.width, std::min(maximumSize.width, measuredWidth));
    measuredHeight = std::max(
        minimumSize.height, std::min(maximumSize.height, measuredHeight));
  }
  return YGSize{
      static_cast<float>(measuredWidth), static_cast<float>(measuredHeight)};
}

float LoomRenderer::textBaseline(
    YGNodeConstRef yogaNode,
    float width,
    float height) {
  auto* node = static_cast<Node*>(YGNodeGetContext(yogaNode));
  auto* owner = node != nullptr ? rendererOf(yogaNode) : nullptr;
  if (owner == nullptr || !owner->operations_.measureLines) {
    return height;
  }
  const auto size = Size{width, height};
  owner->measureAttachments(*node, size);
  const auto& text = node->textOrEmpty();
  const auto lines = owner->operations_.measureLines(
      owner->surfaceId_,
      Node::TextData::stringOf(text.measurementAttributedString),
      text.paragraphAttributes,
      size);
  if (!lines) {
    return height;
  }
  const auto baseline = lines->empty() ? 0.0f : static_cast<float>(lines->front().ascender);
  // Fabric adds the padding for an input only (`ParagraphShadowNode::baseline`, `BaseTextInputShadowNode::baseline`).
  return node->roleIsTextInput
      ? baseline + YGNodeLayoutGetBorder(yogaNode, YGEdgeTop) + YGNodeLayoutGetPadding(yogaNode, YGEdgeTop)
      : baseline;
}

bool LoomRenderer::applyNativeTextInput(
    Tag tag,
    int64_t contentId,
    std::shared_ptr<const AttributedStringBox> content) {
  auto* node = find(tag);
  if (node == nullptr || !node->componentRoles.textInput || !isSurfaceActive()) {
    return false;
  }
  auto& text = node->ensureText();
  text.nativeContentId = contentId;
  text.nativeContentBox = std::move(content);
  ++text.measurementContentGeneration;
  if (node->yogaNode != nullptr) {
    YGNodeMarkDirty(node->yogaNode);
  }
  markNeedsPrepare(*node);
  commit();
  return true;
}

} // namespace facebook::react
#endif // LOOM_RENDERER
