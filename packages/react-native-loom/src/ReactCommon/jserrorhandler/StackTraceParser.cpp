/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// Loom: React Native's parser without std::regex, whose templates were most of its size. Hermes stacks parse to the
// same frames; for another engine it reads the two forms a JavaScript engine for React Native writes
// (`name@file:line:column` and `at name (file:line:column)`).

#include "StackTraceParser.h"

#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace facebook::react {

namespace {

using StackFrame = JsErrorHandler::ProcessedError::StackFrame;

constexpr std::string_view kFramePrefix = "    at ";

bool isDigit(char c) {
  return c >= '0' && c <= '9';
}

/** Takes `:<digits>` off the end of \p text, or returns nothing and leaves it. */
std::optional<int> takeNumber(std::string_view& text) {
  size_t start = text.size();
  while (start > 0 && isDigit(text[start - 1])) {
    --start;
  }
  if (start == text.size() || start == 0 || text[start - 1] != ':') {
    return std::nullopt;
  }
  int value = 0;
  std::from_chars(text.data() + start, text.data() + text.size(), value);
  text.remove_suffix(text.size() - start + 1);
  return value;
}

bool takePrefix(std::string_view& text, std::string_view prefix) {
  if (!text.starts_with(prefix)) {
    return false;
  }
  text.remove_prefix(prefix.size());
  return true;
}

template <typename Line>
void forEachLine(std::string_view text, Line&& line) {
  while (!text.empty()) {
    const auto end = text.find('\n');
    line(text.substr(0, end));
    if (end == std::string_view::npos) {
      return;
    }
    text.remove_prefix(end + 1);
  }
}

enum class HermesLine { Frame, HiddenFrame, Skipped, Other };

/** `    at name (file:line:column)`, `    at name (address at file:line:offset)` or `    at name (native)`. */
HermesLine parseHermesLine(std::string_view line, StackFrame& frame) {
  if (line.find('\r') != std::string_view::npos) {
    return HermesLine::Other;
  }
  auto text = line;
  if (takePrefix(text, kFramePrefix)) {
    for (size_t open = text.find(" (", 1); open != std::string_view::npos; open = text.find(" (", open + 1)) {
      auto location = text.substr(open + 2);
      if (location == "native" || location == "native)") {
        return HermesLine::HiddenFrame;
      }
      if (!location.ends_with(')')) {
        continue;
      }
      location.remove_suffix(1);
      const auto column = takeNumber(location);
      const auto lineNumber = column ? takeNumber(location) : std::nullopt;
      if (!lineNumber) {
        continue;
      }
      const bool bytecode = takePrefix(location, "address at ");
      if (bytecode && location == "InternalBytecode.js") {
        return HermesLine::HiddenFrame;
      }
      frame.methodName = std::string(text.substr(0, open));
      frame.file = std::string(location);
      frame.lineNumber = *lineNumber;
      frame.column = bytecode ? *column : *column - 1;
      return HermesLine::Frame;
    }
    // A component without a location.
    return HermesLine::Skipped;
  }
  // `    ... skipping <count> frames`
  if (line.starts_with("    ") && line.size() > 7) {
    text = line.substr(7);
    if (takePrefix(text, " skipping ")) {
      size_t digits = 0;
      while (digits < text.size() && isDigit(text[digits])) {
        ++digits;
      }
      if (digits > 0 && text.substr(digits) == " frames") {
        return HermesLine::Skipped;
      }
    }
  }
  return HermesLine::Other;
}

std::vector<StackFrame> parseHermes(std::string_view stack) {
  std::vector<StackFrame> frames;
  forEachLine(stack, [&](std::string_view line) {
    if (line.empty()) {
      return;
    }
    StackFrame frame;
    const auto kind = parseHermesLine(line, frame);
    if (kind == HermesLine::Frame) {
      frames.push_back(std::move(frame));
    } else if (kind == HermesLine::Other) {
      // The message: only what follows its last line is the stack.
      frames.clear();
    }
  });
  return frames;
}

std::string_view trimmed(std::string_view text) {
  constexpr std::string_view kSpace = " \t\r\f\v";
  const auto start = text.find_first_not_of(kSpace);
  return start == std::string_view::npos ? std::string_view{}
                                         : text.substr(start, text.find_last_not_of(kSpace) - start + 1);
}

std::vector<StackFrame> parseOthers(std::string_view stack) {
  std::vector<StackFrame> frames;
  forEachLine(stack, [&](std::string_view line) {
    auto location = trimmed(line);
    std::string_view name;
    if (takePrefix(location, "at ")) {
      if (location.ends_with(')')) {
        const auto open = location.rfind(" (");
        if (open == std::string_view::npos) {
          return;
        }
        name = location.substr(0, open);
        location = location.substr(open + 2);
        location.remove_suffix(1);
      }
    } else if (const auto at = location.find('@'); at != std::string_view::npos) {
      name = location.substr(0, at);
      location.remove_prefix(at + 1);
    }
    auto last = takeNumber(location);
    if (!last || location.empty()) {
      return;
    }
    StackFrame frame;
    if (const auto lineNumber = takeNumber(location)) {
      frame.lineNumber = *lineNumber;
      frame.column = *last - 1;
    } else {
      frame.lineNumber = *last;
    }
    frame.methodName = name.empty() ? "<unknown>" : std::string(name);
    frame.file = std::string(location);
    frames.push_back(std::move(frame));
  });
  return frames;
}

} // namespace

std::vector<StackFrame> StackTraceParser::parse(const bool isHermes, const std::string& stackString) {
  return isHermes ? parseHermes(stackString) : parseOthers(stackString);
}

} // namespace facebook::react
