/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// Typed props (design: .local/loom-typed-props-spec.md).
//
// `LoomPropKey`  a process-wide id per prop name; the core keys have fixed ids (LoomPropKeyTable.h).
// `LoomValue`    a 16-byte tagged value: null, bool, int, double, string, object, array, transform.
// `LoomProps`    an immutable, shared, sorted list of (key, value): node props, patches, frames.
//
// Nothing here hashes a string per prop or allocates per scalar. `folly::dynamic` appears only in
// the conversions at the boundaries (`toDynamic`, `fromDynamic`).

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <folly/dynamic.h>
#include <folly/small_vector.h>

namespace facebook::jsi {
class Runtime;
class Value;
class Array;
} // namespace facebook::jsi

namespace facebook::react {

using LoomPropKey = uint16_t;

namespace LoomKey {
enum : LoomPropKey {
  None = 0,
#define LOOM_PROP_KEY(id, name) id,
#include "LoomPropKeyTable.h"
#undef LOOM_PROP_KEY
  FixedCount,
};
} // namespace LoomKey

/** What a key is, decided once per key from its name (the same rules the renderer used per call). */
enum LoomKeyFlag : uint32_t {
  /** Folded by the animation lane without layout (`classifyAnimatedPropKey` Paint). */
  kLoomKeyAnimPaint = 1u << 0,
  /** Drives text shaping (`classifyAnimatedPropKey` Text). */
  kLoomKeyAnimText = 1u << 1,
  /** A Yoga style prop the renderer parses itself (`isStylePropName`). */
  kLoomKeyYogaStyle = 1u << 2,
  /** The paint-only commit lane may take it (`LoomSignalTable::paintKeys`). */
  kLoomKeyPaintLane = 1u << 3,
  /** A paint prop that never forms a view on its own (`isPaintKeyWithoutView`). */
  kLoomKeyPaintWithoutView = 1u << 4,
  /** Feeds layout parsing or the layout-related role flags (`isLayoutShapeKey`). */
  kLoomKeyLayoutShape = 1u << 5,
  /** `border*Width` style keys other than `border` (any defined one forms a view). */
  kLoomKeyBorderWidth = 1u << 6,
  /** A library defines this prop (react/loom/LoomApi.h): it expands or has hooks. */
  kLoomKeyLibrary = 1u << 7,
  /** A library prop with native hooks that keeps its node's view (`needsNativeView`, the default). */
  kLoomKeyKeepsView = 1u << 8,
  /** A library prop whose value names a custom layout (`PropDefinition::selectsLayout`). */
  kLoomKeySelectsLayout = 1u << 9,
  /** A prop that `FormsView` or `FormsStackingContext` reads: every other key never decides either. */
  kLoomKeyViewTerm = 1u << 10,
  /** A handler prop that sets a ViewEvents bit (`onClick`, `onTouchStart`, ...). */
  kLoomKeyViewEvent = 1u << 11,
  /** A colour prop (`color`, `backgroundColor`, `borderTopColor`, ...): its value is a processed colour or a platform colour. */
  kLoomKeyColor = 1u << 12,
  /** A prop Fabric reads as a number / as a bool: any other type is a value it cannot parse, and the prop resets. */
  kLoomKeyNumber = 1u << 13,
  kLoomKeyBool = 1u << 14,
  /** A prop whose structured value holds colours (`boxShadow`, `filter`, `backgroundImage`). */
  kLoomKeyNestedColors = 1u << 15,
};

class LoomPropKeys {
 public:
  /** The id of `name`, registering it on first sight. Never 0. */
  static LoomPropKey idOf(std::string_view name);
  /** The id of `name`, or 0 when no one has registered it (it then cannot be in any props). */
  static LoomPropKey find(std::string_view name);
  static const std::string& nameOf(LoomPropKey key);
  static uint32_t flagsOf(LoomPropKey key);
  /** Adds flags to a key; for a library's definition, made before any renderer runs. */
  static void addFlags(LoomPropKey key, uint32_t flags);
  static bool has(LoomPropKey key, uint32_t flag) {
    return (flagsOf(key) & flag) != 0;
  }
  /** Registered ids are 1 ..< count(). */
  static size_t count();
};

class LoomValue;

namespace loom_props_detail {
struct RefCounted {
  mutable std::atomic<uint32_t> refs{1};
};
template <typename T>
inline T* retain(T* object) {
  if (object != nullptr) {
    object->refs.fetch_add(1, std::memory_order_relaxed);
  }
  return object;
}
template <typename T>
inline void release(T* object) {
  if (object != nullptr && object->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
    delete object;
  }
}
} // namespace loom_props_detail

/** A parsed transform: the ops in order, with their units, ready for a matrix or a View setter. */
struct LoomArray;

struct LoomTransform : loom_props_detail::RefCounted {
  enum class Op : uint8_t {
    Perspective,
    Rotate, // rotate and rotateZ
    RotateX,
    RotateY,
    RotateZ,
    Scale,
    ScaleX,
    ScaleY,
    TranslateX,
    TranslateY,
    SkewX,
    SkewY,
    Matrix,
  };
  /** How the JS value was written, so `toDynamic` gives back the same form. */
  enum class Unit : uint8_t { Number, Deg, Rad, Percent };
  struct Operation {
    Op op;
    Unit unit;
    /** Index into `matrices` for `Matrix`. */
    uint16_t matrix{0};
    double value{0};
  };
  std::vector<Operation> operations;
  std::vector<std::vector<double>> matrices;

  static const char* nameOf(Op op);
  /** Translate, scale and rotate (Z) only, all numbers (no percent): a View sets these directly. */
  bool isSimple2D() const;
  /** No op changes anything (every translate/rotate/skew 0, every scale 1, no matrix). */
  bool isIdentity() const;
  /** The angle in radians, from the value and unit. */
  static double radians(const Operation& operation);
  /** Parses a JS transform array; null when any op is not one this type represents exactly. */
  /** The same, from a JS array (no `folly::dynamic` in between). */
  static LoomTransform* parse(jsi::Runtime& runtime, const jsi::Array& array);
  /** The same, from a value held as an array (a signal's or a list binding's). */
  static LoomTransform* parse(const LoomArray& array);
  folly::dynamic toDynamic() const;
};

struct LoomObject;
struct LoomArray;
struct LoomString : loom_props_detail::RefCounted {
  std::string value;
};

/**
 * A prop value. 16 bytes; scalars are inline and the rest are shared immutable objects, so copying a
 * value never copies its contents.
 */
class LoomValue {
 public:
  enum class Type : uint8_t { Null, Bool, Int, Double, String, Object, Array, Transform };

  LoomValue() noexcept : type_(Type::Null), int_(0) {}
  /* implicit */ LoomValue(std::nullptr_t) noexcept : LoomValue() {}
  /* implicit */ LoomValue(bool value) noexcept : type_(Type::Bool), int_(value ? 1 : 0) {}
  /* implicit */ LoomValue(int value) noexcept : type_(Type::Int), int_(value) {}
  /* implicit */ LoomValue(int64_t value) noexcept : type_(Type::Int), int_(value) {}
  /* implicit */ LoomValue(double value) noexcept : type_(Type::Double), double_(value) {}
  /* implicit */ LoomValue(std::string_view value) : type_(Type::String) {
    auto* string = new LoomString();
    string->value.assign(value.data(), value.size());
    string_ = string;
  }
  /* implicit */ LoomValue(const char* value) : LoomValue(std::string_view(value)) {}
  /* implicit */ LoomValue(const std::string& value) : LoomValue(std::string_view(value)) {}
  /* implicit */ LoomValue(std::string&& value) : type_(Type::String) {
    auto* string = new LoomString();
    string->value = std::move(value);
    string_ = string;
  }
  /** Takes ownership of one reference. */
  static LoomValue adopt(LoomObject* object) noexcept {
    LoomValue value;
    value.type_ = Type::Object;
    value.object_ = object;
    return value;
  }
  static LoomValue adopt(LoomArray* array) noexcept {
    LoomValue value;
    value.type_ = Type::Array;
    value.array_ = array;
    return value;
  }
  static LoomValue adopt(LoomTransform* transform) noexcept {
    LoomValue value;
    value.type_ = Type::Transform;
    value.transform_ = transform;
    return value;
  }

  LoomValue(const LoomValue& other) noexcept : type_(other.type_), int_(other.int_) {
    retainHeap();
  }
  LoomValue(LoomValue&& other) noexcept : type_(other.type_), int_(other.int_) {
    other.type_ = Type::Null;
    other.int_ = 0;
  }
  LoomValue& operator=(const LoomValue& other) noexcept {
    if (this != &other) {
      LoomValue copy(other);
      swap(copy);
    }
    return *this;
  }
  LoomValue& operator=(LoomValue&& other) noexcept {
    if (this != &other) {
      releaseHeap();
      type_ = other.type_;
      int_ = other.int_;
      other.type_ = Type::Null;
      other.int_ = 0;
    }
    return *this;
  }
  ~LoomValue() {
    releaseHeap();
  }
  void swap(LoomValue& other) noexcept {
    std::swap(type_, other.type_);
    std::swap(int_, other.int_);
  }

  Type type() const {
    return type_;
  }
  bool isNull() const {
    return type_ == Type::Null;
  }
  bool isBool() const {
    return type_ == Type::Bool;
  }
  bool isNumber() const {
    return type_ == Type::Int || type_ == Type::Double;
  }
  bool isInt() const {
    return type_ == Type::Int;
  }
  bool isDouble() const {
    return type_ == Type::Double;
  }
  bool isString() const {
    return type_ == Type::String;
  }
  bool isObject() const {
    return type_ == Type::Object;
  }
  bool isArray() const {
    return type_ == Type::Array;
  }
  bool isTransform() const {
    return type_ == Type::Transform;
  }

  bool asBool() const {
    return type_ == Type::Double ? double_ != 0 : int_ != 0;
  }
  double asDouble() const {
    return type_ == Type::Double ? double_
        : (type_ == Type::Int || type_ == Type::Bool) ? static_cast<double>(int_)
                                                       : 0.0;
  }
  int64_t asInt() const {
    return type_ == Type::Double ? static_cast<int64_t>(double_)
        : (type_ == Type::Int || type_ == Type::Bool) ? int_
                                                       : 0;
  }
  /** Empty for a non-string. */
  const std::string& getString() const;
  const LoomObject* object() const {
    return type_ == Type::Object ? object_ : nullptr;
  }
  const LoomArray* array() const {
    return type_ == Type::Array ? array_ : nullptr;
  }
  const LoomTransform* transform() const {
    return type_ == Type::Transform ? transform_ : nullptr;
  }
  /** The transform for an in-place write, when this value is its only holder (else null). */
  LoomTransform* uniqueTransform() {
    return type_ == Type::Transform && transform_->refs.load(std::memory_order_acquire) == 1
        ? transform_
        : nullptr;
  }
  /** A member of an object value, or null. */
  const LoomValue* get(std::string_view key) const;

  /** Same value: numbers compare by value whatever their type, as `folly::dynamic` does. */
  bool operator==(const LoomValue& other) const;
  bool operator!=(const LoomValue& other) const {
    return !(*this == other);
  }
  /** Same object (the cheap test before `==` for shared values). */
  bool identical(const LoomValue& other) const {
    return type_ == other.type_ && int_ == other.int_;
  }

  folly::dynamic toDynamic() const;
  /**
   * From a JS value as `folly::dynamic` holds it. `transformKey` parses an array into a
   * `LoomTransform` when every op is representable (otherwise it stays an array).
   */
  static LoomValue fromDynamic(const folly::dynamic& value, bool transformKey = false);
  /** Straight from JS, with the same rules as `loom::dynamicFromJsi` (undefined members dropped). */
  static LoomValue fromJsi(
      jsi::Runtime& runtime,
      const jsi::Value& value,
      bool transformKey = false,
      bool inArray = false);
  /** The same, taking the value: objects are read without the clone the reference takes. */
  static LoomValue fromJsi(
      jsi::Runtime& runtime,
      jsi::Value&& value,
      bool transformKey = false,
      bool inArray = false);

 private:
  void retainHeap() const noexcept;
  void releaseHeap() noexcept;

  Type type_;
  union {
    int64_t int_;
    double double_;
    LoomString* string_;
    LoomObject* object_;
    LoomArray* array_;
    LoomTransform* transform_;
  };
};

static_assert(sizeof(LoomValue) <= 16, "LoomValue must stay at most 16 bytes");

/** A JS object with no schema: insertion-ordered keys, as JS keeps them. */
struct LoomObject : loom_props_detail::RefCounted {
  std::vector<std::pair<std::string, LoomValue>> items;
  const LoomValue* get(std::string_view key) const;
};
struct LoomArray : loom_props_detail::RefCounted {
  std::vector<LoomValue> items;
};

struct LoomPropEntry {
  LoomPropKey key;
  LoomValue value;
};

/**
 * Props: (key, value) sorted by key, shared and immutable once published. Copies share the list;
 * the first write through a mutating method copies it if anyone else holds it (as `LoomSharedProps`
 * did), so a version a batch or JS still holds is never changed under it.
 *
 * A null value is kept: it is a reset the host must see.
 */
class LoomProps {
 public:
  LoomProps() noexcept = default;
  LoomProps(const LoomProps& other) noexcept : rep_(loom_props_detail::retain(other.rep_)) {}
  LoomProps(LoomProps&& other) noexcept : rep_(std::exchange(other.rep_, nullptr)) {}
  LoomProps& operator=(const LoomProps& other) noexcept {
    if (rep_ != other.rep_) {
      loom_props_detail::release(rep_);
      rep_ = loom_props_detail::retain(other.rep_);
    }
    return *this;
  }
  LoomProps& operator=(LoomProps&& other) noexcept {
    if (this != &other) {
      loom_props_detail::release(rep_);
      rep_ = std::exchange(other.rep_, nullptr);
    }
    return *this;
  }
  ~LoomProps() {
    loom_props_detail::release(rep_);
  }

  bool empty() const {
    return rep_ == nullptr || rep_->count == 0;
  }
  size_t size() const {
    return rep_ == nullptr ? 0 : rep_->count;
  }
  const LoomPropEntry* begin() const {
    return rep_ == nullptr ? nullptr : rep_->data();
  }
  const LoomPropEntry* end() const {
    return rep_ == nullptr ? nullptr : rep_->data() + rep_->count;
  }

  const LoomValue* get(LoomPropKey key) const;
  /** By name: no registration, so an unknown name is simply absent. */
  const LoomValue* get(std::string_view name) const {
    const auto key = LoomPropKeys::find(name);
    return key == 0 ? nullptr : get(key);
  }
  bool contains(LoomPropKey key) const {
    return get(key) != nullptr;
  }
  /** The string at `key`, or empty. */
  const std::string& stringAt(LoomPropKey key) const;
  /** The number at `key`, if it is one. */
  bool numberAt(LoomPropKey key, double& out) const {
    const auto* value = get(key);
    if (value == nullptr || !value->isNumber()) {
      return false;
    }
    out = value->asDouble();
    return true;
  }

  void set(LoomPropKey key, LoomValue value);
  void set(std::string_view name, LoomValue value) {
    set(LoomPropKeys::idOf(name), std::move(value));
  }
  bool erase(LoomPropKey key);
  void clear() {
    loom_props_detail::release(rep_);
    rep_ = nullptr;
  }
  void reserve(size_t count) {
    mutableEntries().reserve(count);
  }
  /**
   * Appends with a key greater than every key present (a builder writing in key order). Falls back to
   * `set` otherwise.
   */
  void append(LoomPropKey key, LoomValue value);
  /** Every entry of `patch` set here, nulls included. */
  void merge(const LoomProps& patch);

  /** No one else holds this list: it can be written in place. */
  bool isUnique() const {
    return rep_ != nullptr && rep_->refs.load(std::memory_order_acquire) == 1;
  }
  /**
   * Makes this hold `source`'s values. When both have the same keys, numbers and transforms of the
   * same shape are written in place (no allocation, nothing shared with `source`); otherwise this
   * shares `source`. For state that is rewritten every frame (an animation's latest values).
   */
  void assignValues(const LoomProps& source);
  /** The same keys in the same order (values aside). */
  bool sameKeys(const LoomProps& other) const;

  /** Same object (no compare needed). */
  bool sharesWith(const LoomProps& other) const {
    return rep_ == other.rep_;
  }
  bool operator==(const LoomProps& other) const;
  bool operator!=(const LoomProps& other) const {
    return !(*this == other);
  }

  folly::dynamic toDynamic() const;
  /** From a props object; a nested `style` is kept as a `style` entry (callers hoist). */
  static LoomProps fromDynamic(const folly::dynamic& object);
  /**
   * The host-ready form of a props object: typed and flat, with a nested `style` (object or array of
   * them) merged into the top level, its keys winning. A `style: null` stays as the `LoomKey::Style`
   * null entry: the reset marker a merge reads (`resetYogaStyleKeys`).
   */
  static LoomProps hoisted(const folly::dynamic& object);
  static LoomProps hoisted(jsi::Runtime& runtime, const jsi::Value& object);
  /** Sets every Yoga style key present to null (a `style: null` reset). */
  void resetYogaStyleKeys();
  static bool isYogaStyleKey(LoomPropKey key) {
    return key >= LoomKey::Width && key <= LoomKey::InsetBlockEnd;
  }

  /**
   * The entries for in-place edits (copy-on-write): a handle on this list, valid until the list is
   * copied or reassigned. Growing reallocates the list, so iterators do not survive `push_back`,
   * `insert` or `reserve`.
   */
  class Entries {
   public:
    explicit Entries(LoomProps& owner) : owner_(owner) {}
    size_t size() const {
      return owner_.size();
    }
    bool empty() const {
      return owner_.empty();
    }
    LoomPropEntry* begin() {
      return owner_.rep_ == nullptr ? nullptr : owner_.rep_->data();
    }
    LoomPropEntry* end() {
      return owner_.rep_ == nullptr ? nullptr : owner_.rep_->data() + owner_.rep_->count;
    }
    LoomPropEntry& operator[](size_t index) {
      return owner_.rep_->data()[index];
    }
    LoomPropEntry& back() {
      return owner_.rep_->data()[owner_.rep_->count - 1];
    }
    void reserve(size_t capacity);
    void push_back(LoomPropEntry entry);
    LoomPropEntry* insert(LoomPropEntry* position, LoomPropEntry entry);
    void append(const LoomPropEntry* first, const LoomPropEntry* last) {
      reserve(size() + static_cast<size_t>(last - first));
      for (; first != last; ++first) {
        push_back(*first);
      }
    }
    LoomPropEntry* erase(LoomPropEntry* position) {
      return erase(position, position + 1);
    }
    LoomPropEntry* erase(LoomPropEntry* first, LoomPropEntry* last);

   private:
    LoomProps& owner_;
  };
  Entries mutableEntries();

 private:
  /** One allocation: the header, then `capacity` entries (`count` of them constructed). */
  struct alignas(8) Rep : loom_props_detail::RefCounted {
    uint32_t count{0};
    uint32_t capacity{0};
    LoomPropEntry* data() {
      return reinterpret_cast<LoomPropEntry*>(this + 1);
    }
    const LoomPropEntry* data() const {
      return reinterpret_cast<const LoomPropEntry*>(this + 1);
    }
    ~Rep() {
      auto* entries = data();
      for (uint32_t i = 0; i < count; ++i) {
        entries[i].~LoomPropEntry();
      }
    }
    static void operator delete(void* pointer) {
      ::operator delete(pointer);
    }
  };
  static Rep* allocate(uint32_t capacity);
  /** Writable, with room for `capacity` entries: copies (or moves, when unique) the entries when shared or full. */
  Rep* writable(uint32_t capacity);
  Rep* rep_{nullptr};
};

/** One (tag, props) item of a batch or an animation frame. */
template <typename TagT>
using LoomTaggedProps = std::pair<TagT, LoomProps>;

} // namespace facebook::react
