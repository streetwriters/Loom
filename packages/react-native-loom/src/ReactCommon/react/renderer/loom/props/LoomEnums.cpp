/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "LoomEnums.h"

namespace facebook::react {

namespace {

enum class EnumType : uint8_t {
  Position,
  Display,
  FlexDirection,
  FlexWrap,
  Justify,
  Align,
  Overflow,
  Direction,
  BoxSizing,
};

struct EnumEntry {
  EnumType type;
  std::string_view text;
  uint8_t id;
};

constexpr EnumEntry kEntries[] = {
#define LOOM_ENUM_VALUE(Type, Id, text) {EnumType::Type, text, loom_enum::Type##_##Id},
#include "LoomEnumTable.h"
#undef LOOM_ENUM_VALUE
};

uint8_t parse(EnumType type, const LoomValue& value) {
  if (!value.isString()) {
    return loom_enum::kUnset;
  }
  const std::string& text = value.getString();
  if (text.empty()) {
    return loom_enum::kUnset;
  }
  for (const auto& entry : kEntries) {
    if (entry.type == type && entry.text == text) {
      return entry.id;
    }
  }
  return loom_enum::kInvalid;
}

} // namespace

bool LoomStyleEnums::apply(LoomPropKey key, const LoomValue& value) {
  switch (key) {
    case LoomKey::Position:
      position = parse(EnumType::Position, value);
      return true;
    case LoomKey::PositionType:
      positionType = parse(EnumType::Position, value);
      return true;
    case LoomKey::Display:
      display = parse(EnumType::Display, value);
      return true;
    case LoomKey::Overflow:
      overflow = parse(EnumType::Overflow, value);
      return true;
    case LoomKey::Direction:
      direction = parse(EnumType::Direction, value);
      return true;
    case LoomKey::BoxSizing:
      boxSizing = parse(EnumType::BoxSizing, value);
      return true;
    case LoomKey::FlexDirection:
      flexDirection = parse(EnumType::FlexDirection, value);
      return true;
    case LoomKey::FlexWrap:
      flexWrap = parse(EnumType::FlexWrap, value);
      return true;
    case LoomKey::JustifyContent:
      justify = parse(EnumType::Justify, value);
      return true;
    case LoomKey::AlignItems:
      alignItems = parse(EnumType::Align, value);
      return true;
    case LoomKey::AlignContent:
      alignContent = parse(EnumType::Align, value);
      return true;
    case LoomKey::AlignSelf:
      alignSelf = parse(EnumType::Align, value);
      return true;
    default:
      return false;
  }
}

void LoomStyleEnums::assign(const LoomProps& props) {
  *this = LoomStyleEnums();
  for (const auto& entry : props) {
    apply(entry.key, entry.value);
  }
}

} // namespace facebook::react
