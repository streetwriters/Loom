/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomPaint.h"
#include "../core/LoomSources.h"

#include <folly/json.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <stdexcept>
#include <unordered_set>

namespace facebook::react {

/** The part of `LoomSources` a paint program evaluates through. */
struct LoomSourcesAccess {
  using Expr = LoomSources::Expr;
  static uint32_t parse(const folly::dynamic& value, std::vector<Expr>& nodes, std::vector<uint64_t>& sources) {
    return LoomSources::parse(value, nodes, sources);
  }
  static double evaluate(const LoomSources& sources, const std::vector<Expr>& nodes, uint32_t index) {
    return sources.evaluate(nodes, index, true);
  }
  static bool stepFollowers(const std::vector<Expr>& nodes, double dt) {
    return LoomSources::stepFollowers(nodes, dt);
  }
  static const double*& ext() {
    return LoomSources::ext_;
  }
  static std::mutex& mutex(LoomSources& sources) {
    return sources.mutex_;
  }
  static void retain(LoomSources& sources, const std::vector<uint64_t>& keys) {
    sources.retainSources(keys);
  }
  static void release(LoomSources& sources, const std::vector<uint64_t>& keys) {
    sources.releaseSources(keys);
  }
  static void markUsed() {
    LoomSources::used_.store(true, std::memory_order_relaxed);
  }
};

namespace {

// Host-leaf slots of `['ext', index]`.
enum Ext : int {
  kExtWidth = 0,
  kExtHeight,
  kExtClock,
  kExtTouchX,
  kExtTouchY,
  kExtTouchDown,
  kExtTouchVx,
  kExtTouchVy,
  kExtItemX,
  kExtItemY,
  kExtItemAge,
  kExtItemIndex,
  kExtItemCount,
  kExtCount
};

constexpr size_t kMaxTaps = 8;
constexpr size_t kMaxTrail = 48;
constexpr double kMaxLife = 10.0;
constexpr double kMaxBleed = 512;
constexpr size_t kMaxFloats = 1 << 20;

std::string describe(const folly::dynamic& value) {
  try {
    return folly::toJson(value);
  } catch (...) {
    return "<value>";
  }
}

float finite(double value) {
  return std::isfinite(value) ? static_cast<float>(value) : 0.0f;
}

/** A compiled expression: a constant, or a node of the program's `LoomSources` expression table. */
struct Num {
  bool constant{true};
  double value{0};
  uint32_t node{0};
};

struct ColorX {
  enum class Kind : uint8_t { Const, Node, Alpha, Mix } kind{Kind::Const};
  uint32_t argb{0};
  uint32_t node{0};
  std::shared_ptr<ColorX> a;
  std::shared_ptr<ColorX> b;
  Num amount;
};

struct StopX {
  Num position;
  ColorX color;
};

struct PaintX {
  enum class Kind : uint8_t { None, Solid, Linear, Radial, Sweep } kind{Kind::None};
  ColorX color;
  Num x0, y0, x1, y1, radius, start;
  std::vector<StopX> stops;
};

struct StyleX {
  PaintX fill;
  PaintX stroke;
  Num strokeWidth;
  int cap{0};
  int join{0};
  Num shadowBlur, shadowDx, shadowDy;
  ColorX shadowColor;
  bool hasShadow{false};
  Num opacity;
  int blend{0};
};

struct SegX {
  int cmd{0};
  Num p[6];
};

struct ItemX {
  enum class Kind : uint8_t { RRect, Circle, Oval, Line, Arc, Path, Text, Group, Each } kind{Kind::RRect};
  Num n[6];
  bool radii4{false};
  Num r[4];
  bool useCenter{false};
  int rule{0};
  /** Nonzero when the shape or group has press handlers: the id JavaScript gave them. */
  int hit{0};
  std::vector<SegX> path;
  // Text: code points of the string and of the font family, the alignment (0 left, 1 center, 2 right).
  std::vector<float> text;
  std::vector<float> family;
  int align{0};
  // Path effects: the stroke is cut to [trimStart, trimEnd] of its length and dashed.
  bool hasTrim{false};
  Num trimStart, trimEnd;
  std::vector<Num> dash;
  Num dashOffset;
  StyleX style;
  // Group
  Num alpha;
  bool hasTranslate{false}, hasScale{false}, hasRotate{false}, hasOrigin{false}, hasTilt{false};
  Num tx, ty, sx, sy, rotate, ox, oy, rotX, rotY;
  std::shared_ptr<ItemX> clip;
  // Each
  int list{0};
  size_t max{0};
  double life{1.0};
  std::vector<ItemX> items;
};

} // namespace

struct LoomPaint::Program {
  std::vector<LoomSourcesAccess::Expr> nodes;
  std::vector<uint64_t> sources;
  Num bleed[4];
  std::vector<ItemX> below;
  std::vector<ItemX> above;
  /** A `warp` effect: its kind and numbers, evaluated for the platform's shader each frame. */
  bool hasWarp{false};
  bool hasPaint{true};
  /** Frames per second the program asks for while it animates; 0 is the display's rate. */
  double fps{0};
  /** The longest run of constant items in `below` and in `above` as `[start, end)`, and the id platforms key caches by. */
  size_t belowRunStart{0}, belowRunEnd{0};
  size_t aboveRunStart{0}, aboveRunEnd{0};
  uint32_t id{0};
  int warpKind{0};
  Num warpArgs[LoomPaint::kWarpArgs];
  bool clock{false};
  bool touch{false};
  bool hits{false};
  bool lists{false};
  bool followers{false};
};

struct LoomPaint::Touch {
  struct Point {
    double x, y, t;
  };
  double x{0}, y{0}, vx{0}, vy{0}, last{0};
  bool down{false};
  std::deque<Point> taps;
  std::deque<Point> trail;
};

namespace {

using Program = LoomPaint::Program;


// ---- Constant items ------------------------------------------------------------------------------------------

bool isConst(const ColorX& color) {
  switch (color.kind) {
    case ColorX::Kind::Const:
      return true;
    case ColorX::Kind::Node:
      return false;
    case ColorX::Kind::Alpha:
      return color.a != nullptr && isConst(*color.a) && color.amount.constant;
    case ColorX::Kind::Mix:
      return color.a != nullptr && color.b != nullptr && isConst(*color.a) && isConst(*color.b) && color.amount.constant;
  }
  return false;
}

bool isConst(const PaintX& paint) {
  if (paint.kind == PaintX::Kind::None) {
    return true;
  }
  if (!isConst(paint.color) || !paint.x0.constant || !paint.y0.constant || !paint.x1.constant || !paint.y1.constant ||
      !paint.radius.constant || !paint.start.constant) {
    return false;
  }
  for (const auto& stop : paint.stops) {
    if (!stop.position.constant || !isConst(stop.color)) {
      return false;
    }
  }
  return true;
}

bool isConst(const StyleX& style) {
  return isConst(style.fill) && isConst(style.stroke) && style.strokeWidth.constant && style.shadowBlur.constant &&
      style.shadowDx.constant && style.shadowDy.constant && isConst(style.shadowColor) && style.opacity.constant;
}

/** True when the item draws the same in every frame: no number or color of it reads a native value. */
bool isStatic(const ItemX& item) {
  if (item.kind == ItemX::Kind::Each) {
    return false;
  }
  for (const auto& n : item.n) {
    if (!n.constant) {
      return false;
    }
  }
  for (const auto& r : item.r) {
    if (!r.constant) {
      return false;
    }
  }
  for (const auto& seg : item.path) {
    for (const auto& p : seg.p) {
      if (!p.constant) {
        return false;
      }
    }
  }
  if (!item.trimStart.constant || !item.trimEnd.constant || !item.dashOffset.constant) {
    return false;
  }
  for (const auto& d : item.dash) {
    if (!d.constant) {
      return false;
    }
  }
  if (!isConst(item.style) || !item.alpha.constant || !item.tx.constant || !item.ty.constant || !item.sx.constant ||
      !item.sy.constant || !item.rotate.constant || !item.ox.constant || !item.oy.constant || !item.rotX.constant ||
      !item.rotY.constant) {
    return false;
  }
  if (item.clip != nullptr && !isStatic(*item.clip)) {
    return false;
  }
  for (const auto& child : item.items) {
    if (!isStatic(child)) {
      return false;
    }
  }
  return true;
}

size_t weight(const ItemX& item) {
  size_t total = 1;
  for (const auto& child : item.items) {
    total += weight(child);
  }
  return total;
}

/** The longest run of constant items, by shape count; empty when it is too short to be worth keeping drawn. */
void staticRun(const std::vector<ItemX>& items, size_t& start, size_t& end) {
  constexpr size_t kMinWeight = 2;
  size_t bestStart = 0, bestEnd = 0, bestWeight = 0;
  size_t i = 0;
  while (i < items.size()) {
    if (!isStatic(items[i])) {
      ++i;
      continue;
    }
    size_t j = i, w = 0;
    while (j < items.size() && isStatic(items[j])) {
      w += weight(items[j]);
      ++j;
    }
    if (w > bestWeight) {
      bestStart = i;
      bestEnd = j;
      bestWeight = w;
    }
    i = j;
  }
  if (bestWeight < kMinWeight) {
    bestStart = bestEnd = 0;
  }
  start = bestStart;
  end = bestEnd;
}

struct Compiler {
  Program& program;
  bool inEach{false};
  bool eachCompiled{false};

  folly::dynamic rewrite(const folly::dynamic& value) {
    if (!value.isArray() || value.empty() || !value[0].isString()) {
      return value;
    }
    const auto& op = value[0].getString();
    const auto field = [&](const char* const* names, size_t count, const char* what) {
      if (value.size() != 2 || !value[1].isString()) {
        throw std::invalid_argument(std::string("expected ['") + what + "', field], got " + describe(value));
      }
      for (size_t i = 0; i < count; ++i) {
        if (value[1].getString() == names[i]) {
          return static_cast<int>(i);
        }
      }
      throw std::invalid_argument(std::string("unknown ") + what + " field in " + describe(value));
    };
    if (op == "size") {
      if (value.size() != 2 || !value[1].isNumber()) {
        throw std::invalid_argument("expected ['size', 0|1], got " + describe(value));
      }
      return folly::dynamic::array("ext", static_cast<int64_t>(value[1].asInt() == 0 ? kExtWidth : kExtHeight));
    }
    if (op == "clock") {
      program.clock = true;
      return folly::dynamic::array("ext", static_cast<int64_t>(kExtClock));
    }
    if (op == "touch") {
      static const char* const names[] = {"x", "y", "down", "vx", "vy"};
      program.touch = true;
      return folly::dynamic::array("ext", static_cast<int64_t>(kExtTouchX + field(names, 5, "touch")));
    }
    if (op == "item") {
      if (!inEach) {
        throw std::invalid_argument("['item', ...] is only valid inside an each body");
      }
      static const char* const names[] = {"x", "y", "age", "index", "count"};
      return folly::dynamic::array("ext", static_cast<int64_t>(kExtItemX + field(names, 5, "item")));
    }
    if (inEach && (op == "timing" || op == "spring")) {
      throw std::invalid_argument("'" + op + "' cannot be used inside an each body");
    }
    folly::dynamic out = folly::dynamic::array(op);
    for (size_t i = 1; i < value.size(); ++i) {
      out.push_back(rewrite(value[i]));
    }
    return out;
  }

  Num num(const folly::dynamic& value, double fallback = 0) {
    Num out;
    if (value.isNull()) {
      out.value = fallback;
      return out;
    }
    if (value.isBool()) {
      out.value = value.asBool() ? 1 : 0;
      return out;
    }
    if (value.isNumber()) {
      out.value = value.asDouble();
      return out;
    }
    if (!value.isArray()) {
      throw std::invalid_argument("expected a number or an expression, got " + describe(value));
    }
    out.constant = false;
    out.node = LoomSourcesAccess::parse(rewrite(value), program.nodes, program.sources);
    return out;
  }

  ColorX color(const folly::dynamic& value) {
    ColorX out;
    if (value.isNull()) {
      return out;
    }
    if (value.isNumber()) {
      out.argb = static_cast<uint32_t>(static_cast<int64_t>(value.asDouble()));
      return out;
    }
    if (value.isString()) {
      throw std::invalid_argument("colors must be processed host colors, got " + describe(value));
    }
    if (value.isArray() && value.size() == 3 && value[0].isString() && value[0].getString() == "alpha") {
      out.kind = ColorX::Kind::Alpha;
      out.a = std::make_shared<ColorX>(color(value[1]));
      out.amount = num(value[2]);
      return out;
    }
    if (value.isArray() && value.size() == 4 && value[0].isString() && value[0].getString() == "mix") {
      out.kind = ColorX::Kind::Mix;
      out.a = std::make_shared<ColorX>(color(value[1]));
      out.b = std::make_shared<ColorX>(color(value[2]));
      out.amount = num(value[3]);
      return out;
    }
    out.kind = ColorX::Kind::Node;
    out.node = LoomSourcesAccess::parse(rewrite(value), program.nodes, program.sources);
    return out;
  }

  std::vector<StopX> stops(const folly::dynamic& value) {
    if (!value.isArray()) {
      throw std::invalid_argument("gradient stops must be an array, got " + describe(value));
    }
    std::vector<StopX> out;
    for (const auto& stop : value) {
      if (!stop.isArray() || stop.size() != 2) {
        throw std::invalid_argument("a gradient stop is [position, color], got " + describe(stop));
      }
      out.push_back({num(stop[0]), color(stop[1])});
    }
    return out;
  }

  void point(const folly::dynamic& value, Num& x, Num& y, const char* what) {
    if (!value.isArray() || value.size() != 2) {
      throw std::invalid_argument(std::string(what) + " must be [x, y], got " + describe(value));
    }
    x = num(value[0]);
    y = num(value[1]);
  }

  PaintX paint(const folly::dynamic& value) {
    PaintX out;
    if (value.isNull()) {
      return out;
    }
    if (!value.isObject()) {
      out.kind = PaintX::Kind::Solid;
      out.color = color(value);
      return out;
    }
    const auto* g = value.get_ptr("g");
    if (g == nullptr || !g->isString()) {
      throw std::invalid_argument("a gradient needs a 'g' of linear, radial or sweep, got " + describe(value));
    }
    const auto& kind = g->getString();
    if (kind == "linear") {
      out.kind = PaintX::Kind::Linear;
      point(value["from"], out.x0, out.y0, "from");
      point(value["to"], out.x1, out.y1, "to");
    } else if (kind == "radial") {
      out.kind = PaintX::Kind::Radial;
      point(value["center"], out.x0, out.y0, "center");
      out.radius = num(value["radius"]);
    } else if (kind == "sweep") {
      out.kind = PaintX::Kind::Sweep;
      point(value["center"], out.x0, out.y0, "center");
      out.start = num(value.getDefault("start", 0));
    } else {
      throw std::invalid_argument("unknown gradient '" + kind + "'");
    }
    out.stops = stops(value["stops"]);
    return out;
  }

  static int blendOf(const folly::dynamic& value) {
    if (!value.isString()) {
      return 0;
    }
    const auto& name = value.getString();
    return name == "plus" ? 1 : name == "screen" ? 2 : name == "multiply" ? 3 : 0;
  }

  StyleX style(const folly::dynamic& value) {
    StyleX out;
    if (const auto* fill = value.get_ptr("fill")) {
      out.fill = paint(*fill);
    }
    if (const auto* stroke = value.get_ptr("stroke"); stroke != nullptr && stroke->isObject()) {
      out.stroke = paint(stroke->getDefault("paint", nullptr));
      out.strokeWidth = num(stroke->getDefault("width", 1));
      if (const auto* cap = stroke->get_ptr("cap"); cap != nullptr && cap->isString()) {
        out.cap = cap->getString() == "round" ? 1 : cap->getString() == "square" ? 2 : 0;
      }
      if (const auto* join = stroke->get_ptr("join"); join != nullptr && join->isString()) {
        out.join = join->getString() == "round" ? 1 : join->getString() == "bevel" ? 2 : 0;
      }
    }
    if (const auto* shadow = value.get_ptr("shadow"); shadow != nullptr && shadow->isObject()) {
      out.hasShadow = true;
      out.shadowColor = color(shadow->getDefault("color", 0xff000000));
      out.shadowBlur = num(shadow->getDefault("blur", 0));
      out.shadowDx = num(shadow->getDefault("dx", 0));
      out.shadowDy = num(shadow->getDefault("dy", 0));
    }
    out.opacity = num(value.getDefault("opacity", 1), 1);
    if (const auto* blend = value.get_ptr("blend")) {
      out.blend = blendOf(*blend);
    }
    return out;
  }

  void geometry(ItemX& item, const folly::dynamic& value, const std::string& type) {
    const auto n = [&](size_t i, const char* name, double fallback = 0) {
      item.n[i] = num(value.getDefault(name, fallback), fallback);
    };
    if (type == "rect" || type == "roundRect") {
      item.kind = ItemX::Kind::RRect;
      n(0, "x");
      n(1, "y");
      n(2, "w");
      n(3, "h");
      const auto* radius = value.get_ptr("radius");
      if (type == "roundRect" && radius != nullptr) {
        if (radius->isArray() && radius->size() == 4 && !(*radius)[0].isString()) {
          item.radii4 = true;
          for (size_t i = 0; i < 4; ++i) {
            item.r[i] = num((*radius)[i]);
          }
        } else {
          item.r[0] = num(*radius);
        }
      }
    } else if (type == "circle") {
      item.kind = ItemX::Kind::Circle;
      n(0, "x");
      n(1, "y");
      n(2, "radius");
    } else if (type == "oval") {
      item.kind = ItemX::Kind::Oval;
      n(0, "x");
      n(1, "y");
      n(2, "w");
      n(3, "h");
    } else if (type == "line") {
      item.kind = ItemX::Kind::Line;
      n(0, "x0");
      n(1, "y0");
      n(2, "x1");
      n(3, "y1");
    } else if (type == "arc") {
      item.kind = ItemX::Kind::Arc;
      n(0, "x");
      n(1, "y");
      n(2, "radius");
      n(3, "start");
      n(4, "sweep", 360);
      const auto* center = value.get_ptr("center");
      item.useCenter = center != nullptr && center->isBool() && center->asBool();
    } else if (type == "path") {
      item.kind = ItemX::Kind::Path;
      const auto* rule = value.get_ptr("rule");
      item.rule = rule != nullptr && rule->isString() && rule->getString() == "evenodd" ? 1 : 0;
      const auto* d = value.get_ptr("d");
      if (d == nullptr || !d->isArray()) {
        throw std::invalid_argument("a path needs 'd', an array of segments, got " + describe(value));
      }
      for (const auto& seg : *d) {
        if (!seg.isArray() || seg.empty() || !seg[0].isString() || seg[0].getString().size() != 1) {
          throw std::invalid_argument("a path segment is ['M'|'L'|'Q'|'C'|'Z', ...], got " + describe(seg));
        }
        SegX out;
        const char c = seg[0].getString()[0];
        size_t need = 0;
        switch (c) {
          case 'M': out.cmd = 0; need = 2; break;
          case 'L': out.cmd = 1; need = 2; break;
          case 'Q': out.cmd = 2; need = 4; break;
          case 'C': out.cmd = 3; need = 6; break;
          case 'Z': out.cmd = 4; need = 0; break;
          default: throw std::invalid_argument("unknown path segment " + describe(seg));
        }
        if (seg.size() != need + 1) {
          throw std::invalid_argument("path segment " + describe(seg) + " takes " + std::to_string(need) + " numbers");
        }
        for (size_t i = 0; i < need; ++i) {
          out.p[i] = num(seg[i + 1]);
        }
        item.path.push_back(std::move(out));
      }
      if (const auto* trim = value.get_ptr("trim"); trim != nullptr && trim->isArray() && trim->size() == 2) {
        item.hasTrim = true;
        item.trimStart = num((*trim)[0]);
        item.trimEnd = num((*trim)[1], 1);
      }
      if (const auto* dash = value.get_ptr("dash"); dash != nullptr && dash->isArray()) {
        for (const auto& length : *dash) {
          item.dash.push_back(num(length));
        }
      }
      item.dashOffset = num(value.getDefault("dashOffset", 0));
    } else if (type == "text") {
      item.kind = ItemX::Kind::Text;
      n(0, "x");
      n(1, "y");
      n(2, "size", 14);
      n(3, "weight", 400);
      const auto codePoints = [](const folly::dynamic* source, std::vector<float>& out, size_t limit) {
        if (source == nullptr || !source->isString()) {
          return;
        }
        const auto& s = source->getString();
        for (size_t i = 0; i < s.size() && out.size() < limit;) {
          const auto byte = static_cast<unsigned char>(s[i]);
          const size_t length = byte < 0x80 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
          uint32_t cp = length == 1 ? byte : byte & (0xFF >> (length + 1));
          for (size_t k = 1; k < length && i + k < s.size(); ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
          }
          out.push_back(static_cast<float>(cp));
          i += length;
        }
      };
      codePoints(value.get_ptr("text"), item.text, 512);
      codePoints(value.get_ptr("family"), item.family, 64);
      const auto* align = value.get_ptr("align");
      item.align = align != nullptr && align->isString() ? (align->getString() == "center" ? 1 : align->getString() == "right" ? 2 : 0) : 0;
    } else {
      throw std::invalid_argument("unknown shape '" + type + "'");
    }
  }

  ItemX item(const folly::dynamic& value) {
    if (!value.isObject()) {
      throw std::invalid_argument("a paint item is an object, got " + describe(value));
    }
    const auto* type = value.get_ptr("t");
    if (type == nullptr || !type->isString()) {
      throw std::invalid_argument("a paint item needs a 't', got " + describe(value));
    }
    ItemX out;
    const auto& t = type->getString();
    if (const auto* hit = value.get_ptr("hit"); hit != nullptr && hit->isNumber() && hit->asInt() > 0 && t != "each") {
      out.hit = static_cast<int>(hit->asInt());
      program.hits = true;
    }
    if (t == "group") {
      out.kind = ItemX::Kind::Group;
      out.alpha = num(value.getDefault("alpha", 1), 1);
      if (const auto* v = value.get_ptr("translate"); v != nullptr && !v->isNull()) {
        out.hasTranslate = true;
        point(*v, out.tx, out.ty, "translate");
      }
      if (const auto* v = value.get_ptr("scale"); v != nullptr && !v->isNull()) {
        out.hasScale = true;
        if (v->isArray()) {
          point(*v, out.sx, out.sy, "scale");
        } else {
          out.sx = out.sy = num(*v);
        }
      }
      if (const auto* v = value.get_ptr("rotate"); v != nullptr && !v->isNull()) {
        out.hasRotate = true;
        out.rotate = num(*v);
      }
      if (const auto* v = value.get_ptr("rotateX"); v != nullptr && !v->isNull()) {
        out.hasTilt = true;
        out.rotX = num(*v);
      }
      if (const auto* v = value.get_ptr("rotateY"); v != nullptr && !v->isNull()) {
        out.hasTilt = true;
        out.rotY = num(*v);
      }
      if (const auto* v = value.get_ptr("origin"); v != nullptr && !v->isNull()) {
        out.hasOrigin = true;
        point(*v, out.ox, out.oy, "origin");
      }
      if (const auto* v = value.get_ptr("clip"); v != nullptr && v->isObject()) {
        out.clip = std::make_shared<ItemX>();
        geometry(*out.clip, *v, v->getDefault("t", "").asString());
      }
      out.items = items(value.getDefault("items", folly::dynamic::array()));
      return out;
    }
    if (t == "each") {
      if (inEach) {
        throw std::invalid_argument("each cannot be nested");
      }
      out.kind = ItemX::Kind::Each;
      const auto* list = value.get_ptr("list");
      if (list == nullptr || !list->isString() || (list->getString() != "taps" && list->getString() != "trail")) {
        throw std::invalid_argument("each needs a list of 'taps' or 'trail', got " + describe(value));
      }
      out.list = list->getString() == "taps" ? 0 : 1;
      out.max = static_cast<size_t>(std::max<int64_t>(0, value.getDefault("max", 0).asInt()));
      out.life = std::clamp(value.getDefault("life", 1000).asDouble() / 1000.0, 0.001, kMaxLife);
      program.lists = true;
      program.touch = true;
      inEach = true;
      out.items = items(value.getDefault("items", folly::dynamic::array()));
      inEach = false;
      return out;
    }
    geometry(out, value, t);
    out.style = style(value);
    return out;
  }

  std::vector<ItemX> items(const folly::dynamic& list) {
    std::vector<ItemX> out;
    if (!list.isArray()) {
      throw std::invalid_argument("items must be an array, got " + describe(list));
    }
    for (const auto& value : list) {
      out.push_back(item(value));
    }
    return out;
  }
};

std::shared_ptr<Program> compile(const folly::dynamic& source) {
  if (!source.isObject()) {
    throw std::invalid_argument("paint must be an object, got " + describe(source));
  }
  const auto* version = source.get_ptr("v");
  if (version == nullptr || !version->isNumber() || version->asInt() != 1) {
    throw std::invalid_argument("unsupported paint version in " + describe(source));
  }
  auto program = std::make_shared<Program>();
  Compiler compiler{*program};
  if (const auto* bleed = source.get_ptr("bleed"); bleed != nullptr && bleed->isArray() && bleed->size() == 4) {
    for (size_t i = 0; i < 4; ++i) {
      program->bleed[i] = compiler.num((*bleed)[i]);
    }
  }
  compiler.eachCompiled = false;
  program->below = compiler.items(source.getDefault("below", folly::dynamic::array()));
  program->above = compiler.items(source.getDefault("above", folly::dynamic::array()));
  program->hasPaint = !program->below.empty() || !program->above.empty();
  staticRun(program->below, program->belowRunStart, program->belowRunEnd);
  staticRun(program->above, program->aboveRunStart, program->aboveRunEnd);
  static std::atomic<uint32_t> nextProgramId{0};
  program->id = ++nextProgramId;
  program->fps = std::clamp(source.getDefault("fps", 0).asDouble(), 0.0, 240.0);
  if (const auto* warp = source.get_ptr("warp"); warp != nullptr && warp->isObject()) {
    program->hasWarp = true;
    if (const auto* fps = warp->get_ptr("fps"); fps != nullptr && fps->isNumber()) {
      program->fps = std::clamp(fps->asDouble(), 0.0, 240.0);
    }
    program->warpKind = static_cast<int>(std::clamp<int64_t>(warp->getDefault("kind", 0).asInt(), 0, 31));
    if (const auto* args = warp->get_ptr("args"); args != nullptr && args->isArray()) {
      for (size_t i = 0; i < args->size() && i < static_cast<size_t>(LoomPaint::kWarpArgs); ++i) {
        program->warpArgs[i] = compiler.num((*args)[i]);
      }
    }
  }
  for (const auto& node : program->nodes) {
    program->followers =
        program->followers || node.op == LoomSourcesAccess::Expr::Op::Timing || node.op == LoomSourcesAccess::Expr::Op::Spring;
  }
  return program;
}

// ---- Evaluation -----------------------------------------------------------------------------------------------

struct Context {
  const Program& program;
  const LoomSources& sources;
  double ext[kExtCount]{};
  std::vector<float>& out;
  const LoomPaint::Touch* touch{nullptr};
  double now{0};
  bool listsLive{false};
};

double evalNum(const Context& c, const Num& n) {
  if (n.constant) {
    return n.value;
  }
  const double value = LoomSourcesAccess::evaluate(c.sources, c.program.nodes, n.node);
  return std::isfinite(value) ? value : 0;
}

struct Rgba {
  float r, g, b, a;
};

Rgba unpack(uint32_t argb) {
  return {
      static_cast<float>((argb >> 16) & 0xff) / 255.0f,
      static_cast<float>((argb >> 8) & 0xff) / 255.0f,
      static_cast<float>(argb & 0xff) / 255.0f,
      static_cast<float>((argb >> 24) & 0xff) / 255.0f};
}

Rgba evalColor(const Context& c, const ColorX& color) {
  switch (color.kind) {
    case ColorX::Kind::Const:
      return unpack(color.argb);
    case ColorX::Kind::Node: {
      const double value = LoomSourcesAccess::evaluate(c.sources, c.program.nodes, color.node);
      return unpack(static_cast<uint32_t>(static_cast<int64_t>(std::isfinite(value) ? value : 0)));
    }
    case ColorX::Kind::Alpha: {
      auto base = evalColor(c, *color.a);
      base.a *= static_cast<float>(std::clamp(evalNum(c, color.amount), 0.0, 1.0));
      return base;
    }
    case ColorX::Kind::Mix: {
      const auto a = evalColor(c, *color.a);
      const auto b = evalColor(c, *color.b);
      const auto t = static_cast<float>(std::clamp(evalNum(c, color.amount), 0.0, 1.0));
      return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
    }
  }
  return {};
}

void push(Context& c, double v) {
  c.out.push_back(finite(v));
}

void pushColor(Context& c, const Rgba& color) {
  c.out.push_back(std::clamp(color.r, 0.0f, 1.0f));
  c.out.push_back(std::clamp(color.g, 0.0f, 1.0f));
  c.out.push_back(std::clamp(color.b, 0.0f, 1.0f));
  c.out.push_back(std::clamp(color.a, 0.0f, 1.0f));
}

struct EvalStop {
  float position;
  Rgba color;
};

std::vector<EvalStop> evalStops(Context& c, const PaintX& paint) {
  std::vector<EvalStop> stops;
  stops.reserve(paint.stops.size());
  for (const auto& stop : paint.stops) {
    stops.push_back({static_cast<float>(std::clamp(evalNum(c, stop.position), 0.0, 1.0)), evalColor(c, stop.color)});
  }
  std::stable_sort(stops.begin(), stops.end(), [](const EvalStop& a, const EvalStop& b) { return a.position < b.position; });
  return stops;
}

bool paintVisible(Context& c, const PaintX& paint) {
  if (paint.kind == PaintX::Kind::None) {
    return false;
  }
  if (paint.kind == PaintX::Kind::Solid) {
    return evalColor(c, paint.color).a > 0;
  }
  return !paint.stops.empty();
}

void emitPaint(Context& c, const PaintX& paint) {
  if (paint.kind == PaintX::Kind::Solid) {
    c.out.push_back(1);
    pushColor(c, evalColor(c, paint.color));
    return;
  }
  auto stops = evalStops(c, paint);
  if (stops.size() == 1) {
    c.out.push_back(1);
    pushColor(c, stops[0].color);
    return;
  }
  if (paint.kind == PaintX::Kind::Linear) {
    const double x0 = evalNum(c, paint.x0), y0 = evalNum(c, paint.y0), x1 = evalNum(c, paint.x1), y1 = evalNum(c, paint.y1);
    if (x0 == x1 && y0 == y1) {
      c.out.push_back(1);
      pushColor(c, stops.back().color);
      return;
    }
    c.out.push_back(2);
    push(c, x0);
    push(c, y0);
    push(c, x1);
    push(c, y1);
  } else if (paint.kind == PaintX::Kind::Radial) {
    const double radius = evalNum(c, paint.radius);
    if (radius <= 0) {
      c.out.push_back(1);
      pushColor(c, stops.back().color);
      return;
    }
    c.out.push_back(3);
    push(c, evalNum(c, paint.x0));
    push(c, evalNum(c, paint.y0));
    push(c, radius);
  } else {
    c.out.push_back(4);
    push(c, evalNum(c, paint.x0));
    push(c, evalNum(c, paint.y0));
    push(c, evalNum(c, paint.start));
  }
  push(c, static_cast<double>(stops.size()));
  for (const auto& stop : stops) {
    c.out.push_back(stop.position);
    pushColor(c, stop.color);
  }
}

void emitStyle(Context& c, const StyleX& style, bool line) {
  const double opacity = std::clamp(evalNum(c, style.opacity), 0.0, 1.0);
  c.out.push_back(static_cast<float>(opacity));
  c.out.push_back(static_cast<float>(style.blend));
  if (!line && paintVisible(c, style.fill)) {
    emitPaint(c, style.fill);
  } else {
    c.out.push_back(0);
  }
  const double width = evalNum(c, style.strokeWidth);
  if (width > 0 && paintVisible(c, style.stroke)) {
    push(c, width);
    c.out.push_back(static_cast<float>(style.cap));
    c.out.push_back(static_cast<float>(style.join));
    emitPaint(c, style.stroke);
  } else {
    c.out.push_back(0);
  }
  const double blur = style.hasShadow ? evalNum(c, style.shadowBlur) : 0;
  const Rgba shadow = style.hasShadow ? evalColor(c, style.shadowColor) : Rgba{};
  if (blur > 0 && shadow.a > 0) {
    push(c, blur);
    push(c, evalNum(c, style.shadowDx));
    push(c, evalNum(c, style.shadowDy));
    pushColor(c, shadow);
  } else {
    c.out.push_back(0);
  }
}

/** True when the style would draw something: a visible fill, stroke or shadow, at a nonzero opacity. */
bool styleVisible(Context& c, const StyleX& style, bool line) {
  if (evalNum(c, style.opacity) <= 0) {
    return false;
  }
  if (!line && paintVisible(c, style.fill)) {
    return true;
  }
  if (evalNum(c, style.strokeWidth) > 0 && paintVisible(c, style.stroke)) {
    return true;
  }
  return style.hasShadow && evalNum(c, style.shadowBlur) > 0 && evalColor(c, style.shadowColor).a > 0;
}

void emitRRectOp(Context& c, int op, const ItemX& item, bool style) {
  const double x = evalNum(c, item.n[0]);
  const double y = evalNum(c, item.n[1]);
  const double w = evalNum(c, item.n[2]);
  const double h = evalNum(c, item.n[3]);
  double radii[4];
  for (int i = 0; i < 4; ++i) {
    radii[i] = item.radii4 ? evalNum(c, item.r[i]) : evalNum(c, item.r[0]);
  }
  const double limit = std::min(w, h) / 2;
  for (auto& radius : radii) {
    radius = std::clamp(radius, 0.0, limit);
  }
  c.out.push_back(static_cast<float>(op));
  push(c, x);
  push(c, y);
  push(c, w);
  push(c, h);
  for (const auto radius : radii) {
    push(c, radius);
  }
  (void)style;
}

void emitItem(Context& c, const ItemX& item);
void emitEffectPath(Context& c, const ItemX& item);

void emitItems(Context& c, const std::vector<ItemX>& items) {
  for (const auto& item : items) {
    emitItem(c, item);
  }
}

/** A group's transform as `[a c tx; b d ty]`: translate, scale, tilt (rotateX and rotateY, seen from above) and rotate about `origin`. */
struct GroupMatrix {
  double a, b, c, d, tx, ty;
};

GroupMatrix groupMatrix(Context& c, const ItemX& item) {
  double tx = item.hasTranslate ? evalNum(c, item.tx) : 0;
  double ty = item.hasTranslate ? evalNum(c, item.ty) : 0;
  const double sx = item.hasScale ? evalNum(c, item.sx) : 1;
  const double sy = item.hasScale ? evalNum(c, item.sy) : 1;
  const double angle = item.hasRotate ? evalNum(c, item.rotate) * M_PI / 180.0 : 0;
  const double rx = item.hasTilt ? evalNum(c, item.rotX) * M_PI / 180.0 : 0;
  const double ry = item.hasTilt ? evalNum(c, item.rotY) * M_PI / 180.0 : 0;
  const double ox = item.hasOrigin ? evalNum(c, item.ox) : 0;
  const double oy = item.hasOrigin ? evalNum(c, item.oy) : 0;
  const double cs = std::cos(angle);
  const double sn = std::sin(angle);
  const double lx = sx * std::cos(ry);
  const double shear = sy * std::sin(rx) * std::sin(ry);
  const double ly = sy * std::cos(rx);
  GroupMatrix m;
  m.a = cs * lx - sn * shear;
  m.b = sn * lx + cs * shear;
  m.c = -sn * ly;
  m.d = cs * ly;
  m.tx = tx + ox - (m.a * ox + m.c * oy);
  m.ty = ty + oy - (m.b * ox + m.d * oy);
  return m;
}

void emitGroup(Context& c, const ItemX& item) {
  const double alpha = std::clamp(evalNum(c, item.alpha), 0.0, 1.0);
  if (alpha <= 0) {
    return;
  }
  const GroupMatrix m = groupMatrix(c, item);
  c.out.push_back(static_cast<float>(LoomPaint::kPush));
  push(c, alpha);
  push(c, m.a);
  push(c, m.b);
  push(c, m.c);
  push(c, m.d);
  push(c, m.tx);
  push(c, m.ty);
  if (item.clip != nullptr) {
    ItemX clip = *item.clip;
    if (clip.kind == ItemX::Kind::Circle) {
      const double cx = evalNum(c, clip.n[0]);
      const double cy = evalNum(c, clip.n[1]);
      const double r = std::max(0.0, evalNum(c, clip.n[2]));
      c.out.push_back(static_cast<float>(LoomPaint::kClipRRect));
      push(c, cx - r);
      push(c, cy - r);
      push(c, r * 2);
      push(c, r * 2);
      for (int i = 0; i < 4; ++i) {
        push(c, r);
      }
    } else if (clip.kind == ItemX::Kind::RRect) {
      emitRRectOp(c, LoomPaint::kClipRRect, clip, false);
    }
  }
  emitItems(c, item.items);
  c.out.push_back(static_cast<float>(LoomPaint::kPop));
}

void emitEach(Context& c, const ItemX& item) {
  if (c.touch == nullptr) {
    return;
  }
  const auto& list = item.list == 0 ? c.touch->taps : c.touch->trail;
  std::vector<const LoomPaint::Touch::Point*> visible;
  for (auto it = list.rbegin(); it != list.rend(); ++it) {
    if (c.now - it->t <= item.life && c.now >= it->t) {
      visible.push_back(&*it);
      if (item.max != 0 && visible.size() >= item.max) {
        break;
      }
    }
  }
  if (!visible.empty()) {
    c.listsLive = true;
  }
  for (size_t i = 0; i < visible.size(); ++i) {
    c.ext[kExtItemX] = visible[i]->x;
    c.ext[kExtItemY] = visible[i]->y;
    c.ext[kExtItemAge] = c.now - visible[i]->t;
    c.ext[kExtItemIndex] = static_cast<double>(i);
    c.ext[kExtItemCount] = static_cast<double>(visible.size());
    emitItems(c, item.items);
  }
}

void emitItem(Context& c, const ItemX& item) {
  switch (item.kind) {
    case ItemX::Kind::Group:
      emitGroup(c, item);
      return;
    case ItemX::Kind::Each:
      emitEach(c, item);
      return;
    case ItemX::Kind::RRect: {
      const double w = evalNum(c, item.n[2]);
      const double h = evalNum(c, item.n[3]);
      if (w <= 0 || h <= 0 || !styleVisible(c, item.style, false)) {
        return;
      }
      emitRRectOp(c, LoomPaint::kRRect, item, true);
      emitStyle(c, item.style, false);
      return;
    }
    case ItemX::Kind::Circle: {
      const double r = evalNum(c, item.n[2]);
      if (r <= 0 || !styleVisible(c, item.style, false)) {
        return;
      }
      c.out.push_back(static_cast<float>(LoomPaint::kCircle));
      push(c, evalNum(c, item.n[0]));
      push(c, evalNum(c, item.n[1]));
      push(c, r);
      emitStyle(c, item.style, false);
      return;
    }
    case ItemX::Kind::Oval: {
      const double w = evalNum(c, item.n[2]);
      const double h = evalNum(c, item.n[3]);
      if (w <= 0 || h <= 0 || !styleVisible(c, item.style, false)) {
        return;
      }
      c.out.push_back(static_cast<float>(LoomPaint::kOval));
      push(c, evalNum(c, item.n[0]));
      push(c, evalNum(c, item.n[1]));
      push(c, w);
      push(c, h);
      emitStyle(c, item.style, false);
      return;
    }
    case ItemX::Kind::Line: {
      if (!styleVisible(c, item.style, true)) {
        return;
      }
      c.out.push_back(static_cast<float>(LoomPaint::kLine));
      for (int i = 0; i < 4; ++i) {
        push(c, evalNum(c, item.n[i]));
      }
      emitStyle(c, item.style, true);
      return;
    }
    case ItemX::Kind::Arc: {
      const double r = evalNum(c, item.n[2]);
      if (r <= 0 || !styleVisible(c, item.style, false)) {
        return;
      }
      c.out.push_back(static_cast<float>(LoomPaint::kArc));
      push(c, evalNum(c, item.n[0]));
      push(c, evalNum(c, item.n[1]));
      push(c, r);
      push(c, evalNum(c, item.n[3]));
      push(c, evalNum(c, item.n[4]));
      c.out.push_back(item.useCenter ? 1.0f : 0.0f);
      emitStyle(c, item.style, false);
      return;
    }
    case ItemX::Kind::Text: {
      if (item.text.empty() || !styleVisible(c, item.style, false)) {
        return;
      }
      const double size = evalNum(c, item.n[2]);
      if (size <= 0) {
        return;
      }
      c.out.push_back(static_cast<float>(LoomPaint::kText));
      push(c, evalNum(c, item.n[0]));
      push(c, evalNum(c, item.n[1]));
      push(c, size);
      push(c, std::clamp(evalNum(c, item.n[3]), 1.0, 1000.0));
      c.out.push_back(static_cast<float>(item.align));
      c.out.push_back(static_cast<float>(item.family.size()));
      c.out.insert(c.out.end(), item.family.begin(), item.family.end());
      c.out.push_back(static_cast<float>(item.text.size()));
      c.out.insert(c.out.end(), item.text.begin(), item.text.end());
      emitStyle(c, item.style, false);
      return;
    }
    case ItemX::Kind::Path: {
      if (item.path.empty() || !styleVisible(c, item.style, false)) {
        return;
      }
      if (item.hasTrim || !item.dash.empty()) {
        emitEffectPath(c, item);
        return;
      }
      c.out.push_back(static_cast<float>(LoomPaint::kPath));
      c.out.push_back(static_cast<float>(item.rule));
      c.out.push_back(static_cast<float>(item.path.size()));
      static const size_t counts[] = {2, 2, 4, 6, 0};
      for (const auto& seg : item.path) {
        c.out.push_back(static_cast<float>(seg.cmd));
        for (size_t i = 0; i < counts[seg.cmd]; ++i) {
          push(c, evalNum(c, seg.p[i]));
        }
      }
      emitStyle(c, item.style, false);
      return;
    }
  }
}

struct Pt {
  double x, y;
};

struct Polyline {
  std::vector<Pt> points;
  bool closed{false};
};

/** The path as polylines: curves are subdivided to a flatness the stroke cannot show. */
std::vector<Polyline> flattenPath(Context& c, const std::vector<SegX>& path) {
  std::vector<Polyline> out;
  Pt cur{0, 0};
  Pt start{0, 0};
  auto at = [&](const SegX& seg, int i) { return evalNum(c, seg.p[i]); };
  for (const auto& seg : path) {
    switch (seg.cmd) {
      case 0:
        out.emplace_back();
        cur = start = {at(seg, 0), at(seg, 1)};
        out.back().points.push_back(cur);
        break;
      case 1:
        if (out.empty()) {
          out.emplace_back();
          out.back().points.push_back(cur);
        }
        cur = {at(seg, 0), at(seg, 1)};
        out.back().points.push_back(cur);
        break;
      case 2:
      case 3: {
        if (out.empty()) {
          out.emplace_back();
          out.back().points.push_back(cur);
        }
        const bool cubic = seg.cmd == 3;
        const Pt p1{at(seg, 0), at(seg, 1)};
        const Pt p2 = cubic ? Pt{at(seg, 2), at(seg, 3)} : p1;
        const Pt p3 = cubic ? Pt{at(seg, 4), at(seg, 5)} : Pt{at(seg, 2), at(seg, 3)};
        const double span = std::hypot(p1.x - cur.x, p1.y - cur.y) + std::hypot(p2.x - p1.x, p2.y - p1.y) +
            std::hypot(p3.x - p2.x, p3.y - p2.y);
        const int steps = std::clamp(static_cast<int>(span / 3), 8, 96);
        for (int i = 1; i <= steps; ++i) {
          const double t = static_cast<double>(i) / steps;
          const double u = 1 - t;
          Pt q;
          if (cubic) {
            q.x = u * u * u * cur.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x;
            q.y = u * u * u * cur.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y;
          } else {
            q.x = u * u * cur.x + 2 * u * t * p1.x + t * t * p3.x;
            q.y = u * u * cur.y + 2 * u * t * p1.y + t * t * p3.y;
          }
          out.back().points.push_back(q);
        }
        cur = p3;
        break;
      }
      default:
        if (!out.empty()) {
          out.back().points.push_back(start);
          out.back().closed = true;
        }
        cur = start;
        break;
    }
  }
  return out;
}

/** The part of `line` between arc lengths [from, to], appended to `out` as one polyline. */
void sliceLine(const Polyline& line, double from, double to, std::vector<Polyline>& out) {
  Polyline piece;
  double walked = 0;
  for (size_t i = 1; i < line.points.size(); ++i) {
    const Pt a = line.points[i - 1];
    const Pt b = line.points[i];
    const double length = std::hypot(b.x - a.x, b.y - a.y);
    const double end = walked + length;
    if (end > from && walked < to && length > 0) {
      const double t0 = std::max(from - walked, 0.0) / length;
      const double t1 = std::min(to - walked, length) / length;
      const Pt p0{a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0};
      const Pt p1{a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1};
      if (piece.points.empty()) {
        piece.points.push_back(p0);
      }
      piece.points.push_back(p1);
    }
    walked = end;
    if (walked >= to) {
      break;
    }
  }
  if (piece.points.size() >= 2) {
    out.push_back(std::move(piece));
  }
}

double lineLength(const Polyline& line) {
  double total = 0;
  for (size_t i = 1; i < line.points.size(); ++i) {
    total += std::hypot(line.points[i].x - line.points[i - 1].x, line.points[i].y - line.points[i - 1].y);
  }
  return total;
}

/** A path with `trim` and `dash`: its fill is drawn as it is, its stroke as the cut polylines. */
void emitEffectPath(Context& c, const ItemX& item) {
  if (paintVisible(c, item.style.fill)) {
    ItemX fillOnly = item;
    fillOnly.hasTrim = false;
    fillOnly.dash.clear();
    fillOnly.style.strokeWidth = Num{};
    emitItem(c, fillOnly);
  }
  if (!(evalNum(c, item.style.strokeWidth) > 0 && paintVisible(c, item.style.stroke))) {
    return;
  }
  auto lines = flattenPath(c, item.path);
  double total = 0;
  for (const auto& line : lines) {
    total += lineLength(line);
  }
  if (total <= 0) {
    return;
  }
  double from = 0;
  double to = total;
  if (item.hasTrim) {
    from = std::clamp(evalNum(c, item.trimStart), 0.0, 1.0) * total;
    to = std::clamp(evalNum(c, item.trimEnd), 0.0, 1.0) * total;
    if (from > to) {
      std::swap(from, to);
    }
  }
  std::vector<Polyline> trimmed;
  double base = 0;
  for (const auto& line : lines) {
    const double length = lineLength(line);
    const double lo = std::max(from - base, 0.0);
    const double hi = std::min(to - base, length);
    if (hi > lo) {
      sliceLine(line, lo, hi, trimmed);
    }
    base += length;
  }
  std::vector<double> pattern;
  double cycle = 0;
  for (const auto& length : item.dash) {
    pattern.push_back(std::max(evalNum(c, length), 0.0));
    cycle += pattern.back();
  }
  if (pattern.size() % 2 == 1) {
    const auto copy = pattern;
    pattern.insert(pattern.end(), copy.begin(), copy.end());
    cycle *= 2;
  }
  std::vector<Polyline> dashed;
  if (cycle > 0) {
    const double offset = std::fmod(std::fmod(evalNum(c, item.dashOffset), cycle) + cycle, cycle);
    for (const auto& line : trimmed) {
      const double length = lineLength(line);
      size_t index = 0;
      double into = offset;
      while (into >= pattern[index]) {
        into -= pattern[index];
        index = (index + 1) % pattern.size();
      }
      double position = -into;
      int guard = 0;
      while (position < length && guard++ < 4096) {
        const double end = position + pattern[index];
        if (index % 2 == 0 && end > 0) {
          // A zero-length dash is a dot: the cap draws it.
          const double dot = pattern[index] == 0 ? 0.01 : 0.0;
          sliceLine(line, std::max(position, 0.0), std::min(end + dot, length), dashed);
        }
        position = end;
        index = (index + 1) % pattern.size();
      }
    }
  } else {
    dashed = std::move(trimmed);
  }
  if (dashed.empty()) {
    return;
  }
  size_t segments = 0;
  for (const auto& line : dashed) {
    segments += line.points.size();
  }
  ItemX strokeOnly = item;
  strokeOnly.style.fill = PaintX{};
  c.out.push_back(static_cast<float>(LoomPaint::kPath));
  c.out.push_back(0.0f);
  c.out.push_back(static_cast<float>(segments));
  for (const auto& line : dashed) {
    for (size_t i = 0; i < line.points.size(); ++i) {
      c.out.push_back(i == 0 ? 0.0f : 1.0f);
      push(c, line.points[i].x);
      push(c, line.points[i].y);
    }
  }
  emitStyle(c, strokeOnly.style, false);
}


// ---- Hit testing ------------------------------------------------------------------------------------------------

/** Distance from (px, py) to the segment a-b. */
double segmentDistance(double px, double py, Pt a, Pt b) {
  const double dx = b.x - a.x;
  const double dy = b.y - a.y;
  const double length2 = dx * dx + dy * dy;
  double t = length2 > 0 ? ((px - a.x) * dx + (py - a.y) * dy) / length2 : 0;
  t = std::clamp(t, 0.0, 1.0);
  return std::hypot(px - (a.x + dx * t), py - (a.y + dy * t));
}

/** Whether (px, py) is inside the rounded rect grown by `grow` on every side. */
bool insideRRect(double px, double py, double x, double y, double w, double h, const double radii[4], double grow) {
  x -= grow;
  y -= grow;
  w += grow * 2;
  h += grow * 2;
  if (px < x || py < y || px > x + w || py > y + h) {
    return false;
  }
  // radii: top-left, top-right, bottom-right, bottom-left
  const double r[4] = {radii[0] + grow, radii[1] + grow, radii[2] + grow, radii[3] + grow};
  double cx = 0;
  double cy = 0;
  double rad = 0;
  if (px < x + r[0] && py < y + r[0]) {
    cx = x + r[0], cy = y + r[0], rad = r[0];
  } else if (px > x + w - r[1] && py < y + r[1]) {
    cx = x + w - r[1], cy = y + r[1], rad = r[1];
  } else if (px > x + w - r[2] && py > y + h - r[2]) {
    cx = x + w - r[2], cy = y + h - r[2], rad = r[2];
  } else if (px < x + r[3] && py > y + h - r[3]) {
    cx = x + r[3], cy = y + h - r[3], rad = r[3];
  } else {
    return true;
  }
  return std::hypot(px - cx, py - cy) <= rad;
}

/** The point is inside the polygons (nonzero winding, or even-odd). */
bool insidePolygons(const std::vector<Polyline>& lines, double px, double py, bool evenOdd) {
  int winding = 0;
  int crossings = 0;
  for (const auto& line : lines) {
    const size_t n = line.points.size();
    if (n < 2) {
      continue;
    }
    for (size_t i = 0; i < n; ++i) {
      const Pt a = line.points[i];
      const Pt b = line.points[(i + 1) % n];
      if ((a.y <= py) != (b.y <= py)) {
        const double at = a.x + (py - a.y) / (b.y - a.y) * (b.x - a.x);
        if (at > px) {
          ++crossings;
          winding += b.y > a.y ? 1 : -1;
        }
      }
    }
  }
  return evenOdd ? (crossings & 1) != 0 : winding != 0;
}

/** Whether the shape (in its own space) covers the point: its fill, or its stroke with a finger-sized margin. */
bool hitShape(Context& c, const ItemX& item, double px, double py) {
  const bool filled = item.style.fill.kind != PaintX::Kind::None;
  const bool stroked = item.style.stroke.kind != PaintX::Kind::None;
  const double half = stroked ? std::max(0.0, evalNum(c, item.style.strokeWidth)) / 2 : 0;
  // A thin or unfilled shape stays touchable.
  const double margin = filled ? half : std::max(half, 6.0);
  switch (item.kind) {
    case ItemX::Kind::RRect: {
      const double x = evalNum(c, item.n[0]);
      const double y = evalNum(c, item.n[1]);
      const double w = evalNum(c, item.n[2]);
      const double h = evalNum(c, item.n[3]);
      double radii[4];
      for (int i = 0; i < 4; ++i) {
        radii[i] = std::clamp(item.radii4 ? evalNum(c, item.r[i]) : evalNum(c, item.r[0]), 0.0, std::min(w, h) / 2);
      }
      if (filled) {
        return insideRRect(px, py, x, y, w, h, radii, half);
      }
      return insideRRect(px, py, x, y, w, h, radii, margin) && !insideRRect(px, py, x, y, w, h, radii, -margin);
    }
    case ItemX::Kind::Circle: {
      const double d = std::hypot(px - evalNum(c, item.n[0]), py - evalNum(c, item.n[1]));
      const double r = evalNum(c, item.n[2]);
      return filled ? d <= r + half : std::abs(d - r) <= margin;
    }
    case ItemX::Kind::Oval: {
      const double w = evalNum(c, item.n[2]);
      const double h = evalNum(c, item.n[3]);
      const double rx = w / 2;
      const double ry = h / 2;
      if (rx <= 0 || ry <= 0) {
        return false;
      }
      const double d = std::hypot((px - (evalNum(c, item.n[0]) + rx)) / rx, (py - (evalNum(c, item.n[1]) + ry)) / ry);
      return filled ? d * std::min(rx, ry) <= std::min(rx, ry) + half : std::abs(d - 1) * std::min(rx, ry) <= margin;
    }
    case ItemX::Kind::Line:
      return segmentDistance(
                 px,
                 py,
                 {evalNum(c, item.n[0]), evalNum(c, item.n[1])},
                 {evalNum(c, item.n[2]), evalNum(c, item.n[3])}) <= std::max(half, 6.0);
    case ItemX::Kind::Arc: {
      const double dx = px - evalNum(c, item.n[0]);
      const double dy = py - evalNum(c, item.n[1]);
      const double r = evalNum(c, item.n[2]);
      double start = evalNum(c, item.n[3]);
      double sweep = evalNum(c, item.n[4]);
      if (sweep < 0) {
        start += sweep;
        sweep = -sweep;
      }
      const double d = std::hypot(dx, dy);
      if (sweep < 360) {
        double rel = std::fmod(std::atan2(dy, dx) * 180.0 / M_PI - start, 360.0);
        if (rel < 0) {
          rel += 360.0;
        }
        if (rel > sweep) {
          return false;
        }
      }
      return (filled || item.useCenter) ? d <= r + half : std::abs(d - r) <= margin;
    }
    case ItemX::Kind::Path: {
      const auto lines = flattenPath(c, item.path);
      if (filled && insidePolygons(lines, px, py, item.rule == 1)) {
        return true;
      }
      for (const auto& line : lines) {
        for (size_t i = 1; i < line.points.size(); ++i) {
          if (segmentDistance(px, py, line.points[i - 1], line.points[i]) <= margin) {
            return true;
          }
        }
      }
      return false;
    }
    default:
      return false;
  }
}

/** The topmost shape under the point that has handlers (its own or a group's): its ids go to `chain`, innermost first. */
bool hitItems(Context& c, const std::vector<ItemX>& items, double px, double py, bool armed, std::vector<int>& chain) {
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const auto& item = *it;
    if (item.kind == ItemX::Kind::Each) {
      continue;
    }
    if (item.kind == ItemX::Kind::Group) {
      if (std::clamp(evalNum(c, item.alpha), 0.0, 1.0) <= 0) {
        continue;
      }
      const GroupMatrix m = groupMatrix(c, item);
      const double a = m.a, b = m.b, cc = m.c, d = m.d, tx = m.tx, ty = m.ty;
      const double det = a * d - b * cc;
      if (std::abs(det) < 1e-9) {
        continue;
      }
      const double qx = px - tx;
      const double qy = py - ty;
      const double lx = (d * qx - cc * qy) / det;
      const double ly = (-b * qx + a * qy) / det;
      if (item.clip != nullptr) {
        const auto& clip = *item.clip;
        bool inside = true;
        if (clip.kind == ItemX::Kind::Circle) {
          inside = std::hypot(lx - evalNum(c, clip.n[0]), ly - evalNum(c, clip.n[1])) <= evalNum(c, clip.n[2]);
        } else if (clip.kind == ItemX::Kind::RRect) {
          const double w = evalNum(c, clip.n[2]);
          const double h = evalNum(c, clip.n[3]);
          double radii[4];
          for (int i = 0; i < 4; ++i) {
            radii[i] = std::clamp(clip.radii4 ? evalNum(c, clip.r[i]) : evalNum(c, clip.r[0]), 0.0, std::min(w, h) / 2);
          }
          inside = insideRRect(lx, ly, evalNum(c, clip.n[0]), evalNum(c, clip.n[1]), w, h, radii, 0);
        }
        if (!inside) {
          continue;
        }
      }
      if (hitItems(c, item.items, lx, ly, armed || item.hit != 0, chain)) {
        if (item.hit != 0) {
          chain.push_back(item.hit);
        }
        return true;
      }
      continue;
    }
    if ((item.hit == 0 && !armed) || !styleVisible(c, item.style, item.kind == ItemX::Kind::Line)) {
      continue;
    }
    if (hitShape(c, item, px, py)) {
      if (item.hit != 0) {
        chain.push_back(item.hit);
      }
      return true;
    }
  }
  return false;
}

/** The handler ids under (x, y), innermost first, topmost shape first: shapes in front of the children, then behind. */
bool hitProgram(
    const Program& program,
    const LoomSources& sources,
    double width,
    double height,
    double now,
    double clock,
    const LoomPaint::Touch* touch,
    double x,
    double y,
    std::vector<int>& chain) {
  static thread_local std::vector<float> scratch;
  scratch.clear();
  Context c{program, sources, {}, scratch, touch, now, false};
  c.ext[kExtWidth] = width;
  c.ext[kExtHeight] = height;
  c.ext[kExtClock] = clock;
  if (touch != nullptr) {
    c.ext[kExtTouchX] = touch->x;
    c.ext[kExtTouchY] = touch->y;
    c.ext[kExtTouchDown] = touch->down ? 1 : 0;
  }
  const double* previous = LoomSourcesAccess::ext();
  LoomSourcesAccess::ext() = c.ext;
  const bool hit = hitItems(c, program.above, x, y, false, chain) || hitItems(c, program.below, x, y, false, chain);
  LoomSourcesAccess::ext() = previous;
  return hit;
}

/** Evaluates `program` into `out`. `moving` is set when a follower still moves or a touch list holds live entries. */
void emitFrame(
    const Program& program,
    const LoomSources& sources,
    double width,
    double height,
    double now,
    double clock,
    const LoomPaint::Touch* touch,
    std::vector<float>& out,
    bool& live) {
  out.clear();
  Context c{program, sources, {}, out, touch, now, false};
  c.ext[kExtWidth] = width;
  c.ext[kExtHeight] = height;
  c.ext[kExtClock] = clock;
  if (touch != nullptr) {
    c.ext[kExtTouchX] = touch->x;
    c.ext[kExtTouchY] = touch->y;
    c.ext[kExtTouchDown] = touch->down ? 1 : 0;
    c.ext[kExtTouchVx] = touch->vx;
    c.ext[kExtTouchVy] = touch->vy;
  }
  struct ExtScope {
    const double* previous;
    explicit ExtScope(const double* values) : previous(LoomSourcesAccess::ext()) {
      LoomSourcesAccess::ext() = values;
    }
    ~ExtScope() {
      LoomSourcesAccess::ext() = previous;
    }
  };
  ExtScope scope(c.ext);
  out.reserve(256);
  out.insert(out.end(), LoomPaint::kHeader, 0.0f);
  for (int i = 0; i < 4; ++i) {
    out[1 + i] = static_cast<float>(std::clamp(evalNum(c, program.bleed[i]), 0.0, kMaxBleed));
  }
  out[0] = 1;
  const auto emitRange = [&](const std::vector<ItemX>& items, size_t from, size_t to) {
    for (size_t i = from; i < to; ++i) {
      emitItem(c, items[i]);
    }
  };
  emitRange(program.below, 0, program.belowRunStart);
  out[7] = static_cast<float>(out.size());
  emitRange(program.below, program.belowRunStart, program.belowRunEnd);
  out[8] = static_cast<float>(out.size());
  emitRange(program.below, program.belowRunEnd, program.below.size());
  out[5] = static_cast<float>(out.size());
  emitRange(program.above, 0, program.aboveRunStart);
  out[9] = static_cast<float>(out.size());
  emitRange(program.above, program.aboveRunStart, program.aboveRunEnd);
  out[10] = static_cast<float>(out.size());
  emitRange(program.above, program.aboveRunEnd, program.above.size());
  out[11] = static_cast<float>(program.id);
  if (out.size() > kMaxFloats) {
    out.resize(LoomPaint::kHeader);
    out[5] = static_cast<float>(LoomPaint::kHeader);
    out[7] = out[8] = out[9] = out[10] = static_cast<float>(LoomPaint::kHeader);
  }
  out[6] = static_cast<float>(out.size());
  live = c.listsLive;
}

} // namespace

// ---- Hooks ----------------------------------------------------------------------------------------------------

std::atomic<bool> LoomPaint::used_{false};

namespace {
std::mutex& hooksMutex() {
  static std::mutex mutex;
  return mutex;
}
LoomPaint::Invalidator& invalidatorHook() {
  static LoomPaint::Invalidator hook;
  return hook;
}
LoomPaint::ClockDriver& driverHook() {
  static LoomPaint::ClockDriver hook;
  return hook;
}
LoomPaint::HitHandler& hitHook() {
  static LoomPaint::HitHandler hook;
  return hook;
}

LoomPaint::MotionHandler& motionHook() {
  static LoomPaint::MotionHandler hook;
  return hook;
}
LoomPaint::ExportHandler& exportHook() {
  static LoomPaint::ExportHandler hook;
  return hook;
}
template <typename T>
T copyHook(T& hook) {
  std::lock_guard lock(hooksMutex());
  return hook;
}
} // namespace

void LoomPaint::setInvalidator(Invalidator invalidator) {
  std::lock_guard lock(hooksMutex());
  invalidatorHook() = std::move(invalidator);
}

void LoomPaint::setClockDriver(ClockDriver driver) {
  std::lock_guard lock(hooksMutex());
  driverHook() = std::move(driver);
}

void LoomPaint::setHitHandler(HitHandler handler) {
  std::lock_guard lock(hooksMutex());
  hitHook() = std::move(handler);
}

void LoomPaint::setMotionHandler(MotionHandler handler) {
  {
    std::lock_guard lock(hooksMutex());
    motionHook() = std::move(handler);
  }
  // The sensors run while something reads a motion channel (a bound style, a watch, a paint program).
  static std::once_flag once;
  std::call_once(once, [] {
    auto readers = std::make_shared<std::atomic<int>>(0);
    for (uint32_t channel = 0; channel < kMotionChannels; ++channel) {
      LoomSources::shared().addDemandHook(LoomSources::kSignalBase | (kMotionSignal + channel), [readers](bool wanted) {
        if (wanted ? readers->fetch_add(1) == 0 : readers->fetch_sub(1) == 1) {
          LoomPaint::motion(wanted);
        }
      });
    }
  });
}

void LoomPaint::motion(bool on) {
  if (const auto handler = copyHook(motionHook())) {
    handler(on);
  }
}

void LoomPaint::setExportHandler(ExportHandler handler) {
  std::lock_guard lock(hooksMutex());
  exportHook() = std::move(handler);
}

LoomPaint& LoomPaint::shared() {
  static LoomPaint instance;
  return instance;
}

void LoomPaint::invalidate(Tag tag) {
  if (auto hook = copyHook(invalidatorHook())) {
    hook(tag);
  }
}

// ---- Renderer -------------------------------------------------------------------------------------------------

std::shared_ptr<const LoomPaint::Program> LoomPaint::compiled(const folly::dynamic& source) {
  constexpr size_t kMaxPrograms = 256;
  const size_t key = source.hash();
  {
    std::lock_guard lock(programCacheMutex_);
    const auto bucket = programCache_.find(key);
    if (bucket != programCache_.end()) {
      for (const auto& entry : bucket->second) {
        if (entry.source == source) {
          return entry.program;
        }
      }
    }
  }
  std::shared_ptr<const Program> program = compile(source);
  std::lock_guard lock(programCacheMutex_);
  if (programCacheSize_ >= kMaxPrograms) {
    programCache_.clear();
    programCacheSize_ = 0;
  }
  programCache_[key].push_back({source, program});
  ++programCacheSize_;
  return program;
}

void LoomPaint::setProgram(Tag tag, const folly::dynamic& source) {
  setProgram(tag, compileProgram(source));
}

std::shared_ptr<const void> LoomPaint::compileProgram(const folly::dynamic& source) {
  return compiled(source);
}

void LoomPaint::setProgram(Tag tag, const std::shared_ptr<const void>& handle) {
  auto program = std::static_pointer_cast<const Program>(handle);
  used_.store(true, std::memory_order_relaxed);
  LoomSourcesAccess::markUsed();
  // A program reads its sources for as long as it is set: they count as wanted (a sensor runs only while read).
  const auto sources = program->sources;
  std::shared_ptr<const Program> previous;
  {
    std::lock_guard lock(mutex_);
    auto& state = states_[tag];
    previous = state.program;
    for (auto& [key, tags] : readers_) {
      tags.erase(std::remove(tags.begin(), tags.end(), tag), tags.end());
    }
    for (const auto key : program->sources) {
      readers_[key].push_back(tag);
    }
    state.program = std::move(program);
    state.animating = false;
    state.clock0 = -1;
    if ((state.program->touch || state.program->hits) && !state.touch) {
      state.touch = std::make_shared<Touch>();
    }
  }
  LoomSourcesAccess::retain(LoomSources::shared(), sources);
  if (previous != nullptr) {
    LoomSourcesAccess::release(LoomSources::shared(), previous->sources);
  }
  invalidate(tag);
}

void LoomPaint::removeProgram(Tag tag) {
  dropTag(tag);
  invalidate(tag);
}

void LoomPaint::setSize(Tag tag, double width, double height) {
  {
    std::lock_guard lock(mutex_);
    const auto found = states_.find(tag);
    if (found == states_.end() || (found->second.width == width && found->second.height == height)) {
      return;
    }
    found->second.width = width;
    found->second.height = height;
  }
  invalidate(tag);
}

void LoomPaint::dropTag(Tag tag) {
  std::shared_ptr<const Program> program;
  {
    std::lock_guard lock(mutex_);
    const auto found = states_.find(tag);
    if (found == states_.end()) {
      return;
    }
    program = found->second.program;
    states_.erase(found);
    for (auto& [key, tags] : readers_) {
      tags.erase(std::remove(tags.begin(), tags.end(), tag), tags.end());
    }
  }
  if (program != nullptr) {
    LoomSourcesAccess::release(LoomSources::shared(), program->sources);
  }
}

bool LoomPaint::has(Tag tag) const {
  std::lock_guard lock(mutex_);
  const auto found = states_.find(tag);
  return found != states_.end() && found->second.program->hasPaint;
}

bool LoomPaint::frameDue(Tag tag, double nowSeconds) {
  std::lock_guard lock(mutex_);
  const auto found = states_.find(tag);
  if (found == states_.end() || found->second.program->fps <= 0) {
    return true;
  }
  auto& state = found->second;
  // A little under the interval: display frames come in steps of the refresh period, not of the requested one.
  if (nowSeconds - state.lastDraw < 1.0 / state.program->fps - 0.002) {
    return false;
  }
  state.lastDraw = nowSeconds;
  return true;
}

bool LoomPaint::hasWarp(Tag tag) const {
  std::lock_guard lock(mutex_);
  const auto found = states_.find(tag);
  return found != states_.end() && found->second.program->hasWarp;
}

bool LoomPaint::warpFor(Tag tag, double nowSeconds, double width, double height, float* out) {
  bool startDriver = false;
  {
    std::lock_guard lock(mutex_);
    const auto found = states_.find(tag);
    if (found == states_.end() || !found->second.program->hasWarp) {
      return false;
    }
    auto& state = found->second;
    const auto& program = *state.program;
    auto& sources = LoomSources::shared();
    std::lock_guard sourcesLock(LoomSourcesAccess::mutex(sources));
    if (state.clock0 < 0) {
      state.clock0 = nowSeconds;
      state.lastNow = nowSeconds;
    }
    const double dt = std::clamp(nowSeconds - state.lastNow, 0.0, 0.1);
    state.lastNow = nowSeconds;
    bool moving = false;
    if (program.followers) {
      moving = LoomSourcesAccess::stepFollowers(program.nodes, dt);
    }
    static thread_local std::vector<float> scratch;
    Context c{program, sources, {}, scratch, state.touch.get(), nowSeconds, false};
    c.ext[kExtWidth] = width >= 0 ? width : state.width;
    c.ext[kExtHeight] = height >= 0 ? height : state.height;
    c.ext[kExtClock] = nowSeconds - state.clock0;
    if (state.touch) {
      c.ext[kExtTouchX] = state.touch->x;
      c.ext[kExtTouchY] = state.touch->y;
      c.ext[kExtTouchDown] = state.touch->down ? 1 : 0;
      c.ext[kExtTouchVx] = state.touch->vx;
      c.ext[kExtTouchVy] = state.touch->vy;
    }
    const double* previous = LoomSourcesAccess::ext();
    LoomSourcesAccess::ext() = c.ext;
    out[0] = static_cast<float>(program.warpKind);
    for (int i = 0; i < kWarpArgs; ++i) {
      out[1 + i] = static_cast<float>(evalNum(c, program.warpArgs[i]));
    }
    LoomSourcesAccess::ext() = previous;
    out[1 + kWarpArgs] = static_cast<float>(c.ext[kExtWidth]);
    out[2 + kWarpArgs] = static_cast<float>(c.ext[kExtHeight]);
    if (program.followers) {
      for (const auto& node : program.nodes) {
        moving = moving || node.follow.moving;
      }
    }
    const bool animating = program.clock || moving || (state.touch && state.touch->down && program.touch);
    startDriver = animating && !state.animating;
    state.animating = animating;
  }
  if (startDriver) {
    if (auto driver = copyHook(driverHook())) {
      driver();
    }
  }
  return true;
}

// ---- Platform -------------------------------------------------------------------------------------------------

bool LoomPaint::frameFor(Tag tag, double nowSeconds, std::vector<float>& out, double width, double height) {
  bool startDriver = false;
  {
    std::lock_guard lock(mutex_);
    const auto found = states_.find(tag);
    if (found == states_.end()) {
      return false;
    }
    auto& state = found->second;
    const auto& program = *state.program;
    auto& sources = LoomSources::shared();
    std::lock_guard sourcesLock(LoomSourcesAccess::mutex(sources));
    if (state.clock0 < 0) {
      state.clock0 = nowSeconds;
      state.lastNow = nowSeconds;
    }
    const double dt = std::clamp(nowSeconds - state.lastNow, 0.0, 0.1);
    state.lastNow = nowSeconds;
    bool moving = false;
    if (program.followers) {
      moving = LoomSourcesAccess::stepFollowers(program.nodes, dt);
    }
    bool live = false;
    // Evaluate once so followers see their new targets, then once more when one just started moving.
    emitFrame(program, sources, width >= 0 ? width : state.width, height >= 0 ? height : state.height, nowSeconds, nowSeconds - state.clock0, state.touch.get(), out, live);
    if (program.followers) {
      for (const auto& node : program.nodes) {
        moving = moving || node.follow.moving;
      }
    }
    if (state.touch) {
      pruneTouch(*state.touch, nowSeconds);
    }
    const bool animating = program.clock || moving || live || (state.touch && state.touch->down && program.touch);
    startDriver = animating && !state.animating;
    state.animating = animating;
  }
  if (startDriver) {
    if (auto driver = copyHook(driverHook())) {
      driver();
    }
  }
  return true;
}

void LoomPaint::pruneTouch(Touch& touch, double now) {
  while (!touch.taps.empty() && now - touch.taps.front().t > kMaxLife) {
    touch.taps.pop_front();
  }
  while (!touch.trail.empty() && now - touch.trail.front().t > kMaxLife) {
    touch.trail.pop_front();
  }
}

bool LoomPaint::animating(Tag tag) const {
  std::lock_guard lock(mutex_);
  const auto found = states_.find(tag);
  return found != states_.end() && found->second.animating;
}

void LoomPaint::animatingTags(std::vector<Tag>& out) const {
  std::lock_guard lock(mutex_);
  for (const auto& [tag, state] : states_) {
    if (state.animating) {
      out.push_back(tag);
    }
  }
}

bool LoomPaint::wantsTouch(Tag tag) const {
  std::lock_guard lock(mutex_);
  const auto found = states_.find(tag);
  return found != states_.end() && (found->second.program->touch || found->second.program->hits);
}

void LoomPaint::touched(Tag tag, TouchPhase phase, double x, double y, double nowSeconds) {
  bool startDriver = false;
  std::vector<std::pair<int, std::vector<int>>> events;
  {
    std::lock_guard lock(mutex_);
    const auto found = states_.find(tag);
    if (found == states_.end() || !found->second.touch) {
      return;
    }
    auto& state = found->second;
    auto& touch = *state.touch;
    const double dt = nowSeconds - touch.last;
    if (phase == kDown) {
      touch.vx = touch.vy = 0;
      touch.down = true;
      touch.taps.push_back({x, y, nowSeconds});
      touch.trail.push_back({x, y, nowSeconds});
    } else if (phase == kMove) {
      if (dt > 0.0005) {
        const double blend = std::min(1.0, dt / 0.05);
        touch.vx += ((x - touch.x) / dt - touch.vx) * blend;
        touch.vy += ((y - touch.y) / dt - touch.vy) * blend;
      }
      touch.down = true;
      touch.trail.push_back({x, y, nowSeconds});
    } else {
      touch.down = false;
      touch.vx = touch.vy = 0;
    }
    touch.x = x;
    touch.y = y;
    touch.last = nowSeconds;
    while (touch.taps.size() > kMaxTaps) {
      touch.taps.pop_front();
    }
    while (touch.trail.size() > kMaxTrail) {
      touch.trail.pop_front();
    }
    startDriver = !state.animating;
    state.animating = true;
    if (state.program->hits) {
      std::vector<int> under;
      if (phase == kDown || phase == kUp) {
        auto& sources = LoomSources::shared();
        std::lock_guard sourcesLock(LoomSourcesAccess::mutex(sources));
        hitProgram(*state.program, sources, state.width, state.height, nowSeconds, state.clock0 < 0 ? 0 : nowSeconds - state.clock0, &touch, x, y, under);
      }
      if (phase == kDown) {
        state.pressed = under;
        if (!under.empty()) {
          events.push_back({kPressIn, under});
        }
      } else if (phase == kUp || phase == kCancel) {
        if (!state.pressed.empty()) {
          if (phase == kUp && !under.empty() && under.front() == state.pressed.front()) {
            events.push_back({kPress, state.pressed});
          }
          events.push_back({kPressOut, state.pressed});
          state.pressed.clear();
        }
      }
    }
  }
  if (!events.empty()) {
    if (auto handler = copyHook(hitHook())) {
      for (auto& event : events) {
        handler(tag, event.first, std::move(event.second), x, y);
      }
    }
  }
  invalidate(tag);
  if (startDriver) {
    if (auto driver = copyHook(driverHook())) {
      driver();
    }
  }
}

void LoomPaint::sourceChanged(uint64_t key) {
  std::vector<Tag> tags;
  {
    std::lock_guard lock(mutex_);
    const auto found = readers_.find(key);
    if (found == readers_.end()) {
      return;
    }
    tags = found->second;
  }
  for (const Tag tag : tags) {
    invalidate(tag);
  }
}

// ---- JavaScript -----------------------------------------------------------------------------------------------

bool LoomPaint::evaluate(const folly::dynamic& program, double width, double height, double nowSeconds, std::vector<float>& out) {
  auto compiled = compile(program);
  auto& sources = LoomSources::shared();
  std::lock_guard sourcesLock(LoomSourcesAccess::mutex(sources));
  bool live = false;
  // Followers are their targets in an export: nothing has moved yet and nothing will.
  for (auto& node : compiled->nodes) {
    node.follow = {};
  }
  emitFrame(*compiled, sources, width, height, nowSeconds, 0, nullptr, out, live);
  for (auto& node : compiled->nodes) {
    if (node.op == LoomSourcesAccess::Expr::Op::Timing || node.op == LoomSourcesAccess::Expr::Op::Spring) {
      node.follow.moving = false;
    }
  }
  return true;
}

void LoomPaint::exportImage(
    std::vector<float> frame,
    int width,
    int height,
    double scale,
    std::string format,
    double quality,
    std::function<void(bool ok, std::string uriOrError)> done) {
  auto handler = copyHook(exportHook());
  if (!handler) {
    done(false, "paint export is not available on this platform");
    return;
  }
  handler(std::move(frame), width, height, scale, std::move(format), quality, std::move(done));
}

} // namespace facebook::react
