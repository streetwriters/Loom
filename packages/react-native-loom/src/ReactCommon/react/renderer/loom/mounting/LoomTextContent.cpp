/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomTextContent.h"

#include <algorithm>
#include <cmath>

namespace facebook::react {

namespace {

Float mix(Float from, Float to, double progress) {
  return static_cast<Float>(from + (to - from) * progress);
}

/** A size only one side sets keeps the target's. */
void mixInto(Float from, Float& to, double progress) {
  if (std::isfinite(from) && std::isfinite(to)) {
    to = mix(from, to, progress);
  }
}

float fontSizeOf(const TextAttributes& attributes) {
  return std::isfinite(attributes.fontSize) ? static_cast<float>(attributes.fontSize)
                                            : static_cast<float>(TextAttributes::defaultTextAttributes().fontSize);
}

bool sameSize(Float a, Float b) {
  return a == b || (std::isnan(a) && std::isnan(b));
}

bool sameSizes(const TextAttributes& a, const TextAttributes& b) {
  return sameSize(a.fontSize, b.fontSize) && sameSize(a.lineHeight, b.lineHeight) &&
      sameSize(a.letterSpacing, b.letterSpacing);
}

template <typename Change>
std::shared_ptr<LoomTextContent> withSizes(const LoomTextContent& content, Change&& change) {
  auto result = std::make_shared<LoomTextContent>(content);
  result->prepared = {};
  result->from = nullptr;
  result->to = nullptr;
  result->unwrapped = -1;
  result->inBetween = true;
  auto string = *content.string;
  auto base = string.getBaseTextAttributes();
  change(base, static_cast<size_t>(-1));
  string.setBaseTextAttributes(base);
  auto& fragments = string.getFragments();
  for (size_t index = 0; index < fragments.size(); ++index) {
    change(fragments[index].textAttributes, index);
  }
  result->string = std::make_shared<const AttributedString>(std::move(string));
  return result;
}

} // namespace

float loomFontSizeOf(const LoomTextContent& content) {
  return fontSizeOf(content.string->getBaseTextAttributes());
}

bool loomHaveSameRuns(const LoomTextContent& from, const LoomTextContent& to) {
  const auto& a = from.string->getFragments();
  const auto& b = to.string->getFragments();
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t index = 0; index < a.size(); ++index) {
    if (a[index].string != b[index].string) {
      return false;
    }
  }
  return true;
}

LoomSharedTextContent loomTextInFontSize(const LoomSharedTextContent& to, float fontSize) {
  const auto own = loomFontSizeOf(*to);
  if (own <= 0 || !std::isfinite(fontSize) || fontSize <= 0 || fontSize == own) {
    return to;
  }
  const auto scale = fontSize / own;
  auto result = withSizes(*to, [scale](TextAttributes& attributes, size_t) {
    attributes.fontSize = fontSizeOf(attributes) * scale;
    attributes.lineHeight *= scale;
    attributes.letterSpacing *= scale;
  });
  result->to = to;
  result->fullHeight = std::max(to->fullHeight, to->box.height);
  auto& box = result->box;
  box.width *= scale;
  box.height *= scale;
  return result;
}

LoomSharedTextContent loomTextBetween(
    const LoomSharedTextContent& from,
    const LoomSharedTextContent& to,
    double progress) {
  if (progress == 1) {
    return to;
  }
  if (!loomHaveSameRuns(*from, *to)) {
    return loomTextInFontSize(to, static_cast<float>(mix(loomFontSizeOf(*from), loomFontSizeOf(*to), progress)));
  }
  bool positive = true;
  const auto& base = from->string->getBaseTextAttributes();
  const auto& fragments = from->string->getFragments();
  auto result = withSizes(*to, [&](TextAttributes& attributes, size_t index) {
    const auto& start = index < fragments.size() ? fragments[index].textAttributes : base;
    const auto fontSize = mix(fontSizeOf(start), fontSizeOf(attributes), progress);
    positive = positive && std::isfinite(fontSize) && fontSize > 0;
    attributes.fontSize = fontSize;
    mixInto(start.lineHeight, attributes.lineHeight, progress);
    mixInto(start.letterSpacing, attributes.letterSpacing, progress);
  });
  if (!positive) {
    return to;
  }
  result->from = from;
  result->to = to;
  result->fullHeight = std::max({from->fullHeight, from->box.height, to->fullHeight, to->box.height});
  auto& box = result->box;
  box.width = std::max<Float>(0, mix(from->box.width, to->box.width, progress));
  box.height = std::max<Float>(0, mix(from->box.height, to->box.height, progress));
  return result;
}

bool loomTextSizesDiffer(const AttributedString& from, const AttributedString& to) {
  if (!sameSizes(from.getBaseTextAttributes(), to.getBaseTextAttributes())) {
    return true;
  }
  const auto& a = from.getFragments();
  const auto& b = to.getFragments();
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t index = 0; index < a.size(); ++index) {
    if (!sameSizes(a[index].textAttributes, b[index].textAttributes)) {
      return true;
    }
  }
  return false;
}

} // namespace facebook::react
