/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <atomic>
#include <memory>

#include <react/renderer/loom/text/LoomTextMeasurement.h>

namespace facebook::react {

/** What a paragraph's view draws: its text, and the content box the text is laid out in. */
struct LoomTextContent {
  LoomTextStateKind kind{LoomTextStateKind::Paragraph};
  /** Never null. */
  std::shared_ptr<const AttributedString> string;
  ParagraphAttributes paragraphAttributes;
  /** In DIP, without borders and padding. */
  Size box{};
  /** The renderer's own layout of exactly this content, when it has one. */
  LoomTextMeasurement prepared;
  /** For sizes in between: the taller box of the two ends, which has room for every line on the way. */
  Float fullHeight{0};
  /** Whether no line of it wraps in `box`; -1 until `LoomBinding::publishTexts` knows. UI thread. */
  mutable int8_t unwrapped{-1};
  /** For sizes in between, until `unwrapped` is known: the ends (`from` null when it is `to` scaled). UI thread. */
  mutable std::shared_ptr<const LoomTextContent> from;
  mutable std::shared_ptr<const LoomTextContent> to;
  bool inBetween{false};
};
using LoomSharedTextContent = std::shared_ptr<const LoomTextContent>;

/** The font size the paragraph draws text without a size of its own in. */
float loomFontSizeOf(const LoomTextContent& content);

/** Whether the two draw the same strings in the same runs, so each run can move between its own sizes. */
bool loomHaveSameRuns(const LoomTextContent& from, const LoomTextContent& to);

/** `to` with every font size, line height and letter spacing scaled so that it draws in `fontSize`. */
LoomSharedTextContent loomTextInFontSize(const LoomSharedTextContent& to, float fontSize);

/**
 * `to` with the sizes it has at `progress` on the way from `from`: each run between its own two sizes when both have
 * the same runs, else all of it in proportion to the paragraph's font size. `to` itself at 1.
 */
LoomSharedTextContent loomTextBetween(const LoomSharedTextContent& from, const LoomSharedTextContent& to, double progress);

/** Whether a font size, line height or letter spacing differs, run by run (or, with other runs, in the base). */
bool loomTextSizesDiffer(const AttributedString& from, const AttributedString& to);

/**
 * Set for good by the first library that animates text sizes: a commit that changes them then keeps the content the
 * view showed before it (`LoomLayoutAnimationGeometry::previousTextOf`).
 */
inline std::atomic<bool>& loomTextSizesWatched() {
  static std::atomic<bool> watched{false};
  return watched;
}

} // namespace facebook::react
