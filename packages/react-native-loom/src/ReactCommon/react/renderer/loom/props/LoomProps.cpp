/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomProps.h"

#include <span>

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <unordered_map>

#include <folly/Conv.h>
#include <jsi/JSIDynamic.h>
#include <jsi/jsi.h>

namespace facebook::react {

#pragma mark - Keys

namespace {

bool startsWith(std::string_view text, std::string_view prefix) {
  return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}
bool endsWith(std::string_view text, std::string_view suffix) {
  return text.size() > suffix.size() &&
      text.substr(text.size() - suffix.size()) == suffix;
}
bool contains(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

/** The props View's `FormsView` and `FormsStackingContext` read, and the event props that set a ViewEvents bit. */
bool readByViewTerms(std::string_view key) {
  static constexpr std::string_view names[] = {
      "collapsable", "pointerEvents", "nativeID", "testID", "accessible", "opacity", "transform", "zIndex", "position",
      "display", "overflow", "backgroundColor", "shadowColor", "accessibilityElementsHidden", "accessibilityViewIsModal",
      "accessibilityLiveRegion", "importantForAccessibility", "removeClippedSubviews", "cursor",
      "onSafeAreaInsetsChange", "experimental_onSafeAreaInsetsChange", "filter", "mixBlendMode", "isolation",
      "elevation", "accessibilityOrder", "experimental_accessibilityOrder", "boxShadow", "backgroundImage",
      "outlineWidth", "focusable", "nativeBackgroundAndroid", "nativeForegroundAndroid",
      "needsOffscreenAlphaCompositing", "renderToHardwareTextureAndroid", "screenReaderFocusable",
      "onPointerEnter", "onPointerMove", "onPointerLeave", "onMoveShouldSetResponder",
      "onMoveShouldSetResponderCapture", "onStartShouldSetResponder", "onStartShouldSetResponderCapture",
      "onResponderGrant", "onResponderReject", "onResponderStart", "onResponderEnd", "onResponderRelease",
      "onResponderMove", "onResponderTerminate", "onResponderTerminationRequest", "onShouldBlockNativeResponder",
      "onTouchStart", "onTouchMove", "onTouchEnd", "onTouchCancel", "onPointerEnterCapture", "onPointerLeaveCapture",
      "onPointerMoveCapture", "onPointerOver", "onPointerOut", "onPointerOverCapture", "onPointerOutCapture", "onClick",
      "onClickCapture", "onGotPointerCapture", "onLostPointerCapture", "onPointerDown", "onPointerDownCapture",
      "onPointerUp", "onPointerUpCapture"};
  for (const auto name : names) {
    if (key == name) {
      return true;
    }
  }
  return false;
}
/**
 * The renderer's per-name rules, evaluated once per key. They are the bodies that used to run per
 * prop per call: `classifyAnimatedPropKey`, `isStylePropName`, `LoomSignalTable::paintKeys`,
 * `isPaintKeyWithoutView` and `isLayoutShapeKey`.
 */
uint32_t computeFlags(LoomPropKey id, std::string_view key) {
  uint32_t flags = 0;
  if (key == "color" || endsWith(key, "Color")) {
    flags |= kLoomKeyColor;
  }
  if (id == LoomKey::Opacity || id == LoomKey::Elevation || id == LoomKey::ShadowOpacity ||
      id == LoomKey::ShadowRadius || id == LoomKey::ZIndex) {
    flags |= kLoomKeyNumber;
  }
  if (id == LoomKey::Accessible || id == LoomKey::Collapsable || id == LoomKey::Focusable ||
      id == LoomKey::RenderToHardwareTextureAndroid || id == LoomKey::NeedsOffscreenAlphaCompositing) {
    flags |= kLoomKeyBool;
  }
  if (id == LoomKey::BoxShadow || id == LoomKey::Filter || id == LoomKey::BackgroundImage) {
    flags |= kLoomKeyNestedColors;
  }
  if (readByViewTerms(key)) {
    flags |= kLoomKeyViewTerm;
    if (startsWith(key, "on") && key != "onSafeAreaInsetsChange") {
      flags |= kLoomKeyViewEvent;
    }
  }
  const bool yogaStyle = id >= LoomKey::Width && id <= LoomKey::InsetBlockEnd;
  if (yogaStyle) {
    flags |= kLoomKeyYogaStyle | kLoomKeyLayoutShape;
    if (key != "border" && startsWith(key, "border")) {
      flags |= kLoomKeyBorderWidth;
    }
  }
  if (id >= LoomKey::Direction && id <= LoomKey::OnLayout) {
    flags |= kLoomKeyLayoutShape;
  }
  // classifyAnimatedPropKey.
  if (key == "opacity" || key == "transform" || key == "transformOrigin" ||
      key == "backgroundColor" || key == "tintColor" || key == "overlayColor" ||
      key == "elevation" ||
      (startsWith(key, "border") && (contains(key, "Color") || contains(key, "Radius"))) ||
      startsWith(key, "shadow")) {
    flags |= kLoomKeyAnimPaint;
  } else if (
      startsWith(key, "font") || key == "lineHeight" || key == "letterSpacing" ||
      key == "lineSpacing" ||
      key == "textAlign" || key == "textAlignVertical" || key == "textTransform" ||
      key == "textDecorationLine" || key == "textShadowColor" ||
      key == "textShadowOffset" || key == "textShadowRadius" ||
      key == "allowFontScaling" || key == "numberOfLines") {
    flags |= kLoomKeyAnimText;
  }
  // LoomSignalTable::paintKeys.
  switch (id) {
    case LoomKey::Opacity:
    case LoomKey::BackgroundColor:
    case LoomKey::Transform:
    case LoomKey::TransformOrigin:
    case LoomKey::TintColor:
    case LoomKey::Color:
    case LoomKey::ShadowColor:
    case LoomKey::ShadowOpacity:
    case LoomKey::ShadowRadius:
    case LoomKey::BackfaceVisibility:
    case LoomKey::BorderColor:
    case LoomKey::BorderTopColor:
    case LoomKey::BorderRightColor:
    case LoomKey::BorderBottomColor:
    case LoomKey::BorderLeftColor:
    case LoomKey::BorderStartColor:
    case LoomKey::BorderEndColor:
    case LoomKey::BorderBlockColor:
    case LoomKey::BorderBlockStartColor:
    case LoomKey::BorderBlockEndColor:
      flags |= kLoomKeyPaintLane;
      break;
    default:
      break;
  }
  // isPaintKeyWithoutView.
  if (key == "borderStyle" || key == "borderCurve" || key == "shadowOffset" ||
      key == "shadowOpacity" || key == "shadowRadius" ||
      (startsWith(key, "border") && (endsWith(key, "Color") || endsWith(key, "Radius")))) {
    flags |= kLoomKeyPaintWithoutView;
  }
  return flags;
}

constexpr size_t kChunkBits = 8;
constexpr size_t kChunkSize = size_t{1} << kChunkBits;
constexpr size_t kMaxChunks = 65536 / kChunkSize;

struct KeyInfo {
  std::string name;
  uint32_t flags{0};
};

struct StringHash {
  using is_transparent = void;
  size_t operator()(std::string_view value) const noexcept {
    return std::hash<std::string_view>{}(value);
  }
};

/**
 * Ids are read without a lock: entries live in fixed chunks that are published once and never move.
 * Names are registered under a lock; the fixed keys are in an immutable table that needs none.
 */
class KeyRegistry {
 public:
  static KeyRegistry& shared() {
    static auto* registry = new KeyRegistry();
    return *registry;
  }

  LoomPropKey find(std::string_view name) {
    if (auto fixed = fixed_.find(name); fixed != fixed_.end()) {
      return fixed->second;
    }
    std::shared_lock lock(mutex_);
    const auto it = dynamic_.find(name);
    return it == dynamic_.end() ? 0 : it->second;
  }

  LoomPropKey idOf(std::string_view name) {
    if (auto fixed = fixed_.find(name); fixed != fixed_.end()) {
      return fixed->second;
    }
    {
      std::shared_lock lock(mutex_);
      if (const auto it = dynamic_.find(name); it != dynamic_.end()) {
        return it->second;
      }
    }
    std::unique_lock lock(mutex_);
    if (const auto it = dynamic_.find(name); it != dynamic_.end()) {
      return it->second;
    }
    const auto id = count_.load(std::memory_order_relaxed);
    if (id >= 65535) {
      throw std::runtime_error("Loom: more than 65534 distinct prop names");
    }
    write(static_cast<LoomPropKey>(id), name);
    dynamic_.emplace(std::string(name), static_cast<LoomPropKey>(id));
    count_.store(id + 1, std::memory_order_release);
    return static_cast<LoomPropKey>(id);
  }

  const KeyInfo& info(LoomPropKey id) const {
    static const KeyInfo kNone{};
    if (id >= count_.load(std::memory_order_acquire)) {
      return kNone;
    }
    return chunks_[id >> kChunkBits].load(std::memory_order_acquire)[id & (kChunkSize - 1)];
  }

  size_t count() const {
    return count_.load(std::memory_order_acquire);
  }

 private:
  KeyRegistry() {
    for (auto& chunk : chunks_) {
      chunk.store(nullptr, std::memory_order_relaxed);
    }
    static constexpr std::array<const char*, LoomKey::FixedCount> kNames = {{
        "",
#define LOOM_PROP_KEY(id, name) name,
#include "LoomPropKeyTable.h"
#undef LOOM_PROP_KEY
    }};
    for (size_t id = 1; id < kNames.size(); ++id) {
      write(static_cast<LoomPropKey>(id), kNames[id]);
      fixed_.emplace(kNames[id], static_cast<LoomPropKey>(id));
    }
    write(0, "");
    count_.store(kNames.size(), std::memory_order_release);
  }

  void write(LoomPropKey id, std::string_view name) {
    auto& slot = chunks_[id >> kChunkBits];
    auto* chunk = slot.load(std::memory_order_acquire);
    if (chunk == nullptr) {
      chunk = new KeyInfo[kChunkSize];
      slot.store(chunk, std::memory_order_release);
    }
    chunk[id & (kChunkSize - 1)] = KeyInfo{std::string(name), computeFlags(id, name)};
  }

  std::array<std::atomic<KeyInfo*>, kMaxChunks> chunks_{};
  std::atomic<size_t> count_{0};
  std::unordered_map<std::string, LoomPropKey, StringHash, std::equal_to<>> fixed_;
  std::shared_mutex mutex_;
  std::unordered_map<std::string, LoomPropKey, StringHash, std::equal_to<>> dynamic_;
};

} // namespace

LoomPropKey LoomPropKeys::idOf(std::string_view name) {
  return KeyRegistry::shared().idOf(name);
}
LoomPropKey LoomPropKeys::find(std::string_view name) {
  return KeyRegistry::shared().find(name);
}
const std::string& LoomPropKeys::nameOf(LoomPropKey key) {
  return KeyRegistry::shared().info(key).name;
}
uint32_t LoomPropKeys::flagsOf(LoomPropKey key) {
  return KeyRegistry::shared().info(key).flags;
}
void LoomPropKeys::addFlags(LoomPropKey key, uint32_t flags) {
  if (key != 0 && key < KeyRegistry::shared().count()) {
    const_cast<KeyInfo&>(KeyRegistry::shared().info(key)).flags |= flags;
  }
}
size_t LoomPropKeys::count() {
  return KeyRegistry::shared().count();
}

#pragma mark - Transform

const char* LoomTransform::nameOf(Op op) {
  switch (op) {
    case Op::Perspective:
      return "perspective";
    case Op::Rotate:
      return "rotate";
    case Op::RotateX:
      return "rotateX";
    case Op::RotateY:
      return "rotateY";
    case Op::RotateZ:
      return "rotateZ";
    case Op::Scale:
      return "scale";
    case Op::ScaleX:
      return "scaleX";
    case Op::ScaleY:
      return "scaleY";
    case Op::TranslateX:
      return "translateX";
    case Op::TranslateY:
      return "translateY";
    case Op::SkewX:
      return "skewX";
    case Op::SkewY:
      return "skewY";
    case Op::Matrix:
      return "matrix";
  }
  return "";
}

bool LoomTransform::isSimple2D() const {
  for (const auto& operation : operations) {
    switch (operation.op) {
      case Op::TranslateX:
      case Op::TranslateY:
        if (operation.unit == Unit::Percent) {
          return false;
        }
        break;
      case Op::Scale:
      case Op::ScaleX:
      case Op::ScaleY:
      case Op::Rotate:
      case Op::RotateZ:
        break;
      default:
        return false;
    }
  }
  return true;
}

bool LoomTransform::isIdentity() const {
  for (const auto& operation : operations) {
    switch (operation.op) {
      case Op::Scale:
      case Op::ScaleX:
      case Op::ScaleY:
        if (operation.value != 1.0) {
          return false;
        }
        break;
      case Op::Matrix:
      case Op::Perspective:
        return false;
      default:
        if (operation.value != 0.0) {
          return false;
        }
        break;
    }
  }
  return true;
}

double LoomTransform::radians(const Operation& operation) {
  return operation.unit == Unit::Deg ? operation.value * M_PI / 180.0 : operation.value;
}

namespace {

bool opFromName(std::string_view name, LoomTransform::Op& op) {
  using Op = LoomTransform::Op;
  static constexpr std::array<std::pair<std::string_view, Op>, 13> kOps = {{
      {"perspective", Op::Perspective},
      {"rotate", Op::Rotate},
      {"rotateX", Op::RotateX},
      {"rotateY", Op::RotateY},
      {"rotateZ", Op::RotateZ},
      {"scale", Op::Scale},
      {"scaleX", Op::ScaleX},
      {"scaleY", Op::ScaleY},
      {"translateX", Op::TranslateX},
      {"translateY", Op::TranslateY},
      {"skewX", Op::SkewX},
      {"skewY", Op::SkewY},
      {"matrix", Op::Matrix},
  }};
  for (const auto& [candidate, value] : kOps) {
    if (candidate == name) {
      op = value;
      return true;
    }
  }
  return false;
}

/** `12.5deg`, `0.3rad`, `50%`: the number and unit, exactly as JS wrote them. */
bool parseUnitString(const std::string& text, LoomTransform::Unit& unit, double& value) {
  std::string_view view(text);
  std::string_view number;
  if (endsWith(view, "deg")) {
    unit = LoomTransform::Unit::Deg;
    number = view.substr(0, view.size() - 3);
  } else if (endsWith(view, "rad")) {
    unit = LoomTransform::Unit::Rad;
    number = view.substr(0, view.size() - 3);
  } else if (endsWith(view, "%")) {
    unit = LoomTransform::Unit::Percent;
    number = view.substr(0, view.size() - 1);
  } else {
    return false;
  }
  auto parsed = folly::tryTo<double>(number);
  if (!parsed.hasValue() || !std::isfinite(*parsed)) {
    return false;
  }
  value = *parsed;
  // Only a form `toDynamic` writes back the same way (no `+`, no leading zeros, no exponent).
  return folly::to<std::string>(value) == number;
}

std::string formatNumber(double value) {
  return folly::to<std::string>(value);
}

} // namespace

namespace {
/** A string operand (`45deg`, `50%`) for `operation.op`; false when the op takes no such unit. */
bool operationFromString(const std::string& text, LoomTransform::Operation& operation) {
  using Op = LoomTransform::Op;
  using Unit = LoomTransform::Unit;
  if (!parseUnitString(text, operation.unit, operation.value)) {
    return false;
  }
  const auto op = operation.op;
  const bool angle = op == Op::Rotate || op == Op::RotateX || op == Op::RotateY ||
      op == Op::RotateZ || op == Op::SkewX || op == Op::SkewY;
  const bool translate = op == Op::TranslateX || op == Op::TranslateY;
  return !(
      (operation.unit == Unit::Percent && !translate) || (operation.unit != Unit::Percent && !angle));
}
// A 2D matrix of nine values is widened to the 4x4 form, as Fabric does.
std::vector<double> widenedMatrix(const std::vector<double>& nine) {
  return {nine[0], nine[1], 0, nine[2], nine[3], nine[4], 0, nine[5], 0, 0, 1, 0, nine[6], nine[7], 0, nine[8]};
}

bool hasSuffixedNumber(const std::string& text, std::initializer_list<std::string_view> suffixes) {
  for (const auto suffix : suffixes) {
    if (endsWith(text, suffix)) {
      return folly::tryTo<double>(std::string_view(text).substr(0, text.size() - suffix.size())).hasValue();
    }
  }
  return false;
}

// Whether Fabric's converter rejects the whole transform: an unknown operation or an operand it does not take.
bool fabricRejectsTransform(const LoomArray& array) {
  const auto isPercentOrNumber = [](const LoomValue& value) {
    return value.isNumber() || (value.isString() && hasSuffixedNumber(value.getString(), {"%"}));
  };
  for (const auto& item : array.items) {
    const auto* object = item.object();
    if (object == nullptr || object->items.size() != 1) {
      return true;
    }
    const auto& [name, value] = object->items.front();
    if (name == "matrix") {
      const auto* elements = value.array();
      if (array.items.size() != 1 || elements == nullptr || (elements->items.size() != 9 && elements->items.size() != 16)) {
        return true;
      }
      for (const auto& element : elements->items) {
        if (!element.isNumber()) {
          return true;
        }
      }
    } else if (name == "perspective" || name == "scale" || name == "scaleX" || name == "scaleY" || name == "scaleZ") {
      if (!value.isNumber()) {
        return true;
      }
    } else if (name == "translateX" || name == "translateY") {
      if (!isPercentOrNumber(value)) {
        return true;
      }
    } else if (name == "translate") {
      const auto* pair = value.array();
      if (pair == nullptr || pair->items.size() != 2 || !isPercentOrNumber(pair->items[0]) || !isPercentOrNumber(pair->items[1])) {
        return true;
      }
    } else if (name == "rotate" || name == "rotateX" || name == "rotateY" || name == "rotateZ" || name == "skewX" || name == "skewY") {
      if (!value.isNumber() && !(value.isString() && hasSuffixedNumber(value.getString(), {"deg", "rad", "grad", "turn"}))) {
        return true;
      }
    }
  }
  return false;
}

/**
 * What Fabric's converter keeps of a transform: an operation it does not know is skipped, a bool in a matrix is a number.
 * False when the array is not a list of single-key objects. `changed` says `kept` differs from `array`.
 */
bool fabricKeptTransform(const LoomArray& array, LoomArray& kept, bool& changed) {
  static constexpr std::string_view known[] = {"matrix", "perspective", "rotateX", "rotateY", "rotateZ", "rotate", "scale", "scaleX",
                                               "scaleY", "scaleZ", "translate", "translateX", "translateY", "skewX", "skewY"};
  for (const auto& item : array.items) {
    const auto* object = item.object();
    if (object == nullptr || object->items.size() != 1) {
      return false;
    }
    const auto& [name, value] = object->items.front();
    if (std::find(std::begin(known), std::end(known), std::string_view(name)) == std::end(known)) {
      changed = true;
      continue;
    }
    if (name == "matrix" && array.items.size() != 1) {
      return false;
    }
    const auto* elements = name == "matrix" ? value.array() : nullptr;
    const bool hasBool = elements != nullptr &&
        std::any_of(elements->items.begin(), elements->items.end(), [](const LoomValue& element) { return element.isBool(); });
    if (!hasBool) {
      kept.items.push_back(item);
      continue;
    }
    changed = true;
    auto* numbers = new LoomArray();
    for (const auto& element : elements->items) {
      numbers->items.push_back(element.isBool() ? LoomValue(static_cast<int64_t>(element.asDouble() != 0)) : element);
    }
    auto* copy = new LoomObject();
    copy->items.emplace_back(name, LoomValue::adopt(numbers));
    kept.items.push_back(LoomValue::adopt(copy));
  }
  return true;
}

/** The one transform normaliser, over the ingestion form: typed when it has an exact typed form, none when Fabric rejects it. */
LoomValue normalizedTransform(LoomValue array) {
  const auto& source = *array.array();
  if (auto* transform = LoomTransform::parse(source)) {
    return LoomValue::adopt(transform);
  }
  auto keptValue = LoomValue::adopt(new LoomArray());
  auto& kept = const_cast<LoomArray&>(*keptValue.array());
  bool changed = false;
  if (!fabricKeptTransform(source, kept, changed) || fabricRejectsTransform(kept)) {
    return LoomValue::adopt(new LoomTransform());
  }
  if (!changed) {
    return array;
  }
  if (auto* transform = LoomTransform::parse(kept)) {
    return LoomValue::adopt(transform);
  }
  return keptValue;
}
} // namespace

LoomTransform* LoomTransform::parse(const LoomArray& array) {
  auto transform = std::make_unique<LoomTransform>();
  transform->operations.reserve(array.items.size());
  for (const auto& item : array.items) {
    const auto* object = item.object();
    if (object == nullptr || object->items.size() != 1) {
      return nullptr;
    }
    const auto& [name, value] = object->items.front();
    Op op;
    if (!opFromName(name, op)) {
      return nullptr;
    }
    Operation operation{op, Unit::Number, 0, 0};
    if (op == Op::Matrix) {
      const auto* elements = value.array();
      if (array.items.size() != 1 || elements == nullptr || (elements->items.size() != 16 && elements->items.size() != 9)) {
        return nullptr;
      }
      std::vector<double> matrix;
      matrix.reserve(16);
      for (const auto& element : elements->items) {
        if (!element.isNumber()) {
          return nullptr;
        }
        matrix.push_back(element.asDouble());
      }
      if (matrix.size() == 9) {
        matrix = widenedMatrix(matrix);
      }
      operation.matrix = static_cast<uint16_t>(transform->matrices.size());
      transform->matrices.push_back(std::move(matrix));
    } else if (value.isNumber()) {
      operation.value = value.asDouble();
    } else if (value.isString()) {
      if (!operationFromString(value.getString(), operation)) {
        return nullptr;
      }
    } else {
      return nullptr;
    }
    transform->operations.push_back(operation);
  }
  return transform.release();
}

LoomTransform* LoomTransform::parse(jsi::Runtime& runtime, const jsi::Array& array) {
  const auto size = array.size(runtime);
  auto transform = std::make_unique<LoomTransform>();
  transform->operations.reserve(size);
  for (size_t i = 0; i < size; ++i) {
    auto item = array.getValueAtIndex(runtime, i);
    if (!item.isObject()) {
      return nullptr;
    }
    // Every JSI call here can take a lock (Reanimated's worklet runtime) and costs a Hermes entry,
    // so the values are moved, never cloned. An array or function item needs no own check: its
    // names are not one op name, and the reference conversion takes it.
    auto object = std::move(item).getObject(runtime);
    auto names = object.getPropertyNames(runtime);
    if (names.size(runtime) != 1) {
      return nullptr;
    }
    auto nameString = names.getValueAtIndex(runtime, 0).getString(runtime);
    const auto name = nameString.utf8(runtime);
    Op op;
    if (!opFromName(name, op)) {
      return nullptr;
    }
    const auto value = object.getProperty(runtime, nameString);
    Operation operation{op, Unit::Number, 0, 0};
    if (op == Op::Matrix) {
      if (size != 1 || !value.isObject() || !value.getObject(runtime).isArray(runtime)) {
        return nullptr;
      }
      auto elements = value.getObject(runtime).getArray(runtime);
      if (elements.size(runtime) != 16) {
        return nullptr;
      }
      std::vector<double> matrix;
      matrix.reserve(16);
      for (size_t element = 0; element < 16; ++element) {
        const auto number = elements.getValueAtIndex(runtime, element);
        if (!number.isNumber()) {
          return nullptr;
        }
        matrix.push_back(number.getNumber());
      }
      operation.matrix = static_cast<uint16_t>(transform->matrices.size());
      transform->matrices.push_back(std::move(matrix));
    } else if (value.isNumber()) {
      operation.value = value.getNumber();
    } else if (value.isString()) {
      if (!operationFromString(value.getString(runtime).utf8(runtime), operation)) {
        return nullptr;
      }
    } else {
      return nullptr;
    }
    transform->operations.push_back(operation);
  }
  return transform.release();
}

folly::dynamic LoomTransform::toDynamic() const {
  folly::dynamic array = folly::dynamic::array();
  array.reserve(operations.size());
  for (const auto& operation : operations) {
    folly::dynamic value;
    if (operation.op == Op::Matrix) {
      value = folly::dynamic::array();
      for (const auto element : matrices[operation.matrix]) {
        value.push_back(element);
      }
    } else {
      switch (operation.unit) {
        case Unit::Number:
          value = operation.value;
          break;
        case Unit::Deg:
          value = formatNumber(operation.value) + "deg";
          break;
        case Unit::Rad:
          value = formatNumber(operation.value) + "rad";
          break;
        case Unit::Percent:
          value = formatNumber(operation.value) + "%";
          break;
      }
    }
    array.push_back(folly::dynamic::object(nameOf(operation.op), std::move(value)));
  }
  return array;
}

#pragma mark - Value

const LoomValue* LoomObject::get(std::string_view key) const {
  for (const auto& item : items) {
    if (item.first == key) {
      return &item.second;
    }
  }
  return nullptr;
}

const LoomValue* LoomValue::get(std::string_view key) const {
  return type_ == Type::Object ? object_->get(key) : nullptr;
}

void LoomValue::retainHeap() const noexcept {
  switch (type_) {
    case Type::String:
      loom_props_detail::retain(string_);
      break;
    case Type::Object:
      loom_props_detail::retain(object_);
      break;
    case Type::Array:
      loom_props_detail::retain(array_);
      break;
    case Type::Transform:
      loom_props_detail::retain(transform_);
      break;
    default:
      break;
  }
}

void LoomValue::releaseHeap() noexcept {
  switch (type_) {
    case Type::String:
      loom_props_detail::release(string_);
      break;
    case Type::Object:
      loom_props_detail::release(object_);
      break;
    case Type::Array:
      loom_props_detail::release(array_);
      break;
    case Type::Transform:
      loom_props_detail::release(transform_);
      break;
    default:
      break;
  }
}

const std::string& LoomValue::getString() const {
  static const std::string kEmpty;
  return type_ == Type::String ? string_->value : kEmpty;
}

bool LoomValue::operator==(const LoomValue& other) const {
  if (isNumber() && other.isNumber()) {
    if (type_ == Type::Int && other.type_ == Type::Int) {
      return int_ == other.int_;
    }
    return asDouble() == other.asDouble();
  }
  if (type_ != other.type_) {
    return false;
  }
  if (int_ == other.int_) {
    return true; // same scalar bits or same shared object
  }
  switch (type_) {
    case Type::Null:
      return true;
    case Type::Bool:
      return (int_ != 0) == (other.int_ != 0);
    case Type::String:
      return string_->value == other.string_->value;
    case Type::Object: {
      const auto& a = object_->items;
      const auto& b = other.object_->items;
      if (a.size() != b.size()) {
        return false;
      }
      // Key order is not part of a JS value's identity.
      for (const auto& item : a) {
        const auto* match = other.object_->get(item.first);
        if (match == nullptr || !(*match == item.second)) {
          return false;
        }
      }
      return true;
    }
    case Type::Array:
      return array_->items == other.array_->items;
    case Type::Transform: {
      const auto& a = *transform_;
      const auto& b = *other.transform_;
      if (a.operations.size() != b.operations.size()) {
        return false;
      }
      for (size_t i = 0; i < a.operations.size(); ++i) {
        const auto& x = a.operations[i];
        const auto& y = b.operations[i];
        if (x.op != y.op || x.unit != y.unit) {
          return false;
        }
        if (x.op == LoomTransform::Op::Matrix
                ? a.matrices[x.matrix] != b.matrices[y.matrix]
                : x.value != y.value) {
          return false;
        }
      }
      return true;
    }
    default:
      return false;
  }
}

folly::dynamic LoomValue::toDynamic() const {
  switch (type_) {
    case Type::Null:
      return nullptr;
    case Type::Bool:
      return int_ != 0;
    case Type::Int:
      return int_;
    case Type::Double:
      return double_;
    case Type::String:
      return string_->value;
    case Type::Object: {
      folly::dynamic object = folly::dynamic::object();
      object.reserve(object_->items.size());
      for (const auto& [key, value] : object_->items) {
        object.insert(key, value.toDynamic());
      }
      return object;
    }
    case Type::Array: {
      folly::dynamic array = folly::dynamic::array();
      array.reserve(array_->items.size());
      for (const auto& value : array_->items) {
        array.push_back(value.toDynamic());
      }
      return array;
    }
    case Type::Transform:
      return transform_->toDynamic();
  }
  return nullptr;
}

LoomValue LoomValue::fromDynamic(const folly::dynamic& value, bool transformKey) {
  switch (value.type()) {
    case folly::dynamic::NULLT:
      return nullptr;
    case folly::dynamic::BOOL:
      return value.getBool();
    case folly::dynamic::INT64:
      return LoomValue(static_cast<int64_t>(value.getInt()));
    case folly::dynamic::DOUBLE:
      return value.getDouble();
    case folly::dynamic::STRING:
      return LoomValue(value.getString());
    case folly::dynamic::OBJECT: {
      auto* object = new LoomObject();
      object->items.reserve(value.size());
      for (const auto& [key, member] : value.items()) {
        object->items.emplace_back(
            key.isString() ? key.getString() : key.asString(), fromDynamic(member));
      }
      return adopt(object);
    }
    case folly::dynamic::ARRAY: {
      auto* array = new LoomArray();
      array->items.reserve(value.size());
      for (const auto& member : value) {
        array->items.push_back(fromDynamic(member));
      }
      return transformKey ? normalizedTransform(adopt(array)) : adopt(array);
    }
  }
  return nullptr;
}

LoomValue LoomValue::fromJsi(
    jsi::Runtime& runtime,
    const jsi::Value& value,
    bool transformKey,
    bool inArray) {
  // A primitive copies without a runtime call; an object clones once, as `getObject` would.
  return fromJsi(runtime, jsi::Value(runtime, value), transformKey, inArray);
}

LoomValue LoomValue::fromJsi(
    jsi::Runtime& runtime,
    jsi::Value&& value,
    bool transformKey,
    bool inArray) {
  if (value.isNumber()) {
    return value.getNumber();
  }
  if (value.isString()) {
    return LoomValue(std::move(value).getString(runtime).utf8(runtime));
  }
  if (value.isBool()) {
    return value.getBool();
  }
  if (value.isUndefined() || value.isNull()) {
    return nullptr;
  }
  if (!value.isObject()) {
    // BigInt / Symbol: the reference conversion raises its error.
    return fromDynamic(jsi::dynamicFromValue(runtime, value));
  }
  // Moved, not cloned; arrays (transforms, the common object here) are tested first.
  auto object = std::move(value).getObject(runtime);
  const bool isArray = object.isArray(runtime);
  if (!isArray && object.isFunction(runtime)) {
    if (inArray) {
      throw jsi::JSError(runtime, "JS Functions are not convertible to dynamic");
    }
    return nullptr;
  }
  if (isArray) {
    auto jsArray = std::move(object).getArray(runtime);
    const auto size = jsArray.size(runtime);
    if (transformKey) {
      // Directly when the transform has an exact typed form (the case for every transform React
      // Native's own props and Reanimated's frames write).
      if (auto* parsed = LoomTransform::parse(runtime, jsArray)) {
        return adopt(parsed);
      }
      // Anything else is normalised from the generic form.
      auto* generic = new LoomArray();
      generic->items.reserve(size);
      for (size_t i = 0; i < size; ++i) {
        generic->items.push_back(fromJsi(runtime, jsArray.getValueAtIndex(runtime, i), false, true));
      }
      return normalizedTransform(adopt(generic));
    }
    auto* array = new LoomArray();
    array->items.reserve(size);
    for (size_t i = 0; i < size; ++i) {
      array->items.push_back(fromJsi(runtime, jsArray.getValueAtIndex(runtime, i), false, true));
    }
    return adopt(array);
  }
  auto names = object.getPropertyNames(runtime);
  const auto count = names.size(runtime);
  auto* result = new LoomObject();
  auto owned = adopt(result);
  result->items.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    auto name = names.getValueAtIndex(runtime, i).getString(runtime);
    auto member = object.getProperty(runtime, name);
    if (member.isUndefined()) {
      continue;
    }
    result->items.emplace_back(name.utf8(runtime), fromJsi(runtime, std::move(member), false, false));
  }
  return owned;
}

#pragma mark - Props

const LoomValue* LoomProps::get(LoomPropKey key) const {
  if (rep_ == nullptr) {
    return nullptr;
  }
  const auto* entries = rep_->data();
  const auto size = rep_->count;
  if (size <= 16) {
    for (size_t i = 0; i < size; ++i) {
      if (entries[i].key == key) {
        return &entries[i].value;
      }
      if (entries[i].key > key) {
        return nullptr;
      }
    }
    return nullptr;
  }
  const auto it = std::lower_bound(
      entries, entries + size, key, [](const LoomPropEntry& entry, LoomPropKey k) {
        return entry.key < k;
      });
  return it != entries + size && it->key == key ? &it->value : nullptr;
}

const std::string& LoomProps::stringAt(LoomPropKey key) const {
  static const std::string kEmpty;
  const auto* value = get(key);
  return value == nullptr ? kEmpty : value->getString();
}

LoomProps::Rep* LoomProps::allocate(uint32_t capacity) {
  void* memory = ::operator new(sizeof(Rep) + static_cast<size_t>(capacity) * sizeof(LoomPropEntry));
  auto* rep = new (memory) Rep();
  rep->capacity = capacity;
  return rep;
}

LoomProps::Rep* LoomProps::writable(uint32_t capacity) {
  if (rep_ == nullptr) {
    rep_ = allocate(capacity);
    return rep_;
  }
  const bool unique = rep_->refs.load(std::memory_order_acquire) == 1;
  if (unique && rep_->capacity >= capacity) {
    return rep_;
  }
  auto* copy = allocate(std::max(capacity, rep_->count));
  auto* from = rep_->data();
  auto* to = copy->data();
  for (uint32_t i = 0; i < rep_->count; ++i) {
    if (unique) {
      new (to + i) LoomPropEntry(std::move(from[i]));
    } else {
      new (to + i) LoomPropEntry(from[i]);
    }
    ++copy->count;
  }
  loom_props_detail::release(rep_);
  rep_ = copy;
  return rep_;
}

LoomProps::Entries LoomProps::mutableEntries() {
  if (rep_ != nullptr) {
    writable(rep_->capacity);
  }
  return Entries(*this);
}

void LoomProps::Entries::reserve(size_t capacity) {
  owner_.writable(static_cast<uint32_t>(capacity));
}

void LoomProps::Entries::push_back(LoomPropEntry entry) {
  const uint32_t count = owner_.rep_ == nullptr ? 0 : owner_.rep_->count;
  auto* rep = owner_.writable(
      owner_.rep_ != nullptr && count < owner_.rep_->capacity ? owner_.rep_->capacity : std::max<uint32_t>(6, count * 2));
  new (rep->data() + rep->count) LoomPropEntry(std::move(entry));
  ++rep->count;
}

LoomPropEntry* LoomProps::Entries::insert(LoomPropEntry* position, LoomPropEntry entry) {
  const auto index = owner_.rep_ == nullptr ? 0 : position - owner_.rep_->data();
  const uint32_t count = owner_.rep_ == nullptr ? 0 : owner_.rep_->count;
  auto* rep = owner_.writable(
      owner_.rep_ != nullptr && count < owner_.rep_->capacity ? owner_.rep_->capacity : std::max<uint32_t>(6, count * 2));
  auto* data = rep->data();
  if (static_cast<uint32_t>(index) == count) {
    new (data + count) LoomPropEntry(std::move(entry));
  } else {
    new (data + count) LoomPropEntry(std::move(data[count - 1]));
    std::move_backward(data + index, data + count - 1, data + count);
    data[index] = std::move(entry);
  }
  ++rep->count;
  return data + index;
}

LoomPropEntry* LoomProps::Entries::erase(LoomPropEntry* first, LoomPropEntry* last) {
  auto* rep = owner_.rep_;
  auto* data = rep->data();
  const auto index = first - data;
  auto* newEnd = std::move(last, data + rep->count, first);
  for (auto* it = newEnd; it != data + rep->count; ++it) {
    it->~LoomPropEntry();
  }
  rep->count = static_cast<uint32_t>(newEnd - data);
  return data + index;
}

void LoomProps::set(LoomPropKey key, LoomValue value) {
  auto entries = mutableEntries();
  auto it = std::lower_bound(
      entries.begin(), entries.end(), key, [](const LoomPropEntry& entry, LoomPropKey k) {
        return entry.key < k;
      });
  if (it != entries.end() && it->key == key) {
    it->value = std::move(value);
  } else {
    entries.insert(it, LoomPropEntry{key, std::move(value)});
  }
}

void LoomProps::append(LoomPropKey key, LoomValue value) {
  if (rep_ != nullptr && rep_->count != 0 && rep_->data()[rep_->count - 1].key >= key) {
    set(key, std::move(value));
    return;
  }
  mutableEntries().push_back(LoomPropEntry{key, std::move(value)});
}

bool LoomProps::erase(LoomPropKey key) {
  if (get(key) == nullptr) {
    return false;
  }
  auto entries = mutableEntries();
  auto it = std::lower_bound(
      entries.begin(), entries.end(), key, [](const LoomPropEntry& entry, LoomPropKey k) {
        return entry.key < k;
      });
  entries.erase(it);
  return true;
}

void LoomProps::merge(const LoomProps& patch) {
  if (patch.empty()) {
    return;
  }
  if (empty()) {
    *this = patch;
    return;
  }
  const std::span<const LoomPropEntry> incoming(patch.begin(), patch.size());
  // One linear walk when the patch only overwrites (the common case); a merge into a new list
  // when it adds keys.
  auto entries = mutableEntries();
  bool allPresent = true;
  {
    size_t i = 0;
    for (const auto& entry : incoming) {
      while (i < entries.size() && entries[i].key < entry.key) {
        ++i;
      }
      if (i == entries.size() || entries[i].key != entry.key) {
        allPresent = false;
        break;
      }
      entries[i].value = entry.value;
    }
  }
  if (allPresent) {
    return;
  }
  LoomProps result;
  auto merged = result.mutableEntries();
  merged.reserve(entries.size() + incoming.size());
  size_t a = 0;
  size_t b = 0;
  while (a < entries.size() || b < incoming.size()) {
    if (b == incoming.size() || (a < entries.size() && entries[a].key < incoming[b].key)) {
      merged.push_back(std::move(entries[a++]));
    } else if (a == entries.size() || incoming[b].key < entries[a].key) {
      merged.push_back(incoming[b++]);
    } else {
      merged.push_back(incoming[b++]);
      ++a;
    }
  }
  *this = std::move(result);
}

bool LoomProps::sameKeys(const LoomProps& other) const {
  if (size() != other.size()) {
    return false;
  }
  const auto* a = begin();
  const auto* b = other.begin();
  for (size_t i = 0; i < size(); ++i) {
    if (a[i].key != b[i].key) {
      return false;
    }
  }
  return true;
}

void LoomProps::assignValues(const LoomProps& source) {
  if (rep_ == source.rep_) {
    return;
  }
  const auto count = source.size();
  if (count == 0 || !sameKeys(source)) {
    *this = source;
    return;
  }
  auto entries = mutableEntries();
  for (size_t i = 0; i < count; ++i) {
    auto& target = entries[i].value;
    const auto& value = source.begin()[i].value;
    if (value.isTransform()) {
      const auto* from = value.transform();
      auto* to = target.uniqueTransform();
      if (to != nullptr && from->matrices.empty() && to->matrices.empty() &&
          to->operations.size() == from->operations.size()) {
        to->operations = from->operations; // same size: no allocation
        continue;
      }
      if (from->matrices.empty()) {
        auto* copy = new LoomTransform();
        copy->operations = from->operations;
        target = LoomValue::adopt(copy);
        continue;
      }
    }
    target = value;
  }
}

bool LoomProps::operator==(const LoomProps& other) const {
  if (rep_ == other.rep_) {
    return true;
  }
  if (size() != other.size()) {
    return false;
  }
  const auto* a = begin();
  const auto* b = other.begin();
  for (size_t i = 0; i < size(); ++i) {
    if (a[i].key != b[i].key || !(a[i].value == b[i].value)) {
      return false;
    }
  }
  return true;
}

folly::dynamic LoomProps::toDynamic() const {
  folly::dynamic object = folly::dynamic::object();
  object.reserve(size());
  for (const auto& entry : *this) {
    object.insert(LoomPropKeys::nameOf(entry.key), entry.value.toDynamic());
  }
  return object;
}

LoomProps LoomProps::fromDynamic(const folly::dynamic& object) {
  LoomProps props;
  if (!object.isObject()) {
    return props;
  }
  auto entries = props.mutableEntries();
  entries.reserve(object.size());
  for (const auto& [key, value] : object.items()) {
    if (!key.isString()) {
      continue;
    }
    const auto id = LoomPropKeys::idOf(key.getString());
    entries.push_back(LoomPropEntry{id, LoomValue::fromDynamic(value, id == LoomKey::Transform)});
  }
  std::sort(entries.begin(), entries.end(), [](const LoomPropEntry& a, const LoomPropEntry& b) {
    return a.key < b.key;
  });
  return props;
}

#pragma mark - Hoisting

void LoomProps::resetYogaStyleKeys() {
  bool any = false;
  for (const auto& entry : *this) {
    any = any || isYogaStyleKey(entry.key);
  }
  if (!any) {
    return;
  }
  for (auto& entry : mutableEntries()) {
    if (isYogaStyleKey(entry.key)) {
      entry.value = nullptr;
    }
  }
}

namespace {

/**
 * Merges a `style` object (or an array of them) into the top level of `props`. Keys are merged one
 * by one, so a patch touching one field cannot drop the others, and a `null` value is kept as an
 * explicit reset. A null style inside an array resets the Yoga keys merged so far, as React's
 * attribute payload does.
 */
void mergeStyleInto(LoomProps& props, const folly::dynamic& style) {
  if (style.isObject()) {
    for (const auto& entry : style.items()) {
      if (entry.first.isString()) {
        const auto key = LoomPropKeys::idOf(entry.first.getString());
        props.set(key, LoomValue::fromDynamic(entry.second, key == LoomKey::Transform));
      }
    }
  } else if (style.isArray()) {
    for (const auto& entry : style) {
      mergeStyleInto(props, entry);
    }
  } else if (style.isNull()) {
    props.resetYogaStyleKeys();
  }
}

void mergeStyleInto(LoomProps& props, jsi::Runtime& runtime, const jsi::Value& style) {
  if (style.isNull()) {
    props.resetYogaStyleKeys();
    return;
  }
  if (!style.isObject()) {
    return;
  }
  auto object = style.getObject(runtime);
  if (object.isFunction(runtime)) {
    return;
  }
  if (object.isArray(runtime)) {
    auto array = object.getArray(runtime);
    const auto size = array.size(runtime);
    for (size_t i = 0; i < size; ++i) {
      mergeStyleInto(props, runtime, array.getValueAtIndex(runtime, i));
    }
    return;
  }
  auto names = object.getPropertyNames(runtime);
  const auto count = names.size(runtime);
  for (size_t i = 0; i < count; ++i) {
    auto name = names.getValueAtIndex(runtime, i).getString(runtime);
    auto member = object.getProperty(runtime, name);
    if (member.isUndefined()) {
      continue;
    }
    const auto key = LoomPropKeys::idOf(name.utf8(runtime));
    props.set(key, LoomValue::fromJsi(runtime, std::move(member), key == LoomKey::Transform));
  }
}

void sortEntries(LoomProps::Entries entries) {
  std::stable_sort(entries.begin(), entries.end(), [](const LoomPropEntry& a, const LoomPropEntry& b) {
    return a.key < b.key;
  });
}

} // namespace

LoomProps LoomProps::hoisted(const folly::dynamic& props) {
  LoomProps hoisted;
  if (!props.isObject()) {
    return hoisted;
  }
  const folly::dynamic* style = nullptr;
  auto entries = hoisted.mutableEntries();
  entries.reserve(props.size());
  for (const auto& item : props.items()) {
    if (!item.first.isString()) {
      continue;
    }
    if (item.first.getString() == "style") {
      style = &item.second;
      continue;
    }
    const auto key = LoomPropKeys::idOf(item.first.getString());
    entries.push_back(
        LoomPropEntry{key, LoomValue::fromDynamic(item.second, key == LoomKey::Transform)});
  }
  sortEntries(entries);
  if (style != nullptr) {
    if (style->isNull()) {
      // Preserve the reset marker until it can be merged against the existing live props.
      hoisted.set(LoomKey::Style, nullptr);
    } else {
      mergeStyleInto(hoisted, *style);
    }
  }
  return hoisted;
}

LoomProps LoomProps::hoisted(jsi::Runtime& runtime, const jsi::Value& value) {
  LoomProps hoisted;
  if (!value.isObject()) {
    return hoisted;
  }
  auto object = value.getObject(runtime);
  if (object.isFunction(runtime) || object.isArray(runtime)) {
    return hoisted;
  }
  auto names = object.getPropertyNames(runtime);
  const auto count = names.size(runtime);
  auto entries = hoisted.mutableEntries();
  entries.reserve(count);
  std::optional<jsi::Value> style;
  for (size_t i = 0; i < count; ++i) {
    auto name = names.getValueAtIndex(runtime, i).getString(runtime);
    auto member = object.getProperty(runtime, name);
    if (member.isUndefined()) {
      continue;
    }
    auto utf8 = name.utf8(runtime);
    if (utf8 == "style") {
      style = std::move(member);
      continue;
    }
    const auto key = LoomPropKeys::idOf(utf8);
    entries.push_back(
        LoomPropEntry{key, LoomValue::fromJsi(runtime, std::move(member), key == LoomKey::Transform)});
  }
  sortEntries(entries);
  if (style.has_value()) {
    if (style->isNull()) {
      hoisted.set(LoomKey::Style, nullptr);
    } else {
      mergeStyleInto(hoisted, runtime, *style);
    }
  }
  return hoisted;
}

} // namespace facebook::react
