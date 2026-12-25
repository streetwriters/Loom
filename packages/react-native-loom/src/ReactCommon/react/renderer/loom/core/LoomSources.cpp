/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomSources.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include "LoomValues.h"
#include "LoomStyleMath.h"
#include "LoomInteraction.h"
#include "LoomInput.h"
#include "LoomObserverSignals.h"

#include <folly/json.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <tuple>

namespace facebook::react {

namespace {

std::mutex& hooksMutex() {
  static std::mutex mutex;
  return mutex;
}
LoomSources::Applier& applierHook() {
  static LoomSources::Applier hook;
  return hook;
}
std::shared_ptr<const LoomSources::LayoutApplier>& layoutHook() {
  static std::shared_ptr<const LoomSources::LayoutApplier> hook;
  return hook;
}
/** The layout applier as it is now: a shared handle, so a call never copies the function. */
std::shared_ptr<const LoomSources::LayoutApplier> layoutSnapshot() {
  std::lock_guard lock(hooksMutex());
  return layoutHook();
}
LoomSources::SpringDriver& springDriver() {
  static LoomSources::SpringDriver driver;
  return driver;
}
LoomSources::WatchNotifier& watchNotifierHook() {
  static LoomSources::WatchNotifier hook;
  return hook;
}
LoomSources::StuckReporter& stuckHook() {
  static LoomSources::StuckReporter hook;
  return hook;
}

template <typename Hook>
Hook copyHook(Hook& hook) {
  std::lock_guard lock(hooksMutex());
  return hook;
}

/** The distinct sources of `keys` (a key is `source << 8 | channel`). */
std::vector<uint32_t> distinctSources(const std::vector<uint64_t>& keys) {
  std::vector<uint32_t> ids;
  ids.reserve(keys.size());
  for (const auto key : keys) {
    ids.push_back(static_cast<uint32_t>(key >> 8));
  }
  std::sort(ids.begin(), ids.end());
  ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
  return ids;
}

/** The point of `points` nearest `value`; 0 when there are none. */
double nearest(const std::vector<double>& points, double value) {
  if (points.empty()) {
    return 0;
  }
  double best = points.front();
  for (const double point : points) {
    if (std::fabs(point - value) < std::fabs(best - value)) {
      best = point;
    }
  }
  return best;
}

std::string describe(const folly::dynamic& value) {
  try {
    return folly::toJson(value);
  } catch (...) {
    return "?";
  }
}

// Paint written in the UI frame (mirrors the paint keys of LoomSources.js). Any other key, a layout length or a
// prop, is patched into the node and committed.
bool isPaintKey(const std::string& name) {
  static const std::unordered_set<std::string> keys = {
      "opacity", "shadowOpacity", "shadowRadius", "elevation", "backgroundColor", "tintColor", "shadowColor"};
  if (keys.count(name) != 0) {
    return true;
  }
  const bool border = name.rfind("border", 0) == 0;
  const auto endsWith = [&](const char* suffix) {
    const size_t n = std::strlen(suffix);
    return name.size() >= n && name.compare(name.size() - n, n, suffix) == 0;
  };
  return border && (endsWith("Radius") || endsWith("Color"));
}

// The cubic bezier (0,0) (x1,y1) (x2,y2) (1,1) at x = t: Newton steps, then bisection (as CSS engines do).
double bezier(const std::array<double, 4>& c, double t) {
  const auto at = [](double a, double b, double u) { return ((1 - 3 * b + 3 * a) * u + (3 * b - 6 * a)) * u * u + 3 * a * u; };
  double u = t;
  for (int i = 0; i < 8; ++i) {
    const double x = at(c[0], c[2], u) - t;
    const double d = (3 * (1 - 3 * c[2] + 3 * c[0]) * u + 2 * (3 * c[2] - 6 * c[0])) * u + 3 * c[0];
    if (std::abs(x) < 1e-6) {
      return at(c[1], c[3], u);
    }
    if (std::abs(d) < 1e-6) {
      break;
    }
    u -= x / d;
  }
  double lo = 0;
  double hi = 1;
  u = t;
  for (int i = 0; i < 30; ++i) {
    const double x = at(c[0], c[2], u);
    if (std::abs(x - t) < 1e-6) {
      break;
    }
    (x < t ? lo : hi) = u;
    u = (lo + hi) / 2;
  }
  return at(c[1], c[3], u);
}

constexpr const char* kTransformOps[] = {"translateX", "translateY", "scale", "scaleX", "scaleY", "rotate", "rotateZ", "rotateX", "rotateY", "perspective"};

} // namespace

std::atomic<bool> LoomSources::used_{false};

bool LoomSources::StickyGeometry::operator==(const StickyGeometry& other) const {
  return scrollTag == other.scrollTag && vertical == other.vertical && start == other.start && size == other.size &&
      parentStart == other.parentStart && parentEnd == other.parentEnd && viewport == other.viewport &&
      inset == other.inset && endInset == other.endInset;
}

void LoomSources::defineBuiltin(uint32_t id, const char* name, uint8_t channels) {
  auto& info = kinds_[id];
  info.name = name;
  info.channels = channels;
  kindByName_[name] = id;
}

LoomSources& LoomSources::shared() {
  static auto* sources = [] {
    auto* made = new LoomSources();
    made->defineBuiltin(Scroll, "loom.scroll", 2);
    made->defineBuiltin(Pan, "loom.pan", 6);
    made->defineBuiltin(Gesture, "loom.gesture", 6);
    made->defineBuiltin(Pointer, "loom.pointer", 3);
    LoomInput::install(*made);
    return made;
  }();
  return *sources;
}

void LoomSources::setApplier(Applier applier) {
  std::lock_guard lock(hooksMutex());
  applierHook() = std::move(applier);
}

void LoomSources::setLayoutApplier(LayoutApplier applier) {
  std::lock_guard lock(hooksMutex());
  layoutHook() = applier ? std::make_shared<const LayoutApplier>(std::move(applier)) : nullptr;
}

void LoomSources::setStuckReporter(StuckReporter reporter) {
  std::lock_guard lock(hooksMutex());
  stuckHook() = std::move(reporter);
}

void LoomSources::attach(Tag tag, uint32_t sourceId, uint32_t kind) {
  used_.store(true, std::memory_order_relaxed);
  std::vector<std::pair<LoomFunction<void(Tag, uint32_t)>, bool>> hooks;
  {
    std::lock_guard lock(mutex_);
    auto& list = producers_[tag];
    const auto same = std::find_if(list.begin(), list.end(), [kind](const auto& entry) { return entry.second == kind; });
    if (same != list.end()) {
      if (same->first == sourceId) {
        return;
      }
      same->first = sourceId;
    } else {
      list.emplace_back(sourceId, kind);
    }
    if (const auto found = kinds_.find(kind); found != kinds_.end()) {
      for (const auto& entry : found->second.hooks) {
        if (entry.second.attach) {
          hooks.emplace_back(entry.second.attach, entry.second.onUIThread);
        }
      }
    }
  }
  for (const auto& [hook, ui] : hooks) {
    if (ui) {
      postToUI([hook, tag, sourceId] { hook(tag, sourceId); });
    } else {
      hook(tag, sourceId);
    }
  }
}

void LoomSources::detach(Tag tag, uint32_t kind) {
  std::vector<std::pair<LoomFunction<void(Tag, uint32_t)>, bool>> hooks;
  uint32_t sourceId = 0;
  {
    std::lock_guard lock(mutex_);
    const auto found = producers_.find(tag);
    if (found == producers_.end()) {
      return;
    }
    auto& list = found->second;
    const auto entry = std::find_if(list.begin(), list.end(), [kind](const auto& item) { return item.second == kind; });
    if (entry == list.end()) {
      return;
    }
    sourceId = entry->first;
    list.erase(entry);
    if (list.empty()) {
      producers_.erase(found);
    }
    if (const auto info = kinds_.find(kind); info != kinds_.end()) {
      for (const auto& item : info->second.hooks) {
        if (item.second.detach) {
          hooks.emplace_back(item.second.detach, item.second.onUIThread);
        }
      }
    }
  }
  for (const auto& [hook, ui] : hooks) {
    if (ui) {
      postToUI([hook, tag, sourceId] { hook(tag, sourceId); });
    } else {
      hook(tag, sourceId);
    }
  }
}

void LoomSources::detach(Tag tag) {
  std::vector<uint32_t> kinds;
  {
    std::lock_guard lock(mutex_);
    const auto found = producers_.find(tag);
    if (found == producers_.end()) {
      return;
    }
    for (const auto& entry : found->second) {
      kinds.push_back(entry.second);
    }
  }
  for (const auto kind : kinds) {
    detach(tag, kind);
  }
}

uint32_t LoomSources::producerOf(Tag tag, uint32_t kind) const {
  const auto found = producers_.find(tag);
  if (found == producers_.end()) {
    return 0;
  }
  for (const auto& [id, entryKind] : found->second) {
    if (entryKind == kind) {
      return id;
    }
  }
  return 0;
}

uint32_t LoomSources::sourceOf(Tag tag, uint32_t kind) {
  std::lock_guard lock(mutex_);
  return producerOf(tag, kind);
}

uint32_t LoomSources::registerKind(const std::string& name, uint8_t channels) {
  return registerKind(name, channels, KindHooks{});
}

uint32_t LoomSources::registerKind(const std::string& name, uint8_t channels, KindHooks hooks) {
  uint32_t id = 0;
  {
    std::lock_guard lock(mutex_);
    const auto found = kindByName_.find(name);
    if (found == kindByName_.end()) {
      id = nextKind_++;
      kindByName_[name] = id;
      kinds_[id].name = name;
    } else {
      id = found->second;
    }
    auto& info = kinds_[id];
    info.channels = std::max(info.channels, channels);
  }
  if (hooks.attach || hooks.detach) {
    addKindHooks(id, std::move(hooks));
  }
  return id;
}

uint8_t LoomSources::kindChannels(uint32_t kind) {
  std::lock_guard lock(mutex_);
  const auto found = kinds_.find(kind);
  return found == kinds_.end() ? 0 : found->second.channels;
}

uint64_t LoomSources::addKindHooks(uint32_t kind, KindHooks hooks) {
  std::vector<std::pair<Tag, uint32_t>> producing;
  auto attach = hooks.attach;
  const bool ui = hooks.onUIThread;
  uint64_t token = 0;
  {
    std::lock_guard lock(mutex_);
    token = nextToken_++;
    kinds_[kind].hooks.emplace_back(token, std::move(hooks));
    if (attach) {
      // A library that loads after its views mounted still hears about them.
      for (const auto& [tag, list] : producers_) {
        for (const auto& [id, entryKind] : list) {
          if (entryKind == kind) {
            producing.emplace_back(tag, id);
          }
        }
      }
    }
  }
  for (const auto& [tag, id] : producing) {
    if (ui) {
      postToUI([attach, tag, id] { attach(tag, id); });
    } else {
      attach(tag, id);
    }
  }
  return token;
}

void LoomSources::removeKindHooks(uint64_t token) {
  std::lock_guard lock(mutex_);
  for (auto& [id, info] : kinds_) {
    auto& hooks = info.hooks;
    hooks.erase(std::remove_if(hooks.begin(), hooks.end(), [token](const auto& entry) { return entry.first == token; }), hooks.end());
  }
}

void LoomSources::acquireLocked(const std::vector<uint64_t>& keys, DemandChanges& changes) {
  for (const auto id : distinctSources(keys)) {
    if (++demand_[id] == 1) {
      changes.emplace_back(id, true);
    }
  }
}

void LoomSources::releaseLocked(const std::vector<uint64_t>& keys, DemandChanges& changes) {
  for (const auto id : distinctSources(keys)) {
    const auto found = demand_.find(id);
    if (found != demand_.end() && --found->second <= 0) {
      demand_.erase(found);
      changes.emplace_back(id, false);
    }
  }
}

void LoomSources::fireDemand(const DemandChanges& changes) {
  for (const auto& [id, wanted] : changes) {
    std::vector<DemandHook> hooks;
    {
      std::lock_guard lock(mutex_);
      if (const auto found = demandHooks_.find(id); found != demandHooks_.end()) {
        hooks = found->second;
      }
    }
    for (const auto& entry : hooks) {
      if (entry.onUIThread) {
        postToUI([hook = entry.hook, wanted] { hook(wanted); });
      } else {
        entry.hook(wanted);
      }
    }
  }
}

void LoomSources::retainSources(const std::vector<uint64_t>& keys) {
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    acquireLocked(keys, changes);
  }
  fireDemand(changes);
}

void LoomSources::releaseSources(const std::vector<uint64_t>& keys) {
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    releaseLocked(keys, changes);
  }
  fireDemand(changes);
}

uint64_t LoomSources::addDemandHook(uint32_t sourceId, LoomFunction<void(bool)> hook, bool onUIThread) {
  bool wanted = false;
  uint64_t token = 0;
  {
    std::lock_guard lock(mutex_);
    token = nextToken_++;
    demandHooks_[sourceId].push_back({token, hook, onUIThread});
    wanted = demand_.count(sourceId) != 0;
  }
  if (wanted) {
    if (onUIThread) {
      postToUI([hook] { hook(true); });
    } else {
      hook(true);
    }
  }
  return token;
}

void LoomSources::removeDemandHook(uint64_t token) {
  std::lock_guard lock(mutex_);
  for (auto it = demandHooks_.begin(); it != demandHooks_.end(); ++it) {
    auto& hooks = it->second;
    if (std::erase_if(hooks, [token](const auto& entry) { return entry.token == token; }) != 0) {
      if (hooks.empty()) {
        demandHooks_.erase(it);
      }
      return;
    }
  }
}

bool LoomSources::demanded(uint32_t sourceId) {
  std::lock_guard lock(mutex_);
  return demand_.count(sourceId) != 0;
}

void LoomSources::trackKeyboard() {
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    if (keyboardPinned_) {
      return;
    }
    keyboardPinned_ = true;
    acquireLocked({keyOf(kKeyboardSource, 0)}, changes);
  }
  fireDemand(changes);
}

namespace {
/** 2D gradient noise: smooth, deterministic, in [-1, 1]. */
double gradientNoise(double x, double y) {
  const auto hash = [](int64_t i, int64_t j) {
    uint32_t h = static_cast<uint32_t>(i) * 374761393u + static_cast<uint32_t>(j) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
  };
  const auto gradient = [&](int64_t i, int64_t j, double dx, double dy) {
    const double angle = (hash(i, j) & 0xffff) * (6.283185307179586 / 65536.0);
    return std::cos(angle) * dx + std::sin(angle) * dy;
  };
  const double fx = std::floor(x);
  const double fy = std::floor(y);
  const auto i = static_cast<int64_t>(fx);
  const auto j = static_cast<int64_t>(fy);
  const double dx = x - fx;
  const double dy = y - fy;
  const auto fade = [](double t) { return t * t * t * (t * (t * 6 - 15) + 10); };
  const double u = fade(dx);
  const double v = fade(dy);
  const double top = gradient(i, j, dx, dy) * (1 - u) + gradient(i + 1, j, dx - 1, dy) * u;
  const double bottom = gradient(i, j + 1, dx, dy - 1) * (1 - u) + gradient(i + 1, j + 1, dx - 1, dy - 1) * u;
  return std::clamp((top * (1 - v) + bottom * v) * 1.4142135623730951, -1.0, 1.0);
}

/** Two host colors mixed per channel; keeps the host's form (Android sends signed 32-bit, iOS unsigned). */
double mixColor(double from, double to, double t) {
  const auto a = static_cast<uint32_t>(static_cast<int64_t>(from));
  const auto b = static_cast<uint32_t>(static_cast<int64_t>(to));
  uint32_t out = 0;
  for (int shift = 0; shift < 32; shift += 8) {
    const double channel = ((a >> shift) & 0xff) + ((double((b >> shift) & 0xff) - double((a >> shift) & 0xff)) * t);
    out |= static_cast<uint32_t>(std::lround(std::clamp(channel, 0.0, 255.0))) << shift;
  }
  return from < 0 || to < 0 ? static_cast<double>(static_cast<int32_t>(out)) : static_cast<double>(out);
}
} // namespace

uint32_t LoomSources::parse(const folly::dynamic& value, std::vector<Expr>& nodes, std::vector<uint64_t>& sources) {
  Expr expr;
  if (value.isNumber()) {
    expr.op = Expr::Op::Const;
    expr.value = value.asDouble();
    nodes.push_back(std::move(expr));
    return static_cast<uint32_t>(nodes.size() - 1);
  }
  if (!value.isArray() || value.empty() || !value[0].isString()) {
    throw std::invalid_argument("expected a number or [operation, ...], got " + describe(value));
  }
  const auto& op = value[0].getString();
  const auto argument = [&](size_t index) {
    if (index >= value.size()) {
      throw std::invalid_argument("'" + op + "' is missing argument " + std::to_string(index) + ": " + describe(value));
    }
    return parse(value[index], nodes, sources);
  };
  if (op == "source") {
    if (value.size() != 3 || !value[1].isNumber() || !value[2].isNumber()) {
      throw std::invalid_argument("expected ['source', id, channel], got " + describe(value));
    }
    expr.op = Expr::Op::Source;
    expr.source = keyOf(static_cast<uint32_t>(value[1].asInt()), static_cast<uint8_t>(value[2].asInt()));
    sources.push_back(expr.source);
  } else if (op == "ext") {
    if (value.size() != 2 || !value[1].isNumber()) {
      throw std::invalid_argument("expected ['ext', index], got " + describe(value));
    }
    expr.op = Expr::Op::Ext;
    expr.value = value[1].asDouble();
  } else if (op == "mod") {
    expr.op = Expr::Op::Mod;
    expr.args = {argument(1), argument(2)};
  } else if (op == "noise") {
    // ['noise', x] or ['noise', x, y]: smooth gradient noise in [-1, 1].
    expr.op = Expr::Op::Noise;
    expr.args = value.size() > 2 ? std::vector<uint32_t>{argument(1), argument(2)} : std::vector<uint32_t>{argument(1)};
  } else if (op == "add" || op == "sub" || op == "mul" || op == "div" || op == "min" || op == "max") {
    expr.op = op == "add" ? Expr::Op::Add
        : op == "sub"     ? Expr::Op::Sub
        : op == "mul"     ? Expr::Op::Mul
        : op == "div"     ? Expr::Op::Div
        : op == "min"     ? Expr::Op::Min
                          : Expr::Op::Max;
    expr.args = {argument(1), argument(2)};
  } else if (op == "clamp") {
    expr.op = Expr::Op::Clamp;
    expr.args = {argument(1), argument(2), argument(3)};
  } else if (op == "above" || op == "below" || op == "and" || op == "or") {
    expr.op = op == "above" ? Expr::Op::Above : op == "below" ? Expr::Op::Below : op == "and" ? Expr::Op::And : Expr::Op::Or;
    expr.args = {argument(1), argument(2)};
  } else if (op == "between") {
    expr.op = Expr::Op::Between;
    expr.args = {argument(1), argument(2), argument(3)};
  } else if (op == "not") {
    expr.op = Expr::Op::Not;
    expr.args = {argument(1)};
  } else if (op == "select") {
    expr.op = Expr::Op::Select;
    expr.args = {argument(1), argument(2), argument(3)};
  } else if (op == "timing") {
    // ['timing', value, durationMs, [x1, y1, x2, y2] | null]
    if (value.size() != 4 || !value[2].isNumber() || value[2].asDouble() < 0) {
      throw std::invalid_argument("expected ['timing', value, durationMs, easing], got " + describe(value));
    }
    expr.op = Expr::Op::Timing;
    expr.args = {argument(1)};
    expr.duration = value[2].asDouble();
    if (value[3].isArray() && value[3].size() == 4) {
      for (size_t i = 0; i < 4; ++i) {
        expr.easing[i] = value[3][i].asDouble();
      }
      expr.eased = true;
    }
  } else if (op == "spring") {
    // ['spring', value, stiffness, damping, mass]
    if (value.size() != 5 || !value[2].isNumber() || !value[3].isNumber() || !value[4].isNumber() ||
        value[2].asDouble() <= 0 || value[3].asDouble() < 0 || value[4].asDouble() <= 0) {
      throw std::invalid_argument("expected ['spring', value, stiffness, damping, mass], got " + describe(value));
    }
    expr.op = Expr::Op::Spring;
    expr.args = {argument(1)};
    expr.stiffness = value[2].asDouble();
    expr.damping = value[3].asDouble();
    expr.mass = value[4].asDouble();
  } else if (op == "interpolate" || op == "interpolateColor") {
    expr.color = op == "interpolateColor";
    if ((value.size() != 6 && value.size() != 7) || !value[2].isArray() || !value[3].isArray() || value[2].size() != value[3].size() ||
        value[2].size() < 2) {
      throw std::invalid_argument(
          "expected ['interpolate', value, inputs, outputs, clampStart, clampEnd] with two or more inputs and as many "
          "outputs, got " +
          describe(value));
    }
    expr.op = Expr::Op::Interpolate;
    expr.args = {argument(1)};
    for (size_t i = 0; i < value[2].size(); ++i) {
      if (!value[2][i].isNumber() || !value[3][i].isNumber()) {
        throw std::invalid_argument("interpolate ranges must hold numbers, got " + describe(value));
      }
      expr.inputs.push_back(value[2][i].asDouble());
      expr.outputs.push_back(value[3][i].asDouble());
      if (i > 0 && expr.inputs[i] < expr.inputs[i - 1]) {
        throw std::invalid_argument("interpolate inputs must not decrease, got " + describe(value[2]));
      }
    }
    expr.clampStart = value[4].isBool() && value[4].asBool();
    expr.clampEnd = value[5].isBool() && value[5].asBool();
    if (value.size() == 7) {
      const auto& curve = value[6];
      if (!curve.isArray() || curve.size() != 4) {
        throw std::invalid_argument("interpolate easing must be [x1, y1, x2, y2], got " + describe(curve));
      }
      for (size_t i = 0; i < 4; ++i) {
        expr.easing[i] = curve[i].asDouble();
      }
      expr.eased = true;
    }
  } else {
    throw std::invalid_argument("unknown operation '" + op + "' in " + describe(value));
  }
  nodes.push_back(std::move(expr));
  return static_cast<uint32_t>(nodes.size() - 1);
}

double LoomSources::evaluate(const std::vector<Expr>& nodes, uint32_t index, bool follow) const {
  const auto& expr = nodes[index];
  const auto arg = [&](size_t i) { return evaluate(nodes, expr.args[i], follow); };
  switch (expr.op) {
    case Expr::Op::Above:
      return arg(0) > arg(1) ? 1 : 0;
    case Expr::Op::Below:
      return arg(0) < arg(1) ? 1 : 0;
    case Expr::Op::Between: {
      const double x = arg(0);
      const double low = arg(1);
      const double high = arg(2);
      return x >= std::min(low, high) && x <= std::max(low, high) ? 1 : 0;
    }
    case Expr::Op::And:
      return arg(0) != 0 && arg(1) != 0 ? 1 : 0;
    case Expr::Op::Or:
      return arg(0) != 0 || arg(1) != 0 ? 1 : 0;
    case Expr::Op::Not:
      return arg(0) != 0 ? 0 : 1;
    case Expr::Op::Select:
      return arg(0) != 0 ? arg(1) : arg(2);
    case Expr::Op::Timing:
    case Expr::Op::Spring: {
      const double target = arg(0);
      if (!follow) {
        return target;
      }
      auto& state = expr.follow;
      if (!state.started) {
        // The first value is where the view already is (its first frame): nothing to animate.
        state = {.started = true, .value = target, .from = target, .to = target};
      } else if (target != state.to) {
        state.from = state.value;
        state.to = target;
        state.elapsed = 0;
        state.moving = true;
      }
      return state.value;
    }
    case Expr::Op::Const:
      return expr.value;
    case Expr::Op::Ext:
      return ext_ != nullptr ? ext_[static_cast<size_t>(expr.value)] : 0;
    case Expr::Op::Source: {
      const auto found = values_.find(expr.source);
      return found != values_.end() ? found->second : 0;
    }
    case Expr::Op::Add:
      return arg(0) + arg(1);
    case Expr::Op::Sub:
      return arg(0) - arg(1);
    case Expr::Op::Mul:
      return arg(0) * arg(1);
    case Expr::Op::Div: {
      const double divisor = arg(1);
      return divisor == 0 ? 0 : arg(0) / divisor;
    }
    case Expr::Op::Mod: {
      const double divisor = arg(1);
      return divisor == 0 ? 0 : arg(0) - divisor * std::floor(arg(0) / divisor);
    }
    case Expr::Op::Noise:
      return gradientNoise(arg(0), expr.args.size() > 1 ? arg(1) : 0.5);
    case Expr::Op::Min:
      return std::min(arg(0), arg(1));
    case Expr::Op::Max:
      return std::max(arg(0), arg(1));
    case Expr::Op::Clamp:
      return std::clamp(arg(0), arg(1), std::max(arg(1), arg(2)));
    case Expr::Op::Interpolate: {
      const double x = arg(0);
      const auto& in = expr.inputs;
      const auto& out = expr.outputs;
      if (x <= in.front() && expr.clampStart) {
        return out.front();
      }
      if (x >= in.back() && expr.clampEnd) {
        return out.back();
      }
      size_t i = 1;
      while (i < in.size() - 1 && x > in[i]) {
        ++i;
      }
      const double span = in[i] - in[i - 1];
      double t = span == 0 ? 0 : (x - in[i - 1]) / span;
      if (expr.eased && t > 0 && t < 1) {
        t = bezier(expr.easing, t);
      }
      if (expr.color) {
        return mixColor(out[i - 1], out[i], std::clamp(t, 0.0, 1.0));
      }
      return out[i - 1] + (out[i] - out[i - 1]) * t;
    }
  }
  return 0;
}

bool LoomSources::stepFollowers(const std::vector<Expr>& nodes, double dt) {
  bool moving = false;
  for (const auto& expr : nodes) {
    auto& state = expr.follow;
    if (!state.moving) {
      continue;
    }
    if (expr.op == Expr::Op::Timing) {
      state.elapsed += dt * 1000;
      const double t = expr.duration <= 0 ? 1 : std::min(1.0, state.elapsed / expr.duration);
      const double eased = expr.eased && t > 0 && t < 1 ? bezier(expr.easing, t) : t;
      state.value = state.from + (state.to - state.from) * eased;
      state.moving = t < 1;
    } else {
      // Semi-implicit Euler in small steps, as the pan release springs.
      constexpr int kSteps = 8;
      const double h = dt / kSteps;
      for (int i = 0; i < kSteps; ++i) {
        state.velocity += (-expr.stiffness * (state.value - state.to) - expr.damping * state.velocity) / expr.mass * h;
        state.value += state.velocity * h;
      }
      const double tolerance = std::max(1e-3, std::fabs(state.to - state.from) * 1e-3);
      if (std::fabs(state.value - state.to) < tolerance && std::fabs(state.velocity) < tolerance * 10) {
        state.value = state.to;
        state.velocity = 0;
        state.moving = false;
      }
    }
    if (!state.moving) {
      state.value = state.to;
    }
    moving = moving || state.moving;
  }
  return moving;
}

double LoomSources::read(uint32_t sourceId, uint8_t channel) {
  std::lock_guard lock(mutex_);
  const auto found = values_.find(keyOf(sourceId, channel));
  return found != values_.end() ? found->second : 0;
}

void LoomSources::watch(uint32_t watchId, const folly::dynamic& expression) {
  used_.store(true, std::memory_order_relaxed);
  Watch watch;
  watch.root = parse(expression, watch.nodes, watch.sources);
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    unwatchLocked(watchId, changes);
    watch.last = evaluate(watch.nodes, watch.root, false);
    for (const auto source : watch.sources) {
      watchDependents_[source].insert(watchId);
    }
    acquireLocked(watch.sources, changes);
    watches_[watchId] = std::move(watch);
  }
  fireDemand(changes);
}

void LoomSources::unwatch(uint32_t watchId) {
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    unwatchLocked(watchId, changes);
  }
  fireDemand(changes);
}

void LoomSources::unwatchLocked(uint32_t watchId, DemandChanges& changes) {
  const auto found = watches_.find(watchId);
  if (found == watches_.end()) {
    return;
  }
  for (const auto source : found->second.sources) {
    if (auto dependents = watchDependents_.find(source); dependents != watchDependents_.end()) {
      dependents->second.erase(watchId);
    }
  }
  releaseLocked(found->second.sources, changes);
  followingWatches_.erase(watchId);
  watches_.erase(found);
}

std::vector<std::pair<uint32_t, double>> LoomSources::takeWatchChanges() {
  std::lock_guard lock(mutex_);
  watchNotified_ = false;
  return std::exchange(watchChanges_, {});
}

void LoomSources::setWatchNotifier(WatchNotifier notifier) {
  std::lock_guard lock(hooksMutex());
  watchNotifierHook() = std::move(notifier);
}

uint64_t LoomSources::newOwner() {
  std::lock_guard lock(mutex_);
  return nextOwner_++;
}

std::vector<uint64_t> LoomSources::sourcesOfLocked(Tag tag) const {
  std::vector<uint64_t> sources;
  if (const auto found = bindings_.find(tag); found != bindings_.end()) {
    for (const auto& owned : found->second) {
      sources.insert(sources.end(), owned.binding.sources.begin(), owned.binding.sources.end());
    }
  }
  return sources;
}

void LoomSources::reindexLocked(Tag tag, const std::vector<uint64_t>& before) {
  for (const auto source : before) {
    dependents_[source].erase(tag);
  }
  for (const auto source : sourcesOfLocked(tag)) {
    dependents_[source].insert(tag);
  }
}

void LoomSources::bind(Tag tag, const folly::dynamic& spec, uint64_t owner) {
  used_.store(true, std::memory_order_relaxed);
  Binding binding;
  if (const auto* props = spec.get_ptr("props"); props != nullptr && props->isObject()) {
    for (const auto& [name, expression] : props->items()) {
      const auto key = LoomPropKeys::idOf(name.asString());
      (isPaintKey(name.asString()) ? binding.props : binding.layout)
          .emplace_back(key, parse(expression, binding.nodes, binding.sources));
    }
  }
  if (const auto* transform = spec.get_ptr("transform"); transform != nullptr && transform->isArray()) {
    for (const auto& item : *transform) {
      if (!item.isArray() || item.size() != 2 || !item[0].isString()) {
        throw std::invalid_argument("transform entries must be [operation, expression], got " + describe(item));
      }
      const auto& name = item[0].getString();
      if (std::find(std::begin(kTransformOps), std::end(kTransformOps), name) == std::end(kTransformOps)) {
        throw std::invalid_argument("transform operation '" + name + "' cannot take a native value");
      }
      binding.transform.emplace_back(name, parse(item[1], binding.nodes, binding.sources));
    }
  }
  for (const auto& node : binding.nodes) {
    binding.followers = binding.followers || node.op == Expr::Op::Timing || node.op == Expr::Op::Spring;
  }
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    const auto before = sourcesOfLocked(tag);
    auto& list = bindings_[tag];
    const auto mine = std::find_if(list.begin(), list.end(), [owner](const Owned& owned) { return owned.owner == owner; });
    if (mine != list.end()) {
      releaseLocked(mine->binding.sources, changes);
      acquireLocked(binding.sources, changes);
      mine->binding = std::move(binding);
    } else {
      acquireLocked(binding.sources, changes);
      list.push_back({owner, std::move(binding)});
    }
    reindexLocked(tag, before);
  }
  fireDemand(changes);
}

bool LoomSources::owns(Tag tag, LoomPropKey key) const {
  if (!used()) {
    return false;
  }
  if (LoomValues::shared().owns(tag, key)) {
    return true;
  }
  std::lock_guard lock(mutex_);
  const auto found = bindings_.find(tag);
  if (key == LoomKey::Transform) {
    if (stickies_.count(tag) != 0) {
      return true;
    }
    if (found != bindings_.end()) {
      for (const auto& owned : found->second) {
        if (!owned.binding.transform.empty()) {
          return true;
        }
      }
    }
    return false;
  }
  if (found == bindings_.end()) {
    return false;
  }
  for (const auto& owned : found->second) {
    for (const auto* list : {&owned.binding.props, &owned.binding.layout}) {
      for (const auto& [bound, index] : *list) {
        if (bound == key) {
          return true;
        }
      }
    }
  }
  return false;
}

void LoomSources::unbind(Tag tag, uint64_t owner) {
  DemandChanges changes;
  bool remaining = false;
  {
    std::lock_guard lock(mutex_);
    const auto found = bindings_.find(tag);
    if (found == bindings_.end()) {
      return;
    }
    auto& list = found->second;
    const auto mine = std::find_if(list.begin(), list.end(), [owner](const Owned& owned) { return owned.owner == owner; });
    if (mine == list.end()) {
      return;
    }
    const auto before = sourcesOfLocked(tag);
    releaseLocked(mine->binding.sources, changes);
    list.erase(mine);
    remaining = !list.empty();
    if (!remaining) {
      bindings_.erase(found);
      following_.erase(tag);
    }
    reindexLocked(tag, before);
  }
  fireDemand(changes);
  if (remaining) {
    // The owners left take their keys over now.
    apply({tag}, false);
  }
}

void LoomSources::dropBindings(Tag tag) {
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    const auto found = bindings_.find(tag);
    if (found == bindings_.end()) {
      return;
    }
    const auto before = sourcesOfLocked(tag);
    for (const auto& owned : found->second) {
      releaseLocked(owned.binding.sources, changes);
    }
    bindings_.erase(found);
    following_.erase(tag);
    reindexLocked(tag, before);
  }
  fireDemand(changes);
}

void LoomSources::dropTag(Tag tag) {
  if (!used()) {
    return;
  }
  dropBindings(tag);
  LoomValues::shared().dropTag(tag);
  clearSticky(tag);
  detach(tag);
  std::lock_guard lock(mutex_);
  scrollOffsets_.erase(tag);
}

void LoomSources::setSticky(Tag tag, const StickyGeometry& geometry) {
  used_.store(true, std::memory_order_relaxed);
  {
    std::lock_guard lock(mutex_);
    auto& sticky = stickies_[tag];
    if (sticky.geometry == geometry && sticky.geometry.scrollTag != 0) {
      return;
    }
    if (sticky.geometry.scrollTag != geometry.scrollTag) {
      stickiesByScroll_[sticky.geometry.scrollTag].erase(tag);
      stickiesByScroll_[geometry.scrollTag].insert(tag);
    }
    sticky.geometry = geometry;
    dirtySticky_.insert(tag);
  }
  stickyDirty_.store(true, std::memory_order_release);
}

void LoomSources::flushSticky() {
  if (!stickyDirty_.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  Frame frame;
  std::vector<std::pair<Tag, bool>> stuckChanges;
  {
    std::lock_guard lock(mutex_);
    frame.reserve(dirtySticky_.size());
    for (const Tag tag : dirtySticky_) {
      const auto found = stickies_.find(tag);
      if (found == stickies_.end()) {
        continue;
      }
      auto& sticky = found->second;
      sticky.translate = stickyTranslate(sticky);
      const bool stuck = sticky.translate != 0;
      if (stuck != sticky.stuck) {
        sticky.stuck = stuck;
        stuckChanges.emplace_back(tag, stuck);
      }
      // Always written: the batch may have reset the view's transform to its committed one.
      frame.emplace_back(tag, paintOf(tag));
    }
    dirtySticky_.clear();
  }
  if (!frame.empty()) {
    if (auto applier = copyHook(applierHook())) {
      applier(std::move(frame), true);
    }
  }
  if (!stuckChanges.empty()) {
    if (auto reporter = copyHook(stuckHook())) {
      for (const auto& [tag, stuck] : stuckChanges) {
        reporter(tag, stuck);
      }
    }
  }
}

void LoomSources::clearSticky(Tag tag) {
  std::lock_guard lock(mutex_);
  const auto found = stickies_.find(tag);
  if (found == stickies_.end()) {
    return;
  }
  stickiesByScroll_[found->second.geometry.scrollTag].erase(tag);
  stickies_.erase(found);
  dirtySticky_.erase(tag);
}

double LoomSources::stickyTranslate(const Sticky& sticky) const {
  const auto& g = sticky.geometry;
  const auto offset = scrollOffsets_.find(g.scrollTag);
  const double scroll = offset == scrollOffsets_.end() ? 0 : (g.vertical ? offset->second.second : offset->second.first);
  double translate = 0;
  if (g.inset) {
    // Pinned to the viewport's start, never past the end of its parent.
    const double pinned = scroll + *g.inset - g.start;
    translate = std::clamp(pinned, 0.0, std::max(0.0, g.parentEnd - (g.start + g.size)));
  } else if (g.endInset) {
    const double pinned = scroll + g.viewport - *g.endInset - (g.start + g.size);
    translate = std::clamp(pinned, std::min(0.0, g.parentStart - g.start), 0.0);
  }
  return translate;
}

LoomProps LoomSources::paintOf(Tag tag) const {
  LoomProps props;
  folly::dynamic transform = folly::dynamic::array();
  if (const auto sticky = stickies_.find(tag); sticky != stickies_.end()) {
    transform.push_back(
        folly::dynamic::object(sticky->second.geometry.vertical ? "translateY" : "translateX", sticky->second.translate));
  }
  if (const auto found = bindings_.find(tag); found != bindings_.end()) {
    // Owners in creation order: a later owner replaces an earlier one's value for the same key, and its transform
    // operations replace the earlier owners' operations of the same name.
    std::vector<std::pair<size_t, folly::dynamic>> operations;
    for (size_t index = 0; index < found->second.size(); ++index) {
      const auto& binding = found->second[index].binding;
      for (const auto& [key, node] : binding.props) {
        const double value = evaluate(binding.nodes, node);
        props.set(key, binding.nodes[node].color ? LoomValue(static_cast<int64_t>(value)) : LoomValue(value));
      }
      if (binding.transform.empty()) {
        continue;
      }
      operations.erase(
          std::remove_if(
              operations.begin(),
              operations.end(),
              [&](const auto& entry) {
                const auto& name = entry.second.items().begin()->first.getString();
                return std::any_of(binding.transform.begin(), binding.transform.end(), [&](const auto& op) { return op.first == name; });
              }),
          operations.end());
      for (const auto& [name, node] : binding.transform) {
        const double value = evaluate(binding.nodes, node);
        if (name == "rotate" || name == "rotateZ" || name == "rotateX" || name == "rotateY") {
          operations.emplace_back(index, folly::dynamic::object(name, std::to_string(value) + "deg"));
        } else {
          operations.emplace_back(index, folly::dynamic::object(name, value));
        }
      }
    }
    for (auto& entry : operations) {
      transform.push_back(std::move(entry.second));
    }
  }
  if (!transform.empty()) {
    props.set(LoomKey::Transform, LoomValue::fromDynamic(transform, true));
  }
  return props;
}

LoomProps LoomSources::layoutOf(Tag tag) const {
  LoomProps props;
  if (const auto found = bindings_.find(tag); found != bindings_.end()) {
    for (const auto& owned : found->second) {
      for (const auto& [key, index] : owned.binding.layout) {
        props.set(key, LoomValue(evaluate(owned.binding.nodes, index)));
      }
    }
  }
  return props;
}

thread_local const double* LoomSources::ext_ = nullptr;
std::atomic<const LoomFunction<void(uint64_t)>*> LoomSources::changeListener_{nullptr};

void LoomSources::setChangeListener(LoomFunction<void(uint64_t)> listener) {
  // Set once, before sources move; the function lives for the process.
  changeListener_.store(new LoomFunction<void(uint64_t)>(std::move(listener)), std::memory_order_release);
}

void LoomSources::update(const std::vector<uint64_t>& keys, Tag scrollTag, bool onUIThread) {
  if (auto listener = changeListener_.load(std::memory_order_acquire); listener != nullptr) {
    for (const auto key : keys) {
      (*listener)(key);
    }
  }
  std::unordered_set<Tag> tags;
  std::vector<std::pair<Tag, bool>> stuckChanges;
  Observed observed;
  bool notify = false;
  bool startFollowing = false;
  {
    std::lock_guard lock(mutex_);
    std::unordered_set<uint32_t> watched;
    for (const auto key : keys) {
      if (const auto found = dependents_.find(key); found != dependents_.end()) {
        tags.insert(found->second.begin(), found->second.end());
      }
      if (const auto found = watchDependents_.find(key); found != watchDependents_.end()) {
        watched.insert(found->second.begin(), found->second.end());
      }
    }
    for (const auto id : watched) {
      const auto found = watches_.find(id);
      if (found == watches_.end()) {
        continue;
      }
      auto& watch = found->second;
      const double value = evaluate(watch.nodes, watch.root, watch.follow);
      if (watch.follow &&
          std::any_of(watch.nodes.begin(), watch.nodes.end(), [](const Expr& node) { return node.follow.moving; })) {
        startFollowing = followingWatches_.insert(id).second || startFollowing;
      }
      if (value != watch.last) {
        watch.last = value;
        if (watch.callback) {
          observed.emplace_back(watch.callback, value, watch.onUIThread);
        } else {
          watchChanges_.emplace_back(id, value);
        }
      }
    }
    if (!watchChanges_.empty() && !watchNotified_) {
      watchNotified_ = true;
      notify = true;
    }
    if (scrollTag != 0) {
      if (const auto found = stickiesByScroll_.find(scrollTag); found != stickiesByScroll_.end()) {
        for (const Tag tag : found->second) {
          auto& sticky = stickies_[tag];
          const double translate = stickyTranslate(sticky);
          const bool stuck = translate != 0;
          if (stuck != sticky.stuck) {
            sticky.stuck = stuck;
            stuckChanges.emplace_back(tag, stuck);
          }
          if (translate != sticky.translate || !onUIThread) {
            sticky.translate = translate;
            tags.insert(tag);
          }
        }
      }
    }
  }
  if (!tags.empty()) {
    apply(tags, onUIThread);
  }
  if (!stuckChanges.empty()) {
    if (auto reporter = copyHook(stuckHook())) {
      for (const auto& [tag, stuck] : stuckChanges) {
        reporter(tag, stuck);
      }
    }
  }
  if (notify) {
    if (auto notifier = copyHook(watchNotifierHook())) {
      notifier();
    }
  }
  notifyObservers(observed, onUIThread);
  if (startFollowing && springDriver()) {
    springDriver()();
  }
}

thread_local LoomSources::ObserverScope* LoomSources::observerScope_ = nullptr;

LoomSources::ObserverScope::ObserverScope() : outermost_(observerScope_ == nullptr) {
  if (outermost_) {
    observerScope_ = this;
  }
}

LoomSources::ObserverScope::~ObserverScope() {
  if (!outermost_) {
    return;
  }
  observerScope_ = nullptr;
  for (const auto& task : tasks_) {
    task();
  }
}

void LoomSources::afterObservers(LoomFunction<void()> task) {
  if (observerScope_ != nullptr) {
    observerScope_->tasks_.push_back(std::move(task));
  } else {
    task();
  }
}

void LoomSources::notifyObservers(const Observed& observed, bool onUIThread) {
  if (observed.empty()) {
    return;
  }
  const ObserverScope scope;
  for (const auto& [callback, value, ui] : observed) {
    if (ui && !onUIThread) {
      postToUI([callback, value] { callback(value); });
    } else {
      callback(value);
    }
  }
}

void LoomSources::apply(const std::unordered_set<Tag>& tags, bool onUIThread) {
  Frame frame;
  Frame layout;
  bool startFollowing = false;
  {
    std::lock_guard lock(mutex_);
    frame.reserve(tags.size());
    for (const Tag tag : tags) {
      auto props = paintOf(tag);
      if (!props.empty()) {
        frame.emplace_back(tag, std::move(props));
      }
      auto lengths = layoutOf(tag);
      if (!lengths.empty()) {
        layout.emplace_back(tag, std::move(lengths));
      }
      // A follower that got a new target moves from the next frame on.
      if (const auto found = bindings_.find(tag); found != bindings_.end()) {
        for (const auto& owned : found->second) {
          if (!owned.binding.followers) {
            continue;
          }
          const bool moving = std::any_of(
              owned.binding.nodes.begin(), owned.binding.nodes.end(), [](const Expr& node) { return node.follow.moving; });
          if (moving) {
            startFollowing = following_.insert(tag).second || startFollowing;
            break;
          }
        }
      }
    }
  }
  if (!layout.empty()) {
    if (auto applier = layoutSnapshot()) {
      (*applier)(std::move(layout));
    }
  }
  if (!frame.empty()) {
    if (auto applier = copyHook(applierHook())) {
      applier(std::move(frame), onUIThread);
    }
  }
  if (startFollowing && springDriver()) {
    springDriver()();
  }
}

void LoomSources::scrolled(Tag scrollTag, double x, double y) {
  if (!used()) {
    return;
  }
  std::vector<uint64_t> keys;
  {
    std::lock_guard lock(mutex_);
    const auto scrollSource = producerOf(scrollTag, Kind::Scroll);
    const bool source = scrollSource != 0;
    const auto stickies = stickiesByScroll_.find(scrollTag);
    const bool sticky = stickies != stickiesByScroll_.end() && !stickies->second.empty();
    if (!source && !sticky) {
      return; // neither a source nor holding a sticky view
    }
    scrollOffsets_[scrollTag] = {x, y};
    if (source) {
      const auto id = scrollSource;
      values_[keyOf(id, 0)] = x;
      values_[keyOf(id, 1)] = y;
      keys = {keyOf(id, 0), keyOf(id, 1)};
    }
  }
  update(keys, scrollTag, true);
}

void LoomSources::setValue(uint32_t sourceId, uint8_t channel, double value) {
  if (!used()) {
    return;
  }
  const std::pair<uint8_t, double> one{channel, value};
  publishBatch(sourceId, &one, 1, true, false);
}

void LoomSources::read2(uint32_t sourceId, uint8_t first, uint8_t second, double& a, double& b) {
  std::lock_guard lock(mutex_);
  const auto x = values_.find(keyOf(sourceId, first));
  const auto y = values_.find(keyOf(sourceId, second));
  a = x != values_.end() ? x->second : 0;
  b = y != values_.end() ? y->second : 0;
}

void LoomSources::publishBatch(
    uint32_t sourceId,
    const std::pair<uint8_t, double>* values,
    size_t count,
    bool onUIThread,
    bool markUsed) {
  if (markUsed) {
    used_.store(true, std::memory_order_relaxed);
  }
  std::vector<uint64_t> keys;
  {
    std::lock_guard lock(mutex_);
    for (size_t i = 0; i < count; i++) {
      const auto channel = values[i].first;
      const auto value = values[i].second;
      const auto key = keyOf(sourceId, channel);
      haltLocked(key);
      const auto [found, inserted] = values_.try_emplace(key, value);
      if (!inserted) {
        if (found->second == value) {
          continue;
        }
        found->second = value;
      }
      keys.push_back(key);
    }
  }
  if (!keys.empty() && used()) {
    update(keys, 0, onUIThread);
  }
}

thread_local LoomSources::Batch* LoomSources::batch_ = nullptr;

LoomSources::Batch::Batch() : outermost_(batch_ == nullptr) {
  if (outermost_) {
    batch_ = this;
  }
}

LoomSources::Batch::~Batch() {
  if (!outermost_) {
    return;
  }
  batch_ = nullptr;
  if (values_.empty()) {
    return;
  }
  auto& sources = shared();
  std::vector<uint64_t> keys;
  keys.reserve(values_.size());
  {
    std::lock_guard lock(sources.mutex_);
    for (const auto& [key, value] : values_) {
      const auto [found, inserted] = sources.values_.try_emplace(key, value);
      if (inserted || found->second != value) {
        found->second = value;
        keys.push_back(key);
      }
    }
  }
  if (!keys.empty()) {
    sources.update(keys, 0, true);
  }
}

void LoomSources::publishCollected(uint32_t sourceId, double value, bool onUIThread) {
  if (onUIThread && batch_ != nullptr) {
    batch_->values_.emplace_back(keyOf(sourceId, 0), value);
    return;
  }
  publishBatch(sourceId, {{0, value}}, onUIThread, true);
}

void LoomSources::forget(uint32_t sourceId) {
  std::lock_guard lock(mutex_);
  values_.erase(keyOf(sourceId, 0));
}

void LoomSources::signalSet(uint32_t signalId, double value) {
  publish(kSignalBase | signalId, 0, value);
}

std::optional<LoomSources::NamedSource> LoomSources::registerNamed(const std::string& name, uint8_t channels, bool typed) {
  used_.store(true, std::memory_order_relaxed);
  std::lock_guard lock(mutex_);
  const auto found = named_.find(name);
  if (found != named_.end()) {
    if (found->second.channels != channels || found->second.typed != typed) {
      return std::nullopt;
    }
    return found->second;
  }
  const NamedSource made{kNamedBase | nextNamed_++, channels, typed};
  named_.emplace(name, made);
  return made;
}

void LoomSources::applyLayout(Frame frame) {
  if (auto applier = layoutSnapshot()) {
    (*applier)(std::move(frame));
  }
}

void LoomSources::endInstance() {
  DemandChanges changes;
  {
    std::lock_guard lock(mutex_);
    bindings_.clear();
    dependents_.clear();
    following_.clear();
    watches_.clear();
    followingWatches_.clear();
    // Nothing of the instance reads anything any more, whoever still holds a compiled expression: a sensor that was
    // running for it hears that it is not wanted.
    for (const auto& [id, count] : demand_) {
      changes.emplace_back(id, false);
    }
    demand_.clear();
    keyboardPinned_ = false;
    watchDependents_.clear();
    watchChanges_.clear();
    watchNotified_ = false;
    motions_.clear();
    uiTasks_.clear();
    stickies_.clear();
    stickiesByScroll_.clear();
    dirtySticky_.clear();
    scrollOffsets_.clear();
    named_.clear();
    for (auto it = values_.begin(); it != values_.end();) {
      const auto id = static_cast<uint32_t>(it->first >> 8);
      it = id >= kNamedBase && id < kSignalBase ? values_.erase(it) : std::next(it);
    }
    for (auto it = kinds_.begin(); it != kinds_.end();) {
      if (it->first >= kFirstCustomKind) {
        kindByName_.erase(it->second.name);
        it = kinds_.erase(it);
      } else {
        ++it;
      }
    }
  }
  fireDemand(changes);
}

std::optional<LoomSources::NamedSource> LoomSources::findNamed(const std::string& name) {
  std::lock_guard lock(mutex_);
  const auto found = named_.find(name);
  if (found == named_.end()) {
    return std::nullopt;
  }
  return found->second;
}

struct LoomSources::Compiled {
  std::vector<Expr> nodes;
  uint32_t root{0};
  std::vector<uint64_t> sources;
  folly::dynamic spec;

  ~Compiled() {
    LoomSources::shared().releaseSources(sources);
  }
};

std::shared_ptr<LoomSources::Compiled> LoomSources::compile(const folly::dynamic& wrapped) {
  const folly::dynamic* expression = &wrapped;
  if (wrapped.isObject()) {
    const auto* version = wrapped.get_ptr("v");
    const auto* body = wrapped.get_ptr("e");
    if (version == nullptr || body == nullptr || !version->isNumber() || version->asDouble() < 1 || version->asDouble() > kSpecVersion) {
      return nullptr;
    }
    expression = body;
  }
  auto compiled = std::make_shared<Compiled>();
  try {
    compiled->root = parse(*expression, compiled->nodes, compiled->sources);
  } catch (const std::exception&) {
    compiled->sources.clear();
    return nullptr;
  }
  compiled->spec = *expression;
  used_.store(true, std::memory_order_relaxed);
  shared().retainSources(compiled->sources);
  return compiled;
}

const std::vector<uint64_t>& LoomSources::sourceKeysOf(const std::shared_ptr<Compiled>& compiled) {
  return compiled->sources;
}

uint32_t LoomSources::observe(const std::shared_ptr<Compiled>& compiled, LoomFunction<void(double)> callback, bool onUIThread, bool follow) {
  used_.store(true, std::memory_order_relaxed);
  Watch watch;
  watch.nodes = compiled->nodes;
  watch.root = compiled->root;
  watch.sources = compiled->sources;
  watch.callback = std::move(callback);
  watch.onUIThread = onUIThread;
  watch.follow = follow;
  DemandChanges changes;
  uint32_t id = 0;
  {
    std::lock_guard lock(mutex_);
    id = nextObserver_++;
    watch.last = evaluate(watch.nodes, watch.root, follow);
    for (const auto source : watch.sources) {
      watchDependents_[source].insert(id);
    }
    acquireLocked(watch.sources, changes);
    watches_[id] = std::move(watch);
  }
  fireDemand(changes);
  return id;
}

void LoomSources::unobserve(uint32_t id) {
  unwatch(id);
}

std::vector<std::pair<uint32_t, uint8_t>> LoomSources::inputsOf(const std::shared_ptr<void>& compiled) {
  const auto* expression = static_cast<const Compiled*>(compiled.get());
  std::vector<std::pair<uint32_t, uint8_t>> inputs;
  for (const auto key : expression->sources) {
    inputs.emplace_back(static_cast<uint32_t>(key >> 8), static_cast<uint8_t>(key & 0xff));
  }
  return inputs;
}

folly::dynamic LoomSources::specOf(const std::shared_ptr<void>& compiled) {
  return static_cast<const Compiled*>(compiled.get())->spec;
}

double LoomSources::valueOf(const std::shared_ptr<void>& compiled) {
  const auto* expression = static_cast<const Compiled*>(compiled.get());
  std::lock_guard lock(mutex_);
  return evaluate(expression->nodes, expression->root, false);
}

void LoomSources::publish(uint32_t sourceId, uint8_t channel, double value) {
  const std::pair<uint8_t, double> one{channel, value};
  publishBatch(sourceId, &one, 1, false, true);
}

void LoomSources::setSafeArea(double top, double right, double bottom, double left) {
  publishBatch(kEnvSource, {{0, top}, {1, right}, {2, bottom}, {3, left}}, true, false);
}

void LoomSources::setSpringDriver(SpringDriver driver) {
  springDriver() = std::move(driver);
}

void LoomSources::postToUI(LoomFunction<void()> task) {
  {
    std::lock_guard lock(mutex_);
    uiTasks_.push_back(std::move(task));
  }
  if (springDriver()) {
    springDriver()();
  }
}

void LoomSources::haltLocked(uint64_t key) {
  if (!motions_.empty()) {
    motions_.erase(key);
  }
}

void LoomSources::halt(uint32_t sourceId, uint8_t channel) {
  std::lock_guard lock(mutex_);
  haltLocked(keyOf(sourceId, channel));
}

void LoomSources::settle(uint32_t sourceId, uint8_t channel, Settle spec) {
  used_.store(true, std::memory_order_relaxed);
  const auto key = keyOf(sourceId, channel);
  {
    std::lock_guard lock(mutex_);
    constexpr double kProjection = 0.2;
    const double current = values_[key];
    Motion motion;
    motion.velocity = spec.velocity;
    motion.target = spec.snap.empty() ? spec.to : nearest(spec.snap, current + spec.velocity * kProjection);
    motion.stiffness = spec.stiffness > 0 ? spec.stiffness : motion.stiffness;
    motion.damping = spec.damping > 0 ? spec.damping : motion.damping;
    motion.mass = spec.mass > 0 ? spec.mass : motion.mass;
    motions_[key] = motion;
  }
  if (springDriver()) {
    springDriver()();
  }
}

bool LoomSources::stepSprings(double dt) {
  std::vector<LoomFunction<void()>> tasks;
  {
    std::lock_guard lock(mutex_);
    tasks.swap(uiTasks_);
  }
  if (!tasks.empty()) {
    const ObserverScope scope;
    for (const auto& task : tasks) {
      task();
    }
  }
  std::vector<uint64_t> keys;
  Observed observed;
  bool running = false;
  {
    std::lock_guard lock(mutex_);
    dt = std::clamp(dt, 0.0, 0.05);
    for (auto it = motions_.begin(); it != motions_.end();) {
      auto& motion = it->second;
      double& x = values_[it->first];
      // Semi-implicit Euler in small steps: stable for stiff springs at 60 or 120 Hz.
      constexpr int kSteps = 8;
      const double h = dt / kSteps;
      for (int i = 0; i < kSteps; i++) {
        motion.velocity += (-motion.stiffness * (x - motion.target) - motion.damping * motion.velocity) / motion.mass * h;
        x += motion.velocity * h;
      }
      keys.push_back(it->first);
      if (std::fabs(x - motion.target) < 0.1 && std::fabs(motion.velocity) < 1) {
        x = motion.target;
        it = motions_.erase(it);
      } else {
        running = true;
        ++it;
      }
    }
  }
  std::unordered_set<Tag> stepped;
  {
    std::lock_guard lock(mutex_);
    for (auto it = following_.begin(); it != following_.end();) {
      const auto found = bindings_.find(*it);
      if (found == bindings_.end()) {
        it = following_.erase(it);
        continue;
      }
      stepped.insert(*it);
      bool moving = false;
      for (const auto& owned : found->second) {
        moving = stepFollowers(owned.binding.nodes, dt) || moving;
      }
      if (moving) {
        running = true;
        ++it;
      } else {
        it = following_.erase(it);
      }
    }
    for (auto it = followingWatches_.begin(); it != followingWatches_.end();) {
      auto& watch = watches_.at(*it);
      const bool moving = stepFollowers(watch.nodes, dt);
      if (const double value = evaluate(watch.nodes, watch.root, true); value != watch.last) {
        watch.last = value;
        observed.emplace_back(watch.callback, value, watch.onUIThread);
      }
      it = moving ? std::next(it) : followingWatches_.erase(it);
    }
  }
  {
    const ObserverScope scope;
    if (!keys.empty()) {
      update(keys, 0, true);
    }
    if (!stepped.empty()) {
      apply(stepped, true);
    }
    notifyObservers(observed, true);
  }
  std::lock_guard lock(mutex_);
  return running || !following_.empty() || !followingWatches_.empty() || !uiTasks_.empty();
}

namespace loom_sources {
void scrolled(Tag scrollTag, double x, double y) {
  if (LoomObserverSignals::scrollUsed()) {
    LoomObserverSignals::scrolled(scrollTag);
  }
  LoomSources::shared().scrolled(scrollTag, x, y);
}
void panned(Tag tag, double x, double y, bool active, double vx, double vy, int fingers) {
  LoomInput::shared().panned(tag, x, y, active, vx, vy, fingers);
}
void gestured(Tag tag, double scale, double rotation, double focalX, double focalY, bool pressed, int fingers) {
  LoomInput::shared().gestured(tag, scale, rotation, focalX, focalY, pressed, fingers);
}
void pointed(Tag tag, double x, double y, bool inside) {
  LoomInput::shared().pointed(tag, x, y, inside);
}
void keyboard(double height, double progress) {
  auto& sources = LoomSources::shared();
  sources.setValue(LoomSources::kKeyboardSource, 0, height);
  sources.setValue(LoomSources::kKeyboardSource, 1, progress);
  auto env = loom_style_math::Env::current();
  env.keyboard = height;
  loom_style_math::Env::set(env);
}
} // namespace loom_sources

} // namespace facebook::react
