/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "../worker/LoomWorker.h"
#include "LoomRenderer.h"
#include "LoomRendererInternals.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <glog/logging.h>
#include <yoga/node/Node.h>

#if LOOM_RENDERER
namespace facebook::react {

void LoomRenderer::syncYogaNode(Node& node) {
  if (node.virtualNode) {
    return;
  }
  if (node.yogaNode == nullptr) {
    node.yogaNode = YGNodeNewWithConfig(yogaConfig_);
    YGNodeSetContext(node.yogaNode, &node);
    node.styleDirty = true;
  }
  const auto previousDisplay = YGNodeStyleGetDisplay(node.yogaNode);
  syncCompatNode(node);
  if (const auto compatYoga =
          node.compatNode() != nullptr ? node.compatNode()->yogaNode() : nullptr;
      compatYoga != nullptr) {
    // The component's own ShadowNode resolved this style: React Native's own
    // props parsing plus whatever its descriptor's `adopt` changed (safe-area
    // insets as padding, for instance). Yoga only re-lays the node out when
    // the copy actually differs.
    YGNodeCopyStyle(node.yogaNode, compatYoga);
    // Offscreen visibility is separate from the component's props.
    if (node.offscreenHidden) {
      YGNodeStyleSetDisplay(node.yogaNode, YGDisplayNone);
    }
    node.styleDirty = false;
    // Fabric dirties a measurable node's Yoga node when a new revision (props,
    // state, or `adopt` calling `dirtyLayout`) invalidates its measurement,
    // so Yoga asks `measureContent` again; a style copy alone keeps Yoga's
    // cached measurement. The component's Yoga node is never laid out, so its
    // dirty flag is only that signal: forward it, then consume it.
    if (YGNodeIsDirty(compatYoga)) {
      if (YGNodeHasMeasureFunc(node.yogaNode)) {
        YGNodeMarkDirty(node.yogaNode);
      }
      const_cast<yoga::Node*>(static_cast<const yoga::Node*>(compatYoga))
          ->setDirty(false);
    }
  } else if (node.styleDirty) {
    if (shapeValid(node) && !node.hostOwned && std::exchange(node.shape->used, true)) {
      // [LoomPerf item 2] Copy the style of a configured template instead of
      // setting it key by key. The template is built once per shape by the
      // same `applyYogaProps`, so the result is identical.
      const auto& shape = *node.shape;
      if (shape.yogaTemplate == nullptr) {
        shape.yogaTemplate = YGNodeNewWithConfig(yogaConfig_);
        const auto live = node.yogaNode;
        node.yogaNode = shape.yogaTemplate;
        applyYogaProps(node);
        node.yogaNode = live;
      }
      YGNodeCopyStyle(node.yogaNode, shape.yogaTemplate);
      // `display` is the node's own: an offscreen boundary (a hidden Activity)
      // hides one node of a shape, not the shape, so the template's value is
      // whichever node built it.
      YGNodeStyleSetDisplay(node.yogaNode, yogaDisplay(node));
      node.styleDirty = false;
    } else {
      applyYogaProps(node);
    }
  }
  if (const auto display = YGNodeStyleGetDisplay(node.yogaNode);
      (display == YGDisplayContents) != (previousDisplay == YGDisplayContents)) {
    // Yoga counts an owner's `display: contents` children as they are inserted and removed: a node that turns into
    // one, or back, is taken out as it was and inserted again as it is.
    if (const auto owner = YGNodeGetOwner(node.yogaNode); owner != nullptr) {
      const auto count = YGNodeGetChildCount(owner);
      size_t index = 0;
      while (index < count && YGNodeGetChild(owner, index) != node.yogaNode) {
        ++index;
      }
      if (index < count) {
        YGNodeStyleSetDisplay(node.yogaNode, previousDisplay);
        YGNodeRemoveChild(owner, node.yogaNode);
        YGNodeStyleSetDisplay(node.yogaNode, display);
        YGNodeInsertChild(owner, node.yogaNode, index);
      }
    }
  }
  // Unset direction inherits the owner direction supplied to calculateLayout;
  // an explicit React direction is the only per-node override.
  YGNodeStyleSetDirection(node.yogaNode, node.direction);
  // A paragraph measures its own content, and so does a compat leaf whose
  // ShadowNode is measurable (Switch, ProgressBar, a host of hosted content);
  // nothing else has a measure function.
  const auto measure = node.textRoot ? &LoomRenderer::measureText
      : node.customLayout ? &LoomRenderer::measureCustomLayout
      : (node.compatNode() != nullptr &&
         (node.children.empty() || node.roleCompatLeaf) &&
         node.compatNode()->measurable())
      ? &LoomRenderer::measureCompat
      : nullptr;
  if (measure != nullptr && YGNodeGetChildCount(node.yogaNode) != 0) {
    // Yoga allows no children under a measured node; `syncYogaChildren` keeps them off from now on.
    YGNodeRemoveAllChildren(node.yogaNode);
  }
  YGNodeSetMeasureFunc(node.yogaNode, measure);
  YGNodeSetBaselineFunc(node.yogaNode, node.textRoot ? &LoomRenderer::textBaseline : nullptr);
}

bool LoomRenderer::syncCompatNode(Node& node) {
  if (!node.compatChecked) {
    node.compatChecked = true;
    const auto* descriptor = compat_ != nullptr && !node.hostOwned
        ? compat_->descriptorFor(node.componentName)
        : nullptr;
    if (descriptor != nullptr) {
      node.ensureCold().compatDescriptor = descriptor;
    } else if (node.cold != nullptr) {
      node.cold->compatDescriptor = nullptr;
    }
  }
  if (node.compatDescriptor() == nullptr) {
    return false;
  }
  bool rebuilt = false;
  auto& cold = *node.cold;
  try {
    // Props the descriptor parsed from the JSI value on the JS thread, when
    // the binding provided them for this props revision; otherwise the merged
    // folly props are parsed here.
    auto parsed = currentCompatProps(node);
    if (cold.compat == nullptr) {
      cold.compat = parsed != nullptr
          ? std::make_unique<LoomCompatNode>(
                compat_,
                *cold.compatDescriptor,
                node.tag,
                surfaceId_,
                node.instanceHandle,
                std::move(parsed))
          : std::make_unique<LoomCompatNode>(
                compat_,
                *cold.compatDescriptor,
                node.tag,
                surfaceId_,
                node.instanceHandle,
                // The compatibility boundary: a Fabric descriptor parses `RawProps`.
                node.props.toDynamic());
      cold.compat->propsGeneration = node.propsGeneration;
      rebuilt = true;
    } else if (cold.compat->propsGeneration != node.propsGeneration) {
      if (parsed != nullptr) {
        cold.compat->updateProps(std::move(parsed));
      } else {
        cold.compat->updateProps(node.props.toDynamic());
      }
      cold.compat->propsGeneration = node.propsGeneration;
      rebuilt = true;
    }
  } catch (const std::exception& error) {
    // A descriptor that cannot take these props leaves the node on Loom's
    // generic path rather than failing the surface.
    LOG(ERROR) << "Loom compat: " << node.componentName << " tag " << node.tag
               << ": " << error.what();
    node.resetCompat();
    return true;
  }
  if (cold.compat->stateDirty && cold.compat->state() != nullptr) {
    node.needsState = true;
    stateUpdates_.push_back(node.tag);
  }
  return rebuilt;
}

YGSize LoomRenderer::measureCompat(
    YGNodeConstRef yogaNode,
    float width,
    YGMeasureMode widthMode,
    float height,
    YGMeasureMode heightMode) {
  const auto* node = static_cast<const Node*>(YGNodeGetContext(yogaNode));
  if (node == nullptr || node->compatNode() == nullptr) {
    return YGSize{0, 0};
  }
  // The constraint mapping of YogaLayoutableShadowNode's measure connector.
  constexpr auto kInfinity = std::numeric_limits<Float>::infinity();
  LayoutConstraints constraints;
  constraints.minimumSize = Size{0, 0};
  constraints.maximumSize = Size{kInfinity, kInfinity};
  if (widthMode == YGMeasureModeExactly) {
    constraints.minimumSize.width = width;
    constraints.maximumSize.width = width;
  } else if (widthMode == YGMeasureModeAtMost) {
    constraints.maximumSize.width = width;
  }
  if (heightMode == YGMeasureModeExactly) {
    constraints.minimumSize.height = height;
    constraints.maximumSize.height = height;
  } else if (heightMode == YGMeasureModeAtMost) {
    constraints.maximumSize.height = height;
  }
  LayoutContext context;
  context.pointScaleFactor =
      rendererOf(yogaNode) != nullptr ? rendererOf(yogaNode)->pointScaleFactor_
                                      : 1.0f;
  Size size;
  LoomWorker::library([&] { size = node->compatNode()->measure(context, constraints); });
  return YGSize{static_cast<float>(size.width), static_cast<float>(size.height)};
}

void LoomRenderer::resetDetachedYogaNode(yoga::Node* detached) {
  detached->setLayout({});
  const auto dirtied = detached->getDirtiedFunc();
  detached->setDirtiedFunc(nullptr);
  detached->setDirty(true);
  detached->setDirtiedFunc(dirtied);
}

void LoomRenderer::resetDepartedYogaChildren() {
  for (const Tag tag : departedYogaChildren_) {
    const auto* node = find(tag);
    if (node != nullptr && node->yogaNode != nullptr && YGNodeGetOwner(node->yogaNode) == nullptr) {
      resetDetachedYogaNode(static_cast<yoga::Node*>(node->yogaNode));
    }
  }
  departedYogaChildren_.clear();
}

void LoomRenderer::syncYogaChildren(Node& node) {
  if (node.textRoot || node.roleCompatLeaf || node.customLayout) {
    // A paragraph measures its own content (its inline views are laid out on their own, see
    // `layoutAttachments`), and so does a LeafYogaNode component (`syncHostedContent`): Yoga
    // does not own their children.
    if (YGNodeGetChildCount(node.yogaNode) != 0) {
      YGNodeRemoveAllChildren(node.yogaNode);
    }
    return;
  }
  // Yoga's own child list is the record of what is attached: compare the
  // live, Yoga-backed children against it in place, and rebuild it only when
  // they differ. A steady-state commit finds it correct and allocates nothing.
  bool matches = true;
  const auto attached = YGNodeGetChildCount(node.yogaNode);
  size_t expected = 0;
  for (const Tag childTag : node.children) {
    const auto* child = find(childTag);
    if (child == nullptr || child->virtualNode || child->yogaNode == nullptr) {
      continue;
    }
    if (expected == attached ||
        YGNodeGetChild(node.yogaNode, expected) != child->yogaNode) {
      matches = false;
      break;
    }
    ++expected;
  }
  if (matches && expected == attached) {
    return;
  }
  // The children that stay keep their layout caches, as in a cloned Fabric shadow tree: only the ones that leave lose
  // theirs. A child is "listed" when it carries this pass's stamp, so telling who left is linear in the two lists.
  const uint32_t stamp = ++yogaSyncEpoch_;
  thread_local std::vector<yoga::Node*> children;
  children.clear();
  for (const Tag childTag : node.children) {
    auto* child = find(childTag);
    if (child == nullptr || child->virtualNode || child->yogaNode == nullptr) {
      continue;
    }
    child->yogaSyncStamp = stamp;
    children.push_back(static_cast<yoga::Node*>(child->yogaNode));
  }
  auto* owner = static_cast<yoga::Node*>(node.yogaNode);
  // As in Fabric, a node stays clean when its children changed only in identity: the same number of them, none of them
  // dirty, and each with the style the child in its place had.
  const std::vector<yoga::Node*>& oldChildren = owner->getChildren();
  bool clean = !owner->isDirty() && oldChildren.size() == children.size();
  if (clean && owner->style().display() != yoga::Display::None) {
    for (size_t i = 0; i < children.size(); ++i) {
      if (children[i]->isDirty() || !(children[i]->style() == oldChildren[i]->style())) {
        clean = false;
        break;
      }
    }
  }
  for (yoga::Node* old : oldChildren) {
    const auto* oldNode = static_cast<const Node*>(old->getContext());
    // A node another parent already adopted is that parent's now: its owner and layout are not ours to clear.
    if ((oldNode != nullptr && oldNode->yogaSyncStamp == stamp) || old->getOwner() != owner) {
      continue;
    }
    old->setOwner(nullptr);
    if (oldNode != nullptr) {
      // Another parent may adopt it later in this commit (a move): it keeps its layout caches then.
      departedYogaChildren_.push_back(oldNode->tag);
    } else {
      resetDetachedYogaNode(old);
    }
  }
  owner->setChildren(children);
  for (yoga::Node* child : children) {
    child->setOwner(owner);
  }
  if (!clean) {
    owner->markDirtyAndPropagate();
  }
}

void LoomRenderer::calculateAttachmentLayout(
    Node& attachment,
    const Size& minimumSize,
    const Size& maximumSize) const {
  if (attachment.yogaNode == nullptr) {
    return;
  }
  // `Float` is float on Android and double on iOS; keep the whole calculation in it and convert once.
  const auto bounded = [](Float value) { return std::isfinite(value); };
  const auto minimumWidth = bounded(minimumSize.width)
      ? std::max(static_cast<Float>(0), minimumSize.width)
      : static_cast<Float>(0);
  const auto minimumHeight = bounded(minimumSize.height)
      ? std::max(static_cast<Float>(0), minimumSize.height)
      : static_cast<Float>(0);
  const auto maximumWidth = bounded(maximumSize.width)
      ? std::max(minimumWidth, maximumSize.width)
      : static_cast<Float>(YGUndefined);
  const auto maximumHeight = bounded(maximumSize.height)
      ? std::max(minimumHeight, maximumSize.height)
      : static_cast<Float>(YGUndefined);
  // Yoga infers a root's sizing mode from its style, so the constraint has to be written there; the maximum is
  // also the owner size, which is what makes percent styles resolve. Fabric does exactly this on the attachment's
  // clone (`YogaLayoutableShadowNode::layoutTree`).
  YGNodeStyleSetMinWidth(attachment.yogaNode, static_cast<float>(minimumWidth));
  YGNodeStyleSetMinHeight(attachment.yogaNode, static_cast<float>(minimumHeight));
  YGNodeStyleSetMaxWidth(attachment.yogaNode, static_cast<float>(maximumWidth));
  YGNodeStyleSetMaxHeight(attachment.yogaNode, static_cast<float>(maximumHeight));
  YGNodeCalculateLayout(
      attachment.yogaNode,
      maximumWidth,
      maximumHeight,
      isRTL_ ? YGDirectionRTL : YGDirectionLTR);
}

void LoomRenderer::measureDirtyAttachmentParagraphs() {
  if (attachmentParagraphs_.empty()) {
    return;
  }
  for (const Tag paragraphTag : attachmentParagraphs_) {
    auto* paragraph = find(paragraphTag);
    if (paragraph == nullptr || paragraph->yogaNode == nullptr ||
        !paragraph->text) {
      continue;
    }
    const auto& text = *paragraph->text;
    if (!text.attachments) {
      continue;
    }
    for (const Tag attachmentTag : text.attachments->tags) {
      const auto* attachment = find(attachmentTag);
      if (attachment != nullptr && attachment->yogaNode != nullptr &&
          YGNodeIsDirty(attachment->yogaNode)) {
        // A child of the inline view changed size: the placeholder, and so the paragraph, is now stale.
        paragraph->textDirty = true;
        YGNodeMarkDirty(paragraph->yogaNode);
        break;
      }
    }
  }
}

void LoomRenderer::layoutAttachments() {
  if (attachmentParagraphs_.empty()) {
    return;
  }
  const float scale = pointScaleFactor_ > 0 ? pointScaleFactor_ : 1.0f;
  for (const Tag paragraphTag : attachmentParagraphs_) {
    auto* paragraph = find(paragraphTag);
    if (paragraph == nullptr || !paragraph->text || paragraph->yogaNode == nullptr) {
      continue;
    }
    if (paragraph->text->attachments) {
      // Fabric measures the paragraph again at its final content size when it lays it out; Yoga does not measure a
      // paragraph whose size is fixed at all, and a measurement taken for other constraints places the inline views
      // elsewhere.
      const auto edge = [&](YGEdge yogaEdge) {
        return YGNodeLayoutGetBorder(paragraph->yogaNode, yogaEdge) +
            YGNodeLayoutGetPadding(paragraph->yogaNode, yogaEdge);
      };
      const auto size = Size{
          std::max(0.0f, YGNodeLayoutGetWidth(paragraph->yogaNode) - edge(YGEdgeLeft) - edge(YGEdgeRight)),
          std::max(0.0f, YGNodeLayoutGetHeight(paragraph->yogaNode) - edge(YGEdgeTop) - edge(YGEdgeBottom))};
      // The same content size, content and measurement as the last pass: the measurement below would repeat it.
      auto& laidOut = *paragraph->text->attachments;
      const auto generation = paragraph->text->measurementContentGeneration;
      if (laidOut.laidOutStamp != laidOut.measureStamp || laidOut.laidOutGeneration != generation ||
          !(laidOut.laidOutSize == size)) {
        measureAttachments(*paragraph, size);
        measureTextNode(*paragraph, size, size);
        laidOut.laidOutStamp = laidOut.measureStamp;
        laidOut.laidOutGeneration = paragraph->text->measurementContentGeneration;
        laidOut.laidOutSize = size;
      }
    }
    const auto& text = *paragraph->text;
    const auto frames = text.latestAttachments();
    if (frames == nullptr || !text.attachments) {
      continue;
    }
    for (size_t index = 0;
         index < text.attachments->tags.size() && index < frames->size();
         ++index) {
      auto* attachment = find(text.attachments->tags[index]);
      if (attachment == nullptr || attachment->yogaNode == nullptr) {
        continue;
      }
      const auto& frame = (*frames)[index];
      attachment->attachmentClipped = frame.clipped;
      if (frame.clipped) {
        continue;
      }
      // Fixed constraints: the subtree is laid out at exactly its placeholder's size, as Fabric does at layout
      // time. Its position is applied when the frame is emitted, not here.
      const auto size = Size{
          std::ceil(std::max(0.0f, frame.width) * scale) / scale,
          std::ceil(std::max(0.0f, frame.height) * scale) / scale};
      calculateAttachmentLayout(*attachment, size, size);
    }
  }
}

std::shared_ptr<const ShadowNode> LoomRenderer::hostedShadowOf(Node& child) {
  auto& cold = child.ensureCold();
  try {
    if (cold.hostedShadow == nullptr) {
      const auto* descriptor = compat_->childDescriptorFor(child.componentName);
      if (descriptor == nullptr) {
        return nullptr;
      }
      cold.hostedShadow = std::make_unique<LoomCompatNode>(
          compat_, *descriptor, child.tag, surfaceId_, child.instanceHandle, child.props.toDynamic());
      cold.hostedShadow->propsGeneration = child.propsGeneration;
    } else if (cold.hostedShadow->propsGeneration != child.propsGeneration) {
      cold.hostedShadow->updateProps(child.props.toDynamic());
      cold.hostedShadow->propsGeneration = child.propsGeneration;
    }
  } catch (const std::exception& error) {
    LOG(ERROR) << "Loom compat: " << child.componentName << " tag " << child.tag << ": " << error.what();
    cold.hostedShadow = nullptr;
    return nullptr;
  }
  return cold.hostedShadow->shadowNodePtr();
}

void LoomRenderer::syncHostedContent() {
  if (compatLeafHosts_.empty()) {
    return;
  }
  const auto points = [](const Node& child, LoomPropKey key) {
    // A component reads only point lengths from its child's style (as Fabric's yoga style holds them).
    return static_cast<Float>(
        loom::numberProp(child.props, key).value_or(std::numeric_limits<float>::quiet_NaN()));
  };
  const LoomCompatNode::HostedLayout layout = [this](Tag tag, const LayoutConstraints& constraints) {
    return layoutHostedChild(tag, constraints);
  };
  for (auto it = compatLeafHosts_.begin(); it != compatLeafHosts_.end();) {
    auto* host = find(*it);
    if (host == nullptr || !host->roleCompatLeaf || host->yogaNode == nullptr ||
        host->cold == nullptr || host->cold->compat == nullptr) {
      it = compatLeafHosts_.erase(it);
      continue;
    }
    ++it;
    hostedChildrenScratch_.clear();
    bool subtreeDirty = false;
    for (const Tag childTag : host->children) {
      auto* child = find(childTag);
      if (child == nullptr || child->virtualNode || child->yogaNode == nullptr) {
        continue;
      }
      std::shared_ptr<const ShadowNode> content;
      if (child->children.empty()) {
        if (child->compatNode() != nullptr) {
          content = child->compatNode()->shadowNodePtr();
        } else {
          content = hostedShadowOf(*child);
        }
      }
      hostedChildrenScratch_.push_back(LoomCompatNode::HostedChild{
          childTag,
          points(*child, LoomKey::MinWidth),
          points(*child, LoomKey::MaxWidth),
          points(*child, LoomKey::MinHeight),
          points(*child, LoomKey::MaxHeight),
          std::move(content)});
      subtreeDirty = subtreeDirty || YGNodeIsDirty(child->yogaNode);
    }
    const bool changed = host->cold->compat->setHostedChildren(hostedChildrenScratch_, layout);
    if ((changed || subtreeDirty) && YGNodeHasMeasureFunc(host->yogaNode)) {
      YGNodeMarkDirty(host->yogaNode);
    }
  }
}

void LoomRenderer::layoutHostedContent() {
  if (compatLeafHosts_.empty()) {
    return;
  }
  LayoutContext context;
  context.pointScaleFactor = pointScaleFactor_ > 0 ? pointScaleFactor_ : 1.0f;
  for (const Tag hostTag : compatLeafHosts_) {
    const auto* host = find(hostTag);
    if (host == nullptr || host->yogaNode == nullptr || host->displayNone ||
        host->compatNode() == nullptr || !host->compatNode()->hostsChildren() ||
        !YGNodeHasMeasureFunc(host->yogaNode)) {
      continue;
    }
    const Size size{
        YGNodeLayoutGetWidth(host->yogaNode), YGNodeLayoutGetHeight(host->yogaNode)};
    LayoutConstraints constraints;
    constraints.minimumSize = size;
    constraints.maximumSize = size;
    LoomWorker::library([&] {
      host->compatNode()->measure(context, constraints);
      host->compatNode()->layout(context, size);
    });
    // A leaf child is hosted as its own ShadowNode, not a stand-in whose layout calls `layoutHostedChild`: its
    // view is sized here, within the host.
    LayoutConstraints childConstraints;
    childConstraints.maximumSize = size;
    for (const Tag childTag : host->children) {
      if (auto* child = find(childTag); child != nullptr && !child->virtualNode && child->yogaNode != nullptr &&
          child->children.empty() &&
          (child->compatNode() != nullptr || (child->cold != nullptr && child->cold->hostedShadow != nullptr))) {
        layoutHostedChild(childTag, childConstraints);
      }
    }
  }
}

Size LoomRenderer::layoutHostedChild(Tag tag, const LayoutConstraints& constraints) {
  auto* child = find(tag);
  if (child == nullptr || child->yogaNode == nullptr) {
    return {};
  }
  calculateAttachmentLayout(*child, constraints.minimumSize, constraints.maximumSize);
  return Size{YGNodeLayoutGetWidth(child->yogaNode), YGNodeLayoutGetHeight(child->yogaNode)};
}

void LoomRenderer::layoutTree() {
  resetDepartedYogaChildren();
  auto* root = find(rootTag_);
  if (root == nullptr || root->yogaNode == nullptr) {
    return;
  }

  // Yoga infers the root's sizing mode from the root's own style, so the
  // surface constraints are expressed exactly the way the shadow-tree path
  // expresses them: as min/max dimensions on the root, with the maximum also
  // passed as the owner size so percent styles resolve against it.
  if (minWidth_ != laidOutMinWidth_ || maxWidth_ != laidOutMaxWidth_) {
    YGNodeStyleSetMinWidth(root->yogaNode, minWidth_);
    YGNodeStyleSetMaxWidth(
        root->yogaNode, maxWidth_ > 0 ? maxWidth_ : YGUndefined);
    laidOutMinWidth_ = minWidth_;
    laidOutMaxWidth_ = maxWidth_;
  }
  if (minHeight_ != laidOutMinHeight_ || maxHeight_ != laidOutMaxHeight_) {
    YGNodeStyleSetMinHeight(root->yogaNode, minHeight_);
    YGNodeStyleSetMaxHeight(
        root->yogaNode, maxHeight_ > 0 ? maxHeight_ : YGUndefined);
    laidOutMinHeight_ = minHeight_;
    laidOutMaxHeight_ = maxHeight_;
  }

  measureDirtyAttachmentParagraphs();
  syncHostedContent();
  syncCustomLayouts();
  YGNodeCalculateLayout(
      root->yogaNode,
      maxWidth_ > 0 ? maxWidth_ : YGUndefined,
      maxHeight_ > 0 ? maxHeight_ : YGUndefined,
      isRTL_ ? YGDirectionRTL : YGDirectionLTR);
  // The inline views' own subtrees now that the text layout answered where their placeholders go. The estimating
  // pass of `speculateTextMeasurements` has no real frames to apply.
  if (speculativeTextRequests_ == nullptr) {
    layoutAttachments();
    layoutHostedContent();
    layoutCustomContent();
  }
#if LOOM_PROFILE
  if (LoomWorkerProfile::enabled()) {
    // TEMPORARY DIAGNOSTIC: is the root actually bounded to the viewport?
    loomLog(
        LoomLogLevel::Profile,
        "LoomRootSize",
        "surface=%d rootW=%.1f rootH=%.1f",
        static_cast<int>(surfaceId_),
        YGNodeLayoutGetWidth(root->yogaNode),
        YGNodeLayoutGetHeight(root->yogaNode));
  }
#endif
}

} // namespace facebook::react
#endif // LOOM_RENDERER
