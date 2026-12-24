/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <optional>
#include "LoomRenderer.h"
#include "LoomRendererInternals.h"
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/runtimescheduler/LoomMainThreadCalls.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <react/renderer/loom/core/LoomFunction.h>
#include <limits>
#include <string>
#include <utility>

#if LOOM_RENDERER
namespace facebook::react {
namespace {

using loom::findProp;
using loom::numberProp;
using loom::propsFromValue;
using loom::requireArguments;
using loom::stringProp;



} // namespace

/**
 * `pointerEvents` gates both whether a node can be hit itself and whether its
 * children can, exactly as `ConcreteViewShadowNode` decides it. An unset or
 * unrecognized value is `auto`, which allows both.
 */
namespace {
constexpr int kPointerEventsAuto = 0;
constexpr int kPointerEventsBoxNone = 1;
constexpr int kPointerEventsBoxOnly = 2;
constexpr int kPointerEventsNone = 3;

int pointerEventsOf(const LoomProps& props) {
  const auto* value = props.get(LoomKey::PointerEvents);
  if (value == nullptr || !value->isString()) {
    return kPointerEventsAuto;
  }
  const auto& name = value->getString();
  if (name == "box-none") {
    return kPointerEventsBoxNone;
  }
  if (name == "box-only") {
    return kPointerEventsBoxOnly;
  }
  if (name == "none") {
    return kPointerEventsNone;
  }
  return kPointerEventsAuto;
}

struct DirectScrollOffset {
  float x{0};
  float y{0};
};

DirectScrollOffset scrollOffsetOf(const LoomProps& props) {
  DirectScrollOffset offset;
  if (const auto* value = findProp(props, "scrollLeft");
      value != nullptr && value->isNumber()) {
    offset.x = static_cast<float>(value->asDouble());
  }
  if (const auto* value = findProp(props, "scrollTop");
      value != nullptr && value->isNumber()) {
    offset.y = static_cast<float>(value->asDouble());
  }
  if (const auto* value = props.get(LoomKey::ContentOffset);
      value != nullptr && value->isObject()) {
    if (const auto* x = value->get("x"); x != nullptr && x->isNumber()) {
      offset.x = static_cast<float>(x->asDouble());
    }
    if (const auto* y = value->get("y"); y != nullptr && y->isNumber()) {
      offset.y = static_cast<float>(y->asDouble());
    }
  }
  return offset;
}

DirectScrollOffset liveScrollOffsetOf(
    const LoomRenderer::NativeOperations& operations,
    SurfaceId surfaceId,
    Tag tag,
    const LoomProps& props) {
  if (operations.getScrollOffset) {
    const auto offset = operations.getScrollOffset(surfaceId, tag);
    return {offset.first, offset.second};
  }
  return scrollOffsetOf(props);
}

struct DirectTransform {
  float a{1};
  float b{0};
  float c{0};
  float d{1};
  float tx{0};
  float ty{0};

  std::pair<float, float> apply(float x, float y) const {
    return {a * x + c * y + tx, b * x + d * y + ty};
  }

  std::pair<float, float> inverse(float x, float y) const {
    const auto determinant = a * d - b * c;
    if (std::abs(determinant) < 0.000001f) {
      return {x, y};
    }
    const auto localX = x - tx;
    const auto localY = y - ty;
    return {
        (d * localX - c * localY) / determinant,
        (-b * localX + a * localY) / determinant};
  }
};

DirectTransform multiplyTransform(
    const DirectTransform& left,
    const DirectTransform& right) {
  return DirectTransform{
      left.a * right.a + left.c * right.b,
      left.b * right.a + left.d * right.b,
      left.a * right.c + left.c * right.d,
      left.b * right.c + left.d * right.d,
      left.a * right.tx + left.c * right.ty + left.tx,
      left.b * right.tx + left.d * right.ty + left.ty};
}

float angleRadians(const LoomValue& value) {
  if (value.isNumber()) {
    return static_cast<float>(value.asDouble());
  }
  if (!value.isString()) {
    return 0;
  }
  const auto& string = value.getString();
  char* end = nullptr;
  const auto angle = std::strtof(string.c_str(), &end);
  if (end == string.c_str()) {
    return 0;
  }
  const bool degrees =
      string.size() >= 3 && string.compare(string.size() - 3, 3, "deg") == 0;
  return degrees ? angle * static_cast<float>(3.14159265358979323846 / 180.0) : angle;
}

/** One 2D step from an op of the parsed form. A percent translate is of `width` or `height`; without them it is skipped. */
DirectTransform
transformStep(const LoomTransform& transform, const LoomTransform::Operation& op, float width, float height) {
  using Op = LoomTransform::Op;
  DirectTransform next;
  const auto value = static_cast<float>(op.value);
  switch (op.op) {
    case Op::TranslateX:
      next.tx = op.unit == LoomTransform::Unit::Percent ? width * value / 100.0f : value;
      break;
    case Op::TranslateY:
      next.ty = op.unit == LoomTransform::Unit::Percent ? height * value / 100.0f : value;
      break;
    case Op::Scale:
      next.a = next.d = value;
      break;
    case Op::ScaleX:
      next.a = value;
      break;
    case Op::ScaleY:
      next.d = value;
      break;
    case Op::Rotate:
    case Op::RotateZ: {
      const auto angle = static_cast<float>(LoomTransform::radians(op));
      next.a = next.d = std::cos(angle);
      next.b = std::sin(angle);
      next.c = -next.b;
      break;
    }
    case Op::SkewX:
      next.c = std::tan(static_cast<float>(LoomTransform::radians(op)));
      break;
    case Op::SkewY:
      next.b = std::tan(static_cast<float>(LoomTransform::radians(op)));
      break;
    case Op::Matrix: {
      // React Native supplies a 4x4 column-major matrix; one that leaves the plane goes through `projectedTransform`.
      const auto& m = transform.matrices[op.matrix];
      next.a = static_cast<float>(m[0]);
      next.b = static_cast<float>(m[1]);
      next.c = static_cast<float>(m[4]);
      next.d = static_cast<float>(m[5]);
      next.tx = static_cast<float>(m[12]);
      next.ty = static_cast<float>(m[13]);
      break;
    }
    default:
      break;
  }
  return next;
}

/** An op that leaves the plane: later ops see it through z. */
bool leavesPlane(const LoomTransform& transform, const LoomTransform::Operation& op) {
  using Op = LoomTransform::Op;
  if (op.op == Op::Matrix) {
    const auto& m = transform.matrices[op.matrix];
    return m[2] != 0 || m[3] != 0 || m[6] != 0 || m[7] != 0 || m[8] != 0 || m[9] != 0 || m[11] != 0 || m[14] != 0 ||
        m[15] != 1;
  }
  return op.op == Op::Perspective || op.op == Op::RotateX || op.op == Op::RotateY;
}

/** The ops multiplied as 4x4 matrices, then the x and y they give the view's plane: what Fabric measures. */
DirectTransform projectedTransform(const LoomTransform& transform, float width, float height) {
  using Op = LoomTransform::Op;
  using Matrix = std::array<double, 16>;
  constexpr Matrix kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  auto result = kIdentity;
  for (const auto& op : transform.operations) {
    auto next = kIdentity;
    if (op.op == Op::RotateX || op.op == Op::RotateY) {
      const auto angle = LoomTransform::radians(op);
      const auto cosine = std::cos(angle);
      const auto sine = std::sin(angle);
      next[10] = cosine;
      if (op.op == Op::RotateX) {
        next[5] = cosine;
        next[6] = sine;
        next[9] = -sine;
      } else {
        next[0] = cosine;
        next[2] = -sine;
        next[8] = sine;
      }
    } else if (op.op == Op::Perspective) {
      next[11] = op.value != 0 ? -1 / op.value : 0;
    } else if (op.op == Op::Matrix) {
      std::copy_n(transform.matrices[op.matrix].begin(), 16, next.begin());
    } else {
      const auto step = transformStep(transform, op, width, height);
      next[0] = step.a;
      next[1] = step.b;
      next[4] = step.c;
      next[5] = step.d;
      next[12] = step.tx;
      next[13] = step.ty;
    }
    Matrix product{};
    for (size_t column = 0; column < 4; ++column) {
      for (size_t row = 0; row < 4; ++row) {
        for (size_t k = 0; k < 4; ++k) {
          product[column * 4 + row] += result[k * 4 + row] * next[column * 4 + k];
        }
      }
    }
    result = product;
  }
  const auto at = [&result](size_t index) { return static_cast<float>(result[index]); };
  return DirectTransform{at(0), at(1), at(4), at(5), at(12), at(13)};
}

DirectTransform transformOf(const LoomProps& props, float width, float height) {
  const auto* transformProp = props.get(LoomKey::Transform);
  if (transformProp == nullptr) {
    return {};
  }
  DirectTransform result;
  if (const auto* parsed = transformProp->transform()) {
    for (const auto& op : parsed->operations) {
      if (leavesPlane(*parsed, op)) {
        return projectedTransform(*parsed, width, height);
      }
      result = multiplyTransform(result, transformStep(*parsed, op, width, height));
    }
    return result;
  }
  // A form the parsed transform does not hold (a 6-value matrix, an unknown op).
  const auto* array = transformProp->array();
  if (array == nullptr) {
    return {};
  }
  for (const auto& operation : array->items) {
    if (!operation.isObject()) {
      continue;
    }
    DirectTransform next;
    if (const auto* value = operation.get("translateX"); value != nullptr && value->isNumber()) {
      next.tx = static_cast<float>(value->asDouble());
    }
    if (const auto* value = operation.get("translateY"); value != nullptr && value->isNumber()) {
      next.ty = static_cast<float>(value->asDouble());
    }
    if (const auto* value = operation.get("scale"); value != nullptr && value->isNumber()) {
      next.a = next.d = static_cast<float>(value->asDouble());
    }
    if (const auto* value = operation.get("scaleX"); value != nullptr && value->isNumber()) {
      next.a = static_cast<float>(value->asDouble());
    }
    if (const auto* value = operation.get("scaleY"); value != nullptr && value->isNumber()) {
      next.d = static_cast<float>(value->asDouble());
    }
    for (const auto* name : {"rotate", "rotateZ"}) {
      if (const auto* value = operation.get(name); value != nullptr) {
        const auto angle = angleRadians(*value);
        next.a = next.d = std::cos(angle);
        next.b = std::sin(angle);
        next.c = -next.b;
      }
    }
    if (const auto* value = operation.get("skewX"); value != nullptr) {
      next.c = std::tan(angleRadians(*value));
    }
    if (const auto* value = operation.get("skewY"); value != nullptr) {
      next.b = std::tan(angleRadians(*value));
    }
    if (const auto* value = operation.get("matrix"); value != nullptr && value->isArray()) {
      const auto& m = value->array()->items;
      if (m.size() == 6) {
        next.a = static_cast<float>(m[0].asDouble());
        next.b = static_cast<float>(m[1].asDouble());
        next.c = static_cast<float>(m[2].asDouble());
        next.d = static_cast<float>(m[3].asDouble());
        next.tx = static_cast<float>(m[4].asDouble());
        next.ty = static_cast<float>(m[5].asDouble());
      } else if (m.size() >= 16) {
        next.a = static_cast<float>(m[0].asDouble());
        next.b = static_cast<float>(m[1].asDouble());
        next.c = static_cast<float>(m[4].asDouble());
        next.d = static_cast<float>(m[5].asDouble());
        next.tx = static_cast<float>(m[12].asDouble());
        next.ty = static_cast<float>(m[13].asDouble());
      }
    }
    result = multiplyTransform(result, next);
  }
  return result;
}

float transformOriginPart(
    const LoomValue& value,
    float size,
    bool horizontal) {
  if (value.isNumber()) {
    return static_cast<float>(value.asDouble());
  }
  if (!value.isString()) {
    return size * 0.5f;
  }
  const auto& text = value.getString();
  if (text == "center") {
    return size * 0.5f;
  }
  if (text == "left" || text == "top") {
    return 0;
  }
  if (text == "right" || text == "bottom") {
    return size;
  }
  try {
    const auto percent = text.size() > 1 && text.back() == '%';
    const auto number = std::stof(text);
    return percent ? size * number / 100.0f : number;
  } catch (const std::exception&) {
    return horizontal ? size * 0.5f : size * 0.5f;
  }
}

/** The point of an explicit `transformOrigin`, or none when the prop is absent. */
std::optional<std::pair<float, float>> explicitOriginOf(const LoomProps& props, float width, float height) {
  const auto* origin = props.get(LoomKey::TransformOrigin);
  if (origin == nullptr || !origin->isArray() || origin->array()->items.empty()) {
    return std::nullopt;
  }
  const auto& items = origin->array()->items;
  return std::pair{
      transformOriginPart(items[0], width, true), items.size() > 1 ? transformOriginPart(items[1], height, false) : height * 0.5f};
}

DirectTransform aroundPoint(const DirectTransform& transform, float x, float y) {
  return multiplyTransform(
      DirectTransform{1, 0, 0, 1, x, y}, multiplyTransform(transform, DirectTransform{1, 0, 0, 1, -x, -y}));
}

DirectTransform transformAroundOrigin(const LoomProps& props, float width, float height) {
  const auto transform = transformOf(props, width, height);
  if (transform.a == 1 && transform.b == 0 && transform.c == 0 && transform.d == 1 && transform.tx == 0 &&
      transform.ty == 0) {
    return transform;
  }
  // Without `transformOrigin` a transform is applied around the view's centre, as Fabric does.
  const auto origin = explicitOriginOf(props, width, height).value_or(std::pair{width * 0.5f, height * 0.5f});
  return aroundPoint(transform, origin.first, origin.second);
}

/** Fabric's own transform matrix of a node: its operations, around an explicit `transformOrigin` only. */
DirectTransform matrixOf(const LoomProps& props, float width, float height) {
  const auto transform = transformOf(props, width, height);
  const auto origin = explicitOriginOf(props, width, height);
  return origin ? aroundPoint(transform, origin->first, origin->second) : transform;
}

float hitSlopValue(const LoomProps& props, const char* key) {
  const auto* hitSlop = props.get(LoomKey::HitSlop);
  if (hitSlop == nullptr) {
    return 0;
  }
  if (hitSlop->isNumber()) {
    return static_cast<float>(hitSlop->asDouble());
  }
  if (hitSlop->isObject()) {
    const auto* value = hitSlop->get(key);
    return value != nullptr && value->isNumber()
        ? static_cast<float>(value->asDouble())
        : 0;
  }
  return 0;
}

int zIndexOf(const LoomProps& props, const LoomStyleEnums& enums) {
  if (enums.position == loom_enum::Position_Static) {
    return 0;
  }
  const auto* value = props.get(LoomKey::ZIndex);
  return value != nullptr && value->isNumber() ? value->asInt() : 0;
}
} // namespace

Rect LoomRenderer::reachOf(const Node& node, const std::array<float, 4>& overflow) const {
  const auto width = YGNodeLayoutGetWidth(node.yogaNode);
  const auto height = YGNodeLayoutGetHeight(node.yogaNode);
  Rect box{{overflow[0], overflow[1]}, {width - overflow[2] - overflow[0], height - overflow[3] - overflow[1]}};
  if (node.props.get(LoomKey::HitSlop) != nullptr) {
    const auto left = hitSlopValue(node.props, "left");
    const auto top = hitSlopValue(node.props, "top");
    box.unionInPlace(
        {{-left, -top},
         {width + left + hitSlopValue(node.props, "right"), height + top + hitSlopValue(node.props, "bottom")}});
  }
  auto reach = box;
  if (node.props.get(LoomKey::Transform) != nullptr) {
    auto originX = width * 0.5f;
    auto originY = height * 0.5f;
    if (const auto* origin = node.props.get(LoomKey::TransformOrigin); origin != nullptr && origin->isArray()) {
      const auto& parts = origin->array()->items;
      originX = !parts.empty() ? transformOriginPart(parts[0], width, true) : originX;
      originY = parts.size() > 1 ? transformOriginPart(parts[1], height, false) : originY;
    }
    const auto transform = transformOf(node.props, width, height);
    for (const auto x : {box.getMinX(), box.getMaxX()}) {
      for (const auto y : {box.getMinY(), box.getMaxY()}) {
        const auto corner = transform.apply(x - originX, y - originY);
        reach.unionInPlace({{originX + corner.first, originY + corner.second}, {0, 0}});
      }
    }
  }
  reach.origin.x += YGNodeLayoutGetLeft(node.yogaNode);
  reach.origin.y += YGNodeLayoutGetTop(node.yogaNode);
  return reach;
}

std::pair<float, float> LoomRenderer::scrollOffset(Tag tag) const {
  const auto* node = find(tag);
  if (node == nullptr) {
    return {0, 0};
  }
  const auto offset =
      liveScrollOffsetOf(operations_, surfaceId_, tag, node->props);
  return {offset.x, offset.y};
}

std::pair<float, float> LoomRenderer::scrollContentSize(Tag tag) const {
  const auto* node = find(tag);
  if (node == nullptr || node->yogaNode == nullptr) {
    return {0, 0};
  }
  const auto border = borderWidths(tag);
  const float ownWidth = std::max(
      0.0f,
      YGNodeLayoutGetWidth(node->yogaNode) -
          static_cast<float>(border[0] + border[2]));
  const float ownHeight = std::max(
      0.0f,
      YGNodeLayoutGetHeight(node->yogaNode) -
          static_cast<float>(border[1] + border[3]));
  float minX = 0;
  float minY = 0;
  float maxX = ownWidth;
  float maxY = ownHeight;
  LoomFunction<void(Tag)> visit = [&](Tag parentTag) {
    for (const auto childTag : childrenOf(parentTag)) {
      Metrics childMetrics;
      if (metricsRelativeTo(childTag, tag, childMetrics, false, false)) {
        minX = std::min(minX, childMetrics.x);
        minY = std::min(minY, childMetrics.y);
        maxX = std::max(maxX, childMetrics.x + childMetrics.width);
        maxY = std::max(maxY, childMetrics.y + childMetrics.height);
      }
      visit(childTag);
    }
  };
  visit(tag);
  return {std::max(ownWidth, maxX - minX), std::max(ownHeight, maxY - minY)};
}

bool LoomRenderer::inlineAttachmentFrame(
    const Node& node,
    float& left,
    float& top,
    float& width,
    float& height) const {
  if (node.customPlaced && node.cold != nullptr) {
    left = node.cold->placedFrame[0];
    top = node.cold->placedFrame[1];
    width = node.cold->placedFrame[2];
    height = node.cold->placedFrame[3];
    return true;
  }
  if (!node.inlineAttachment || node.cold == nullptr || node.cold->attachmentParagraph == 0) {
    return false;
  }
  const auto* paragraph = find(node.cold->attachmentParagraph);
  if (paragraph == nullptr || !paragraph->text ||
      paragraph->yogaNode == nullptr) {
    return false;
  }
  const auto frames = paragraph->text->latestAttachments();
  if (frames == nullptr || node.cold->attachmentFragmentIndex >= frames->size()) {
    return false;
  }
  const auto& frame = (*frames)[node.cold->attachmentFragmentIndex];
  if (frame.clipped) {
    // Fabric gives a clipped inline view an empty frame (`DisplayType::None`), not the paragraph's padding offset.
    left = top = width = height = 0;
    return true;
  }
  const auto edge = [&](YGEdge yogaEdge) {
    return YGNodeLayoutGetBorder(paragraph->yogaNode, yogaEdge) +
        YGNodeLayoutGetPadding(paragraph->yogaNode, yogaEdge);
  };
  // The platform reports the placeholder in the paragraph's content box; this frame is relative to its border box,
  // matching what Yoga reports for a normal child.
  left = edge(YGEdgeLeft) + frame.x;
  top = edge(YGEdgeTop) + frame.y;
  width = frame.width;
  height = frame.height;
  return true;
}

Tag LoomRenderer::findNodeAtPoint(Tag tag, float x, float y) const {
  const auto* node = find(tag);
  // A view-less node has no frame to be hit in; its text is part of the
  // paragraph that owns it.
  if (node == nullptr || node->yogaNode == nullptr || node->displayNone) {
    return 0;
  }

  const auto pointerEvents = pointerEventsOf(node->props);
  if (pointerEvents == kPointerEventsNone) {
    return 0;
  }
  const bool canBeTarget = (pointerEvents == kPointerEventsAuto ||
                            pointerEvents == kPointerEventsBoxOnly) &&
      !node->hostOwned;
  const bool canChildrenBeTarget = pointerEvents == kPointerEventsAuto ||
      pointerEvents == kPointerEventsBoxNone;

  // Convert the point into this node's local coordinate space before testing
  // bounds or descending. This handles translation, scale, and rotation using
  // the same matrix that measurement uses.
  const auto localPoint = transformAroundOrigin(
                              node->props,
                              YGNodeLayoutGetWidth(node->yogaNode),
                              YGNodeLayoutGetHeight(node->yogaNode))
                              .inverse(x, y);
  x = localPoint.first;
  y = localPoint.second;

  auto width = YGNodeLayoutGetWidth(node->yogaNode);
  auto height = YGNodeLayoutGetHeight(node->yogaNode);
  float attachmentLeft = 0;
  float attachmentTop = 0;
  inlineAttachmentFrame(*node, attachmentLeft, attachmentTop, width, height);
  const auto leftSlop = hitSlopValue(node->props, "left");
  const auto rightSlop = hitSlopValue(node->props, "right");
  const auto topSlop = hitSlopValue(node->props, "top");
  const auto bottomSlop = hitSlopValue(node->props, "bottom");
  const bool inside = x >= -leftSlop && y >= -topSlop &&
      x < width + rightSlop && y < height + bottomSlop;
  const bool insideBounds = x >= 0 && y >= 0 && x < width && y < height;

  const auto overflow = node->enums.overflow;
  if ((overflow == loom_enum::Overflow_Hidden || overflow == loom_enum::Overflow_Scroll) && !insideBounds) {
    return 0;
  }

  if (!canChildrenBeTarget) {
    // `box-only` never delegates to descendants, even when overflow is
    // visible. It may target itself only inside its own hit rectangle.
    return inside && canBeTarget ? node->tag : 0;
  }

  // Back to front: higher zIndex wins, then later sibling order wins.
  std::vector<Tag> hitChildren = node->children;
  std::stable_sort(
      hitChildren.begin(), hitChildren.end(), [this](Tag left, Tag right) {
        const auto* leftNode = find(left);
        const auto* rightNode = find(right);
        return leftNode != nullptr && rightNode != nullptr &&
            zIndexOf(leftNode->props, leftNode->enums) < zIndexOf(rightNode->props, rightNode->enums);
      });
  const auto scroll =
      liveScrollOffsetOf(operations_, surfaceId_, node->tag, node->props);
  for (auto it = hitChildren.rbegin(); it != hitChildren.rend(); ++it) {
    const auto* child = find(*it);
    if (child == nullptr || child->yogaNode == nullptr) {
      continue;
    }
    // An inline view is hit where the text layout put it, not where Yoga would.
    float childLeft = YGNodeLayoutGetLeft(child->yogaNode);
    float childTop = YGNodeLayoutGetTop(child->yogaNode);
    float childWidth = 0;
    float childHeight = 0;
    inlineAttachmentFrame(*child, childLeft, childTop, childWidth, childHeight);
    const auto hit = findNodeAtPoint(
        child->tag,
        x - childLeft + scroll.x,
        y - childTop + scroll.y);
    if (hit != 0) {
      return hit;
    }
  }

  return inside && canBeTarget ? node->tag : 0;
}

unsigned LoomRenderer::compareDocumentPosition(Tag tag, Tag otherTag)
    const {
  constexpr unsigned disconnected = 0x01;
  constexpr unsigned preceding = 0x02;
  constexpr unsigned following = 0x04;
  constexpr unsigned contains = 0x08;
  constexpr unsigned containedBy = 0x10;

  if (!exists(tag) || !exists(otherTag)) {
    return disconnected;
  }
  if (tag == otherTag) {
    return 0;
  }
  if (!isConnected(tag) || !isConnected(otherTag)) {
    return disconnected;
  }
  if (tag == rootTag_) {
    // `tag` is the surface root, so everything else in it is contained by it.
    return containedBy | following;
  }
  if (otherTag == rootTag_) {
    return contains | preceding;
  }

  // Raw-text leaves have identity and a parent edge but no Yoga Node. Build
  // paths through the shared parent/child graph so DOM ordering works for
  // both ordinary nodes and paragraph-owned raw text.
  auto ancestryOf = [this](Tag start) {
    std::vector<size_t> chain;
    auto current = start;
    while (current != rootTag_) {
      const auto parentTag = parentOfAny(current);
      const auto* parent = find(parentTag);
      if (parent == nullptr) {
        break;
      }
      const auto position = std::find(
          parent->children.begin(), parent->children.end(), current);
      chain.push_back(
          position == parent->children.end()
              ? parent->children.size()
              : static_cast<size_t>(position - parent->children.begin()));
      current = parentTag;
    }
    std::reverse(chain.begin(), chain.end());
    return chain;
  };

  const auto ancestors = ancestryOf(tag);
  const auto otherAncestors = ancestryOf(otherTag);
  size_t index = 0;
  while (index < ancestors.size() && index < otherAncestors.size() &&
         ancestors[index] == otherAncestors[index]) {
    index += 1;
  }

  if (index == ancestors.size()) {
    return containedBy | following;
  }
  if (index == otherAncestors.size()) {
    return contains | preceding;
  }
  return ancestors[index] > otherAncestors[index] ? preceding : following;
}

template <typename Source>
bool LoomRenderer::metricsAlong(
    const Source& source,
    Tag tag,
    Tag ancestorTag,
    Metrics& out,
    bool includeTransform,
    bool includeScroll) const {
  ChainLink self;
  // A view-less node (a span, a raw run, a paragraph's non-text child) has no
  // frame of its own, exactly as it has no layout metrics in the shadow tree.
  if (!source.link(tag, self) || !self.hasFrame) {
    return false;
  }
  DirectTransform accumulated;
  std::pair<float, float> scrollShift{0, 0};
  // Fabric applies each chain node's transform around its centre, so a node with a non-finite frame makes the whole
  // result non-finite even under an identity transform.
  bool nonFinite = false;
  // The plain translation along the chain, kept apart from the matrix: a matrix product turns `0 * infinity` into NaN.
  float translateX = 0;
  float translateY = 0;

  // Every ancestor's live scroll offset, read together. Each separate read of
  // live view state makes a JavaScript thread wait for the UI thread, and
  // Pressability measures on every press-in.
  std::vector<std::pair<float, float>> liveScrolls;
  size_t nextScroll = 0;
  if (includeScroll && operations_.readLive) {
    std::vector<Tag> scrollTags;
    for (ChainLink current = self;;) {
      if (ancestorTag != 0 && current.tag == ancestorTag) {
        break;
      }
      if (current.parent == 0) {
        break;
      }
      ChainLink parent;
      if (!source.link(current.parent, parent)) {
        break;
      }
      scrollTags.push_back(parent.tag);
      current = parent;
    }
    if (!scrollTags.empty()) {
      liveScrolls = liveScrollOffsets(scrollTags);
    }
  }

  // Build one local-to-ancestor matrix. In particular, zero means “surface
  // root”, not “stop after the first parent”.
  ChainLink current = self;
  for (bool first = true;; first = false) {
    if (ancestorTag != 0 && current.tag == ancestorTag) {
      break;
    }
    // As Fabric's getRelativeLayoutMetrics: a RootNodeKind ancestor is the origin of its content
    // (its own frame and transform are not applied; its content offset and scroll above were).
    if (!first && current.rootNodeKind) {
      break;
    }
    if (current.hasFrame) {
      if (includeTransform && !current.rootNodeKind &&
          !(std::isfinite(current.left) && std::isfinite(current.top) && std::isfinite(current.width) &&
            std::isfinite(current.height))) {
        nonFinite = true;
      }
      translateX += current.left;
      translateY += current.top;
      DirectTransform local{1, 0, 0, 1, current.left, current.top};
      if (includeTransform) {
        local = multiplyTransform(local, transformAroundOrigin(*current.props, current.width, current.height));
      }
      accumulated = multiplyTransform(local, accumulated);
    }
    if (scrollShift.first != 0 || scrollShift.second != 0) {
      accumulated = multiplyTransform(DirectTransform{1, 0, 0, 1, scrollShift.first, scrollShift.second}, accumulated);
      scrollShift = {0, 0};
    }

    if (current.parent == 0) {
      if (ancestorTag != 0) {
        return false;
      }
      break;
    }
    ChainLink parent;
    if (!source.link(current.parent, parent)) {
      return false;
    }
    // Fabric's getRelativeLayoutMetrics moves a descendant by each ancestor's
    // `getContentOriginOffset(true)` whenever it includes transforms. A component
    // whose ShadowNode overrides it places its content natively away from its
    // layout origin (react-native-screens' screen sits below the native header on
    // iOS, by the height its view reports in state), so a measurement taken from
    // the layout alone has to add it too. A ScrollView's is its scroll position,
    // which `includeScroll` reads from the live view.
    if (includeTransform && !parent.scrollView) {
      const auto origin = source.contentOrigin(parent.tag);
      if (origin.first != 0 || origin.second != 0) {
        accumulated = multiplyTransform(DirectTransform{1, 0, 0, 1, origin.first, origin.second}, accumulated);
      }
    }
    if (includeScroll) {
      const auto scroll = nextScroll < liveScrolls.size()
          ? DirectScrollOffset{liveScrolls[nextScroll].first, liveScrolls[nextScroll].second}
          : liveScrollOffsetOf(operations_, surfaceId_, parent.tag, *parent.props);
      nextScroll += 1;
      translateX -= scroll.x;
      translateY -= scroll.y;
      accumulated = multiplyTransform(DirectTransform{1, 0, 0, 1, -scroll.x, -scroll.y}, accumulated);
      if (includeTransform && parent.scrollView) {
        // Fabric moves the content by `transform * (-offset, 1)`: the scroll view's own translation is added once more.
        const auto matrix = matrixOf(*parent.props, parent.width, parent.height);
        scrollShift = {matrix.tx, matrix.ty};
      }
    }
    current = parent;
  }

  if (nonFinite) {
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    out.x = out.y = out.width = out.height = nan;
    return true;
  }
  if (!includeTransform) {
    // Only translations were accumulated: the size is the node's own, whatever it is.
    out.x = translateX;
    out.y = translateY;
    out.width = self.width;
    out.height = self.height;
    return true;
  }
  const auto p0 = accumulated.apply(0, 0);
  const auto p1 = accumulated.apply(self.width, 0);
  const auto p2 = accumulated.apply(0, self.height);
  const auto p3 = accumulated.apply(self.width, self.height);
  out.x = std::min({p0.first, p1.first, p2.first, p3.first});
  out.y = std::min({p0.second, p1.second, p2.second, p3.second});
  out.width = std::max({p0.first, p1.first, p2.first, p3.first}) - out.x;
  out.height = std::max({p0.second, p1.second, p2.second, p3.second}) - out.y;
  return true;
}

namespace {
std::pair<float, float> contentOriginOf(const LoomCompatNode* compat) {
  if (compat != nullptr) {
    if (const auto* layoutable = dynamic_cast<const LayoutableShadowNode*>(&compat->shadowNode())) {
      const auto origin = layoutable->getContentOriginOffset(true);
      return {static_cast<float>(origin.x), static_cast<float>(origin.y)};
    }
  }
  return {0, 0};
}
} // namespace

/** The live renderer as a source of chain links. */
struct LoomRenderer::LiveChain {
  const LoomRenderer& renderer;
  bool link(Tag tag, ChainLink& out) const {
    const auto* node = renderer.find(tag);
    if (node == nullptr) {
      return false;
    }
    out.tag = node->tag;
    out.parent = node->parent;
    out.hasFrame = node->yogaNode != nullptr;
    out.rootNodeKind = node->roleRootNodeKind;
    out.scrollView = renderer.isScrollViewName(node->componentName);
    out.props = &node->props;
    if (out.hasFrame) {
      out.width = fabricLayoutValue(YGNodeLayoutGetWidth(node->yogaNode));
      out.height = fabricLayoutValue(YGNodeLayoutGetHeight(node->yogaNode));
      out.left = fabricLayoutValue(YGNodeLayoutGetLeft(node->yogaNode));
      out.top = fabricLayoutValue(YGNodeLayoutGetTop(node->yogaNode));
      renderer.inlineAttachmentFrame(*node, out.left, out.top, out.width, out.height);
    }
    return true;
  }
  std::pair<float, float> contentOrigin(Tag tag) const {
    const auto* node = renderer.find(tag);
    return contentOriginOf(node == nullptr ? nullptr : node->compatNode());
  }
};

/** A published view as a source of chain links. */
struct LoomRenderer::PublishedChain {
  const PublishedView& view;
  bool link(Tag tag, ChainLink& out) const {
    const auto* node = view.find(tag);
    if (node == nullptr) {
      return false;
    }
    out.tag = tag;
    out.parent = node->parent;
    out.hasFrame = node->hasFrame;
    out.rootNodeKind = node->rootNodeKind;
    out.scrollView = node->scrollView;
    out.props = &node->props;
    out.left = node->left;
    out.top = node->top;
    out.width = node->width;
    out.height = node->height;
    return true;
  }
  std::pair<float, float> contentOrigin(Tag tag) const {
    const auto* node = view.find(tag);
    return node == nullptr ? std::pair<float, float>{0, 0} : std::pair<float, float>{node->originX, node->originY};
  }
};

bool LoomRenderer::metricsRelativeTo(
    Tag tag,
    Tag ancestorTag,
    Metrics& out,
    bool includeTransform,
    bool includeScroll) const {
  return metricsAlong(LiveChain{*this}, tag, ancestorTag, out, includeTransform, includeScroll);
}

LoomRenderer::ObservedBox LoomRenderer::observedBox(Tag tag) const {
  ObservedBox box;
  box.pointScaleFactor = pointScaleFactor_;
  const auto* target = find(tag);
  if (target == nullptr) {
    return box;
  }
  for (const auto* node = target; node != nullptr; node = node->parent == 0 ? nullptr : find(node->parent)) {
    box.depth += 1;
    box.hidden = box.hidden || node->displayNone;
    if (node->tag == rootTag_) {
      box.connected = true;
      break;
    }
  }
  ChainLink self;
  if (!box.connected || box.hidden || !LiveChain{*this}.link(tag, self) || !self.hasFrame) {
    return box;
  }
  const auto border = [&](YGEdge edge) { return fabricLayoutValue(YGNodeLayoutGetBorder(target->yogaNode, edge)); };
  const auto padding = [&](YGEdge edge) { return fabricLayoutValue(YGNodeLayoutGetPadding(target->yogaNode, edge)); };
  box.width = self.width;
  box.height = self.height;
  box.paddingLeft = padding(YGEdgeLeft);
  box.paddingTop = padding(YGEdgeTop);
  box.contentWidth = std::max(
      0.0f, self.width - border(YGEdgeLeft) - border(YGEdgeRight) - box.paddingLeft - padding(YGEdgeRight));
  box.contentHeight = std::max(
      0.0f, self.height - border(YGEdgeTop) - border(YGEdgeBottom) - box.paddingTop - padding(YGEdgeBottom));
  return box;
}

void LoomRenderer::collectScrollAncestors(Tag tag, std::vector<Tag>& out) const {
  const auto* node = find(tag);
  while (node != nullptr && node->parent != 0) {
    node = find(node->parent);
    if (node != nullptr && isScrollViewName(node->componentName)) {
      out.push_back(node->tag);
    }
  }
}

bool LoomRenderer::observedRect(
    Tag tag,
    Tag ancestorTag,
    bool clip,
    const TagMap<std::pair<float, float>>& scrollOffsets,
    Metrics& out) const {
  const LiveChain chain{*this};
  ChainLink current;
  if (!chain.link(tag, current) || !current.hasFrame) {
    return false;
  }
  float left = 0;
  float top = 0;
  float right = current.width;
  float bottom = current.height;
  const auto map = [&](const DirectTransform& matrix) {
    const float xs[4] = {left, right, left, right};
    const float ys[4] = {top, top, bottom, bottom};
    for (int i = 0; i < 4; ++i) {
      const float x = matrix.a * xs[i] + matrix.c * ys[i] + matrix.tx;
      const float y = matrix.b * xs[i] + matrix.d * ys[i] + matrix.ty;
      left = i == 0 ? x : std::min(left, x);
      right = i == 0 ? x : std::max(right, x);
      top = i == 0 ? y : std::min(top, y);
      bottom = i == 0 ? y : std::max(bottom, y);
    }
  };
  while (current.tag != ancestorTag) {
    const auto* node = find(current.tag);
    if (node->displayNone) {
      return false;
    }
    if (current.hasFrame && !current.rootNodeKind) {
      map(multiplyTransform(
          DirectTransform{1, 0, 0, 1, current.left, current.top},
          transformAroundOrigin(*current.props, current.width, current.height)));
    }
    if (current.parent == 0) {
      if (ancestorTag != 0 || current.tag != rootTag_) {
        return false;
      }
      break;
    }
    ChainLink parent;
    if (!chain.link(current.parent, parent)) {
      return false;
    }
    float moveX = 0;
    float moveY = 0;
    if (parent.scrollView) {
      if (const auto offset = scrollOffsets.find(parent.tag); offset != scrollOffsets.end()) {
        moveX = -offset->second.first;
        moveY = -offset->second.second;
      }
    } else {
      std::tie(moveX, moveY) = chain.contentOrigin(parent.tag);
    }
    left += moveX;
    right += moveX;
    top += moveY;
    bottom += moveY;
    if (clip && parent.tag != ancestorTag && parent.hasFrame &&
        (parent.scrollView || find(parent.tag)->roleClipsOverflow)) {
      left = std::max(left, 0.0f);
      top = std::max(top, 0.0f);
      right = std::min(right, parent.width);
      bottom = std::min(bottom, parent.height);
      if (right < left || bottom < top) {
        return false;
      }
    }
    current = parent;
  }
  out = Metrics{left, top, right - left, bottom - top};
  return true;
}

bool LoomRenderer::metricsFromPublished(
    const PublishedView& view,
    Tag tag,
    Tag ancestorTag,
    Metrics& out,
    bool includeTransform,
    bool includeScroll) const {
  return metricsAlong(PublishedChain{view}, tag, ancestorTag, out, includeTransform, includeScroll);
}

std::shared_ptr<const LoomRenderer::PublishedView> LoomRenderer::publish(
    const std::vector<Tag>& held,
    const std::shared_ptr<const PublishedView>& previous) const {
  // The held nodes and every ancestor, each once, with how many of them each has as children and the last one.
  struct Collected {
    uint32_t children{0};
    Tag child{0};
  };
  std::vector<const Node*> nodes;
  TagMap<Collected> collected;
  collected.reserve(held.size() * 4);
  for (const auto tag : held) {
    for (const auto* node = find(tag); node != nullptr && collected.emplace(node->tag, Collected{}).second;
         node = node->parent == 0 ? nullptr : find(node->parent)) {
      nodes.push_back(node);
    }
  }
  for (const auto* node : nodes) {
    if (const auto parent = collected.find(node->parent); parent != collected.end()) {
      parent->second.children += 1;
      parent->second.child = node->tag;
    }
  }
  std::vector<std::pair<Tag, std::shared_ptr<const PublishedNode>>> records;
  records.reserve(nodes.size());
  bool changed = previous == nullptr || previous->rootTag != rootTag_ || previous->nodes.size() != nodes.size();
  std::vector<Tag> children;
  for (const auto* node : nodes) {
    ChainLink link;
    LiveChain{*this}.link(node->tag, link);
    const auto* compat = node->compatNode();
    const uint64_t compatRevision = compat == nullptr ? 0 : compat->revision();
    // Children in the renderer's order; only a node with several of them collected scans its own.
    const auto& counted = collected.at(node->tag);
    children.clear();
    if (counted.children == 1) {
      children.push_back(counted.child);
    } else if (counted.children > 1) {
      for (const auto child : node->children) {
        if (collected.contains(child)) {
          children.push_back(child);
        }
      }
    }
    const auto* old = previous == nullptr ? nullptr : previous->find(node->tag);
    if (old != nullptr && old->identity == node->identity && old->parent == node->parent &&
        old->propsGeneration == node->propsGeneration && old->hasFrame == link.hasFrame &&
        old->rootNodeKind == link.rootNodeKind && old->scrollView == link.scrollView && old->left == link.left &&
        old->top == link.top && old->width == link.width && old->height == link.height &&
        old->compatRevision == compatRevision && old->layoutOnly == node->layoutOnlyNode &&
        old->virtualNode == node->virtualNode && old->children == children) {
      records.emplace_back(node->tag, previous->nodes.at(node->tag));
      continue;
    }
    changed = true;
    PublishedNode record;
    record.identity = node->identity;
    record.parent = node->parent;
    record.propsGeneration = node->propsGeneration;
    record.componentName = node->componentName.str();
    record.props = node->props;
    record.layoutOnly = node->layoutOnlyNode;
    record.virtualNode = node->virtualNode;
    record.hasFrame = link.hasFrame;
    record.rootNodeKind = link.rootNodeKind;
    record.scrollView = link.scrollView;
    record.left = link.left;
    record.top = link.top;
    record.width = link.width;
    record.height = link.height;
    record.children = children;
    if (compat != nullptr) {
      record.compatDescriptor = &compat->shadowNode().getComponentDescriptor();
      record.compatProps = compat->shadowNode().getProps();
      record.compatRevision = compatRevision;
      if (old != nullptr && old->compatRevision == compatRevision) {
        record.originX = old->originX;
        record.originY = old->originY;
      } else if (!record.scrollView) {
        std::tie(record.originX, record.originY) = contentOriginOf(compat);
      }
    }
    records.emplace_back(node->tag, std::make_shared<const PublishedNode>(std::move(record)));
  }
  if (!changed) {
    return previous;
  }
  auto view = std::make_shared<PublishedView>();
  view->rootTag = rootTag_;
  view->nodes.reserve(records.size());
  for (auto& [tag, record] : records) {
    view->nodes.emplace(tag, std::move(record));
  }
  return view;
}

namespace {
/**
 * Host views that put their children somewhere other than Yoga's layout says: react-native-screens'
 * header items (positioned by the native toolbar), a Modal's content (its own window), a pager's
 * pages and a drawer's panes. A measure inside one of them has to read where the view really is.
 */
bool positionsChildrenNatively(const std::string& name) {
  return name.rfind("RNSScreenStackHeader", 0) == 0 || name.find("Modal") != std::string::npos ||
      name.find("Pager") != std::string::npos || name.find("DrawerLayout") != std::string::npos;
}
} // namespace

bool LoomRenderer::readsLivePosition(Tag tag, bool platformReadsLive) const {
  // LoomList places and scrolls its rows natively and has no Fabric counterpart to agree with: always the live view.
  for (const auto* node = find(tag); node != nullptr && node->parent != 0;) {
    node = find(node->parent);
    if (node != nullptr && node->componentName.str() == "LoomListView") {
      return true;
    }
  }
  return platformReadsLive && hasNativelyPositionedAncestor(tag);
}

bool LoomRenderer::hasNativelyPositionedAncestor(Tag tag) const {
  const auto* node = find(tag);
  // The view itself counts: a header item is the subview, not only what is inside it.
  if (node != nullptr && positionsChildrenNatively(node->componentName.str())) {
    return true;
  }
  while (node != nullptr && node->parent != 0) {
    const auto* parent = find(node->parent);
    if (parent == nullptr) {
      return true; // an unknown ancestor: stay on the live read
    }
    if (isScrollViewName(parent->componentName) || positionsChildrenNatively(parent->componentName.str())) {
      return true;
    }
    node = parent;
  }
  return false;
}

thread_local LoomRenderer::LiveReadScope* LoomRenderer::activeLiveReads_ =
    nullptr;

LoomRenderer::LiveReadScope::LiveReadScope(
    const LoomRenderer& renderer,
    Tag tag,
    bool withLocation,
    const LoomFunction<bool(Tag)>* isMounted,
    LoomComputeGateLock* computeGate,
    bool scrollContainersOnly)
    : renderer_(&renderer), previous_(activeLiveReads_) {
  if (renderer.operations_.readLive) {
    std::vector<Tag> scrollTags;
    for (const auto* node = renderer.find(tag); node != nullptr;) {
      if (node->parent == 0) {
        break;
      }
      const auto* parent = renderer.find(node->parent);
      if (parent == nullptr) {
        break;
      }
      if (!scrollContainersOnly || renderer.isScrollViewName(parent->componentName)) {
        scrollTags.push_back(parent->tag);
      } else {
        unmounted_.insert(parent->tag); // no offset of its own: zero, nothing to ask
      }
      node = parent;
    }
    if (scrollContainersOnly && withLocation) {
      withLocation = false;
      layoutLocationTag_ = tag;
    }
    if (isMounted != nullptr) {
      std::vector<Tag> mounted;
      for (const Tag scrollTag : scrollTags) {
        if ((*isMounted)(scrollTag)) {
          mounted.push_back(scrollTag);
        } else {
          unmounted_.insert(scrollTag);
        }
      }
      scrollTags = std::move(mounted);
      if (withLocation && !(*isMounted)(tag)) {
        withLocation = false;
        unmountedLocationTag_ = tag;
      }
    }
    if (withLocation) {
      locationTag_ = tag;
    }
    if (!scrollTags.empty() || withLocation) {
      // The UI thread can be waiting for the compute lock (a job that computes in its own apply),
      // so it is not held while this thread waits for the UI thread.
      const bool relock = computeGate != nullptr && computeGate->owns_lock();
      if (relock) {
        computeGate->unlock();
      }
      auto reads = renderer.operations_.readLive(
          renderer.surfaceId_, scrollTags, locationTag_);
      if (relock && !computeGate->try_lock()) {
        // The UI thread runs the library calls of the compute it waits for (`LoomWorker::library`).
        if (LoomMainThreadCalls::onMainThread()) {
          LoomMainThreadCalls::waitServing([computeGate] { return computeGate->try_lock(); });
        } else {
          computeGate->lock();
        }
      }
      for (size_t index = 0;
           index < scrollTags.size() && index < reads.scrollOffsets.size();
           ++index) {
        scroll_[scrollTags[index]] = reads.scrollOffsets[index];
      }
      location_ = reads.location;
    }
  }
  activeLiveReads_ = this;
}

LoomRenderer::LiveReadScope::~LiveReadScope() {
  activeLiveReads_ = previous_;
}

std::vector<std::pair<float, float>> LoomRenderer::liveScrollOffsets(
    const std::vector<Tag>& tags) const {
  auto* scope = activeLiveReads_ != nullptr && activeLiveReads_->renderer_ == this
      ? activeLiveReads_
      : nullptr;
  std::vector<std::pair<float, float>> offsets(tags.size(), {0, 0});
  std::vector<Tag> missing;
  std::vector<size_t> missingIndex;
  for (size_t index = 0; index < tags.size(); ++index) {
    if (scope != nullptr) {
      const auto known = scope->scroll_.find(tags[index]);
      if (known != scope->scroll_.end()) {
        offsets[index] = known->second;
        continue;
      }
      if (scope->unmounted_.count(tags[index]) != 0) {
        continue; // no native view yet: offset zero, nothing to ask
      }
    }
    missing.push_back(tags[index]);
    missingIndex.push_back(index);
  }
  if (!missing.empty()) {
    const auto reads = operations_.readLive(surfaceId_, missing, 0);
    for (size_t index = 0;
         index < missing.size() && index < reads.scrollOffsets.size();
         ++index) {
      offsets[missingIndex[index]] = reads.scrollOffsets[index];
      if (scope != nullptr) {
        scope->scroll_[missing[index]] = reads.scrollOffsets[index];
      }
    }
  }
  return offsets;
}

std::optional<std::pair<float, float>> LoomRenderer::viewLocationInSurface(
    Tag tag) const {
  if (activeLiveReads_ != nullptr && activeLiveReads_->renderer_ == this &&
      activeLiveReads_->locationTag_ == tag) {
    return activeLiveReads_->location_;
  }
  if (activeLiveReads_ != nullptr && activeLiveReads_->renderer_ == this &&
      (activeLiveReads_->unmountedLocationTag_ == tag ||
       activeLiveReads_->layoutLocationTag_ == tag)) {
    return std::nullopt; // not mounted, or the layout gives the position
  }
  if (!operations_.getViewLocationInSurface) {
    return std::nullopt;
  }
  return operations_.getViewLocationInSurface(surfaceId_, tag);
}


} // namespace facebook::react
#endif // LOOM_RENDERER
