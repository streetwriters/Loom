/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// LoomRenderer: what a library reads from and sends through the tree (`loom::NodeTree`).

#include <array>
#include "LoomRenderer.h"
#include "LoomRendererInternals.h"

#include <yoga/node/Node.h>

#if LOOM_RENDERER
namespace facebook::react {

bool LoomRenderer::layoutSizeOf(Tag tag, float& width, float& height) const {
  const auto* node = find(tag);
  if (node == nullptr || node->yogaNode == nullptr) {
    return false;
  }
  width = fabricLayoutValue(YGNodeLayoutGetWidth(node->yogaNode));
  height = fabricLayoutValue(YGNodeLayoutGetHeight(node->yogaNode));
  return true;
}

bool LoomRenderer::layoutIsRtl(Tag tag) const {
  const auto* node = find(tag);
  return node != nullptr && node->yogaNode != nullptr && YGNodeLayoutGetDirection(node->yogaNode) == YGDirectionRTL;
}

bool LoomRenderer::componentNameOf(Tag tag, std::string& name) const {
  const auto* node = find(tag);
  if (node == nullptr) {
    return false;
  }
  name = node->componentName.str();
  return true;
}

const LoomProps* LoomRenderer::propsOf(Tag tag) const {
  const auto* node = find(tag);
  return node == nullptr ? nullptr : &node->props;
}

namespace {
/** The `ViewEvents::Offset` of each event prop the pointer processor reads (react/renderer/components/view/primitives.h). */
struct EventProp {
  const char* name;
  uint8_t offset;
};
constexpr EventProp kEventProps[] = {
    {"onPointerEnter", 0}, {"onPointerMove", 1}, {"onPointerLeave", 2}, {"onPointerEnterCapture", 23},
    {"onPointerLeaveCapture", 24}, {"onPointerMoveCapture", 25}, {"onPointerOver", 26}, {"onPointerOut", 27},
    {"onPointerOverCapture", 28}, {"onPointerOutCapture", 29}, {"onClick", 30}, {"onClickCapture", 31},
    {"onGotPointerCapture", 32}, {"onLostPointerCapture", 33}, {"onPointerDown", 34}, {"onPointerDownCapture", 35},
    {"onPointerUp", 36}, {"onPointerUpCapture", 37}};
} // namespace

uint64_t LoomRenderer::viewEventBitsOf(Tag tag) const {
  const auto* node = find(tag);
  if (node == nullptr) {
    return 0;
  }
  if (node->eventBitsGeneration != node->propsGeneration + 1) {
    static const auto keys = [] {
      std::array<LoomPropKey, std::size(kEventProps)> ids{};
      for (size_t i = 0; i < ids.size(); i++) {
        ids[i] = LoomPropKeys::idOf(kEventProps[i].name);
      }
      return ids;
    }();
    uint64_t bits = 0;
    for (size_t i = 0; i < keys.size(); i++) {
      const auto* value = node->props.get(keys[i]);
      if (value != nullptr && !value->isNull() && value->asBool()) {
        bits |= uint64_t{1} << kEventProps[i].offset;
      }
    }
    node->eventBits = bits;
    node->eventBitsGeneration = node->propsGeneration + 1;
  }
  return node->eventBits;
}

bool LoomRenderer::syncRowForLayout(Node& node) {
  if (node.virtualNode) {
    return true; // a span: its paragraph rebuilds the text
  }
  if (node.yogaNode == nullptr || !node.preparedOnce) {
    return false;
  }
  if (node.styleDirty) {
    syncYogaNode(node);
  }
  for (const Tag childTag : node.children) {
    if (auto* child = find(childTag); child != nullptr && !syncRowForLayout(*child)) {
      return false;
    }
  }
  if (node.textRoot && node.textDirty) {
    buildTextContent(node);
  }
  return true;
}

bool LoomRenderer::layoutRow(Tag tag, float crossSize, bool horizontal, float& width, float& height) {
  auto* node = find(tag);
  if (node == nullptr || !syncRowForLayout(*node)) {
    return false;
  }
  YGNodeCalculateLayout(
      node->yogaNode,
      horizontal ? YGUndefined : crossSize,
      horizontal ? crossSize : YGUndefined,
      isRTL_ ? YGDirectionRTL : YGDirectionLTR);
  width = fabricLayoutValue(YGNodeLayoutGetWidth(node->yogaNode));
  height = fabricLayoutValue(YGNodeLayoutGetHeight(node->yogaNode));
  // The next commit places the cell among its siblings: the list's layout runs again (the cell's own result is reused
  // from Yoga's cache when its constraints match), so the position this root pass gave it is never the one shown.
  if (const auto owner = YGNodeGetOwner(node->yogaNode); owner != nullptr) {
    static_cast<yoga::Node*>(owner)->markDirtyAndPropagate();
  }
  return true;
}

std::string LoomRenderer::nativeIdOf(Tag tag) const {
  const auto* node = find(tag);
  if (node == nullptr) {
    return {};
  }
  const auto* value = node->props.get(LoomKey::NativeID);
  return value != nullptr && value->isString() ? value->getString() : std::string();
}

bool LoomRenderer::boolPropOf(Tag tag, const char* name) const {
  const auto* node = find(tag);
  if (node == nullptr) {
    return false;
  }
  const auto* value = loom::findProp(node->props, name);
  return value != nullptr && value->isBool() && value->asBool();
}

void LoomRenderer::emitEvent(Tag tag, const std::string& name, folly::dynamic payload) {
  if (!operations_.dispatchEvent || find(tag) == nullptr) {
    return;
  }
  operations_.dispatchEvent(surfaceId_, tag, name, std::move(payload), RawEvent::Category::Unspecified, false);
}

} // namespace facebook::react
#endif // LOOM_RENDERER
