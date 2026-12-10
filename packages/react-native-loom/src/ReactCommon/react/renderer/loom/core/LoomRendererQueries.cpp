/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#ifdef LOOM_RENDERER
#include "LoomRenderer.h"
#include "LoomSources.h"

#include <yoga/Yoga.h>

#include <limits>
#include <optional>

namespace facebook::react {

LoomPropKey loomWhenKey() {
  static std::atomic<LoomPropKey> cached{0};
  auto key = cached.load(std::memory_order_relaxed);
  if (key == 0) {
    key = LoomPropKeys::find("when");
    if (key != 0) {
      cached.store(key, std::memory_order_relaxed);
    }
  }
  return key;
}

namespace {

constexpr const char* kStateKeyNames[kLoomStateCount] = {
    ":hovered",
    ":focusWithin",
    ":focused",
    ":pressed",
    ":checked",
    ":selected",
    ":placeholderShown",
    ":stuck",
    ":disabled",
};

std::atomic<LoomPropKey> gStateKeys[kLoomStateCount];
std::atomic<bool> gStateKeysUsed{false};
std::atomic<uint8_t> gColorScheme{0};
std::atomic<bool> gReduceMotion{false};

} // namespace

LoomPropKey loomStateKey(LoomStateKind kind) {
  auto& cached = gStateKeys[static_cast<size_t>(kind)];
  auto key = cached.load(std::memory_order_relaxed);
  if (key == 0) {
    key = LoomPropKeys::find(kStateKeyNames[static_cast<size_t>(kind)]);
    if (key != 0) {
      cached.store(key, std::memory_order_relaxed);
      gStateKeysUsed.store(true, std::memory_order_relaxed);
    }
  }
  return key;
}

bool loomQueryKeysUsed() {
  if (gStateKeysUsed.load(std::memory_order_relaxed)) {
    return true;
  }
  // Called for every node a props patch touches. The keys are registered by the first style that writes one, so the
  // answer can only change when the registry grows: look again only then.
  static std::atomic<size_t> checkedCount{0};
  const auto count = LoomPropKeys::count();
  if (count == checkedCount.load(std::memory_order_relaxed)) {
    return false;
  }
  if (loomWhenKey() != 0) {
    return true;
  }
  for (size_t i = 0; i < kLoomStateCount; ++i) {
    if (loomStateKey(static_cast<LoomStateKind>(i)) != 0) {
      return true;
    }
  }
  checkedCount.store(count, std::memory_order_relaxed);
  return false;
}

LoomMediaState LoomMediaState::current() {
  return LoomMediaState{gColorScheme.load(std::memory_order_relaxed), gReduceMotion.load(std::memory_order_relaxed)};
}

bool LoomMediaState::set(LoomMediaState state) {
  const bool changed = gColorScheme.exchange(state.colorScheme, std::memory_order_relaxed) != state.colorScheme;
  return (gReduceMotion.exchange(state.reduceMotion, std::memory_order_relaxed) != state.reduceMotion) || changed;
}

namespace {

/** `when` entries take the low bits of the match mask, states the bits from `kStateBit`. */
constexpr size_t kMaxEntries = 48;
constexpr size_t kStateBit = 48;

bool matches(const LoomValue& entry, float width, float height) {
  const auto bound = [&](const char* name, float size, bool minimum) {
    const auto* value = entry.get(name);
    if (value == nullptr || value->isNull()) {
      return true;
    }
    if (!value->isNumber()) {
      return false; // an invalid bound never matches (development reports it)
    }
    return minimum ? size >= value->asDouble() : size <= value->asDouble();
  };
  if (!(bound("minWidth", width, true) && bound("maxWidth", width, false) && bound("minHeight", height, true) &&
        bound("maxHeight", height, false))) {
    return false;
  }
  const auto media = LoomMediaState::current();
  if (const auto* scheme = entry.get("colorScheme"); scheme != nullptr && !scheme->isNull()) {
    if (!scheme->isString()) {
      return false;
    }
    const bool dark = media.colorScheme == 2;
    if (scheme->getString() != (dark ? "dark" : "light")) {
      return false;
    }
  }
  if (const auto* reduce = entry.get("reduceMotion"); reduce != nullptr && !reduce->isNull()) {
    if (!reduce->isBool() || reduce->asBool() != media.reduceMotion) {
      return false;
    }
  }
  return true;
}

/** True when `entries` names a size bound, so it needs a laid-out parent to match. */
bool needsParentSize(const LoomValue& entry) {
  for (const char* name : {"minWidth", "maxWidth", "minHeight", "maxHeight"}) {
    if (const auto* value = entry.get(name); value != nullptr && !value->isNull()) {
      return true;
    }
  }
  return false;
}

bool flagOf(const LoomProps& props, const char* aria, const char* state) {
  if (const auto* value = props.get(aria); value != nullptr && value->isBool() && value->asBool()) {
    return true;
  }
  const auto* accessibility = props.get("accessibilityState");
  if (accessibility == nullptr) {
    return false;
  }
  const auto* value = accessibility->get(state);
  return value != nullptr && value->isBool() && value->asBool();
}

/** The states read from the node's own props (`Checked`, `Selected`, `Disabled`), as `LoomStateKind` bits. */
uint16_t propStates(const LoomProps& props) {
  uint16_t bits = 0;
  if (flagOf(props, "aria-checked", "checked")) {
    bits |= 1u << static_cast<size_t>(LoomStateKind::Checked);
  }
  if (flagOf(props, "aria-selected", "selected")) {
    bits |= 1u << static_cast<size_t>(LoomStateKind::Selected);
  }
  const auto* editable = props.get("editable");
  if (flagOf(props, "aria-disabled", "disabled") || (editable != nullptr && editable->isBool() && !editable->asBool())) {
    bits |= 1u << static_cast<size_t>(LoomStateKind::Disabled);
  }
  return bits;
}

void appendStyle(LoomProps& overlay, const LoomValue& style) {
  const auto* object = style.object();
  if (object == nullptr) {
    return;
  }
  for (const auto& [name, value] : object->items) {
    const auto key = LoomPropKeys::find(name);
    if (key == 0) {
      continue; // never registered: no view takes it (development reports it)
    }
    overlay.set(key, key == LoomKey::Transform ? LoomValue::fromDynamic(value.toDynamic(), true) : value);
  }
}

/** The matched entries' style as props, later entries winning, then the active states' in state order. */
LoomProps overlayOf(const LoomQueryState& query, uint64_t mask) {
  LoomProps overlay;
  if (const auto* entries = query.spec.array()) {
    for (size_t i = 0; i < entries->items.size() && i < kMaxEntries; ++i) {
      if ((mask & (uint64_t{1} << i)) == 0) {
        continue;
      }
      if (const auto* style = entries->items[i].get("style")) {
        appendStyle(overlay, *style);
      }
    }
  }
  for (size_t i = 0; i < kLoomStateCount; ++i) {
    if ((mask & (uint64_t{1} << (kStateBit + i))) != 0) {
      appendStyle(overlay, query.states[i]);
    }
  }
  return overlay;
}

/** The content box of `node`'s Yoga parent: the space the parent lays its children out in. */
bool parentContentSize(YGNodeConstRef node, float& width, float& height) {
  auto parent = YGNodeGetParent(const_cast<YGNodeRef>(node));
  if (parent == nullptr) {
    return false;
  }
  width = YGNodeLayoutGetWidth(parent) - YGNodeLayoutGetPadding(parent, YGEdgeLeft) -
      YGNodeLayoutGetPadding(parent, YGEdgeRight) - YGNodeLayoutGetBorder(parent, YGEdgeLeft) -
      YGNodeLayoutGetBorder(parent, YGEdgeRight);
  height = YGNodeLayoutGetHeight(parent) - YGNodeLayoutGetPadding(parent, YGEdgeTop) -
      YGNodeLayoutGetPadding(parent, YGEdgeBottom) - YGNodeLayoutGetBorder(parent, YGEdgeTop) -
      YGNodeLayoutGetBorder(parent, YGEdgeBottom);
  return true;
}

} // namespace

void LoomRenderer::initQuery(Node& node) {
  if (const auto whenKey = loomWhenKey(); whenKey != 0) {
    if (const auto* spec = node.props.get(whenKey); spec != nullptr && !spec->isNull()) {
      node.query = std::make_unique<LoomQueryState>();
      node.query->spec = *spec;
    }
  }
  for (size_t i = 0; i < kLoomStateCount; ++i) {
    const auto key = loomStateKey(static_cast<LoomStateKind>(i));
    const auto* style = key != 0 ? node.props.get(key) : nullptr;
    if (style == nullptr || style->isNull()) {
      continue;
    }
    if (node.query == nullptr) {
      node.query = std::make_unique<LoomQueryState>();
    }
    node.query->states[i] = *style;
    node.query->declared |= 1u << i;
  }
  if (node.query != nullptr) {
    if ((node.query->declared & (1u << static_cast<size_t>(LoomStateKind::PlaceholderShown))) != 0) {
      const auto* value = node.props.get("value");
      const auto* initial = node.props.get("defaultValue");
      const auto empty = [](const LoomValue* text) {
        return text == nullptr || text->isNull() || (text->isString() && text->getString().empty());
      };
      if (empty(value) && empty(initial)) {
        node.query->active |= 1u << static_cast<size_t>(LoomStateKind::PlaceholderShown);
      }
    }
    queryNodes_.insert(node.tag);
  }
}

bool LoomRenderer::mergeQueryProps(Node& node, const LoomProps& patch) {
  const auto ensure = [&]() -> LoomQueryState& {
    if (node.query == nullptr) {
      node.query = std::make_unique<LoomQueryState>();
    }
    queryNodes_.insert(node.tag);
    return *node.query;
  };
  if (const auto whenKey = loomWhenKey(); whenKey != 0) {
    if (const auto* spec = patch.get(whenKey)) {
      if (!spec->isNull()) {
        auto& query = ensure();
        query.spec = *spec;
        query.force = true;
      } else if (node.query != nullptr) {
        node.query->spec = LoomValue();
        node.query->force = true; // restores what it overrode, then goes
      }
    }
  }
  for (size_t i = 0; i < kLoomStateCount; ++i) {
    const auto key = loomStateKey(static_cast<LoomStateKind>(i));
    const auto* style = key != 0 ? patch.get(key) : nullptr;
    if (style == nullptr) {
      continue;
    }
    if (!style->isNull()) {
      auto& query = ensure();
      query.states[i] = *style;
      query.declared |= 1u << i;
      query.force = true;
    } else if (node.query != nullptr) {
      node.query->states[i] = LoomValue();
      node.query->declared &= ~(1u << i);
      node.query->force = true;
    }
  }
  if (node.query == nullptr || node.query->applied.empty()) {
    return false;
  }
  auto& query = *node.query;
  if (const auto* style = patch.get(LoomKey::Style); style != nullptr && style->isNull()) {
    query.force = true; // the Yoga style reset clears overridden keys too
  }
  LoomProps rest;
  bool diverted = false;
  for (const auto& entry : patch) {
    if (query.applied.get(entry.key) != nullptr) {
      query.base.set(entry.key, entry.value); // React's value, shown again when no entry sets the key
      diverted = true;
    } else {
      rest.set(entry.key, entry.value);
    }
  }
  if (!diverted) {
    return false;
  }
  mergePropsNow(node, rest);
  return true;
}

bool LoomRenderer::resolveQueries() {
  bool changed = false;
  for (auto it = queryNodes_.begin(); it != queryNodes_.end();) {
    auto* node = find(*it);
    if (node == nullptr || node->query == nullptr) {
      it = queryNodes_.erase(it);
      continue;
    }
    auto& query = *node->query;
    uint64_t mask = 0;
    float width = 0;
    float height = 0;
    if (const auto* entries = query.spec.array()) {
      const bool sized = node->yogaNode != nullptr && parentContentSize(node->yogaNode, width, height);
      for (size_t i = 0; i < entries->items.size() && i < kMaxEntries; ++i) {
        const auto& entry = entries->items[i];
        if ((sized || !needsParentSize(entry)) && matches(entry, width, height)) {
          mask |= uint64_t{1} << i;
        }
      }
    }
    if (query.declared != 0) {
      const uint16_t on = (query.active | propStates(node->props)) & query.declared;
      mask |= uint64_t{on} << kStateBit;
    }
    if (mask == query.mask && !query.force) {
      ++it;
      continue;
    }
    const auto overlay = overlayOf(query, mask);
    LoomProps patch;
    LoomProps base;
    for (const auto& entry : overlay) {
      if (const auto* kept = query.base.get(entry.key); kept != nullptr && query.applied.get(entry.key) != nullptr) {
        base.set(entry.key, *kept);
      } else {
        const auto* current = node->props.get(entry.key);
        base.set(entry.key, current != nullptr ? *current : LoomValue());
      }
      const auto* current = node->props.get(entry.key);
      if (current == nullptr || *current != entry.value) {
        patch.set(entry.key, entry.value);
      }
    }
    for (const auto& entry : query.applied) {
      if (overlay.get(entry.key) == nullptr) {
        const auto* kept = query.base.get(entry.key);
        patch.set(entry.key, kept != nullptr ? *kept : LoomValue());
      }
    }
    query.applied = overlay;
    query.base = std::move(base);
    query.mask = mask;
    query.force = false;
    if (!patch.empty()) {
      queryWrite_ = true;
      mergePropsNow(*node, patch);
      queryWrite_ = false;
      node->shape.reset(); // the shape's cached Yoga style is React's, not the overlay's
      refreshStyle(*node); // as a React update does after merging: the Yoga style and text follow the props
      markTextDirty(node->tag);
      changed = true;
    }
    if (query.spec.isNull() && query.declared == 0 && query.applied.empty()) {
      node->query.reset();
      it = queryNodes_.erase(it);
    } else {
      ++it;
    }
  }
  return changed;
}

void LoomRenderer::setInteraction(Tag tag, LoomStateKind kind, bool on) {
  const auto index = static_cast<size_t>(kind);
  const uint16_t bit = 1u << index;
  bool changed = false;
  const auto setOn = [&](Node& node, LoomStateKind state) {
    if (node.query == nullptr) {
      return;
    }
    const auto stateIndex = static_cast<size_t>(state);
    const uint16_t stateBit = 1u << stateIndex;
    if ((node.query->active & stateBit) != 0) {
      return;
    }
    node.query->active |= stateBit;
    interactionNodes_[stateIndex].push_back(node.tag);
    changed = changed || (node.query->declared & stateBit) != 0;
  };
  const auto clear = [&](LoomStateKind state) {
    const auto stateIndex = static_cast<size_t>(state);
    const uint16_t stateBit = 1u << stateIndex;
    for (const Tag held : interactionNodes_[stateIndex]) {
      if (auto* node = find(held); node != nullptr && node->query != nullptr && (node->query->active & stateBit) != 0) {
        node->query->active &= ~stateBit;
        changed = changed || (node->query->declared & stateBit) != 0;
      }
    }
    interactionNodes_[stateIndex].clear();
  };
  switch (kind) {
    case LoomStateKind::Pressed:
    case LoomStateKind::Hovered:
      // One pointer: a new press or hover target replaces the previous one.
      clear(kind);
      if (on) {
        for (auto* node = find(tag); node != nullptr; node = node->parent != 0 ? find(node->parent) : nullptr) {
          setOn(*node, kind);
        }
      }
      break;
    case LoomStateKind::Focused:
      clear(LoomStateKind::Focused);
      clear(LoomStateKind::FocusWithin);
      if (on) {
        if (auto* node = find(tag)) {
          setOn(*node, LoomStateKind::Focused);
          for (auto* parent = node->parent != 0 ? find(node->parent) : nullptr; parent != nullptr;
               parent = parent->parent != 0 ? find(parent->parent) : nullptr) {
            setOn(*parent, LoomStateKind::FocusWithin);
          }
        }
      }
      break;
    default:
      if (auto* node = find(tag); node != nullptr && node->query != nullptr) {
        const bool was = (node->query->active & bit) != 0;
        if (was != on) {
          node->query->active = on ? (node->query->active | bit) : (node->query->active & ~bit);
          changed = (node->query->declared & bit) != 0;
        }
      }
      break;
  }
  if (changed) {
    commit();
  }
}

void LoomRenderer::publishStickyGeometry() {
  for (auto it = stickyNodes_.begin(); it != stickyNodes_.end();) {
    const auto* node = find(*it);
    if (node == nullptr || node->yogaNode == nullptr) {
      LoomSources::shared().clearSticky(*it);
      it = stickyNodes_.erase(it);
      continue;
    }
    // The nearest scroll view: the view pins inside it.
    const Node* scroll = nullptr;
    for (auto* parent = node->parent != 0 ? find(node->parent) : nullptr; parent != nullptr;
         parent = parent->parent != 0 ? find(parent->parent) : nullptr) {
      if (isScrollViewName(parent->componentName)) {
        scroll = parent;
        break;
      }
    }
    const auto* parent = node->parent != 0 ? find(node->parent) : nullptr;
    Metrics own;
    Metrics container;
    if (scroll == nullptr || scroll->yogaNode == nullptr || parent == nullptr ||
        !metricsRelativeTo(node->tag, scroll->tag, own, false, false)) {
      LoomSources::shared().clearSticky(*it);
      ++it;
      continue;
    }
    // A scroll view's children sit in its content container: the parent is measured the same way unless it is the
    // scroll view itself.
    if (parent == scroll) {
      container = Metrics{0, 0, YGNodeLayoutGetWidth(scroll->yogaNode), YGNodeLayoutGetHeight(scroll->yogaNode)};
    } else if (!metricsRelativeTo(parent->tag, scroll->tag, container, false, false)) {
      ++it;
      continue;
    }
    const auto number = [&](const char* name) -> std::optional<double> {
      const auto* value = node->props.get(name);
      return value != nullptr && value->isNumber() ? std::optional<double>(value->asDouble()) : std::nullopt;
    };
    const auto* horizontal = scroll->props.get("horizontal");
    LoomSources::StickyGeometry geometry;
    geometry.scrollTag = scroll->tag;
    geometry.vertical = horizontal == nullptr || !horizontal->isBool() || !horizontal->asBool();
    const auto padding = [&](YGEdge edge) {
      return parent->yogaNode != nullptr && parent != scroll ? YGNodeLayoutGetPadding(parent->yogaNode, edge) : 0.0f;
    };
    if (geometry.vertical) {
      geometry.start = own.y;
      geometry.size = own.height;
      geometry.parentStart = container.y + padding(YGEdgeTop);
      geometry.parentEnd = parent == scroll ? std::numeric_limits<double>::max()
                                            : container.y + container.height - padding(YGEdgeBottom);
      geometry.viewport = YGNodeLayoutGetHeight(scroll->yogaNode);
      geometry.inset = number("top");
      geometry.endInset = number("bottom");
    } else {
      geometry.start = own.x;
      geometry.size = own.width;
      geometry.parentStart = container.x + padding(YGEdgeLeft);
      geometry.parentEnd = parent == scroll ? std::numeric_limits<double>::max()
                                            : container.x + container.width - padding(YGEdgeRight);
      geometry.viewport = YGNodeLayoutGetWidth(scroll->yogaNode);
      geometry.inset = number("left");
      geometry.endInset = number("right");
    }
    if (!geometry.inset && !geometry.endInset) {
      geometry.inset = 0.0; // CSS needs an inset; `position: 'sticky'` alone pins to the top here
    }
    LoomSources::shared().setSticky(node->tag, geometry);
    ++it;
  }
}

void LoomRenderer::refreshQueries() {
  if (queryNodes_.empty()) {
    return;
  }
  for (const Tag tag : queryNodes_) {
    if (auto* node = find(tag); node != nullptr && node->query != nullptr) {
      node->query->force = true;
    }
  }
  commit();
}

} // namespace facebook::react
#endif // LOOM_RENDERER
