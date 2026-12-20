/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "LoomProps.h"

namespace facebook::react {

namespace loom_enum {
/** 0: the prop is absent or empty. `kInvalid`: a string that is none of the type's values. Otherwise the value's id, from 1. */
constexpr uint8_t kUnset = 0;
constexpr uint8_t kInvalid = 255;

#define LOOM_ENUM_VALUE(Type, Id, text) Type##_##Id,
/** Ids are unique across types (0 and 255 are reserved); compare a field to the constants of its own type. */
enum Value : uint8_t {
  kNone_ = 0,
#include "LoomEnumTable.h"
#undef LOOM_ENUM_VALUE
};
} // namespace loom_enum

/** The enumerated style values of a node, parsed once when the prop is written. */
struct LoomStyleEnums {
  uint8_t position{0};
  uint8_t positionType{0};
  uint8_t display{0};
  uint8_t overflow{0};
  uint8_t direction{0};
  uint8_t boxSizing{0};
  uint8_t flexDirection{0};
  uint8_t flexWrap{0};
  uint8_t justify{0};
  uint8_t alignItems{0};
  uint8_t alignContent{0};
  uint8_t alignSelf{0};

  /** The position the style uses: `position`, or the legacy `positionType` when it is empty. */
  uint8_t effectivePosition() const {
    return position != loom_enum::kUnset ? position : positionType;
  }
  /** Sets the field of an enum prop `key` from its value; false for any other key. */
  bool apply(LoomPropKey key, const LoomValue& value);
  /** Sets every field from `props`. */
  void assign(const LoomProps& props);
};

} // namespace facebook::react
