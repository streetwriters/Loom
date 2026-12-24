/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomTransitions.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include <react/renderer/loom/mounting/LoomMountBatch.h>


#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <string>
#include <tuple>
#include <variant>

namespace facebook::react {

namespace {

/** `Color` is a paragraph's text color: it animates through `textColor`, not the view's props. */
constexpr std::array<loom::PropKey, 6> kPaintKeys = {
    loom::Key::Opacity,
    loom::Key::BackgroundColor,
    loom::Key::BorderRadius,
    loom::Key::Transform,
    loom::Key::BorderColor,
    loom::Key::Color,
};
constexpr size_t kTextColorIndex = 5;

bool isColorKey(loom::PropKey key) {
  return key == loom::Key::BackgroundColor || key == loom::Key::BorderColor || key == loom::Key::Color;
}

/** Every transition applies at once: the `transitions` setting is off, or the system asks for reduced motion. */
bool instant() {
  return loom::setting("transitions").value_or(1) == 0 || loom::currentEnvironment().reduceMotion;
}

double nowSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

loom::PropKey transitionKey() {
  static std::atomic<loom::PropKey> cached{0};
  auto key = cached.load(std::memory_order_relaxed);
  if (key == 0) {
    key = loom::PropKeys::find("transition");
    if (key != 0) {
      cached.store(key, std::memory_order_relaxed);
    }
  }
  return key;
}

/** CSS `cubic-bezier(x1, y1, x2, y2)` at `t`. */
double cubicBezier(const std::array<double, 4>& c, double t) {
  if (t <= 0 || t >= 1) {
    return std::clamp(t, 0.0, 1.0);
  }
  auto at = [](double a, double b, double s) {
    const double u = 1 - s;
    return 3 * u * u * s * a + 3 * u * s * s * b + s * s * s;
  };
  // Solve x(s) = t for s (Newton, then bisection), then return y(s).
  double s = t;
  for (int i = 0; i < 8; ++i) {
    const double x = at(c[0], c[2], s) - t;
    const double u = 1 - s;
    const double dx = 3 * u * u * c[0] + 6 * u * s * (c[2] - c[0]) + 3 * s * s * (1 - c[2]);
    if (std::abs(x) < 1e-6 || std::abs(dx) < 1e-6) {
      break;
    }
    s = std::clamp(s - x / dx, 0.0, 1.0);
  }
  double lo = 0, hi = 1;
  for (int i = 0; i < 20 && std::abs(at(c[0], c[2], s) - t) > 1e-6; ++i) {
    (at(c[0], c[2], s) < t ? lo : hi) = s;
    s = (lo + hi) / 2;
  }
  return at(c[1], c[3], s);
}

/** A damped spring from 0 to 1 over normalized time `t`, settled (within 2%) at 1. */
double springProgress(double damping, double t) {
  if (t >= 1) {
    return 1;
  }
  const double zeta = std::clamp(damping, 0.05, 2.0);
  const double omega = 4.0 / std::min(zeta, 1.0);
  if (zeta >= 1) {
    return 1 - std::exp(-omega * t) * (1 + omega * t);
  }
  const double root = std::sqrt(1 - zeta * zeta);
  const double d = omega * root;
  return 1 - std::exp(-zeta * omega * t) * (std::cos(d * t) + (zeta / root) * std::sin(d * t));
}

uint32_t colorOf(const loom::PropValue& value) {
  return static_cast<uint32_t>(static_cast<int64_t>(value.asNumber()));
}

double mix(double from, double to, double p) {
  return from + (to - from) * p;
}

using FrameOp = LoomTransitions::FrameOp;

FrameOp frameOpAt(const loom::MountBatch& batch, size_t index) {
  return FrameOp{batch.tag(index), batch.parentTag(index), batch.frame(index).value_or(loom::ViewFrame{})};
}

bool isMatrixOp(loom::TransformOp::Op op) {
  return op == loom::TransformOp::Op::Matrix;
}

loom::PropValue scaleTransform(const loom::PropValue* base, loom::TransformOp::Op kind, double value) {
  std::vector<loom::TransformOp> operations;
  if (base != nullptr && base->isTransform()) {
    const auto existing = base->asTransform().operations();
    operations.assign(existing.begin(), existing.end());
  }
  loom::TransformOp op;
  op.op = kind;
  op.unit = loom::TransformOp::Unit::Number;
  op.value = value;
  operations.push_back(op);
  return loom::PropValue::transform(operations);
}

loom::TransformOp::Op scaleKind(const std::string& property) {
  return property == "scaleX" ? loom::TransformOp::Op::ScaleX
      : property == "scaleY"  ? loom::TransformOp::Op::ScaleY
                              : loom::TransformOp::Op::Scale;
}

/** Whether `from` can animate to `to`: both numbers, or two transforms with the same operations. */
bool interpolatable(loom::PropKey key, const loom::PropValue& from, const loom::PropValue& to) {
  if (key == loom::Key::Transform) {
    if (!from.isTransform() || !to.isTransform()) {
      return false;
    }
    const auto a = from.asTransform().operations();
    const auto b = to.asTransform().operations();
    if (a.size != b.size) {
      return false;
    }
    for (size_t i = 0; i < a.size; ++i) {
      if (a[i].op != b[i].op || a[i].unit != b[i].unit || a[i].op == loom::TransformOp::Op::Matrix) {
        return false;
      }
    }
    return true;
  }
  return from.isNumber() && to.isNumber();
}

loom::PropValue interpolate(loom::PropKey key, const loom::PropValue& from, const loom::PropValue& to, double p) {
  if (key == loom::Key::Transform) {
    const auto source = from.asTransform().operations();
    const auto target = to.asTransform().operations();
    std::vector<loom::TransformOp> operations(source.begin(), source.end());
    for (size_t i = 0; i < operations.size(); ++i) {
      operations[i].value = mix(operations[i].value, target[i].value, p);
    }
    return loom::PropValue::transform(operations);
  }
  if (isColorKey(key)) {
    const uint32_t a = colorOf(from);
    const uint32_t b = colorOf(to);
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
      const double channel = mix((a >> shift) & 0xff, (b >> shift) & 0xff, p);
      out |= static_cast<uint32_t>(std::lround(std::clamp(channel, 0.0, 255.0))) << shift;
    }
    // Keep the host's color form: Android sends colors as signed 32-bit, iOS as unsigned.
    const bool signedForm = from.asNumber() < 0 || to.asNumber() < 0;
    return loom::PropValue(signedForm ? static_cast<int64_t>(static_cast<int32_t>(out)) : static_cast<int64_t>(out));
  }
  return loom::PropValue(mix(from.asNumber(), to.asNumber(), p));
}

} // namespace

struct LoomTransitions::Config {
  struct Timing {
    double duration{0.25};
    double delay{0};
    std::array<double, 4> easing{0.25, 0.1, 0.25, 1.0};
    bool linear{false};
    /** A damping ratio above 0 makes the curve a spring that settles within the duration. */
    double spring{0};

    double progress(double elapsed) const {
      if (duration <= 0) {
        return 1;
      }
      const double t = std::clamp(elapsed / duration, 0.0, 1.0);
      if (spring > 0) {
        return springProgress(spring, t);
      }
      return linear ? t : cubicBezier(easing, t);
    }
  };

  double duration{0.25};
  double delay{0};
  std::array<double, 4> easing{0.25, 0.1, 0.25, 1.0};
  bool linear{false};
  double spring{0};
  bool layout{true};
  std::array<bool, kPaintKeys.size()> paint{true, true, true, true, true, true};
  /** The array form: each paint key's own timing (`keyTimings`) instead of the shared one. */
  bool perKey{false};
  std::array<Timing, kPaintKeys.size()> keyTimings{};
  /** A different `id` starts over: the view takes its new values at once (a recycled list cell). */
  double id{-1};

  Timing shared() const {
    return Timing{duration, delay, easing, linear, spring};
  }

  /** The timing of paint key `index`. */
  Timing timingOf(size_t index) const {
    return perKey ? keyTimings[index] : shared();
  }

  double progress(double elapsed) const {
    return shared().progress(elapsed);
  }

  /**
   * Reads `transition`: a duration in ms, `{duration, delay, easing, properties}`, or an array of those objects
   * (each property takes the first entry that names it; the frame takes the first naming `layout` or `all`).
   * Invalid parts keep defaults.
   */
  static Config parse(const loom::PropValue& value) {
    auto config = parseOne(value);
    if (instant()) {
      config.duration = 0;
      config.delay = 0;
      for (auto& timing : config.keyTimings) {
        timing.duration = 0;
        timing.delay = 0;
      }
    }
    return config;
  }

  static Config parseOne(const loom::PropValue& value) {
    if (value.isArray()) {
      Config merged;
      merged.layout = false;
      merged.paint.fill(false);
      merged.perKey = true;
      for (size_t index = 0; index < value.size(); ++index) {
        const auto& item = value.at(index);
        if (!item.isObject()) {
          continue;
        }
        const auto entry = parseOne(item);
        for (size_t i = 0; i < kPaintKeys.size(); ++i) {
          if (entry.paint[i] && !merged.paint[i]) {
            merged.paint[i] = true;
            merged.keyTimings[i] = entry.shared();
          }
        }
        if (entry.layout && !merged.layout) {
          merged.layout = true;
          merged.duration = entry.duration;
          merged.delay = entry.delay;
          merged.easing = entry.easing;
          merged.linear = entry.linear;
          merged.id = entry.id;
        }
      }
      return merged;
    }
    Config config;
    if (value.isNumber()) {
      if (value.asNumber() >= 0) {
        config.duration = value.asNumber() / 1000.0;
      }
      return config;
    }
    if (!value.isObject()) {
      return config;
    }
    if (const auto* id = value.get("id"); id != nullptr && id->isNumber()) {
      config.id = id->asNumber();
    }
    if (const auto* duration = value.get("duration");
        duration != nullptr && duration->isNumber() && duration->asNumber() >= 0) {
      config.duration = duration->asNumber() / 1000.0;
    }
    if (const auto* delay = value.get("delay"); delay != nullptr && delay->isNumber() && delay->asNumber() >= 0) {
      config.delay = delay->asNumber() / 1000.0;
    }
    if (const auto* easing = value.get("easing"); easing != nullptr) {
      if (easing->isString()) {
        const auto& name = easing->asString();
        if (name == "linear") {
          config.linear = true;
        } else if (name == "ease-in") {
          config.easing = {0.42, 0, 1, 1};
        } else if (name == "ease-out") {
          config.easing = {0, 0, 0.58, 1};
        } else if (name == "ease-in-out") {
          config.easing = {0.42, 0, 0.58, 1};
        }
      } else if (easing->isArray() && easing->size() == 4) {
        for (size_t i = 0; i < 4; ++i) {
          config.easing[i] = easing->at(i).isNumber() ? easing->at(i).asNumber() : config.easing[i];
        }
      }
    }
    if (const auto* properties = value.get("properties"); properties != nullptr && properties->isArray()) {
      config.layout = false;
      config.paint.fill(false);
      for (size_t index = 0; index < properties->size(); ++index) {
        const auto& item = properties->at(index);
        if (!item.isString()) {
          continue;
        }
        const auto& name = item.asString();
        if (name == "all") {
          config.layout = true;
          config.paint.fill(true);
        } else if (name == "layout") {
          config.layout = true;
        } else {
          for (size_t i = 0; i < kPaintKeys.size(); ++i) {
            if (loom::PropKeys::nameOf(kPaintKeys[i]) == name) {
              config.paint[i] = true;
            }
          }
        }
      }
    }
    return config;
  }
};

struct LoomTransitions::Moved {
  size_t index;
  FrameOp op;
  std::optional<FrameOp> previous;
};

struct LoomTransitions::PropAnimation {
  bool running{false};
  loom::PropValue from;
  loom::PropValue to;
  double start{0};
};

struct LoomTransitions::ViewState {
  Config config;
  /** The committed value of each paint key (`kPaintKeys` order), and whether it is known. */
  std::array<loom::PropValue, kPaintKeys.size()> values;
  std::array<bool, kPaintKeys.size()> known{};
  std::array<PropAnimation, kPaintKeys.size()> animations;
  /** Made by `configureNext` for one animation: dropped once it has run. */
  bool ephemeral{false};
  bool hasFrame{false};
  FrameOp frame{};
  bool frameRunning{false};
  FrameOp frameFrom{};
  double frameStart{0};
  /** The sizes of a paragraph's text move with the frame's timing. */
  bool textRunning{false};
  loom::TextContent textFrom;
  loom::TextContent textTo;
  double textStart{0};

  loom::TextContent currentText(double now) const {
    return textRunning ? loom::TextContent::between(textFrom, textTo, config.progress(now - textStart)) : textTo;
  }

  /** Takes what a commit published besides the sizes (a color). Other sizes come with their own batch. */
  void refreshText(Tag tag, const loom::MountGeometry& geometry) {
    if (const auto text = geometry.textOf(tag); text.hasSizesOf(textTo)) {
      textTo = text;
    }
  }

  /** Moves the text sizes from what the view draws to those of `to`; returns what it draws now. */
  loom::TextContent startText(const loom::TextContent& previous, const loom::TextContent& to, double now) {
    textFrom = textRunning ? currentText(now) : previous;
    textTo = to;
    textRunning = true;
    textStart = now + config.delay;
    return textFrom;
  }

  loom::PropValue currentValue(size_t index, double now) const {
    const auto& animation = animations[index];
    if (!animation.running) {
      return values[index];
    }
    return interpolate(
        kPaintKeys[index], animation.from, animation.to, config.timingOf(index).progress(now - animation.start));
  }

  FrameOp currentFrame(double now) const {
    if (!frameRunning) {
      return frame;
    }
    const double p = config.progress(now - frameStart);
    auto out = frame;
    out.frame.x = static_cast<float>(mix(frameFrom.frame.x, frame.frame.x, p));
    out.frame.y = static_cast<float>(mix(frameFrom.frame.y, frame.frame.y, p));
    out.frame.width = static_cast<float>(mix(frameFrom.frame.width, frame.frame.width, p));
    out.frame.height = static_cast<float>(mix(frameFrom.frame.height, frame.frame.height, p));
    return out;
  }

  /** The animation of its text stops here: the view draws the committed content. */
  void settleText(Tag tag, loom::MountBatch& batch, const loom::MountGeometry& geometry) {
    if (!textRunning) {
      return;
    }
    const auto committed = geometry.textOf(tag);
    batch.setText(tag, committed ? committed : textTo);
    textRunning = false;
  }

  bool running() const {
    if (frameRunning || textRunning) {
      return true;
    }
    for (const auto& animation : animations) {
      if (animation.running) {
        return true;
      }
    }
    return false;
  }

  bool sameFrame(const FrameOp& op) const {
    return op.frame.x == frame.frame.x && op.frame.y == frame.frame.y && op.frame.width == frame.frame.width &&
        op.frame.height == frame.frame.height;
  }

  /** Moves toward `op` from the frame on screen; writes that frame into `op`. */
  void startFrame(FrameOp& op, double now) {
    frameFrom = currentFrame(now);
    frame = op;
    frameRunning = true;
    frameStart = now + config.delay;
    op.frame.x = frameFrom.frame.x;
    op.frame.y = frameFrom.frame.y;
    op.frame.width = frameFrom.frame.width;
    op.frame.height = frameFrom.frame.height;
  }

  void record(const loom::Props& props) {
    for (size_t i = 0; i < kPaintKeys.size(); ++i) {
      if (const auto* value = props.get(kPaintKeys[i])) {
        values[i] = *value;
        known[i] = true;
      }
    }
  }
};

struct LoomTransitions::TextAnimation {
  SurfaceId surface{};
  PropAnimation animation;
  Config::Timing timing;

  loom::PropValue current(double now) const {
    return animation.running
        ? interpolate(loom::Key::Color, animation.from, animation.to, timing.progress(now - animation.start))
        : animation.to;
  }
};

struct LoomTransitions::Surface {
  std::unordered_map<Tag, std::unique_ptr<ViewState>> views;
  /** Views without `transition` moving with one (frame only); dropped when they settle. */
  std::unordered_map<Tag, std::unique_ptr<ViewState>> followers;
  /** The last frame sent for every view, so a follower knows where it starts. */
  std::unordered_map<Tag, FrameOp> frames;
  /** How many of `views` animate a text (an upper bound: a view deleted meanwhile still counts until the next frame). */
  size_t runningTexts{0};
};

LoomTransitions::LoomTransitions(Host host) : host_(std::move(host)) {}

namespace {
/** Followers of every instance that animate a text. */
std::atomic<int> gFollowingTexts{0};
/** Views of every instance held for their delete animation. */
std::atomic<int> gHeldViews{0};
} // namespace

LoomTransitions::~LoomTransitions() {
  gFollowingTexts.fetch_sub(followingTexts_, std::memory_order_relaxed);
  gHeldViews.fetch_sub(static_cast<int>(heldViews_.size()), std::memory_order_relaxed);
}

namespace {
LoomTransitions::NextPart nextPartOf(const folly::dynamic& config, const char* name, double fallbackDuration, bool& any) {
  LoomTransitions::NextPart part;
  part.duration = fallbackDuration;
  const auto* value = config.get_ptr(name);
  if (value == nullptr || !value->isObject()) {
    return part;
  }
  part.present = true;
  any = true;
  if (const auto* duration = value->get_ptr("duration"); duration != nullptr && duration->isNumber()) {
    part.duration = std::max(0.0, duration->asDouble()) / 1000.0;
  }
  if (const auto* delay = value->get_ptr("delay"); delay != nullptr && delay->isNumber()) {
    part.delay = std::max(0.0, delay->asDouble()) / 1000.0;
  }
  if (const auto* type = value->get_ptr("type"); type != nullptr && type->isString()) {
    part.type = type->getString();
  }
  if (const auto* property = value->get_ptr("property"); property != nullptr && property->isString()) {
    part.property = property->getString();
  }
  if (const auto* damping = value->get_ptr("springDamping"); damping != nullptr && damping->isNumber()) {
    part.springDamping = damping->asDouble();
  }
  return part;
}
} // namespace

bool LoomTransitions::parseNext(const folly::dynamic& config, NextAnimation& out) {
  if (!config.isObject()) {
    return false;
  }
  double total = 0.3;
  if (const auto* duration = config.get_ptr("duration"); duration != nullptr && duration->isNumber()) {
    total = std::max(0.0, duration->asDouble()) / 1000.0;
  }
  bool any = false;
  out.create = nextPartOf(config, "create", total, any);
  out.update = nextPartOf(config, "update", total, any);
  out.remove = nextPartOf(config, "delete", total, any);
  return true;
}

namespace {
std::mutex gNextMutex;
std::optional<LoomTransitions::NextAnimation> gNext;
} // namespace

void LoomTransitions::armNext(NextAnimation next) {
  loom::watchTextSizes();
  LoomFunction<void()> previous;
  {
    std::lock_guard<std::mutex> lock(gNextMutex);
    if (gNext) {
      previous = std::move(gNext->onEnd); // replaced before its commit: it ends at once
    }
    gNext = std::move(next);
    loom::keepPreviousFrames(true);
  }
  if (previous) {
    previous();
  }
}

bool LoomTransitions::applyNext(
    SurfaceId surfaceId,
    loom::MountBatch& batch,
    const loom::MountGeometry& geometry,
    double now) {
  using loom::MountOp;
  bool hasCreate = false;
  bool hasLayout = false;
  bool hasRemove = false;
  for (size_t index = 0; index < batch.size(); ++index) {
    const auto op = batch.op(index);
    hasCreate = hasCreate || op == MountOp::Create;
    hasLayout = hasLayout || op == MountOp::Layout;
    hasRemove = hasRemove || op == MountOp::Remove;
  }
  NextAnimation next;
  {
    std::lock_guard<std::mutex> nextLock(gNextMutex);
    if (!gNext || !(hasCreate || hasLayout || hasRemove)) {
      if (!gNext) {
        loom::keepPreviousFrames(false);
      }
      return false;
    }
    next = std::move(*gNext);
    gNext.reset();
    loom::keepPreviousFrames(false);
  }

  double latest = now;
  bool started = false;
  const auto configOf = [](const NextPart& part, bool layout) {
    Config config;
    config.duration = part.duration;
    config.delay = part.delay;
    config.layout = layout;
    config.paint.fill(!layout);
    if (part.type == "spring") {
      config.spring = std::max(part.springDamping, 0.05);
    } else if (part.type == "linear") {
      config.linear = true;
    } else if (part.type == "easeIn") {
      config.easing = {0.42, 0, 1, 1};
    } else if (part.type == "easeOut") {
      config.easing = {0, 0, 0.58, 1};
    } else if (part.type == "keyboard") {
      config.easing = {0.17, 0.59, 0.4, 0.77};
    } else {
      config.easing = {0.42, 0, 0.58, 1};
    }
    return config;
  };
  if (!instant()) {
    auto& surface = surfaces_[surfaceId];
    std::unordered_set<Tag> created;
    std::unordered_set<Tag> deleted;
    for (size_t index = 0; index < batch.size(); ++index) {
      if (batch.op(index) == MountOp::Create) {
        created.insert(batch.tag(index));
      } else if (batch.op(index) == MountOp::Delete) {
        deleted.insert(batch.tag(index));
      }
    }
    // A view laid out again moves and resizes from the frame it had.
    if (next.update.present) {
      const auto config = configOf(next.update, true);
      // A view with a `transition` of its own moves with that.
      const auto hasOwn = [&surface](Tag tag) {
        const auto own = surface.views.find(tag);
        return own != surface.views.end() && !own->second->ephemeral && own->second->config.layout;
      };
      for (size_t index = 0; index < batch.size(); ++index) {
        if (batch.op(index) != MountOp::Layout || created.count(batch.tag(index)) != 0 || hasOwn(batch.tag(index))) {
          continue;
        }
        auto layout = frameOpAt(batch, index);
        const auto previous = geometry.previousFrameOf(layout.tag);
        if (!previous ||
            (std::abs(previous->x - layout.frame.x) < 0.01f && std::abs(previous->y - layout.frame.y) < 0.01f &&
             std::abs(previous->width - layout.frame.width) < 0.01f &&
             std::abs(previous->height - layout.frame.height) < 0.01f)) {
          continue;
        }
        auto state = std::make_unique<ViewState>();
        state->config = config;
        state->frame = layout;
        state->frame.frame.x = previous->x;
        state->frame.frame.y = previous->y;
        state->frame.frame.width = previous->width;
        state->frame.frame.height = previous->height;
        state->hasFrame = true;
        state->startFrame(layout, now);
        batch.setFrame(index, layout.frame);
        auto& slot = surface.followers[layout.tag];
        if (slot != nullptr && slot->textRunning) {
          state->startText(slot->currentText(now), slot->textTo, now); // goes on from the size on screen
          batch.setText(layout.tag, state->textFrom);
        }
        slot = std::move(state);
        latest = std::max(latest, now + config.delay + config.duration);
        started = true;
      }
      for (const Tag tag : geometry.resizedTexts()) {
        if (hasOwn(tag)) {
          continue;
        }
        auto& state = surface.followers[tag];
        if (state == nullptr) {
          state = std::make_unique<ViewState>();
          state->config = config;
        }
        batch.setText(tag, state->startText(geometry.previousTextOf(tag), geometry.textOf(tag), now));
        latest = std::max(latest, now + config.delay + config.duration);
        started = true;
      }
      countFollowingTexts();
    }
    // A view created fades or scales in.
    if (next.create.present) {
      const auto config = configOf(next.create, false);
      const bool scale = next.create.property != "opacity";
      for (size_t index = 0; index < batch.size(); ++index) {
        if (batch.op(index) != MountOp::Create) {
          continue;
        }
        loom::Props props = batch.props(index);
        auto state = std::make_unique<ViewState>();
        state->config = config;
        state->ephemeral = true;
        state->record(props);
        if (!scale) {
          const auto* shown = props.get(loom::Key::Opacity);
          const double target = shown != nullptr && shown->isNumber() ? shown->asNumber() : 1.0;
          state->values[0] = loom::PropValue(target);
          state->known[0] = true;
          state->animations[0] = PropAnimation{true, loom::PropValue(0.0), loom::PropValue(target), now + config.delay};
          props.set(loom::Key::Opacity, loom::PropValue(0.0));
        } else {
          const auto* shown = props.get(loom::Key::Transform);
          if (shown != nullptr && shown->isTransform()) {
            const auto operations = shown->asTransform().operations();
            if (std::any_of(operations.begin(), operations.end(), [](const auto& op) { return isMatrixOp(op.op); })) {
              continue;
            }
          }
          const auto kind = scaleKind(next.create.property);
          const auto target = scaleTransform(shown, kind, 1);
          const auto from = scaleTransform(shown, kind, 0);
          state->values[3] = target;
          state->known[3] = true;
          state->animations[3] = PropAnimation{true, from, target, now + config.delay};
          props.set(loom::Key::Transform, from);
        }
        const Tag tag = batch.tag(index);
        batch.setProps(index, std::move(props));
        surface.views[tag] = std::move(state);
        latest = std::max(latest, now + config.delay + config.duration);
        started = true;
      }
    }
    // A view removed stays, fading or scaling out, and is removed when that has run. Only a removal that moves no
    // other view of its parent (so its indices still hold when it runs later) is held.
    if (next.remove.present && !deleted.empty()) {
      std::unordered_set<Tag> parents;
      bool removesAny = false;
      for (size_t index = 0; index < batch.size(); ++index) {
        if (batch.op(index) == MountOp::Remove && deleted.count(batch.tag(index)) != 0) {
          parents.insert(batch.parentTag(index));
          removesAny = true;
        }
      }
      bool eligible = removesAny;
      for (size_t index = 0; index < batch.size(); ++index) {
        if (batch.op(index) == MountOp::Insert) {
          eligible = eligible && parents.count(batch.parentTag(index)) == 0;
        } else if (batch.op(index) == MountOp::Remove) {
          eligible = eligible && (deleted.count(batch.tag(index)) != 0 || parents.count(batch.parentTag(index)) == 0);
        }
      }
      if (eligible) {
        const auto config = configOf(next.remove, false);
        const bool scale = next.remove.property != "opacity";
        std::vector<bool> take(batch.size(), false);
        for (size_t index = 0; index < batch.size(); ++index) {
          const auto op = batch.op(index);
          const bool removed = op == MountOp::Remove && deleted.count(batch.tag(index)) != 0;
          if (!removed && op != MountOp::Delete) {
            continue;
          }
          take[index] = true;
          if (removed && deleted.count(batch.parentTag(index)) == 0) {
            // The root of a removed subtree is the view that animates.
            auto state = std::make_unique<ViewState>();
            state->config = config;
            state->ephemeral = true;
            if (!scale) {
              state->values[0] = loom::PropValue(0.0);
              state->known[0] = true;
              state->animations[0] = PropAnimation{true, loom::PropValue(1.0), loom::PropValue(0.0), now + config.delay};
            } else {
              const auto kind = scaleKind(next.remove.property);
              state->values[3] = scaleTransform(nullptr, kind, 0);
              state->known[3] = true;
              state->animations[3] =
                  PropAnimation{true, scaleTransform(nullptr, kind, 1), scaleTransform(nullptr, kind, 0), now + config.delay};
            }
            surface.views[batch.tag(index)] = std::move(state);
          }
        }
        auto held = batch.extract([&take](size_t index) { return take[index]; });
        for (size_t index = 0; index < held.size(); ++index) {
          if (held.op(index) == MountOp::Remove && deleted.count(held.parentTag(index)) == 0) {
            hold(held.parentTag(index), held.tag(index), held.childIndex(index));
          }
        }
        const double at = now + config.delay + config.duration;
        heldRemovals_.push_back(HeldRemoval{surfaceId, std::move(held), at});
        latest = std::max(latest, at);
        started = true;
      }
    }
  }
  if (next.onEnd) {
    pendingEnds_.push_back(PendingEnd{started ? latest : now, std::move(next.onEnd)});
    started = true;
  }
  return started;
}

bool LoomTransitions::used() {
  return transitionKey() != 0;
}

void LoomTransitions::dropInactiveSurfaces(SurfaceId surfaceId) {
  if (surfaces_.size() > 1 && host_.isSurfaceActive) {
    // A stopped surface's frames go with the next batch of another: `frame` only runs while something animates.
    for (auto it = surfaces_.begin(); it != surfaces_.end();) {
      it = it->first != surfaceId && !host_.isSurfaceActive(it->first) ? surfaces_.erase(it) : std::next(it);
    }
  }
}

void LoomTransitions::applyNextBatch(
    SurfaceId surfaceId,
    loom::MountBatch& batch,
    const loom::MountGeometry& geometry) {
  std::vector<HeldRemoval> released;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    dropInactiveSurfaces(surfaceId);
    released = releaseHeldInDeleted(batch);
    if (applyNext(surfaceId, batch, geometry, nowSeconds())) {
      ensureRunning();
    }
    mapIndices(batch);
  }
  applyRemovals(released);
}

bool LoomTransitions::holdsViews() {
  return gHeldViews.load(std::memory_order_relaxed) > 0;
}

void LoomTransitions::aroundHeld(loom::MountBatch& batch) {
  std::vector<HeldRemoval> released;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    released = releaseHeldInDeleted(batch);
    mapIndices(batch);
  }
  applyRemovals(released);
}

/** React removed `tag` from place `index` of `parent`; it stays there natively. */
void LoomTransitions::hold(Tag parent, Tag tag, size_t index) {
  auto place = heldViews_.end();
  for (auto view = heldViews_.begin(); view != heldViews_.end(); ++view) {
    if (view->parent == parent && view->before > index) {
      --view->before;
      if (place == heldViews_.end()) {
        place = view;
      }
    }
  }
  heldViews_.insert(place, HeldView{parent, tag, index});
  gHeldViews.fetch_add(1, std::memory_order_relaxed);
}

/** The native place of React's child index `index`, for a child put there or taken from there now. */
size_t LoomTransitions::nativeIndex(Tag parent, size_t index, bool insert) {
  size_t native = index;
  for (auto& view : heldViews_) {
    if (view.parent != parent) {
      continue;
    }
    if (insert ? view.before < index : view.before <= index) {
      ++native;
    } else {
      view.before += insert ? 1 : -1;
    }
  }
  return native;
}

void LoomTransitions::mapIndices(loom::MountBatch& batch) {
  if (heldViews_.empty() || batch.size() == 0) {
    return;
  }
  for (auto& operation : batch.internalBatch().operations) {
    if (auto* remove = std::get_if<DirectRemoveOperation>(&operation)) {
      remove->index = nativeIndex(remove->parentTag, remove->index, false);
    } else if (auto* insert = std::get_if<DirectInsertOperation>(&operation)) {
      insert->index = nativeIndex(insert->parentTag, insert->index, true);
    }
  }
}

/** The removal runs now: its views leave the places they have natively. */
void LoomTransitions::placeHeld(HeldRemoval& removal) {
  for (auto& operation : removal.batch.internalBatch().operations) {
    auto* remove = std::get_if<DirectRemoveOperation>(&operation);
    if (remove == nullptr) {
      continue;
    }
    size_t earlier = 0;
    for (auto view = heldViews_.begin(); view != heldViews_.end(); ++view) {
      if (view->parent != remove->parentTag) {
        continue;
      }
      if (view->tag == remove->tag) {
        remove->index = view->before + earlier;
        heldViews_.erase(view);
        gHeldViews.fetch_sub(1, std::memory_order_relaxed);
        break;
      }
      ++earlier;
    }
  }
}

/** A deleted parent takes the views it still holds with it, first. */
std::vector<LoomTransitions::HeldRemoval> LoomTransitions::releaseHeldInDeleted(const loom::MountBatch& batch) {
  std::vector<HeldRemoval> released;
  for (size_t index = 0; index < batch.size() && !heldViews_.empty(); ++index) {
    if (batch.op(index) != loom::MountOp::Delete) {
      continue;
    }
    const Tag parent = batch.tag(index);
    for (auto removal = heldRemovals_.begin(); removal != heldRemovals_.end();) {
      bool inParent = false;
      for (size_t i = 0; i < removal->batch.size() && !inParent; ++i) {
        inParent = removal->batch.op(i) == loom::MountOp::Remove && removal->batch.parentTag(i) == parent;
      }
      if (!inParent) {
        ++removal;
        continue;
      }
      placeHeld(*removal);
      if (auto surface = surfaces_.find(removal->surface); surface != surfaces_.end()) {
        for (size_t i = 0; i < removal->batch.size(); ++i) {
          surface->second.views.erase(removal->batch.tag(i));
        }
      }
      released.push_back(std::move(*removal));
      removal = heldRemovals_.erase(removal);
    }
  }
  return released;
}

void LoomTransitions::applyRemovals(std::vector<HeldRemoval>& removals) {
  for (auto& removal : removals) {
    if (!host_.isSurfaceActive || host_.isSurfaceActive(removal.surface)) {
      host_.applyBatch(removal.surface, std::move(removal.batch));
    }
  }
}

void LoomTransitions::processBatch(SurfaceId surfaceId, loom::MountBatch& batch, const loom::MountGeometry& geometry) {
  using loom::MountOp;
  const auto key = transitionKey();
  if (key == 0) {
    return;
  }
  loom::watchTextSizes();
  std::lock_guard<std::mutex> lock(mutex_);
  dropInactiveSurfaces(surfaceId);
  const double now = nowSeconds();
  bool started = false;
  auto& surface = surfaces_[surfaceId];
  auto& views = surface.views;
  /** Layout ops of views without `transition`, with the frame they had before this batch. */
  std::vector<Moved> moved;
  /** Views whose frame animation started here, and the config their followers take. */
  std::vector<std::pair<Tag, Config>> triggers;
  /** Views that got `transition`, or a new `id`, in this batch: they take their values at once. */
  std::unordered_set<Tag> fresh;

  for (size_t index = 0; index < batch.size(); ++index) {
    const Tag tag = batch.tag(index);
    switch (batch.op(index)) {
      case MountOp::Create: {
        const auto& props = batch.props(index);
        if (const auto* value = props.get(key)) {
          auto state = std::make_unique<ViewState>();
          state->config = Config::parse(*value);
          state->record(props);
          views[tag] = std::move(state);
          fresh.insert(tag);
        }
        break;
      }
      case MountOp::UpdateProps: {
        const auto& props = batch.props(index);
        const auto* value = props.get(key);
        if (value == nullptr) {
          if (const auto* full = geometry.propsOf(tag)) {
            value = full->get(key);
          }
        }
        auto found = views.find(tag);
        if (value == nullptr || value->isNull()) {
          if (found != views.end()) {
            found->second->settleText(tag, batch, geometry);
            views.erase(found); // `transition` removed: the commit's values apply at once
          }
          break;
        }
        if (found == views.end()) {
          auto state = std::make_unique<ViewState>();
          state->config = Config::parse(*value);
          if (const auto* full = geometry.propsOf(tag)) {
            state->record(*full);
          }
          state->record(props);
          views[tag] = std::move(state);
          fresh.insert(tag);
          break; // the first commit with `transition` has no previous value to animate from
        }
        auto config = Config::parse(*value);
        if (config.id != found->second->config.id) {
          auto state = std::make_unique<ViewState>();
          state->config = config;
          if (const auto* full = geometry.propsOf(tag)) {
            state->record(*full);
          }
          state->record(props);
          found->second->settleText(tag, batch, geometry);
          found->second = std::move(state);
          fresh.insert(tag);
          break; // a new id: this commit's values apply at once
        }
        auto& state = *found->second;
        state.config = config;
        loom::Props rewritten = props;
        bool changed = false;
        for (size_t i = 0; i < kPaintKeys.size(); ++i) {
          const auto* next = i == kTextColorIndex ? nullptr : props.get(kPaintKeys[i]);
          if (next == nullptr) {
            continue;
          }
          auto& animation = state.animations[i];
          if (!state.config.paint[i] || !state.known[i] || loom::isBound(tag, kPaintKeys[i])) {
            animation.running = false;
            state.values[i] = *next;
            state.known[i] = true;
            continue;
          }
          if (*next == state.values[i]) {
            if (animation.running) {
              rewritten.set(kPaintKeys[i], state.currentValue(i, now)); // keep the frame on screen
              changed = true;
            }
            continue;
          }
          const auto from = state.currentValue(i, now);
          state.values[i] = *next;
          if (!interpolatable(kPaintKeys[i], from, *next)) {
            animation.running = false;
            continue;
          }
          animation = PropAnimation{true, from, *next, now + state.config.timingOf(i).delay};
          rewritten.set(kPaintKeys[i], from);
          changed = true;
          started = true;
        }
        if (changed) {
          batch.setProps(index, std::move(rewritten));
        }
        break;
      }
      case MountOp::Layout: {
        auto op = frameOpAt(batch, index);
        auto cached = surface.frames.find(tag);
        std::optional<FrameOp> previous;
        if (cached != surface.frames.end()) {
          previous = cached->second;
          cached->second = op;
        } else {
          surface.frames.emplace(tag, op);
        }
        auto found = views.find(tag);
        if (found == views.end()) {
          moved.push_back(Moved{index, op, previous});
          break;
        }
        auto& state = *found->second;
        if (!state.hasFrame || !state.config.layout) {
          state.frame = op;
          state.hasFrame = true;
          state.frameRunning = false;
          break;
        }
        if (state.sameFrame(op)) {
          if (state.frameRunning) {
            batch.setFrame(index, state.currentFrame(now).frame);
          }
          state.frame.parentTag = op.parentTag;
          break;
        }
        state.startFrame(op, now);
        batch.setFrame(index, op.frame);
        triggers.emplace_back(tag, state.config);
        started = true;
        break;
      }
      case MountOp::Insert: {
        if (!batch.frame(index)) {
          break;
        }
        const auto op = frameOpAt(batch, index);
        surface.frames[tag] = op;
        auto found = views.find(tag);
        if (found != views.end()) {
          found->second->frame = op;
          found->second->hasFrame = true;
        }
        break;
      }
      case MountOp::Delete:
        views.erase(tag);
        surface.followers.erase(tag);
        surface.frames.erase(tag);
        break;
      default:
        break;
    }
  }
  if (!triggers.empty()) {
    started = follow(surface, batch, moved, triggers, geometry, now) || started;
  } else {
    for (const auto& entry : moved) {
      stopFollowing(surface, entry.op.tag, batch, geometry); // a later commit moved it on its own
    }
  }
  if (!views.empty()) {
    started = resizeTexts(surface, batch, geometry, fresh, now) || started;
  }
  if (started) {
    ensureRunning();
  }
}

bool LoomTransitions::followsTexts() {
  return gFollowingTexts.load(std::memory_order_relaxed) > 0;
}

void LoomTransitions::countFollowingTexts() {
  int count = 0;
  for (const auto& surface : surfaces_) {
    for (const auto& follower : surface.second.followers) {
      count += follower.second->textRunning ? 1 : 0;
    }
  }
  gFollowingTexts.fetch_add(count - followingTexts_, std::memory_order_relaxed);
  followingTexts_ = count;
}

void LoomTransitions::continueTexts(SurfaceId surfaceId, loom::MountBatch& batch, const loom::MountGeometry& geometry) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto surface = surfaces_.find(surfaceId);
  if (surface == surfaces_.end()) {
    return;
  }
  const double now = nowSeconds();
  const auto resized = geometry.resizedTexts();
  for (auto& [tag, state] : surface->second.followers) {
    if (!state->textRunning) {
      continue;
    }
    if (std::find(resized.begin(), resized.end(), tag) != resized.end() &&
        !geometry.textOf(tag).hasSizesOf(state->textTo)) {
      state->textRunning = false; // this commit gave it other sizes: they apply at once
      continue;
    }
    state->refreshText(tag, geometry);
    batch.setText(tag, state->currentText(now));
  }
  countFollowingTexts();
}

void LoomTransitions::stopFollowing(
    Surface& surface,
    Tag tag,
    loom::MountBatch& batch,
    const loom::MountGeometry& geometry) {
  const auto found = surface.followers.find(tag);
  if (found != surface.followers.end()) {
    found->second->settleText(tag, batch, geometry);
    surface.followers.erase(found);
  }
}

bool LoomTransitions::resizeTexts(
    Surface& surface,
    loom::MountBatch& batch,
    const loom::MountGeometry& geometry,
    const std::unordered_set<Tag>& fresh,
    double now) {
  bool started = false;
  const auto resized = geometry.resizedTexts();
  for (const Tag tag : resized) {
    const auto found = surface.views.find(tag);
    if (found == surface.views.end() || !found->second->config.layout || fresh.count(tag) != 0) {
      continue;
    }
    if (!found->second->textRunning) {
      ++surface.runningTexts;
    }
    batch.setText(tag, found->second->startText(geometry.previousTextOf(tag), geometry.textOf(tag), now));
    started = true;
  }
  if (surface.runningTexts > 0) {
    // This commit may have published a running text again (its color, its box): it goes on toward that content.
    for (auto& [tag, state] : surface.views) {
      if (!state->textRunning || std::find(resized.begin(), resized.end(), tag) != resized.end()) {
        continue;
      }
      state->refreshText(tag, geometry);
      batch.setText(tag, state->currentText(now));
    }
  }
  return started;
}

std::optional<loom::PropValue> LoomTransitions::textColor(
    SurfaceId surfaceId,
    Tag tag,
    const loom::PropValue& from,
    const loom::PropValue& to,
    const loom::PropValue& transition) {
  const auto config = Config::parse(transition);
  const auto timing = config.timingOf(kTextColorIndex);
  std::lock_guard<std::mutex> lock(mutex_);
  const double now = nowSeconds();
  auto found = texts_.find(tag);
  // From the color on screen: a change during an animation continues from where it is.
  const auto shown = found != texts_.end() && found->second.surface == surfaceId && found->second.animation.running
      ? found->second.current(now)
      : from;
  if (!config.paint[kTextColorIndex] || (timing.duration <= 0 && timing.delay <= 0) ||
      !interpolatable(loom::Key::Color, shown, to)) {
    if (found != texts_.end()) {
      texts_.erase(found);
    }
    return std::nullopt;
  }
  texts_[tag] = TextAnimation{surfaceId, PropAnimation{true, shown, to, now + timing.delay}, timing};
  ensureRunning();
  return shown;
}

bool LoomTransitions::follow(
    Surface& surface,
    loom::MountBatch& batch,
    std::vector<Moved>& moved,
    const std::vector<std::pair<Tag, Config>>& triggers,
    const loom::MountGeometry& geometry,
    double now) {
  // The containers a trigger's size change can push: its parent and every ancestor above it.
  std::unordered_map<Tag, const Config*> containers;
  for (const auto& [tag, config] : triggers) {
    for (Tag parent = geometry.parentOf(tag); parent != 0; parent = geometry.parentOf(parent)) {
      if (!containers.emplace(parent, &config).second) {
        break;
      }
    }
  }
  static const auto kAbsolute = loom::PropValue("absolute");
  bool started = false;
  for (auto& entry : moved) {
    auto& op = entry.op;
    // The mounted parent too: a flattened (layout-only) parent moves its children's native frames.
    auto container = containers.find(op.parentTag);
    if (container == containers.end()) {
      container = containers.find(geometry.parentOf(op.tag));
    }
    if (container == containers.end()) {
      stopFollowing(surface, op.tag, batch, geometry);
      continue;
    }
    // An absolutely positioned view is never pushed by a sibling's size: it moved on its own (a recycled list cell
    // placed by a virtualized list) and takes its new frame at once.
    if (const auto* props = geometry.propsOf(op.tag); props != nullptr) {
      if (const auto* position = props->get(loom::Key::Position); position != nullptr && *position == kAbsolute) {
        stopFollowing(surface, op.tag, batch, geometry);
        continue;
      }
    }
    auto found = surface.followers.find(op.tag);
    if (found == surface.followers.end()) {
      if (!entry.previous) {
        continue; // first frame: nothing to move from
      }
      auto state = std::make_unique<ViewState>();
      state->frame = *entry.previous;
      state->hasFrame = true;
      found = surface.followers.emplace(op.tag, std::move(state)).first;
    }
    auto& state = *found->second;
    state.config = *container->second;
    state.startFrame(op, now);
    batch.setFrame(entry.index, op.frame);
    if (const auto previous = geometry.previousTextOf(op.tag)) {
      batch.setText(op.tag, state.startText(previous, geometry.textOf(op.tag), now));
    } else if (state.textRunning) {
      state.refreshText(op.tag, geometry);
      batch.setText(op.tag, state.currentText(now));
    }
    started = true;
  }
  countFollowingTexts();
  return started;
}

void LoomTransitions::ensureRunning() {
  if (running_) {
    return;
  }
  running_ = true;
  std::weak_ptr<LoomTransitions> weak = weak_from_this();
  subscription_ = loom::onDisplayFrame([weak](double) {
    if (auto self = weak.lock()) {
      self->frame();
    }
  });
}

bool LoomTransitions::stepFrame(ViewState& state, loom::MountBatch& batch, double now) {
  if (!state.frameRunning) {
    return false;
  }
  if (now < state.frameStart) {
    return true;
  }
  const bool done = now - state.frameStart >= state.config.duration;
  const auto shown = done ? state.frame : state.currentFrame(now);
  batch.appendLayout(shown.tag, shown.parentTag, shown.frame);
  state.frameRunning = !done;
  return !done;
}

bool LoomTransitions::stepText(Tag tag, ViewState& state, loom::MountBatch& batch, double now) {
  if (!state.textRunning) {
    return false;
  }
  if (now < state.textStart) {
    return true;
  }
  const bool done = now - state.textStart >= state.config.duration;
  batch.setText(tag, done ? state.textTo : state.currentText(now));
  if (done) {
    state.textRunning = false;
    state.textFrom = {};
    state.textTo = {};
  }
  return !done;
}

void LoomTransitions::frame() {
  std::vector<std::pair<Tag, loom::Props>> paint;
  std::vector<std::pair<SurfaceId, loom::MountBatch>> frames;
  std::vector<std::tuple<SurfaceId, Tag, loom::Props>> texts;
  std::vector<HeldRemoval> dueRemovals;
  std::vector<LoomFunction<void()>> ends;
  loom::Subscription stopped;
  bool running = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const double now = nowSeconds();
    for (auto surface = surfaces_.begin(); surface != surfaces_.end();) {
      if (host_.isSurfaceActive && !host_.isSurfaceActive(surface->first)) {
        surface = surfaces_.erase(surface);
        continue;
      }
      loom::MountBatch batch;
      batch.setAnimationFrame(true);
      auto& surfaceViews = surface->second.views;
      size_t runningTexts = 0;
      for (auto view = surfaceViews.begin(); view != surfaceViews.end();) {
        const Tag tag = view->first;
        auto& state = *view->second;
        loom::Props props;
        for (size_t i = 0; i < kPaintKeys.size(); ++i) {
          auto& animation = state.animations[i];
          if (!animation.running || now < animation.start) {
            running = running || animation.running;
            continue;
          }
          const bool done = now - animation.start >= state.config.timingOf(i).duration;
          props.set(kPaintKeys[i], done ? animation.to : state.currentValue(i, now));
          animation.running = !done;
          running = running || !done;
        }
        if (!props.empty()) {
          paint.emplace_back(tag, std::move(props));
        }
        running = stepFrame(state, batch, now) || running;
        if (state.textRunning) {
          if (stepText(tag, state, batch, now)) {
            ++runningTexts;
            running = true;
          }
        }
        if (state.ephemeral && !state.running()) {
          view = surfaceViews.erase(view);
        } else {
          ++view;
        }
      }
      surface->second.runningTexts = runningTexts;
      auto& followers = surface->second.followers;
      for (auto follower = followers.begin(); follower != followers.end();) {
        const bool moving = stepFrame(*follower->second, batch, now);
        if (stepText(follower->first, *follower->second, batch, now) || moving) {
          running = true;
          ++follower;
        } else {
          follower = followers.erase(follower);
        }
      }
      if (followingTexts_ > 0) {
        countFollowingTexts();
      }
      if (!batch.empty()) {
        frames.emplace_back(surface->first, std::move(batch));
      }
      ++surface;
    }
    for (auto held = heldRemovals_.begin(); held != heldRemovals_.end();) {
      if (now >= held->at) {
        placeHeld(*held);
        dueRemovals.push_back(std::move(*held));
        held = heldRemovals_.erase(held);
      } else {
        running = true;
        ++held;
      }
    }
    for (auto end = pendingEnds_.begin(); end != pendingEnds_.end();) {
      if (now >= end->at) {
        ends.push_back(std::move(end->run));
        end = pendingEnds_.erase(end);
      } else {
        running = true;
        ++end;
      }
    }
    for (auto text = texts_.begin(); text != texts_.end();) {
      auto& animation = text->second.animation;
      if (now < animation.start) {
        running = true;
        ++text;
        continue;
      }
      const bool done = now - animation.start >= text->second.timing.duration;
      loom::Props props;
      props.set(loom::Key::Color, done ? animation.to : text->second.current(now));
      texts.emplace_back(text->second.surface, text->first, std::move(props));
      if (done) {
        text = texts_.erase(text);
      } else {
        running = true;
        ++text;
      }
    }
    if (!running && running_) {
      // Ended outside the lock: the display link is ticking this callback.
      stopped = std::move(subscription_);
      running_ = false;
    }
  }
  if (!paint.empty() && host_.applyPaint) {
    host_.applyPaint(paint);
  }
  for (auto& [surfaceId, batch] : frames) {
    host_.applyBatch(surfaceId, std::move(batch));
  }
  applyRemovals(dueRemovals);
  for (auto& end : ends) {
    end();
  }
  std::vector<Tag> gone;
  for (auto& [surfaceId, tag, props] : texts) {
    if (!host_.applyText || !host_.applyText(surfaceId, tag, std::move(props))) {
      gone.push_back(tag);
    }
  }
  if (!gone.empty()) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto tag : gone) {
      texts_.erase(tag);
    }
  }
}

} // namespace facebook::react
