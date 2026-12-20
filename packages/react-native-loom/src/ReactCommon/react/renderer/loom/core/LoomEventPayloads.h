/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <array>
#include <string>
#include <vector>

#include <folly/dynamic.h>
#include <jsi/jsi.h>
#include <react/renderer/core/EventPayload.h>
#include <react/renderer/loom/text/LoomTextMeasurement.h>

namespace facebook::react {

/**
 * The payloads of the layout events the renderer raises itself. They hold the numbers and write the JS object directly, in
 * the key order Fabric's emitters use (`ViewEventEmitter::onLayout`, `ParagraphEventEmitter::onTextLayout`): no map in
 * between, no lookup, no reordering.
 */
struct LoomLayoutPayload final : EventPayload {
  /** x, y, width, height. */
  std::array<float, 4> frame;

  explicit LoomLayoutPayload(const std::array<float, 4>& frame) : frame(frame) {}

  jsi::Value asJSIValue(jsi::Runtime& runtime) const override {
    auto layout = jsi::Object(runtime);
    layout.setProperty(runtime, "x", static_cast<double>(frame[0]));
    layout.setProperty(runtime, "y", static_cast<double>(frame[1]));
    layout.setProperty(runtime, "width", static_cast<double>(frame[2]));
    layout.setProperty(runtime, "height", static_cast<double>(frame[3]));
    auto payload = jsi::Object(runtime);
    payload.setProperty(runtime, "layout", std::move(layout));
    return jsi::Value(runtime, std::move(payload));
  }
  EventPayloadType getType() const override {
    return EventPayloadType::ValueFactory;
  }
  /** For a host that has no typed path (tests, diagnostics). */
  folly::dynamic toDynamic() const {
    return folly::dynamic::object(
        "layout",
        folly::dynamic::object("x", static_cast<double>(frame[0]))("y", static_cast<double>(frame[1]))(
            "width", static_cast<double>(frame[2]))("height", static_cast<double>(frame[3])));
  }
};

struct LoomTextLayoutPayload final : EventPayload {
  LoomTextLines lines;

  explicit LoomTextLayoutPayload(LoomTextLines lines) : lines(std::move(lines)) {}

  jsi::Value asJSIValue(jsi::Runtime& runtime) const override {
    auto array = jsi::Array(runtime, lines.size());
    for (size_t index = 0; index < lines.size(); ++index) {
      const auto& line = lines[index];
      auto entry = jsi::Object(runtime);
      entry.setProperty(runtime, "text", jsi::String::createFromUtf8(runtime, line.text));
      entry.setProperty(runtime, "x", line.x);
      entry.setProperty(runtime, "y", line.y);
      entry.setProperty(runtime, "width", line.width);
      entry.setProperty(runtime, "height", line.height);
      entry.setProperty(runtime, "descender", line.descender);
      entry.setProperty(runtime, "capHeight", line.capHeight);
      entry.setProperty(runtime, "ascender", line.ascender);
      entry.setProperty(runtime, "xHeight", line.xHeight);
      array.setValueAtIndex(runtime, index, std::move(entry));
    }
    auto payload = jsi::Object(runtime);
    payload.setProperty(runtime, "lines", std::move(array));
    return jsi::Value(runtime, std::move(payload));
  }
  EventPayloadType getType() const override {
    return EventPayloadType::ValueFactory;
  }
  folly::dynamic toDynamic() const {
    auto array = folly::dynamic::array();
    for (const auto& line : lines) {
      array.push_back(folly::dynamic::object("text", line.text)("x", line.x)("y", line.y)("width", line.width)(
          "height", line.height)("descender", line.descender)("capHeight", line.capHeight)("ascender", line.ascender)(
          "xHeight", line.xHeight));
    }
    return folly::dynamic::object("lines", std::move(array));
  }
};

} // namespace facebook::react
