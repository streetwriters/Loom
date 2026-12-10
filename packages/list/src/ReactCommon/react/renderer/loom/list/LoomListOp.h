#pragma once

// One message of the `loom.list` channel, decoded: the list's JS controller writes it (Libraries/Lists/LoomListWire.js),
// ListManager::apply reads it.

#if LOOM_RENDERER

#include <cstdint>
#include <utility>
#include <vector>

#include <folly/dynamic.h>
#include <react/loom/LoomExtensions.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/loom/props/LoomProps.h>

namespace facebook::react::loom_list {

/** The first word of a `loom.list` message: what it is. */
enum class OpKind : uint8_t {
  /** The list's settings: `[config, word...]`. */
  Config = 1,
  /** Rows replaced: `[splice, start, deleteCount, count, (key, type, flags) * count]`. */
  Splice = 2,
  /** Item fields, merged: `[fields, count, (key, n, (slot, kind, word) * n) ...]`; `kind` is a `FieldKind`. */
  Fields = 3,
  /** A command: `[command, command, a, b, c]`. */
  Command = 4,
  /** Binding programs: `[template, firstIndex]` and the programs as the first value. */
  Template = 5,
  /** One cell: `[cell, slot, cellTag, type, mode]` and its bindings as the first value. */
  Cell = 6,
  /** An item-scoped signal write: `[signal, key]` and `[id, value, deleted]` as the first value. */
  Signal = 7,
};

/** How a `Fields` value is written: a number or a boolean is the word itself, a string or an object is a value index. */
enum class FieldKind : uint8_t { Null = 0, Number = 1, Boolean = 2, Side = 3 };

struct ListOp {
  OpKind code{OpKind::Config};
  Tag tag{0};
  /** Config: the settings; Command: `command, a, b, c`; Cell: `slot, cellTag, type, mode`; Template: `firstIndex`; Signal: `key`. */
  std::vector<double> words;
  uint32_t start{0};
  uint32_t deleteCount{0};
  struct Row {
    uint64_t key;
    uint32_t type;
    uint8_t flags;
  };
  std::vector<Row> rows;
  /** Fields: per item, the fields that changed, as (path slot, value). */
  std::vector<std::pair<uint64_t, std::vector<std::pair<uint32_t, LoomValue>>>> fields;
  /** Template: the programs; Cell: the bindings; Signal: `[id, value]`. */
  folly::dynamic payload{nullptr};
};

} // namespace facebook::react::loom_list

#endif // LOOM_RENDERER
