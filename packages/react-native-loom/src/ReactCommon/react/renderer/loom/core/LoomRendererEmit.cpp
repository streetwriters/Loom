/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// LoomRenderer: emitting mount operations (create, update, insert, remove, layout,
// delete) and layout events.

#include "LoomRendererShared.h"

#include <atomic>
#include <cmath>
#include <limits>

#include <react/renderer/components/view/conversions.h>

#if LOOM_RENDERER
namespace facebook::react {

namespace {
std::atomic<int> gUnmountsHiddenOverride{-1};
}

void LoomRenderer::overrideUnmountsHiddenForTesting(int value) {
  gUnmountsHiddenOverride.store(value);
}

bool LoomRenderer::unmountsHidden() {
  if (const int forced = gUnmountsHiddenOverride.load(); forced >= 0) {
    return forced != 0;
  }
#ifdef ANDROID
  static const bool flag = ReactNativeFeatureFlags::useTraitHiddenOnAndroid();
  return flag;
#else
  return true;
#endif
}

bool LoomRenderer::defersHidden() const {
  return unmountsHidden() || LoomSettings::enabled(LoomSettingId::DeferHiddenViews);
}

bool LoomRenderer::hidesItsSubtree(const Node& node) const {
  return LoomSettings::enabled(LoomSettingId::DeferHiddenViews) ? node.displayNone : node.styleDisplayNone;
}

bool LoomRenderer::hiddenForCreate(const Node& node) const {
  if (!anyStyleHidden_ && !LoomSettings::enabled(LoomSettingId::DeferHiddenViews)) {
    return false;
  }
  // The ancestors' answers are shared by the whole pass: each node is resolved once, from its parent's answer.
  if ((node.hiddenMemo >> 1) == hiddenMemoEpoch_) {
    return (node.hiddenMemo & 1u) != 0;
  }
  bool hidden = hidesItsSubtree(node);
  if (!hidden && !node.hostOwned && node.parent != 0) {
    if (const auto* parent = find(node.parent)) {
      hidden = hiddenForCreate(*parent);
    }
  }
  node.hiddenMemo = (hiddenMemoEpoch_ << 1) | (hidden ? 1u : 0u);
  return hidden;
}

bool LoomRenderer::layoutHiddenByAncestor(const Node& node) const {
  if (node.layoutVisitStamp == commitStamp_) {
    return false;
  }
  for (const auto* ancestor = find(node.parent); ancestor != nullptr; ancestor = find(ancestor->parent)) {
    if (ancestor->displayNone) {
      return true;
    }
  }
  return false;
}

Tag LoomRenderer::nearestHider(const Node& node) const {
  for (const Node* current = &node; current != nullptr;
       current = current->parent == 0 ? nullptr : find(current->parent)) {
    if (hidesItsSubtree(*current)) {
      return current->tag;
    }
    if (current->hostOwned) {
      break;
    }
  }
  return 0;
}

void LoomRenderer::unmountHiddenSubtree(Node& root) {
  std::vector<Node*> order;
  std::vector<Node*> stack{&root};
  while (!stack.empty()) {
    auto* node = stack.back();
    stack.pop_back();
    if (node->hostOwned || (node->hostDeferred && node != &root)) {
      continue;
    }
    order.push_back(node);
    for (const Tag childTag : node->children) {
      if (auto* child = find(childTag); child != nullptr) {
        stack.push_back(child);
      }
    }
  }
  // Children before parents, as every other delete.
  for (size_t index = order.size(); index-- > 0;) {
    auto* node = order[index];
    if (node->hostCreated) {
      retireHostView(*node, /*markHost*/ true);
      node->hostCreated = false;
      node->hasMountedLayout = false;
      node->hasMountedInsets = false;
      node->childrenDirty = true;
    }
    if (!node->hostDeferred) {
      node->hostDeferred = true;
      const Tag hider = nearestHider(*node);
      node->deferredUnder = hider;
      deferredByHider_[hider].push_back(node->tag);
    }
  }
  if (auto* parent = find(root.parent); parent != nullptr) {
    parent->childrenDirty = true;
    markNeedsPrepare(*parent);
  }
}

void LoomRenderer::revealDeferred(Node& node) {
  if (!defersHidden()) {
    return;
  }
  // Every never-created node under it (or the node itself) is prepared again: an unchanged
  // subtree is otherwise skipped by `prepare`, and only prepared nodes are created. Their host
  // parents re-derive their mounted lists to insert them. Deferred nodes can be anywhere below:
  // under flattened wrappers and under views that were created before the node was hidden.
  const auto entry = deferredByHider_.find(node.tag);
  if (entry == deferredByHider_.end()) {
    return;
  }
  auto revealed = std::move(entry->second);
  deferredByHider_.erase(entry);
  bool any = false;
  for (const Tag tag : revealed) {
    auto* deferred = find(tag);
    // Gone, created, or registered under another node since (an older entry).
    if (deferred == nullptr || !deferred->hostDeferred ||
        deferred->deferredUnder != node.tag) {
      continue;
    }
    deferred->deferredUnder = 0;
    // Still hidden by another node above this one (or below it, hidden since): it waits
    // for that one instead. One hidden in this same commit but not updated yet is prepared
    // here and registered again by the commit, which sees it hidden.
    if (const Tag hider = nearestHider(*deferred); hider != 0) {
      deferredByHider_[hider].push_back(tag);
      deferred->deferredUnder = hider;
      continue;
    }
    any = true;
    markNeedsPrepare(*deferred);
    deferred->childrenDirty = true;
    if (auto* parent = find(deferred->parent); parent != nullptr) {
      parent->childrenDirty = true;
    }
  }
  if (any) {
    markNeedsPrepare(node);
    node.childrenDirty = true;
    if (auto* parent = find(node.parent); parent != nullptr) {
      parent->childrenDirty = true;
      markNeedsPrepare(*parent);
    }
  }
}

void LoomRenderer::emitCreate(Node& node) {
  if (node.hostOwned) {
    // The surface root view belongs to the host; this renderer only ever adds
    // children to it.
    return;
  }
  // Virtual text still gets a create so React-facing tag bookkeeping remains
  // available. Raw text leaves are stored separately and never reach here.
  // View-less tags are not inserted, which keeps text spans out of the native
  // view hierarchy.
  if (!propsDeltas_.empty()) {
    propsDeltas_.erase(node.tag);
  }
  if (node.hostDeferred) {
    // `deferHiddenViews`: a view deferred while hidden is created now that it is shown, by the
    // commit loop or ahead of it (`emitEarlyCreates`). Either way its host parent has to insert
    // it, and it has to stop counting as deferred.
    node.hostDeferred = false;
    node.deferredUnder = 0;
    node.childrenDirty = true;
    if (auto* parentNode = find(node.parent); parentNode != nullptr) {
      parentNode->childrenDirty = true;
    }
    if (node.needsState) {
      stateUpdates_.push_back(node.tag);
    }
  }
  if (node.cold != nullptr) {
    node.cold->resetKeys.clear(); // the create carries every prop
  }
  if (node.layoutOnlyNode) {
    // Flattened: it has no view, accessibility, events or commands, so the host never hears of it. Its first create is
    // the one it gets if a prop later makes it form a view.
    node.replacesHostTagThisCommit = false;
    node.propsDirty = false;
    return;
  }
  pendingOperations_.append(DirectCreateOperation{
      node.tag,
      !node.virtualNode,
      node.componentName,
      node.props,
      currentCompatProps(node),
      node.compatNode() != nullptr ? node.compatNode()->state() : nullptr});
  node.hostCreated = true;
  node.hostLayoutable = !node.virtualNode;
  // A flattened node records its frame without sending it; the view it forms now has none yet.
  node.hasMountedLayout = false;
  node.hasMountedInsets = false;
  node.createdThisCommit = true;
  node.replacesHostTagThisCommit = false;
  node.propsDirty = false;
}

void LoomRenderer::emitUpdateProps(Node& node) {
  // A virtual or layout-only node has no native view to update (its create carried the props).
  if (node.hostOwned || node.layoutOnlyNode || node.virtualNode || !node.propsDirty) {
    return;
  }
  if (!node.roleFlagsValid) {
    refreshRoleFlags(node);
  }
  const auto delta = propsDeltas_.find(node.tag);
  if (node.roleSendsPropDiffs && delta != propsDeltas_.end() &&
      !delta->second.empty()) {
    pendingOperations_.append(DirectUpdatePropsOperation{
        node.tag, std::move(delta->second), currentCompatProps(node)});
    propsDeltas_.erase(delta);
    node.propsDirty = false;
    return;
  }
  if (delta != propsDeltas_.end()) {
    propsDeltas_.erase(delta);
  }
  if (node.cold != nullptr && !node.cold->resetKeys.empty()) {
    LoomProps withResets = node.props;
    for (const auto key : node.cold->resetKeys) {
      if (withResets.get(key) == nullptr) {
        withResets.set(key, LoomValue());
      }
    }
    node.cold->resetKeys.clear();
    pendingOperations_.append(DirectUpdatePropsOperation{node.tag, std::move(withResets), currentCompatProps(node)});
  } else {
    pendingOperations_.append(DirectUpdatePropsOperation{node.tag, node.props, currentCompatProps(node)});
  }
  node.propsDirty = false;
}

std::shared_ptr<const Props> LoomRenderer::currentCompatProps(const Node& node) {
  return node.cold != nullptr && node.cold->compatProps != nullptr &&
          node.cold->compatPropsGeneration == node.propsGeneration
      ? node.cold->compatProps
      : nullptr;
}

void LoomRenderer::setCompatProps(Tag tag, std::shared_ptr<const Props> props) {
  auto* node = find(tag);
  if (node == nullptr) {
    return;
  }
  if (props == nullptr && node->cold == nullptr) {
    return;
  }
  auto& cold = node->ensureCold();
  cold.compatProps = std::move(props);
  cold.compatPropsGeneration = node->propsGeneration;
}

void LoomRenderer::emitRemovals(
    Node& node,
    std::pair<size_t, size_t> ends,
    const EdgeSet& stationaryChildren) {
  auto& mounted = node.mountedChildren;
  for (size_t index = mounted.size() - ends.second; index-- > ends.first;) {
    if (stationaryChildren.count(childPairKey(node.tag, mounted[index])) != 0) {
      continue;
    }
    pendingOperations_.append(
        DirectRemoveOperation{node.tag, mounted[index], index});
  }
}

void LoomRenderer::emitInsertions(
    Node& node,
    const Tag* next,
    size_t nextCount,
    std::pair<size_t, size_t> ends,
    const EdgeSet& stationaryChildren) {
  const bool carryLayout =
      LoomPlatformTraits::current().insertsCarryInitialLayout;
  for (size_t index = ends.first; index < nextCount - ends.second; ++index) {
    if (stationaryChildren.count(childPairKey(node.tag, next[index])) != 0) {
      continue;
    }
    // Only inserted children: a stationary one was already in this list.
    if (auto* child = find(next[index]); child != nullptr) {
      child->mountedInTag = node.tag;
      if (carryLayout && child->createdThisCommit) {
        initialInsertIndexes_[next[index]] =
            pendingOperations_.operations.size();
      }
    }
    pendingOperations_.append(
        DirectInsertOperation{node.tag, next[index], index});
  }
  if (nextCount == 0) {
    node.mountedChildren.clear();
  } else {
    node.mountedChildren.assign(next, next + nextCount);
  }
}

Rect LoomRenderer::contentsBoxFrame(const Node& node) const {
  // Yoga zeroes a `display: contents` node and lays its children out in its parent's space, so
  // their frames are already where Fabric's RNGestureHandlerDetectorShadowNode::layout reads them.
  float minX = std::numeric_limits<float>::infinity();
  float minY = std::numeric_limits<float>::infinity();
  float maxX = -std::numeric_limits<float>::infinity();
  float maxY = -std::numeric_limits<float>::infinity();
  for (const Tag childTag : node.children) {
    const auto* child = find(childTag);
    if (child == nullptr || child->yogaNode == nullptr || child->displayNone) {
      continue;
    }
    const auto x = YGNodeLayoutGetLeft(child->yogaNode);
    const auto y = YGNodeLayoutGetTop(child->yogaNode);
    minX = std::min(minX, x);
    minY = std::min(minY, y);
    maxX = std::max(maxX, x + YGNodeLayoutGetWidth(child->yogaNode));
    maxY = std::max(maxY, y + YGNodeLayoutGetHeight(child->yogaNode));
  }
  const float ownX = node.yogaNode != nullptr ? YGNodeLayoutGetLeft(node.yogaNode) : 0.0f;
  const float ownY = node.yogaNode != nullptr ? YGNodeLayoutGetTop(node.yogaNode) : 0.0f;
  if (!(minX <= maxX) || !(minY <= maxY)) {
    return Rect{{ownX, ownY}, {0, 0}};
  }
  return Rect{{ownX + minX, ownY + minY}, {maxX - minX, maxY - minY}};
}

void LoomRenderer::emitLayout(
    Node& node,
    const LayoutParent& parent,
    const std::array<float, 4>& overflowInsets) {
  if (node.hostOwned || node.yogaNode == nullptr || node.hostDeferred) {
    return;
  }
  auto left = fabricLayoutValue(YGNodeLayoutGetLeft(node.yogaNode));
  auto top = fabricLayoutValue(YGNodeLayoutGetTop(node.yogaNode));
  auto width = fabricLayoutValue(YGNodeLayoutGetWidth(node.yogaNode));
  auto height = fabricLayoutValue(YGNodeLayoutGetHeight(node.yogaNode));
  if (node.roleContentsBox && !node.layoutOnlyNode) {
    const auto box = contentsBoxFrame(node);
    left = box.origin.x;
    top = box.origin.y;
    width = box.size.width;
    height = box.size.height;
  }
  if (node.inlineAttachment || node.customPlaced) {
    // An inline view is placed by the text layout, and a custom layout's child by that layout, not by Yoga; the frame
    // is computed in one place.
    float attachmentLeft = 0;
    float attachmentTop = 0;
    float attachmentWidth = 0;
    float attachmentHeight = 0;
    if (inlineAttachmentFrame(
            node,
            attachmentLeft,
            attachmentTop,
            attachmentWidth,
            attachmentHeight)) {
      const float scale = pointScaleFactor_ > 0 ? pointScaleFactor_ : 1.0f;
      // Fabric's rounding for an attachment frame: origin to the nearest pixel, size up to the next.
      left = std::round(attachmentLeft * scale) / scale;
      top = std::round(attachmentTop * scale) / scale;
      width = std::ceil(attachmentWidth * scale) / scale;
      height = std::ceil(attachmentHeight * scale) / scale;
    }
  }
  const auto direction =
      YGNodeLayoutGetDirection(node.yogaNode) == YGDirectionRTL
      ? kLayoutDirectionRTL
      : kLayoutDirectionLTR;
  // Fabric's AndroidHorizontalScrollContentViewShadowNode: Yoga extends right-to-left content off to the left; the
  // scroll view scrolls to its end instead.
  if (direction == kLayoutDirectionRTL && node.horizontalScrollContent && left < 0) {
    left = 0;
  } else if (left != 0 && node.scrollContentAtOrigin) {
    const auto* scroll = find(node.parent);
    if (scroll != nullptr && scroll->yogaNode != nullptr &&
        YGNodeLayoutGetDirection(scroll->yogaNode) == YGDirectionRTL) {
      left = 0;
    }
  }

  float flattenedOffsetX = parent.offsetX;
  float flattenedOffsetY = parent.offsetY;
  bool hiddenByAncestor = false;
  auto ancestorTag = parentOfAny(node.tag);
  while (ancestorTag != 0 && ancestorTag != parent.tag) {
    const auto* ancestor = find(ancestorTag);
    if (ancestor == nullptr) {
      break;
    }
    // Flattened and hoisting ancestors alike: Yoga places a child relative
    // to its parent's border box, which is where Fabric's accumulated
    // `layoutOffset` puts it in the host too.
    if ((ancestor->layoutOnlyNode || ancestor->hoistsChildren) &&
        ancestor->yogaNode != nullptr) {
      float ancestorLeft = fabricLayoutValue(YGNodeLayoutGetLeft(ancestor->yogaNode));
      float ancestorTop = fabricLayoutValue(YGNodeLayoutGetTop(ancestor->yogaNode));
      if (ancestor->inlineAttachment) {
        // Placed by the text layout, not by Yoga.
        float attachmentWidth = 0;
        float attachmentHeight = 0;
        if (inlineAttachmentFrame(*ancestor, ancestorLeft, ancestorTop, attachmentWidth, attachmentHeight)) {
          const float scale = pointScaleFactor_ > 0 ? pointScaleFactor_ : 1.0f;
          ancestorLeft = std::round(ancestorLeft * scale) / scale;
          ancestorTop = std::round(ancestorTop * scale) / scale;
        }
      }
      flattenedOffsetX += ancestorLeft;
      flattenedOffsetY += ancestorTop;
    }
    // A `display: none` ancestor with no view of its own (flattened or hoisting) cannot hide its
    // subtree, so the views under it hide themselves. Yoga zeroes the layout of a hidden subtree,
    // but only re-reports the nodes it visits, so a deeper view keeps its old frame inside a
    // zero-sized parent that does not clip: without this it is drawn at the parent's new origin.
    hiddenByAncestor = hiddenByAncestor || ancestor->displayNone;
    ancestorTag = parentOfAny(ancestorTag);
  }
  const auto displayType =
      (node.displayNone || hiddenByAncestor || node.attachmentClipped)
      ? kDisplayNone
      : kDisplayFlex;
  // A `display: contents` component that keeps its view is sized by its children: without any it has no layout, and
  // gesture-handler's detector asserts it has one.
  if (auto* compat = node.compatNode(); compat != nullptr && node.children.empty() && !node.roleContentsBox &&
      displayType != kDisplayNone && YGNodeGetHasNewLayout(node.yogaNode)) {
    LayoutContext context;
    context.pointScaleFactor = pointScaleFactor_ > 0 ? pointScaleFactor_ : 1.0f;
    auto metrics = layoutMetricsFromYogaNode(*static_cast<yoga::Node*>(node.yogaNode));
    metrics.frame = {{left, top}, {width, height}};
    metrics.pointScaleFactor = context.pointScaleFactor;
    if (compat->layout(context, metrics)) {
      node.needsState = true;
      stateUpdates_.push_back(node.tag);
    }
  }
  // Under a hidden flattened wrapper the view is only hidden: it keeps the frame it had, as
  // everything below a `display: none` node does in Fabric, instead of the zeroed one Yoga now
  // holds.
  const bool keepLastFrame = hiddenByAncestor && node.hasMountedLayout;
  if (keepLastFrame) {
    left = node.mountedLeft;
    top = node.mountedTop;
    width = node.mountedWidth;
    height = node.mountedHeight;
  }
  const auto nativeLeft = keepLastFrame ? node.mountedNativeLeft : flattenedOffsetX + left;
  const auto nativeTop = keepLastFrame ? node.mountedNativeTop : flattenedOffsetY + top;

  const auto edge = [&](YGEdge yogaEdge) {
    return fabricLayoutValue(YGNodeLayoutGetBorder(node.yogaNode, yogaEdge)) +
        fabricLayoutValue(YGNodeLayoutGetPadding(node.yogaNode, yogaEdge));
  };
  const auto border = [&](YGEdge yogaEdge) {
    return fabricLayoutValue(YGNodeLayoutGetBorder(node.yogaNode, yogaEdge));
  };
  const std::array<float, 4> borderWidths = keepLastFrame && node.hasMountedInsets
      ? node.mountedInsets().border
      : std::array<float, 4>{
            border(YGEdgeLeft), border(YGEdgeTop), border(YGEdgeRight), border(YGEdgeBottom)};
  const std::array<float, 4> contentInsets = keepLastFrame && node.hasMountedInsets
      ? node.mountedInsets().content
      : std::array<float, 4>{
            edge(YGEdgeLeft), edge(YGEdgeTop), edge(YGEdgeRight), edge(YGEdgeBottom)};

  /*
   * The recursive calculation intentionally uses the current Yoga result,
   * rather than a child's previously mounted inset. Parent overflow therefore
   * updates in the same direct batch when a descendant moves or resizes.
   */
  constexpr float epsilon = 0.01f;
  const bool frameChanged = !node.hasMountedLayout ||
      std::abs(left - node.mountedLeft) > epsilon ||
      std::abs(top - node.mountedTop) > epsilon ||
      std::abs(width - node.mountedWidth) > epsilon ||
      std::abs(height - node.mountedHeight) > epsilon ||
      parent.tag != node.mountedParentTag ||
      displayType != node.mountedDisplayType ||
      direction != node.mountedDirection;
  const bool nativePositionChanged =
      std::abs(nativeLeft - node.mountedNativeLeft) > epsilon ||
      std::abs(nativeTop - node.mountedNativeTop) > epsilon;
  const bool contentBoxChanged = !node.hasMountedInsets ||
      contentInsets != node.mountedInsets().content ||
      borderWidths != node.mountedInsets().border;
  const bool insetsChanged = contentBoxChanged ||
      (!keepLastFrame && overflowInsets != node.mountedInsets().overflow);
  if (node.layoutOnlyNode) {
    if (frameChanged) {
      const auto* wantsLayout = node.props.get(LoomKey::OnLayout);
      if (wantsLayout != nullptr && wantsLayout->isBool() &&
          wantsLayout->asBool()) {
        layoutEvents_.push_back(node.tag);
      }
      node.mountedLeft = left;
      node.mountedTop = top;
      node.mountedWidth = width;
      node.mountedHeight = height;
      node.mountedParentTag = parent.tag;
      node.mountedDisplayType = displayType;
      node.mountedDirection = direction;
      node.hasMountedLayout = true;
    }
    return;
  }

  if (node.needsState && node.textRoot) {
    // Held back by `flush` while the text was hidden.
    stateUpdates_.push_back(node.tag);
  }

  const bool changed = frameChanged || nativePositionChanged;
  if (!changed && !insetsChanged) {
    return;
  }

  // `insertsCarryInitialLayout`: a view created in this batch starts at zero
  // insets, so only non-zero ones are sent, and its first frame rides on its
  // insert.
  const bool initialLayout = node.createdThisCommit &&
      LoomPlatformTraits::current().insertsCarryInitialLayout;
  if (insetsChanged) {
    constexpr std::array<float, 4> kNoInsets{};
    if (!initialLayout || contentInsets != kNoInsets) {
      pendingOperations_.append(
          DirectPaddingOperation{node.tag, contentInsets, borderWidths});
    }
    if (!initialLayout || overflowInsets != kNoInsets) {
      pendingOperations_.append(
          DirectOverflowInsetOperation{node.tag, overflowInsets});
    }
    if (node.insets || contentInsets != kNoInsets || borderWidths != kNoInsets || overflowInsets != kNoInsets) {
      if (!node.insets) {
        node.insets = std::make_unique<Node::MountedInsets>();
      }
      node.insets->content = contentInsets;
      node.insets->border = borderWidths;
      node.insets->overflow = overflowInsets;
    }
    node.hasMountedInsets = true;
  }

  // A host that draws text in the state's content size needs a resize
  // republished even when the text itself is unchanged. A mounted input owns
  // what was typed, which this state would overwrite, as Fabric never does.
  if (LoomPlatformTraits::current().republishTextStateOnResize &&
      node.textRoot && (changed || insetsChanged) &&
      (!node.roleIsTextInput || node.createdThisCommit) &&
      node.textOrEmpty().hasTextMeasurementCache) {
    node.needsState = true;
    stateUpdates_.push_back(node.tag);
  }

  if (!changed && !(contentBoxChanged && LoomPlatformTraits::current().layoutAppliesInsets)) {
    return;
  }

  auto insert = initialLayout ? initialInsertIndexes_.find(node.tag)
                              : initialInsertIndexes_.end();
  if (insert != initialInsertIndexes_.end()) {
    auto& carried = std::get<DirectInsertOperation>(
        pendingOperations_.operations[insert->second]);
    carried.hasLayout = true;
    carried.displayType = displayType;
    carried.layoutDirection = direction;
    carried.x = nativeLeft;
    carried.y = nativeTop;
    carried.width = width;
    carried.height = height;
    pendingOperations_.instructionCount += 6;
  } else {
    pendingOperations_.append(DirectLayoutOperation{
        node.tag,
        parent.tag,
        displayType,
        direction,
        nativeLeft,
        nativeTop,
        width,
        height});
  }

  if (loomNextLayoutAnimationArmed().load(std::memory_order_relaxed) && node.hasMountedLayout &&
      parent.tag == node.mountedParentTag) {
    previousFrames_[node.tag] = {node.mountedNativeLeft, node.mountedNativeTop, node.mountedWidth, node.mountedHeight};
  }
  node.mountedLeft = left;
  node.mountedTop = top;
  node.mountedWidth = width;
  node.mountedHeight = height;
  node.mountedParentTag = parent.tag;
  node.mountedNativeLeft = nativeLeft;
  node.mountedNativeTop = nativeTop;
  node.mountedDisplayType = displayType;
  node.mountedDirection = direction;
  node.hasMountedLayout = true;

  // A node only reports a layout when it has one, which is what the `onLayout`
  // prop records on the JS side.
  const auto* wantsLayout = node.props.get(LoomKey::OnLayout);
  // A view that is only being hidden has no new layout to report.
  if (frameChanged && !hiddenByAncestor && wantsLayout != nullptr &&
      wantsLayout->isBool() && wantsLayout->asBool()) {
    layoutEvents_.push_back(node.tag);
  }
}

template <typename Payload>
void LoomRenderer::sendPayload(Tag tag, const char* type, std::shared_ptr<Payload> payload) {
  if (layoutEventBatch_ != nullptr) {
    if (const auto* node = find(tag); node != nullptr && node->instanceHandle != nullptr) {
      layoutEventBatch_->push_back({node->instanceHandle, type, std::move(payload)});
      return;
    }
  }
  if (operations_.dispatchPayload) {
    operations_.dispatchPayload(surfaceId_, tag, type, std::move(payload), RawEvent::Category::Unspecified, false);
  } else {
    operations_.dispatchEvent(surfaceId_, tag, type, payload->toDynamic(), RawEvent::Category::Unspecified, false);
  }
}

void LoomRenderer::dispatchLayoutEvent(Tag tag) {
  auto* node = find(tag);
  if (node == nullptr || node->yogaNode == nullptr || !operations_.dispatchEvent) {
    return;
  }
  const std::array<float, 4> frame{
      fabricLayoutValue(YGNodeLayoutGetLeft(node->yogaNode)),
      fabricLayoutValue(YGNodeLayoutGetTop(node->yogaNode)),
      fabricLayoutValue(YGNodeLayoutGetWidth(node->yogaNode)),
      fabricLayoutValue(YGNodeLayoutGetHeight(node->yogaNode))};
  // Fabric's emitter sends a frame once: a change of anything else in the layout metrics (direction, display, parent)
  // that leaves the frame where it was reports nothing.
  if (node->reportedLayout && *node->reportedLayout == frame) {
    return;
  }
  if (!node->reportedLayout) {
    node->reportedLayout = std::make_unique<std::array<float, 4>>();
  }
  *node->reportedLayout = frame;
  // The shadow-tree path normalizes "layout" to "topLayout" on the way out, and that is the name the JS renderer matches on.
  sendPayload(tag, "topLayout", std::make_shared<LoomLayoutPayload>(frame));
}

void LoomRenderer::dispatchTextLayoutEvent(Tag tag) {
  auto* node = find(tag);
  if (node == nullptr || node->yogaNode == nullptr || !operations_.measureLines || !operations_.dispatchEvent) {
    return;
  }
  // The box the host lays the text out in (see `flush`), as Fabric's `rawContentSize`.
  const auto inset = [&](YGEdge edge) {
    return YGNodeLayoutGetBorder(node->yogaNode, edge) + YGNodeLayoutGetPadding(node->yogaNode, edge);
  };
  const Size size{
      std::max(0.0f, YGNodeLayoutGetRawWidth(node->yogaNode) - inset(YGEdgeLeft) - inset(YGEdgeRight)),
      std::max(0.0f, YGNodeLayoutGetRawHeight(node->yogaNode) - inset(YGEdgeTop) - inset(YGEdgeBottom))};
  const auto& text = node->textOrEmpty();
  auto lines = operations_.measureLines(
      surfaceId_, Node::TextData::stringOf(text.attributedString), text.paragraphAttributes, size);
  if (!lines || *lines == (node->cold ? node->cold->reportedLines : LoomTextLines{})) {
    return;
  }
  auto payload = std::make_shared<LoomTextLayoutPayload>(*lines);
  node->ensureCold().reportedLines = std::move(*lines);
  sendPayload(tag, "topTextLayout", std::move(payload));
}

void LoomRenderer::emitLayoutEvents() {
  std::vector<LoomLayoutEvent> batch;
  layoutEventBatch_ = operations_.dispatchLayoutEvents ? &batch : nullptr;
  // Fabric sends these while it lays the paragraph out, so ahead of every `onLayout`.
  for (const auto tag : textLayoutEvents_) {
    if (!isSurfaceActive()) {
      break;
    }
    dispatchTextLayoutEvent(tag);
  }
  textLayoutEvents_.clear();
  // Sent as a batch after the host has the new geometry, so a handler that
  // measures straight away sees the frame it was told about.
  for (const auto tag : layoutEvents_) {
    if (!isSurfaceActive()) {
      break;
    }
    dispatchLayoutEvent(tag);
  }
  layoutEvents_.clear();
  layoutEventBatch_ = nullptr;
  if (batch.empty() || !isSurfaceActive() || operations_.dispatchLayoutEvents(surfaceId_, batch)) {
    return;
  }
  for (auto& event : batch) {
    operations_.dispatchPayload(
        surfaceId_, event.handle->getTag(), event.type, std::move(event.payload), RawEvent::Category::Unspecified, false);
  }
}

void LoomRenderer::reportLayoutOfAdopted(Tag tag) {
  // A replayed node was laid out (and its layout event dropped) before any JS handler existed; the
  // JS node adopting it is mounted for the first time, so it gets the event a mounted node gets.
  auto* node = find(tag);
  if (node == nullptr || !isSurfaceActive()) {
    return;
  }
  ++hiddenMemoEpoch_;
  if (node->roleWantsTextLayout && node->textRoot && !hiddenForCreate(*node)) {
    if (node->cold) {
      node->cold->reportedLines.clear();
    }
    dispatchTextLayoutEvent(tag);
  }
  const auto* wantsLayout = node->props.get(LoomKey::OnLayout);
  if (wantsLayout != nullptr && wantsLayout->isBool() && wantsLayout->asBool()) {
    // The JS node is new: a frame dispatched before it existed was dropped, so it is reported again.
    node->reportedLayout.reset();
    dispatchLayoutEvent(tag);
  }
}

void LoomRenderer::emitDelete(Tag tag) {
  pendingOperations_.append(DirectDeleteOperation{tag});
}

void LoomRenderer::retireEdge(Tag parentTag, Tag childTag, size_t index) {
  pendingOperations_.append(
      DirectRemoveOperation{parentTag, childTag, index},
      LoomMountBatch::CreateAndProps);
  retiredEdgeKeys_.insert(
      (static_cast<uint64_t>(parentTag) << 32) | static_cast<uint64_t>(childTag));
}

void LoomRenderer::retireHostView(Node& node, bool markHost) {
  auto& children = node.mountedChildren;
  for (size_t index = children.size(); index-- > 0;) {
    retireEdge(node.tag, children[index], index);
  }
  children.clear();
  // Its host parent: the list it was last mounted in, else where it was last laid out or
  // prepared.
  for (const Tag hostTag :
       {node.mountedInTag, node.mountedParentTag, node.lastParentViewTag}) {
    auto* host = hostTag == 0 ? nullptr : find(hostTag);
    if (host == nullptr) {
      continue;
    }
    auto& siblings = host->mountedChildren;
    const auto it = std::find(siblings.begin(), siblings.end(), node.tag);
    if (it == siblings.end()) {
      continue;
    }
    retireEdge(host->tag, node.tag, static_cast<size_t>(it - siblings.begin()));
    siblings.erase(it);
    host->childrenDirty = true;
    if (markHost) {
      markNeedsPrepare(*host);
    }
    break;
  }
  pendingOperations_.append(
      DirectDeleteOperation{node.tag}, LoomMountBatch::CreateAndProps);
}

} // namespace facebook::react
#endif // LOOM_RENDERER
