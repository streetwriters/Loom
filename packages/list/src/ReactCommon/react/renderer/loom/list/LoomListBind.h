/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// LoomList bindings: what the compiler proved about how an item reaches a cell's views, as small
// programs over the item's fields. Native evaluates them for whichever item a cell shows, so scrolling binds rows with
// no JS. Platform-free: programs are compiled from their JSON form once; values are `loom::PropValue`s (shared, never copied),
// with JavaScript's semantics for the operators it has.
//
// A program is JSON, resolved by JS (src/Libraries/Lists/LoomListBind.js `resolve`):
//   ["l", v]                 a literal
//   ["p", src, slot]         a field of the item (src 0), the previous item (1) or the next one (2); `slot` is the
//                            index of the path JS sends the field under (`ListFields`)
//   ["i"]                    the item's index
//   ["s", id, init]          an item-scoped signal: its value for the item, or `init` evaluated when it has none
//   ["c", id, init]          a cell-scoped signal (`scope: 'cell'`): its value in the cell, reset to `init` (for the
//                            item) whenever the cell binds another item
//   ["?", c, a, b] ["&&", a, b] ["||", a, b] ["??", a, b] ["!", a] ["neg", a] ["num", a] ["str", a]
//   ["===", a, b] ["!==", a, b] ["==", a, b] ["!=", a, b] ["<", a, b] [">", a, b] ["<=", a, b] [">=", a, b]
//   ["+", a, b] ["-", a, b] ["*", a, b] ["/", a, b] ["%", a, b]
//   ["tpl", a, b, ...]       a template literal: the parts' ToString, concatenated
//   ["cat", a, b, ...]       a Text's children: what React shows for each part (nothing for null), concatenated
//   ["get", a, key]          a property of a computed value (`length`, an object's key)
//   ["call", name, recv, args...]   a pure string, number or array method (charAt, slice, toUpperCase, toFixed, ...)
//   ["obj", k, v, ...] ["arr", a, ...]

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <folly/dynamic.h>
#include <react/loom/LoomTypes.h>

namespace facebook::react::loom_list {

/** One compiled node of a program. */
struct Expr {
  enum class Op : uint8_t {
    Literal,
    Field,
    Index,
    Signal,
    CellSignal,
    Cond,
    And,
    Or,
    Coalesce,
    Not,
    Neg,
    ToNumber,
    ToString,
    StrictEq,
    StrictNe,
    LooseEq,
    LooseNe,
    Lt,
    Gt,
    Le,
    Ge,
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Template,
    TextConcat,
    Get,
    Call,
    Object,
    Array,
  };
  Op op{Op::Literal};
  loom::PropValue value;
  /** Field: the source item (0 item, 1 previous, 2 next) and the path's slot in its fields. */
  uint8_t src{0};
  uint32_t slot{0};
  /** Get: the key; Call: the method; Signal: the id; Object: the keys. */
  std::string name;
  std::vector<std::string> keys;
  std::vector<Expr> args;
  /** The program reads a field of the previous or next item (a neighbour's change rebinds this item). */
  bool readsNeighbour() const;
};

/** One item's fields, by path slot (a slot JS has not sent is null). */
using FieldRow = std::vector<loom::PropValue>;

/** What a program reads its fields from: one item, its neighbours, its index and its signals. */
struct EvalContext {
  const FieldRow* fields[3]{nullptr, nullptr, nullptr};
  double index{0};
  /** The item's signal values, `{id: value}`, or null when none was written. */
  const loom::PropValue* signals{nullptr};
  /** The cell's signal values (`scope: 'cell'`), `{id: value}`, or null. */
  const loom::PropValue* cellSignals{nullptr};
};

/** Compiles a resolved program. Throws std::invalid_argument for a malformed one. */
Expr compileProgram(const folly::dynamic& program);

loom::PropValue evaluate(const Expr& expr, const EvalContext& context);

// JavaScript's conversions, exactly where the program language needs them.
bool jsTruthy(const loom::PropValue& value);
double jsToNumber(const loom::PropValue& value);
/** `String(value)`: numbers as `Number.prototype.toString` (shortest round trip, exponent at 1e21 and below 1e-6). */
std::string jsToString(const loom::PropValue& value);
std::string jsNumberToString(double value);
/** What React shows for a text child: nothing for null and booleans, `String(value)` otherwise. */
std::string jsTextOf(const loom::PropValue& value);
bool jsStrictEquals(const loom::PropValue& a, const loom::PropValue& b);
bool jsLooseEquals(const loom::PropValue& a, const loom::PropValue& b);

} // namespace facebook::react::loom_list
