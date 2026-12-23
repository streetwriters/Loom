/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomStyleMath.h"
#include <react/renderer/loom/core/LoomFunction.h>

#include <algorithm>
#include <cstdio>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace facebook::react::loom_style_math {

struct Expression {
  enum class Op : uint8_t { Number, Percent, Vw, Vh, Vmin, Vmax, Env, Add, Sub, Mul, Div, Min, Max, Clamp };
  Op op{Op::Number};
  double value{0};
  /** Env: the variable (0..4: safe top, right, bottom, left, keyboard). */
  uint8_t variable{0};
  std::vector<std::shared_ptr<const Expression>> args;
};

namespace {

using Ptr = std::shared_ptr<const Expression>;

std::atomic<double> gEnv[5];
std::atomic<bool> gUsed{false};
std::atomic<bool> gKeyboardRequested{false};
std::mutex gHookMutex;
LoomFunction<void(uint8_t)> gListener;
LoomFunction<void()> gKeyboardRequester;

constexpr const char* kEnvNames[5] = {
    "safe-area-inset-top", "safe-area-inset-right", "safe-area-inset-bottom", "safe-area-inset-left",
    "keyboard-inset-height"};

Ptr make(Expression::Op op, double value = 0, std::vector<Ptr> args = {}) {
  auto expression = std::make_shared<Expression>();
  expression->op = op;
  expression->value = value;
  expression->args = std::move(args);
  return expression;
}

/** A recursive-descent parser over CSS math: sums of products of numbers, units and functions. */
class Parser {
 public:
  explicit Parser(const std::string& text) : text_(text) {}

  Ptr parseAll() {
    auto expression = sum();
    skipSpace();
    if (position_ != text_.size()) {
      fail("unexpected '" + text_.substr(position_, 1) + "'");
    }
    return expression;
  }

  uint8_t dependencies{0};
  bool hasPercent{false};

 private:
  [[noreturn]] void fail(const std::string& what) const {
    throw std::invalid_argument(what + " at position " + std::to_string(position_));
  }

  void skipSpace() {
    while (position_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[position_]))) {
      ++position_;
    }
  }

  bool take(char c) {
    skipSpace();
    if (position_ < text_.size() && text_[position_] == c) {
      ++position_;
      return true;
    }
    return false;
  }

  void expect(char c) {
    if (!take(c)) {
      fail(std::string("expected '") + c + "'");
    }
  }

  Ptr sum() {
    auto left = product();
    while (true) {
      skipSpace();
      // CSS needs spaces around + and - inside calc(); a sign glued to a number is part of it.
      if (take('+')) {
        left = make(Expression::Op::Add, 0, {left, product()});
      } else if (position_ < text_.size() && text_[position_] == '-' && position_ > 0 &&
                 std::isspace(static_cast<unsigned char>(text_[position_ - 1]))) {
        ++position_;
        left = make(Expression::Op::Sub, 0, {left, product()});
      } else {
        return left;
      }
    }
  }

  Ptr product() {
    auto left = term();
    while (true) {
      if (take('*')) {
        left = make(Expression::Op::Mul, 0, {left, term()});
      } else if (take('/')) {
        left = make(Expression::Op::Div, 0, {left, term()});
      } else {
        return left;
      }
    }
  }

  std::string identifier() {
    skipSpace();
    const auto start = position_;
    while (position_ < text_.size() &&
           (std::isalpha(static_cast<unsigned char>(text_[position_])) || text_[position_] == '-')) {
      ++position_;
    }
    return text_.substr(start, position_ - start);
  }

  std::vector<Ptr> list() {
    std::vector<Ptr> args;
    expect('(');
    do {
      args.push_back(sum());
    } while (take(','));
    expect(')');
    return args;
  }

  Ptr term() {
    skipSpace();
    if (position_ >= text_.size()) {
      fail("unexpected end");
    }
    if (take('(')) {
      auto inner = sum();
      expect(')');
      return inner;
    }
    const char c = text_[position_];
    if (std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '+') {
      return number();
    }
    const auto name = identifier();
    if (name == "calc") {
      expect('(');
      auto inner = sum();
      expect(')');
      return inner;
    }
    if (name == "min" || name == "max") {
      auto args = list();
      return make(name == "min" ? Expression::Op::Min : Expression::Op::Max, 0, std::move(args));
    }
    if (name == "clamp") {
      auto args = list();
      if (args.size() != 3) {
        fail("clamp() takes three values (minimum, preferred, maximum), got " + std::to_string(args.size()));
      }
      return make(Expression::Op::Clamp, 0, std::move(args));
    }
    if (name == "env") {
      expect('(');
      const auto variable = identifier();
      auto found = std::find(std::begin(kEnvNames), std::end(kEnvNames), variable);
      if (found == std::end(kEnvNames)) {
        fail("unknown env() value '" + variable +
             "': use safe-area-inset-top, safe-area-inset-right, safe-area-inset-bottom, safe-area-inset-left or "
             "keyboard-inset-height");
      }
      Ptr fallback;
      if (take(',')) {
        fallback = sum(); // the value is always known natively: the fallback is accepted and never needed
      }
      expect(')');
      auto expression = std::make_shared<Expression>();
      expression->op = Expression::Op::Env;
      expression->variable = static_cast<uint8_t>(found - std::begin(kEnvNames));
      dependencies |= expression->variable == 4 ? kKeyboard : kSafeArea;
      return expression;
    }
    fail(name.empty() ? "expected a value" : "unknown function or unit '" + name + "'");
  }

  Ptr number() {
    skipSpace();
    const char* start = text_.c_str() + position_;
    char* end = nullptr;
    const double value = std::strtod(start, &end);
    if (end == start) {
      fail("expected a number");
    }
    position_ += static_cast<size_t>(end - start);
    if (position_ < text_.size() && text_[position_] == '%') {
      ++position_;
      hasPercent = true;
      return make(Expression::Op::Percent, value);
    }
    const auto unit = identifier();
    if (unit.empty() || unit == "px") {
      return make(Expression::Op::Number, value);
    }
    Expression::Op op;
    if (unit == "vw") {
      op = Expression::Op::Vw;
    } else if (unit == "vh") {
      op = Expression::Op::Vh;
    } else if (unit == "vmin") {
      op = Expression::Op::Vmin;
    } else if (unit == "vmax") {
      op = Expression::Op::Vmax;
    } else {
      fail("unknown unit '" + unit + "': use a number, %, vw, vh, vmin or vmax");
    }
    dependencies |= kViewport;
    return make(op, value);
  }

  const std::string& text_;
  size_t position_{0};
};

bool containsPercent(const Expression& expression) {
  if (expression.op == Expression::Op::Percent) {
    return true;
  }
  return std::any_of(expression.args.begin(), expression.args.end(), [](const Ptr& arg) {
    return containsPercent(*arg);
  });
}

/** The forms Yoga takes natively: `P%`, `clamp(A, P%, B)`, `max(A, P%)`, `min(P%, B)`. */
bool mapPercent(Parsed& parsed, const Expression& root) {
  const auto isPercent = [](const Ptr& arg) { return arg->op == Expression::Op::Percent; };
  const auto plain = [](const Ptr& arg) { return !containsPercent(*arg); };
  if (root.op == Expression::Op::Percent) {
    parsed.percentValue = static_cast<float>(root.value);
    return true;
  }
  if (root.op == Expression::Op::Clamp && isPercent(root.args[1]) && plain(root.args[0]) && plain(root.args[2])) {
    parsed.percentValue = static_cast<float>(root.args[1]->value);
    parsed.lower = root.args[0];
    parsed.upper = root.args[2];
    return true;
  }
  if ((root.op == Expression::Op::Min || root.op == Expression::Op::Max) && root.args.size() == 2) {
    const int percentAt = isPercent(root.args[0]) ? 0 : isPercent(root.args[1]) ? 1 : -1;
    if (percentAt < 0 || !plain(root.args[1 - percentAt])) {
      return false;
    }
    parsed.percentValue = static_cast<float>(root.args[percentAt]->value);
    (root.op == Expression::Op::Max ? parsed.lower : parsed.upper) = root.args[1 - percentAt];
    return true;
  }
  return false;
}

} // namespace

Env Env::current() {
  Env env;
  env.safeTop = gEnv[0].load(std::memory_order_relaxed);
  env.safeRight = gEnv[1].load(std::memory_order_relaxed);
  env.safeBottom = gEnv[2].load(std::memory_order_relaxed);
  env.safeLeft = gEnv[3].load(std::memory_order_relaxed);
  env.keyboard = gEnv[4].load(std::memory_order_relaxed);
  return env;
}

uint8_t Env::set(const Env& env) {
  const double next[5] = {env.safeTop, env.safeRight, env.safeBottom, env.safeLeft, env.keyboard};
  uint8_t changed = 0;
  for (int i = 0; i < 5; ++i) {
    if (gEnv[i].exchange(next[i], std::memory_order_relaxed) != next[i]) {
      changed |= i == 4 ? kKeyboard : kSafeArea;
    }
  }
  if (changed != 0 && used()) {
    LoomFunction<void(uint8_t)> listener;
    {
      std::lock_guard lock(gHookMutex);
      listener = gListener;
    }
    if (listener) {
      listener(changed);
    }
  }
  return changed;
}

void Env::setListener(LoomFunction<void(uint8_t)> listener) {
  std::lock_guard lock(gHookMutex);
  gListener = std::move(listener);
}

void Env::setKeyboardRequester(LoomFunction<void()> requester) {
  std::lock_guard lock(gHookMutex);
  gKeyboardRequester = std::move(requester);
}

bool Env::used() {
  return gUsed.load(std::memory_order_relaxed);
}

bool looksLikeMath(const std::string& text) {
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '(' || c == 'v' || c == 'e') {
      return true;
    }
  }
  return false;
}

std::shared_ptr<const Parsed> parse(const std::string& text) {
  static std::mutex mutex;
  static std::unordered_map<std::string, std::shared_ptr<const Parsed>> cache;
  {
    std::lock_guard lock(mutex);
    if (const auto found = cache.find(text); found != cache.end()) {
      return found->second;
    }
  }
  auto parsed = std::make_shared<Parsed>();
  try {
    Parser parser(text);
    auto expression = parser.parseAll();
    parsed->dependencies = parser.dependencies;
    if ((parser.dependencies & kKeyboard) != 0 && !gKeyboardRequested.exchange(true)) {
      LoomFunction<void()> requester;
      {
        std::lock_guard lock(gHookMutex);
        requester = gKeyboardRequester;
      }
      if (requester) {
        requester();
      }
    }
    if (parser.hasPercent) {
      if (!mapPercent(*parsed, *expression)) {
        throw std::invalid_argument(
            "a percentage can only be the whole value, or the middle of clamp(A, P%, B), or one side of min()/max() "
            "with a value that has no percentage: Yoga resolves percentages against the parent during layout");
      }
      parsed->percent = true;
    } else {
      parsed->expression = std::move(expression);
    }
    gUsed.store(true, std::memory_order_relaxed);
  } catch (const std::invalid_argument& error) {
    parsed->error = "Loom: cannot read the length '" + text + "': " + error.what() +
        ". Write a number, a percentage, 'auto', or CSS math such as '50vw', 'calc(100vh - 80)', "
        "'clamp(200, 50%, 600)' or 'max(env(safe-area-inset-bottom), 12)'.";
  }
  std::lock_guard lock(mutex);
  if (cache.size() > 4096) {
    cache.clear(); // style strings are a small fixed set in practice; a generator of distinct strings must not grow this
  }
  cache.emplace(text, parsed);
  return parsed;
}

double resolve(const Expression& expression, double width, double height) {
  const auto arg = [&](size_t i) { return resolve(*expression.args[i], width, height); };
  switch (expression.op) {
    case Expression::Op::Number:
      return expression.value;
    case Expression::Op::Percent:
      return 0; // mapped to Yoga's percent before resolving: never reached
    case Expression::Op::Vw:
      return expression.value * width / 100;
    case Expression::Op::Vh:
      return expression.value * height / 100;
    case Expression::Op::Vmin:
      return expression.value * std::min(width, height) / 100;
    case Expression::Op::Vmax:
      return expression.value * std::max(width, height) / 100;
    case Expression::Op::Env:
      return gEnv[expression.variable].load(std::memory_order_relaxed);
    case Expression::Op::Add:
      return arg(0) + arg(1);
    case Expression::Op::Sub:
      return arg(0) - arg(1);
    case Expression::Op::Mul:
      return arg(0) * arg(1);
    case Expression::Op::Div: {
      const double divisor = arg(1);
      return divisor == 0 ? 0 : arg(0) / divisor;
    }
    case Expression::Op::Min:
    case Expression::Op::Max: {
      double result = arg(0);
      for (size_t i = 1; i < expression.args.size(); ++i) {
        result = expression.op == Expression::Op::Min ? std::min(result, arg(i)) : std::max(result, arg(i));
      }
      return result;
    }
    case Expression::Op::Clamp:
      return std::max(arg(0), std::min(arg(1), arg(2)));
  }
  return 0;
}

} // namespace facebook::react::loom_style_math
