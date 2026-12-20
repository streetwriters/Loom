/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// LoomRenderer: what a library reads from and sends through the tree (`loom::NodeTree`).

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
