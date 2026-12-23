/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <cstdint>
#include <react/renderer/loom/core/LoomFunction.h>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace facebook::react {

/**
 * Style math in length props, as CSS strings: viewport units (`50vw`, `vh`, `vmin`, `vmax`), `env()` values and
 * `min()`, `max()`, `clamp()`, `calc()` over them (`'max(env(safe-area-inset-bottom), 12)'`). A string is parsed once
 * (cached by its text) and resolved against the surface's viewport and the window's env values whenever they change.
 */
namespace loom_style_math {

/** What a resolved value depends on: a change re-resolves only the views that read it. */
enum Dependency : uint8_t {
  kViewport = 1 << 0,
  kSafeArea = 1 << 1,
  kKeyboard = 1 << 2,
};

/** The window's env values, in points (`env(safe-area-inset-top)`, `env(keyboard-inset-height)`). */
struct Env {
  double safeTop{0};
  double safeRight{0};
  double safeBottom{0};
  double safeLeft{0};
  double keyboard{0};

  static Env current();
  /** Stores `env`; returns the dependency bits that changed (0: nothing did). */
  static uint8_t set(const Env& env);
  /** True once a style used `env()` or a viewport unit: until then the platform need not report changes. */
  static bool used();
  /** Told the changed dependency bits after a `set` that changed something a style reads (the binding re-lays out). */
  static void setListener(LoomFunction<void(uint8_t changed)> listener);
  /** Called once when a style first reads the keyboard, so the platform starts tracking it. */
  static void setKeyboardRequester(LoomFunction<void()> requester);
};

struct Expression;

/** A parsed length expression: the resolver and what it reads. */
struct Parsed {
  std::shared_ptr<const Expression> expression;
  uint8_t dependencies{0};
  /** A top-level percent Yoga can take: `P%` with an optional lower (`max(A, P%)`, `clamp`) and upper bound. */
  bool percent{false};
  std::shared_ptr<const Expression> lower;
  std::shared_ptr<const Expression> upper;
  float percentValue{0};
  /** Set when the text is not valid: what is wrong and how to write it. */
  std::string error;
};

/** True when `text` is meant as style math (a unit, a function), not a plain length. */
bool looksLikeMath(const std::string& text);

/** The parse of `text`, cached by text. Never null. */
std::shared_ptr<const Parsed> parse(const std::string& text);

/** The value in points with the viewport `width` x `height` and the current env. */
double resolve(const Expression& expression, double width, double height);

} // namespace loom_style_math
} // namespace facebook::react
