/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// LoomRenderer: what the Loom API adds to the tree: frames, detached measurement, native nodes and custom layouts.

#include "LoomRenderer.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include "LoomRendererInternals.h"

#include <yoga/node/Node.h>

#include <cmath>
#include <limits>

#if LOOM_RENDERER
namespace facebook::react {

bool LoomRenderer::layoutFrameOf(Tag tag, float& x, float& y, float& width, float& height) const {
  const auto* node = find(tag);
  if (node == nullptr || node->yogaNode == nullptr) {
    return false;
  }
  if (node->customPlaced && node->cold != nullptr) {
    x = node->cold->placedFrame[0];
    y = node->cold->placedFrame[1];
    width = node->cold->placedFrame[2];
    height = node->cold->placedFrame[3];
    return true;
  }
  x = fabricLayoutValue(YGNodeLayoutGetLeft(node->yogaNode));
  y = fabricLayoutValue(YGNodeLayoutGetTop(node->yogaNode));
  width = fabricLayoutValue(YGNodeLayoutGetWidth(node->yogaNode));
  height = fabricLayoutValue(YGNodeLayoutGetHeight(node->yogaNode));
  return true;
}

bool LoomRenderer::measureDetached(
    Tag tag,
    float minWidth,
    float maxWidth,
    float minHeight,
    float maxHeight,
    float& width,
    float& height) {
  auto* node = find(tag);
  if (node == nullptr || !syncRowForLayout(*node)) {
    return false;
  }
  calculateAttachmentLayout(*node, Size{minWidth, minHeight}, Size{maxWidth, maxHeight});
  width = fabricLayoutValue(YGNodeLayoutGetWidth(node->yogaNode));
  height = fabricLayoutValue(YGNodeLayoutGetHeight(node->yogaNode));
  if (const auto owner = YGNodeGetOwner(node->yogaNode); owner != nullptr) {
    static_cast<yoga::Node*>(owner)->markDirtyAndPropagate();
  }
  return true;
}

Tag LoomRenderer::instantiateSubtree(Tag templateTag) {
  if (const auto* leaf = findRawText(templateTag); leaf != nullptr) {
    const Tag tag = nextNativeTag_;
    nextNativeTag_ += 2;
    createRawTextNode(tag, leaf->text);
    return tag;
  }
  const auto* source = find(templateTag);
  if (source == nullptr || source->hostOwned) {
    return 0;
  }
  const Tag tag = nextNativeTag_;
  nextNativeTag_ += 2;
  const auto children = source->children;
  createNode(tag, source->componentName.str(), source->props, source->instanceHandle);
  for (const Tag child : children) {
    if (const Tag copy = instantiateSubtree(child); copy != 0) {
      insertChildTag(tag, copy, 0);
    }
  }
  if (auto* node = find(tag); node != nullptr) {
    node->retained = true;
  }
  return tag;
}

bool LoomRenderer::detachRetained(Tag tag) {
  auto* node = find(tag);
  if (node == nullptr || node->hostOwned) {
    return false;
  }
  node->retained = true;
  if (const Tag parent = parentOfAny(tag); parent != 0) {
    removeChildTag(parent, tag);
  }
  return true;
}

void LoomRenderer::releaseRetained(Tag tag) {
  auto* node = find(tag);
  if (node == nullptr || !node->retained) {
    return;
  }
  node->retained = false;
  if (parentOfAny(tag) == 0) {
    noteOrphanCandidate(tag);
  }
}

// ---- Custom layouts -------------------------------------------------------------------------------------

namespace {

class CustomLayoutContext final : public loom::LayoutContext {
 public:
  CustomLayoutContext(Tag node, std::vector<Tag> children, bool rtl,
                      LoomFunction<loom::Measurement(Tag, const loom::Constraints&)> measure,
                      LoomFunction<void(Tag, const loom::Frame&)> place,
                      LoomFunction<const LoomProps*(Tag)> props)
      : node_(node),
        children_(std::move(children)),
        rtl_(rtl),
        measure_(std::move(measure)),
        place_(std::move(place)),
        props_(std::move(props)) {}

  Tag node() const override {
    return node_;
  }
  const std::vector<Tag>& children() const override {
    return children_;
  }
  const loom::Props* propsOf(Tag tag) const override {
    return reinterpret_cast<const loom::Props*>(props_(tag));
  }
  bool isRtl() const override {
    return rtl_;
  }
  loom::Measurement measure(Tag child, const loom::Constraints& constraints) override {
    return measure_(child, constraints);
  }
  void place(Tag child, const loom::Frame& frame) override {
    place_(child, frame);
  }

 private:
  Tag node_;
  std::vector<Tag> children_;
  bool rtl_;
  LoomFunction<loom::Measurement(Tag, const loom::Constraints&)> measure_;
  LoomFunction<void(Tag, const loom::Frame&)> place_;
  LoomFunction<const LoomProps*(Tag)> props_;
};

} // namespace

void LoomRenderer::refreshCustomLayout(Node& node) {
  const loom::LayoutFn* layout = nullptr;
  if (LoomLibraries::anyLayouts() && !node.textRoot && !node.virtualNode && !node.hostOwned) {
    layout = LoomLibraries::layoutOf(node.componentName.str(), node.props);
  }
  const bool custom = layout != nullptr;
  if (custom) {
    node.ensureCold().layout = layout;
  }
  if (custom == node.customLayout) {
    return;
  }
  node.customLayout = custom;
  node.childrenDirty = true;
  node.styleDirty = true;
  if (custom) {
    customLayoutHosts_.insert(node.tag);
  } else {
    customLayoutHosts_.erase(node.tag);
    if (node.cold != nullptr) {
      node.cold->layout = nullptr;
    }
    for (const Tag childTag : node.children) {
      if (auto* child = find(childTag); child != nullptr) {
        child->customPlaced = false;
      }
    }
  }
}

loom::Measurement LoomRenderer::runCustomLayout(Node& node, const loom::Constraints& constraints) {
  if (node.cold == nullptr || node.cold->layout == nullptr) {
    return {};
  }
  std::vector<Tag> children;
  children.reserve(node.children.size());
  for (const Tag childTag : node.children) {
    const auto* child = find(childTag);
    if (child != nullptr && !child->virtualNode && child->yogaNode != nullptr && !child->displayNone) {
      children.push_back(childTag);
    }
  }
  const bool rtl = node.yogaNode != nullptr && YGNodeLayoutGetDirection(node.yogaNode) == YGDirectionRTL;
  CustomLayoutContext context(
      node.tag,
      std::move(children),
      rtl,
      [this](Tag tag, const loom::Constraints& c) {
        loom::Measurement result;
        auto* child = find(tag);
        if (child == nullptr || child->yogaNode == nullptr) {
          return result;
        }
        calculateAttachmentLayout(*child, Size{c.minWidth, c.minHeight}, Size{c.maxWidth, c.maxHeight});
        result.size.width = YGNodeLayoutGetWidth(child->yogaNode);
        result.size.height = YGNodeLayoutGetHeight(child->yogaNode);
        return result;
      },
      [this](Tag tag, const loom::Frame& frame) {
        auto* child = find(tag);
        if (child == nullptr || child->yogaNode == nullptr) {
          return;
        }
        if (std::abs(YGNodeLayoutGetWidth(child->yogaNode) - frame.width) > 0.001f ||
            std::abs(YGNodeLayoutGetHeight(child->yogaNode) - frame.height) > 0.001f) {
          const Size size{frame.width, frame.height};
          calculateAttachmentLayout(*child, size, size);
        }
        auto& cold = child->ensureCold();
        const std::array<float, 4> placed{frame.x, frame.y, frame.width, frame.height};
        if (!child->customPlaced || cold.placedFrame != placed) {
          cold.placedFrame = placed;
          child->customPlaced = true;
        }
      },
      [this](Tag tag) -> const LoomProps* { return propsOf(tag); });
  return (*node.cold->layout)(context, constraints);
}

YGSize LoomRenderer::measureCustomLayout(
    YGNodeConstRef yogaNode,
    float width,
    YGMeasureMode widthMode,
    float height,
    YGMeasureMode heightMode) {
  auto* node = const_cast<Node*>(static_cast<const Node*>(YGNodeGetContext(yogaNode)));
  auto* renderer = rendererOf(yogaNode);
  if (node == nullptr || renderer == nullptr) {
    return YGSize{0, 0};
  }
  loom::Constraints constraints;
  if (widthMode == YGMeasureModeExactly) {
    constraints.minWidth = width;
    constraints.maxWidth = width;
  } else if (widthMode == YGMeasureModeAtMost) {
    constraints.maxWidth = width;
  }
  if (heightMode == YGMeasureModeExactly) {
    constraints.minHeight = height;
    constraints.maxHeight = height;
  } else if (heightMode == YGMeasureModeAtMost) {
    constraints.maxHeight = height;
  }
  const auto measured = renderer->runCustomLayout(*node, constraints);
  const auto clamp = [](float value, float low, float high) {
    return std::isfinite(high) ? std::min(std::max(value, low), high) : std::max(value, low);
  };
  return YGSize{
      clamp(measured.size.width, constraints.minWidth, constraints.maxWidth),
      clamp(measured.size.height, constraints.minHeight, constraints.maxHeight)};
}

void LoomRenderer::syncCustomLayouts() {
  if (customLayoutHosts_.empty()) {
    return;
  }
  for (auto it = customLayoutHosts_.begin(); it != customLayoutHosts_.end();) {
    auto* host = find(*it);
    if (host == nullptr || !host->customLayout || host->yogaNode == nullptr) {
      it = customLayoutHosts_.erase(it);
      continue;
    }
    ++it;
    bool dirty = host->childrenDirty;
    for (const Tag childTag : host->children) {
      const auto* child = find(childTag);
      if (child != nullptr && child->yogaNode != nullptr && YGNodeIsDirty(child->yogaNode)) {
        dirty = true;
        break;
      }
    }
    if (dirty && YGNodeHasMeasureFunc(host->yogaNode)) {
      YGNodeMarkDirty(host->yogaNode);
    }
  }
}

void LoomRenderer::layoutCustomContent() {
  if (customLayoutHosts_.empty()) {
    return;
  }
  for (const Tag hostTag : customLayoutHosts_) {
    auto* host = find(hostTag);
    if (host == nullptr || host->yogaNode == nullptr || host->displayNone || !YGNodeHasMeasureFunc(host->yogaNode)) {
      continue;
    }
    const float width = YGNodeLayoutGetWidth(host->yogaNode);
    const float height = YGNodeLayoutGetHeight(host->yogaNode);
    runCustomLayout(*host, loom::Constraints{width, width, height, height});
  }
}

} // namespace facebook::react
#endif // LOOM_RENDERER
