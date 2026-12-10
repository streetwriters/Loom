/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomListBind.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <unordered_map>

#include <double-conversion/double-conversion.h>

namespace facebook::react::loom_list {
namespace {

using Op = Expr::Op;

const std::unordered_map<std::string, Op>& opTable() {
  static const std::unordered_map<std::string, Op> table = {
      {"l", Op::Literal},     {"p", Op::Field},     {"i", Op::Index},      {"s", Op::Signal},     {"c", Op::CellSignal},   {"?", Op::Cond},
      {"&&", Op::And},        {"||", Op::Or},       {"??", Op::Coalesce},  {"!", Op::Not},      {"neg", Op::Neg},
      {"num", Op::ToNumber},  {"str", Op::ToString}, {"===", Op::StrictEq}, {"!==", Op::StrictNe}, {"==", Op::LooseEq},
      {"!=", Op::LooseNe},    {"<", Op::Lt},        {">", Op::Gt},         {"<=", Op::Le},      {">=", Op::Ge},
      {"+", Op::Add},         {"-", Op::Sub},       {"*", Op::Mul},        {"/", Op::Div},      {"%", Op::Mod},
      {"tpl", Op::Template},  {"cat", Op::TextConcat}, {"get", Op::Get},     {"call", Op::Call},    {"obj", Op::Object}, {"arr", Op::Array},
  };
  return table;
}

[[noreturn]] void malformed(const char* what) {
  throw std::invalid_argument(std::string("LoomList binding: ") + what);
}

std::string keyString(const folly::dynamic& value) {
  if (value.isString()) {
    return value.getString();
  }
  if (value.isNumber()) {
    return jsNumberToString(value.asDouble());
  }
  malformed("a key is not a string or a number");
}

// ---- UTF-16 views of UTF-8 strings: JavaScript's string methods count UTF-16 code units.

std::u16string toUtf16(const std::string& in) {
  std::u16string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size();) {
    const auto c = static_cast<unsigned char>(in[i]);
    uint32_t cp = 0;
    size_t extra = 0;
    if (c < 0x80) {
      cp = c;
    } else if ((c >> 5) == 0x6) {
      cp = c & 0x1F;
      extra = 1;
    } else if ((c >> 4) == 0xE) {
      cp = c & 0x0F;
      extra = 2;
    } else if ((c >> 3) == 0x1E) {
      cp = c & 0x07;
      extra = 3;
    } else {
      cp = 0xFFFD;
    }
    ++i;
    for (size_t k = 0; k < extra && i < in.size(); ++k, ++i) {
      cp = (cp << 6) | (static_cast<unsigned char>(in[i]) & 0x3F);
    }
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>(cp));
    }
  }
  return out;
}

void appendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

std::string toUtf8(const std::u16string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    uint32_t cp = in[i];
    if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < in.size() && in[i + 1] >= 0xDC00 && in[i + 1] < 0xE000) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (in[i + 1] - 0xDC00);
      ++i;
    }
    appendUtf8(out, cp);
  }
  return out;
}

/** A relative index as `slice` reads it: negative counts from the end, clamped to [0, length]. */
int64_t relativeIndex(double value, int64_t length) {
  if (std::isnan(value)) {
    return 0;
  }
  const double integer = std::trunc(value);
  if (integer < 0) {
    return std::max<int64_t>(0, length + static_cast<int64_t>(std::max(integer, -1e15)));
  }
  return std::min<int64_t>(length, static_cast<int64_t>(std::min(integer, 1e15)));
}

int64_t clampIndex(double value, int64_t length) {
  if (std::isnan(value) || value < 0) {
    return 0;
  }
  return std::min<int64_t>(length, static_cast<int64_t>(std::min(std::trunc(value), 1e15)));
}

bool isJsWhitespace(char16_t c) {
  return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r' || c == 0x0B || c == 0x0C || c == 0xA0 || c == 0xFEFF ||
      c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F ||
      c == 0x3000;
}

LoomValue stringMethod(const std::string& name, const std::string& receiver, const std::vector<LoomValue>& args) {
  const auto arg = [&](size_t i) -> const LoomValue& {
    static const LoomValue undefinedValue;
    return i < args.size() ? args[i] : undefinedValue;
  };
  const auto has = [&](size_t i) { return i < args.size() && !args[i].isNull(); };
  if (name == "toUpperCase" || name == "toLowerCase") {
    // ASCII case mapping; anything else is left as it is (the dev overlay lists non-ASCII data as a risk).
    std::string out = receiver;
    const bool upper = name == "toUpperCase";
    for (auto& ch : out) {
      if (upper && ch >= 'a' && ch <= 'z') {
        ch = static_cast<char>(ch - 32);
      } else if (!upper && ch >= 'A' && ch <= 'Z') {
        ch = static_cast<char>(ch + 32);
      }
    }
    return out;
  }
  if (name == "toString" || name == "valueOf") {
    return receiver;
  }
  const auto units = toUtf16(receiver);
  const auto length = static_cast<int64_t>(units.size());
  if (name == "charAt") {
    const double at = has(0) ? std::trunc(jsToNumber(arg(0))) : 0;
    if (std::isnan(at) || at < 0 || at >= static_cast<double>(length)) {
      return std::string();
    }
    return toUtf8(units.substr(static_cast<size_t>(at), 1));
  }
  if (name == "slice") {
    const int64_t from = has(0) ? relativeIndex(jsToNumber(arg(0)), length) : 0;
    const int64_t to = has(1) ? relativeIndex(jsToNumber(arg(1)), length) : length;
    return from < to ? toUtf8(units.substr(static_cast<size_t>(from), static_cast<size_t>(to - from))) : std::string();
  }
  if (name == "substring") {
    int64_t from = has(0) ? clampIndex(jsToNumber(arg(0)), length) : 0;
    int64_t to = has(1) ? clampIndex(jsToNumber(arg(1)), length) : length;
    if (from > to) {
      std::swap(from, to);
    }
    return toUtf8(units.substr(static_cast<size_t>(from), static_cast<size_t>(to - from)));
  }
  if (name == "trim" || name == "trimStart" || name == "trimEnd") {
    size_t from = 0;
    size_t to = units.size();
    if (name != "trimEnd") {
      while (from < to && isJsWhitespace(units[from])) {
        ++from;
      }
    }
    if (name != "trimStart") {
      while (to > from && isJsWhitespace(units[to - 1])) {
        --to;
      }
    }
    return toUtf8(units.substr(from, to - from));
  }
  if (name == "startsWith" || name == "endsWith" || name == "includes" || name == "indexOf") {
    const auto needle = toUtf16(jsToString(arg(0)));
    if (name == "startsWith") {
      return units.compare(0, needle.size(), needle) == 0 && needle.size() <= units.size();
    }
    if (name == "endsWith") {
      return needle.size() <= units.size() && units.compare(units.size() - needle.size(), needle.size(), needle) == 0;
    }
    const auto found = units.find(needle);
    if (name == "includes") {
      return found != std::u16string::npos;
    }
    return found == std::u16string::npos ? -1.0 : static_cast<double>(found);
  }
  if (name == "padStart" || name == "padEnd") {
    const double target = jsToNumber(arg(0));
    const auto fill = has(1) ? toUtf16(jsToString(arg(1))) : std::u16string(u" ");
    if (std::isnan(target) || target <= static_cast<double>(length) || fill.empty()) {
      return receiver;
    }
    std::u16string pad;
    const auto want = static_cast<size_t>(target) - units.size();
    while (pad.size() < want) {
      pad += fill;
    }
    pad.resize(want);
    return toUtf8(name == "padStart" ? pad + units : units + pad);
  }
  if (name == "repeat") {
    const double count = jsToNumber(arg(0));
    std::string out;
    for (int i = 0; i < static_cast<int>(std::min(count, 1000.0)); ++i) {
      out += receiver;
    }
    return out;
  }
  malformed("an unknown string method");
}

LoomValue numberMethod(const std::string& name, double receiver, const std::vector<LoomValue>& args) {
  using double_conversion::DoubleToStringConverter;
  if (name == "toString" && args.empty()) {
    return jsNumberToString(receiver);
  }
  if (name == "toFixed") {
    const double digits = args.empty() ? 0 : std::trunc(jsToNumber(args[0]));
    if (std::isnan(receiver)) {
      return std::string("NaN");
    }
    if (std::fabs(receiver) >= 1e21 || !std::isfinite(receiver)) {
      return jsNumberToString(receiver);
    }
    char buffer[256];
    double_conversion::StringBuilder builder(buffer, sizeof(buffer));
    DoubleToStringConverter::EcmaScriptConverter().ToFixed(
        receiver, static_cast<int>(std::clamp(digits, 0.0, 100.0)), &builder);
    return std::string(builder.Finalize());
  }
  if (name == "valueOf") {
    return receiver;
  }
  malformed("an unknown number method");
}

bool isNumberLike(const LoomValue& value) {
  return value.isNumber() || value.isBool() || value.isNull();
}

int compareValues(const LoomValue& a, const LoomValue& b, bool& undefinedResult) {
  // Abstract relational comparison: two strings compare by code units, anything else as numbers.
  undefinedResult = false;
  if (a.isString() && b.isString()) {
    const auto ua = toUtf16(a.getString());
    const auto ub = toUtf16(b.getString());
    return ua < ub ? -1 : ua > ub ? 1 : 0;
  }
  const double x = jsToNumber(a);
  const double y = jsToNumber(b);
  if (std::isnan(x) || std::isnan(y)) {
    undefinedResult = true;
    return 0;
  }
  return x < y ? -1 : x > y ? 1 : 0;
}

LoomValue getProperty(const LoomValue& object, const std::string& key) {
  if (object.isString()) {
    if (key == "length") {
      return static_cast<double>(toUtf16(object.getString()).size());
    }
    return nullptr;
  }
  if (const auto* array = object.array()) {
    if (key == "length") {
      return static_cast<double>(array->items.size());
    }
    char* end = nullptr;
    const long index = std::strtol(key.c_str(), &end, 10);
    if (end != key.c_str() && *end == '\0' && index >= 0 && static_cast<size_t>(index) < array->items.size()) {
      return array->items[static_cast<size_t>(index)];
    }
    return nullptr;
  }
  if (const auto* found = object.get(key)) {
    return *found;
  }
  return nullptr;
}

} // namespace

bool Expr::readsNeighbour() const {
  if (op == Op::Field && src != 0) {
    return true;
  }
  for (const auto& arg : args) {
    if (arg.readsNeighbour()) {
      return true;
    }
  }
  return false;
}

Expr compileProgram(const folly::dynamic& program) {
  if (!program.isArray() || program.empty() || !program[0].isString()) {
    malformed("a program is not an array that starts with its op");
  }
  const auto& table = opTable();
  const auto found = table.find(program[0].getString());
  if (found == table.end()) {
    malformed("an unknown op");
  }
  Expr expr;
  expr.op = found->second;
  const size_t n = program.size();
  switch (expr.op) {
    case Op::Literal:
      expr.value = n > 1 ? LoomValue::fromDynamic(program[1]) : LoomValue();
      return expr;
    case Op::Field:
      if (n < 3) {
        malformed("a field without its source and slot");
      }
      if (!program[2].isNumber() || program[2].asDouble() < 0) {
        malformed("a field slot is not a number");
      }
      expr.src = static_cast<uint8_t>(std::clamp<int64_t>(program[1].asInt(), 0, 2));
      expr.slot = static_cast<uint32_t>(program[2].asDouble());
      return expr;
    case Op::Index:
      return expr;
    case Op::Signal:
    case Op::CellSignal:
      if (n < 3) {
        malformed("a signal without its id and initial value");
      }
      expr.name = keyString(program[1]);
      expr.args.push_back(compileProgram(program[2]));
      return expr;
    case Op::Get:
      if (n < 3) {
        malformed("a get without its key");
      }
      expr.args.push_back(compileProgram(program[1]));
      expr.name = keyString(program[2]);
      return expr;
    case Op::Call:
      if (n < 3 || !program[1].isString()) {
        malformed("a call without its method and receiver");
      }
      expr.name = program[1].getString();
      for (size_t i = 2; i < n; ++i) {
        expr.args.push_back(compileProgram(program[i]));
      }
      return expr;
    case Op::Object:
      for (size_t i = 1; i + 1 < n; i += 2) {
        expr.keys.push_back(keyString(program[i]));
        expr.args.push_back(compileProgram(program[i + 1]));
      }
      return expr;
    default:
      for (size_t i = 1; i < n; ++i) {
        expr.args.push_back(compileProgram(program[i]));
      }
      break;
  }
  const size_t arity = expr.args.size();
  switch (expr.op) {
    case Op::Cond:
      if (arity != 3) {
        malformed("a conditional needs three operands");
      }
      break;
    case Op::Not:
    case Op::Neg:
    case Op::ToNumber:
    case Op::ToString:
      if (arity != 1) {
        malformed("a unary op needs one operand");
      }
      break;
    case Op::Template:
    case Op::TextConcat:
    case Op::Array:
      break;
    default:
      if (arity != 2) {
        malformed("a binary op needs two operands");
      }
      break;
  }
  return expr;
}

LoomValue evaluate(const Expr& e, const EvalContext& c) {
  switch (e.op) {
    case Op::Literal:
      return e.value;
    case Op::Field: {
      const FieldRow* fields = c.fields[e.src];
      if (fields == nullptr || e.slot >= fields->size()) {
        return nullptr;
      }
      return (*fields)[e.slot];
    }
    case Op::Index:
      return c.index;
    case Op::Signal:
    case Op::CellSignal: {
      const LoomValue* values = e.op == Op::Signal ? c.signals : c.cellSignals;
      if (values != nullptr) {
        if (const auto* found = values->get(e.name)) {
          return *found;
        }
      }
      return evaluate(e.args[0], c);
    }
    case Op::Cond:
      return jsTruthy(evaluate(e.args[0], c)) ? evaluate(e.args[1], c) : evaluate(e.args[2], c);
    case Op::And: {
      auto left = evaluate(e.args[0], c);
      return jsTruthy(left) ? evaluate(e.args[1], c) : left;
    }
    case Op::Or: {
      auto left = evaluate(e.args[0], c);
      return jsTruthy(left) ? left : evaluate(e.args[1], c);
    }
    case Op::Coalesce: {
      auto left = evaluate(e.args[0], c);
      return left.isNull() ? evaluate(e.args[1], c) : left;
    }
    case Op::Not:
      return !jsTruthy(evaluate(e.args[0], c));
    case Op::Neg:
      return -jsToNumber(evaluate(e.args[0], c));
    case Op::ToNumber:
      return jsToNumber(evaluate(e.args[0], c));
    case Op::ToString:
      return jsToString(evaluate(e.args[0], c));
    case Op::StrictEq:
      return jsStrictEquals(evaluate(e.args[0], c), evaluate(e.args[1], c));
    case Op::StrictNe:
      return !jsStrictEquals(evaluate(e.args[0], c), evaluate(e.args[1], c));
    case Op::LooseEq:
      return jsLooseEquals(evaluate(e.args[0], c), evaluate(e.args[1], c));
    case Op::LooseNe:
      return !jsLooseEquals(evaluate(e.args[0], c), evaluate(e.args[1], c));
    case Op::Lt:
    case Op::Gt:
    case Op::Le:
    case Op::Ge: {
      bool undefinedResult = false;
      const auto a = evaluate(e.args[0], c);
      const auto b = evaluate(e.args[1], c);
      const int order = compareValues(a, b, undefinedResult);
      if (undefinedResult) {
        return false;
      }
      switch (e.op) {
        case Op::Lt:
          return order < 0;
        case Op::Gt:
          return order > 0;
        case Op::Le:
          return order <= 0;
        default:
          return order >= 0;
      }
    }
    case Op::Add: {
      const auto a = evaluate(e.args[0], c);
      const auto b = evaluate(e.args[1], c);
      if (a.isString() || b.isString() || a.isObject() || b.isObject() || a.isArray() || b.isArray()) {
        return jsToString(a) + jsToString(b);
      }
      return jsToNumber(a) + jsToNumber(b);
    }
    case Op::Sub:
      return jsToNumber(evaluate(e.args[0], c)) - jsToNumber(evaluate(e.args[1], c));
    case Op::Mul:
      return jsToNumber(evaluate(e.args[0], c)) * jsToNumber(evaluate(e.args[1], c));
    case Op::Div:
      return jsToNumber(evaluate(e.args[0], c)) / jsToNumber(evaluate(e.args[1], c));
    case Op::Mod:
      return std::fmod(jsToNumber(evaluate(e.args[0], c)), jsToNumber(evaluate(e.args[1], c)));
    case Op::Template: {
      std::string out;
      for (const auto& part : e.args) {
        out += jsToString(evaluate(part, c));
      }
      return out;
    }
    case Op::TextConcat: {
      std::string out;
      for (const auto& part : e.args) {
        out += jsTextOf(evaluate(part, c));
      }
      return out;
    }
    case Op::Get:
      return getProperty(evaluate(e.args[0], c), e.name);
    case Op::Call: {
      const auto receiver = evaluate(e.args[0], c);
      std::vector<LoomValue> args;
      args.reserve(e.args.size() - 1);
      for (size_t i = 1; i < e.args.size(); ++i) {
        args.push_back(evaluate(e.args[i], c));
      }
      if (receiver.isString()) {
        return stringMethod(e.name, receiver.getString(), args);
      }
      if (receiver.isNumber()) {
        return numberMethod(e.name, receiver.asDouble(), args);
      }
      return nullptr; // a method of null: JS would throw; the compiler made the read null-safe
    }
    case Op::Object: {
      auto* out = new LoomObject();
      out->items.reserve(e.keys.size());
      for (size_t i = 0; i < e.keys.size(); ++i) {
        auto value = evaluate(e.args[i], c);
        auto existing = std::find_if(out->items.begin(), out->items.end(), [&](const auto& item) { return item.first == e.keys[i]; });
        if (existing != out->items.end()) {
          existing->second = std::move(value);
        } else {
          out->items.emplace_back(e.keys[i], std::move(value));
        }
      }
      return LoomValue::adopt(out);
    }
    case Op::Array: {
      auto* out = new LoomArray();
      out->items.reserve(e.args.size());
      for (const auto& item : e.args) {
        out->items.push_back(evaluate(item, c));
      }
      return LoomValue::adopt(out);
    }
  }
  return nullptr;
}

bool jsTruthy(const LoomValue& value) {
  using Type = LoomValue::Type;
  switch (value.type()) {
    case Type::Null:
      return false;
    case Type::Bool:
      return value.asBool();
    case Type::Int:
      return value.asInt() != 0;
    case Type::Double: {
      const double d = value.asDouble();
      return d != 0 && !std::isnan(d);
    }
    case Type::String:
      return !value.getString().empty();
    default:
      return true;
  }
}

double jsToNumber(const LoomValue& value) {
  using Type = LoomValue::Type;
  switch (value.type()) {
    case Type::Null:
      return 0; // null is 0 (undefined would be NaN; JSON has no undefined, and fields send null for both)
    case Type::Bool:
      return value.asBool() ? 1 : 0;
    case Type::Int:
      return static_cast<double>(value.asInt());
    case Type::Double:
      return value.asDouble();
    case Type::String: {
      const auto& s = value.getString();
      size_t from = 0;
      size_t to = s.size();
      while (from < to && std::isspace(static_cast<unsigned char>(s[from]))) {
        ++from;
      }
      while (to > from && std::isspace(static_cast<unsigned char>(s[to - 1]))) {
        --to;
      }
      if (from == to) {
        return 0;
      }
      const std::string trimmed = s.substr(from, to - from);
      if (trimmed == "Infinity" || trimmed == "+Infinity") {
        return std::numeric_limits<double>::infinity();
      }
      if (trimmed == "-Infinity") {
        return -std::numeric_limits<double>::infinity();
      }
      if (trimmed.size() > 2 && trimmed[0] == '0' && (trimmed[1] == 'x' || trimmed[1] == 'X')) {
        char* end = nullptr;
        const auto parsed = std::strtoull(trimmed.c_str() + 2, &end, 16);
        return *end == '\0' ? static_cast<double>(parsed) : std::numeric_limits<double>::quiet_NaN();
      }
      double_conversion::StringToDoubleConverter converter(
          double_conversion::StringToDoubleConverter::NO_FLAGS, 0.0, std::numeric_limits<double>::quiet_NaN(), nullptr,
          nullptr);
      int processed = 0;
      const double parsed = converter.StringToDouble(trimmed.c_str(), static_cast<int>(trimmed.size()), &processed);
      return processed == static_cast<int>(trimmed.size()) ? parsed : std::numeric_limits<double>::quiet_NaN();
    }
    default:
      return std::numeric_limits<double>::quiet_NaN();
  }
}

std::string jsNumberToString(double value) {
  char buffer[128];
  double_conversion::StringBuilder builder(buffer, sizeof(buffer));
  double_conversion::DoubleToStringConverter::EcmaScriptConverter().ToShortest(value, &builder);
  return std::string(builder.Finalize());
}

std::string jsToString(const LoomValue& value) {
  using Type = LoomValue::Type;
  switch (value.type()) {
    case Type::Null:
      return "null";
    case Type::Bool:
      return value.asBool() ? "true" : "false";
    case Type::Int:
      return jsNumberToString(static_cast<double>(value.asInt()));
    case Type::Double:
      return jsNumberToString(value.asDouble());
    case Type::String:
      return value.getString();
    case Type::Array: {
      const auto& items = value.array()->items;
      std::string out;
      for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
          out += ",";
        }
        if (!items[i].isNull()) {
          out += jsToString(items[i]);
        }
      }
      return out;
    }
    default:
      return "[object Object]";
  }
}

std::string jsTextOf(const LoomValue& value) {
  if (value.isNull() || value.isBool()) {
    return std::string();
  }
  return jsToString(value);
}

bool jsStrictEquals(const LoomValue& a, const LoomValue& b) {
  if (a.isNumber() && b.isNumber()) {
    return a.asDouble() == b.asDouble();
  }
  if (a.type() != b.type()) {
    return false;
  }
  if (a.isObject() || a.isArray() || a.isTransform()) {
    return false; // two different objects (programs never compare identities)
  }
  return a == b;
}

bool jsLooseEquals(const LoomValue& a, const LoomValue& b) {
  if (a.isNull() || b.isNull()) {
    return a.isNull() && b.isNull();
  }
  if ((a.isString() && b.isString()) || (a.isNumber() && b.isNumber())) {
    return jsStrictEquals(a, b);
  }
  if (isNumberLike(a) || isNumberLike(b) || a.isString() || b.isString()) {
    if (a.isObject() || a.isArray() || b.isObject() || b.isArray()) {
      return jsToString(a) == jsToString(b);
    }
    return jsToNumber(a) == jsToNumber(b);
  }
  return false;
}

} // namespace facebook::react::loom_list
