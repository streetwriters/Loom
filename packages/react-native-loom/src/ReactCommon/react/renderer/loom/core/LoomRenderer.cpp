/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// LoomRenderer: construction, the node tree (create, children, identity, drop), native
// props, animation frames, commands and accessors.
// The rest of the class lives beside this file:
//   LoomRendererProps.cpp   props, style and role flags
//   LoomRendererCommit.cpp  the commit pipeline: prepare, layout, flush
//   LoomRendererEmit.cpp    mount operations and layout events
//   LoomRendererText.cpp, LoomRendererTree.cpp, LoomRendererDOM.cpp, LoomRendererMetrics.cpp

#include "LoomRendererShared.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include "LoomSources.h"
#include <yoga/config/Config.h>

#if LOOM_RENDERER
namespace facebook::react {

LoomRenderer::LoomRenderer(
    SurfaceId surfaceId,
    NativeOperations operations)
    : surfaceId_(surfaceId),
      operations_(std::move(operations)),
      scrollViewName_(
          LoomPlatformTraits::current().components.hostName("ScrollView")),
      horizontalScrollViewName_(
          LoomPlatformTraits::current().components.hostName(
              "AndroidHorizontalScrollView")),
      yogaConfig_(YGConfigNew()),
      strictYogaConfig_(YGConfigNew()) {
  LoomLibraries::freeze();
  // Measure functions find their renderer through the node's config.
  YGConfigSetContext(yogaConfig_, this);
  YGConfigSetContext(strictYogaConfig_, this);
  // A power-of-two bucket count keeps `nodes_` on mask-based indexing (see TagHash).
  nodes_.reserve(1024);
  rawTextLeaves_.reserve(256);
  // Match YogaLayoutableShadowNode::initializeYogaConfig and its legacy
  // compatibility configuration used by the normal Fabric renderer.
  YGConfigSetUseWebDefaults(yogaConfig_, false);
  YGConfigSetErrata(yogaConfig_, YGErrataAll);
  yoga::resolveRef(yogaConfig_)->setLiveTree(true);
  yoga::resolveRef(strictYogaConfig_)->setLiveTree(true);
  YGConfigSetExperimentalFeatureEnabled(
      yogaConfig_,
      YGExperimentalFeatureFixFlexBasisFitContent,
      ReactNativeFeatureFlags::fixYogaFlexBasisFitContentInMainAxis());
  // YogaLayoutableShadowNode::resolveErrata for LayoutConformance::Strict.
  YGConfigSetUseWebDefaults(strictYogaConfig_, false);
  YGConfigSetErrata(
      strictYogaConfig_,
      ReactNativeFeatureFlags::enableFlexboxAutoMinSizeInStrictMode()
          ? YGErrataNone
          : YGErrataMinSizeUndefinedInsteadOfAuto);
  YGConfigSetExperimentalFeatureEnabled(
      strictYogaConfig_,
      YGExperimentalFeatureFixFlexBasisFitContent,
      ReactNativeFeatureFlags::fixYogaFlexBasisFitContentInMainAxis());
}

LoomRenderer::~LoomRenderer() {
  // A surface can stop without React sending a delete for every retained node.
  // Event targets are surface-owned and must be removed at teardown, otherwise
  // a later tag reuse can dispatch into the old surface.
  if (isSurfaceActive()) {
    std::vector<Tag> released;
    for (const auto& entry : nodes_) {
      if (entry.second->hasEventTarget || entry.first >= kReplayTagOffset) {
        released.push_back(entry.first);
      }
    }
    unregisterEventTargets(std::move(released));
  }
  // Nodes still here when the surface stops were never deleted: what libraries and sources hold for them goes now.
  for (const auto& entry : nodes_) {
    if (LoomLibraries::active()) {
      LoomLibraries::nodeDeleted(
          surfaceId_, entry.first, entry.second->componentName.str(), entry.second->props);
    }
    if (LoomSources::used()) {
      LoomSources::shared().dropTag(entry.first);
    }
  }
  for (auto& entry : nodes_) {
    if (entry.second->yogaNode != nullptr) {
      YGNodeFree(entry.second->yogaNode);
      entry.second->yogaNode = nullptr;
    }
  }
  // Shapes own Yoga template nodes; release them while the config is alive.
  shapeCache_.clear();
  shapeOrder_.clear();
  for (auto& entry : nodes_) {
    entry.second->shape.reset();
  }
  YGConfigFree(yogaConfig_);
  YGConfigFree(strictYogaConfig_);
}

void LoomRenderer::detachFromParent(Node& node) {
  if (node.parent == 0) {
    return;
  }
  if (auto* parent = find(node.parent); parent != nullptr) {
    const auto oldSize = parent->children.size();
    parent->children.erase(
        std::remove(parent->children.begin(), parent->children.end(), node.tag),
        parent->children.end());
    parent->childrenDirty =
        parent->childrenDirty || parent->children.size() != oldSize;
    markNeedsPrepare(*parent);
    // A move can target a new parent whose subtree is prepared before the old
    // parent is visited (or the old parent may itself be removed). Detach the
    // Yoga edge here, while the old owner is still known, so Yoga never sees a
    // child inserted into two parents.
    if (parent->yogaNode != nullptr && node.yogaNode != nullptr &&
        YGNodeGetParent(node.yogaNode) == parent->yogaNode) {
      // Its layout caches stay for the parent that adopts it; one that nobody adopts is reset before layout.
      static_cast<yoga::Node*>(parent->yogaNode)->removeChild(static_cast<yoga::Node*>(node.yogaNode));
      static_cast<yoga::Node*>(node.yogaNode)->setOwner(nullptr);
      departedYogaChildren_.push_back(node.tag);
      static_cast<yoga::Node*>(parent->yogaNode)->markDirtyAndPropagate();
    }
  }
  node.parent = 0;
  noteOrphanCandidate(node.tag);
}

void LoomRenderer::unregisterEventTargets(std::vector<Tag> tags) {
  if (tags.empty()) {
    return;
  }
  if (operations_.unregisterEventTargets) {
    operations_.unregisterEventTargets(surfaceId_, std::move(tags));
  } else if (operations_.unregisterEventTarget) {
    for (const auto tag : tags) {
      operations_.unregisterEventTarget(surfaceId_, tag);
    }
  }
}

void LoomRenderer::dropSubtree(Tag tag) {
  if (auto* leaf = findRawText(tag); leaf != nullptr) {
    detachRawTextFromParent(*leaf);
    rawTextLeaves_.erase(tag);
    droppedTags_.push_back(tag);
    return;
  }
  auto* node = find(tag);
  if (node == nullptr) {
    return;
  }
  droppedTags_.push_back(tag);
  // Native hierarchy removals are emitted from mountedChildren during the
  // commit diff (including captured edges for removed parents). `node.parent`
  // is the React/Yoga parent and may be a flattened layout-only node, so it is
  // never a reliable Java ViewGroup tag here. Emitting a remove from it can
  // crash when that parent has no native View.
  const auto children = node->children;
  for (const Tag childTag : children) {
    dropSubtree(childTag);
  }
  // A replayed node that was never adopted has no event target, but events its view emitted while it
  // waited are parked per tag (LoomEventManager), so its removal releases them too.
  if (node->hasEventTarget || tag >= kReplayTagOffset) {
    if (releasedEventTargets_ != nullptr) {
      releasedEventTargets_->push_back(tag);
    } else if (operations_.unregisterEventTarget) {
      operations_.unregisterEventTarget(surfaceId_, tag);
    }
    node->hasEventTarget = false;
  }
  // A node can be reconciled speculatively and removed before any commit ever
  // creates its host entry. In that case there is nothing for the platform to
  // delete (and, on iOS, no component-view descriptor to look up).
  if (node->hostCreated) {
    emitDelete(tag);
  }
  if (node->yogaNode != nullptr) {
    YGNodeFree(node->yogaNode);
    node->yogaNode = nullptr;
  }
  invalidateFindCache(tag);
  if (!propsDeltas_.empty()) {
    propsDeltas_.erase(tag);
  }
  if (!deferredByHider_.empty()) {
    deferredByHider_.erase(tag);
  }
  signalTable_.unbindTag(tag);
  if (LoomLibraries::active()) {
    LoomLibraries::nodeDeleted(surfaceId_, tag, node->componentName.str(), node->props);
  }
  if (libraryChanges_ != nullptr) {
    libraryChanges_->deleted.emplace_back(tag, node->componentName.str());
  }
  if (node->customLayout) {
    customLayoutHosts_.erase(tag);
  }
  if (LoomSources::used()) {
    LoomSources::shared().dropTag(tag);
    stickyNodes_.erase(tag);
    envNodes_.erase(tag);
  }
  if (node->query != nullptr) {
    queryNodes_.erase(tag);
  }
  if (node->textRoot) {
    noteTextRoot(tag, false);
  }
  nodes_.erase(tag);
}

void LoomRenderer::createNode(
    Tag tag,
    const std::string& componentName,
    const folly::dynamic& props,
    InstanceHandle::Shared instanceHandle) {
  createNode(tag, componentName, hoistedProps(props), std::move(instanceHandle));
}

void LoomRenderer::createNode(
    Tag tag,
    const std::string& componentName,
    LoomProps props,
    InstanceHandle::Shared instanceHandle) {
  const auto& components = LoomPlatformTraits::current().components;
  if (components.classify(componentName).isRawText()) {
    const auto* text = props.get(LoomKey::Text);
    createRawTextNode(
        tag,
        text == nullptr ? std::string()
                        : (text->isString() ? text->getString() : text->toDynamic().asString()));
    return;
  }

  auto iterator = nodes_.find(tag);
  Node* node = nullptr;
  Tag previousParent = 0;
  if (auto* oldLeaf = findRawText(tag); oldLeaf != nullptr) {
    previousParent = oldLeaf->parent;
    detachRawTextFromParent(*oldLeaf);
    rawTextLeaves_.erase(tag);
  }
  if (iterator == nodes_.end()) {
    auto fresh = std::make_unique<Node>();
    fresh->tag = tag;
    fresh->parent = previousParent;
    node = fresh.get();
    nodes_.emplace(tag, std::move(fresh));
  } else {
    node = iterator->second.get();
    if (node->hostCreated) {
      // React reuses a tag for a different component after it was unmounted
      // without an explicit delete; drop what the host knows about it first.
      if (node->hasEventTarget && operations_.unregisterEventTarget) {
        operations_.unregisterEventTarget(surfaceId_, tag);
      }
      retireHostView(*node, /*markHost*/ true);
      node->replacesHostTagThisCommit = true;
      node->hostCreated = false;
      node->hasEventTarget = false;
      node->hostOwned = false;
    }
  }

  // The host name maps LayoutConformance to a plain view; keep what it is.
  node->layoutConformance = componentName == "LayoutConformance";
  node->horizontalScrollContent = componentName == "AndroidHorizontalScrollContentView";
  node->componentName =
      LoomComponentName(internComponentNameString(components.hostName(componentName)));
  node->componentRoles = components.classify(node->componentName);
  node->collectPropsDelta = componentSendsPropDiffs(node->componentName);
  if (node->parent != 0) {
    if (auto* parent = find(node->parent); parent != nullptr) {
      parent->childrenDirty = true;
      markNeedsPrepare(*parent);
    }
  }
  if (node->parent == 0) {
    node->parent = previousParent;
  }
  node->hasMountedLayout = false;
  node->mountedParentTag = 0;
  node->hasMountedInsets = false;
  node->hostOwned =
      tag == surfaceId_ || node->componentName == kRootComponentName;
  node->childrenDirty = true;
  // Shared with the version that created the node (immutable once shared); the
  // `style: null` reset marker is not a prop.
  if (props.contains(LoomKey::Style)) {
    props.erase(LoomKey::Style);
  }
  std::vector<LoomPropKey> nulls;
  for (const auto& entry : props) {
    if (entry.value.isNull()) {
      nulls.push_back(entry.key);
    }
  }
  for (const auto key : nulls) {
    props.erase(key);
  }
  if (node->cold != nullptr) {
    node->cold->libraries.reset();
  }
  if (libraryChanges_ != nullptr) {
    libraryChanges_->created.push_back(tag);
  }
  if (LoomLibraries::active() && LoomLibraries::touches(props)) {
    node->props = LoomProps();
    LoomProps add;
    if (extendProps(*node, props, add)) {
      props.merge(add);
    }
  }
  if (auto resolved = resolvedPlatformColors(tag, props)) {
    props = std::move(*resolved);
  }
  node->props = std::move(props);
  node->enums.assign(node->props);
  node->query.reset();
  if (loomQueryKeysUsed()) {
    initQuery(*node);
  }
  if (!propsDeltas_.empty()) {
    propsDeltas_.erase(node->tag);
  }
  // Both inputs of the role flags change here, so the cache must not survive.
  node->roleFlagsValid = false;
  ++node->propsGeneration;
  node->propsDirty = true;
  node->styleDirty = true;
  node->textDirty = true;
  node->genericStateInitialized = false;
  node->intrinsicMeasurementReported = false;
  node->shape.reset();
  // A (re)created node starts a new family: its compat ShadowNode, if any, is
  // rebuilt from these props on the next prepare.
  node->resetCompat();
  node->compatChecked = false;
  // Offscreen hiding belongs to a version of the node it replaces; a new
  // version starts visible, and the refresh below recomputes displayNone.
  node->offscreenHidden = false;
  // A re-created tag is a different node: what the host measured for the old one does not carry over.
  if (node->cold != nullptr) {
    node->cold->measured.reset();
  }
  if (operations_.initialMeasuredSize && !node->hostOwned) {
    if (auto initial = operations_.initialMeasuredSize(tag, componentName, node->props);
        initial.has_value() && !initial->empty()) {
      node->ensureCold().measured = std::move(initial);
    }
  }
  refreshStyleCached(*node);

  node->instanceHandle = instanceHandle;
  if (instanceHandle != nullptr && operations_.registerEventTarget) {
    operations_.registerEventTarget(surfaceId_, tag, instanceHandle);
    node->hasEventTarget = true;
  }

  if (node->hostOwned && rootTag_ == 0) {
    rootTag_ = tag;
  }
  // A recreated node is a new version: prepare it and its children afresh.
  node->preparedOnce = false;
  markNeedsPrepare(*node);
  if (node->parent == 0) {
    noteOrphanCandidate(tag);
  }
}

void LoomRenderer::createRawTextNode(Tag tag, std::string text) {
  Tag parent = 0;
  if (auto* oldNode = find(tag); oldNode != nullptr) {
    parent = oldNode->parent;
    if (oldNode->hostCreated) {
      if (oldNode->hasEventTarget && operations_.unregisterEventTarget) {
        operations_.unregisterEventTarget(surfaceId_, tag);
      }
      emitDelete(tag);
    }
    if (oldNode->yogaNode != nullptr) {
      YGNodeFree(oldNode->yogaNode);
    }
    invalidateFindCache(tag);
    if (!propsDeltas_.empty()) {
      propsDeltas_.erase(tag);
    }
    nodes_.erase(tag);
  }
  if (auto* oldLeaf = findRawText(tag); oldLeaf != nullptr) {
    parent = oldLeaf->parent;
    detachRawTextFromParent(*oldLeaf);
    rawTextLeaves_.erase(tag);
  }

  RawTextLeaf leaf;
  leaf.tag = tag;
  leaf.parent = parent;
  leaf.text = std::move(text);
  rawTextLeaves_.emplace(tag, std::move(leaf));
  markTextDirty(parent);
  if (parent == 0) {
    noteOrphanCandidate(tag);
  } else if (auto* parentNode = find(parent); parentNode != nullptr) {
    markNeedsPrepare(*parentNode);
  }
}

void LoomRenderer::updateRawText(Tag tag, std::string text) {
  if (auto* leaf = findRawText(tag); leaf != nullptr && leaf->text != text) {
    leaf->text = std::move(text);
    markTextDirty(leaf->parent);
  }
}

void LoomRenderer::setAnimatedText(Tag tag, std::string text, const LoomValue& prop) {
  auto* node = find(tag);
  if (node == nullptr) {
    return;
  }
  if (node->componentRoles.textInput) {
    // The field has no raw text child: its content is host state, published like a `value` change.
    if (node->ensureCold().animatedInputText != text) {
      node->ensureCold().animatedInputText = std::move(text);
      node->animatedInputPending = true;
      markTextDirty(tag);
      commit();
    }
    return;
  }
  for (const Tag childTag : node->children) {
    if (auto* leaf = findRawText(childTag); leaf != nullptr) {
      if (leaf->text != text) {
        leaf->text = std::move(text);
        markTextDirty(leaf->parent);
        commit();
      }
      return;
    }
  }
  if (!prop.isNull() && !node->componentRoles.carriesText()) {
    LoomProps patch;
    patch.set(LoomPropKeys::idOf("text"), prop);
    applyAnimationFrame({}, {{tag, std::move(patch)}});
  }
}

void LoomRenderer::setInstanceHandle(
    Tag tag,
    InstanceHandle::Shared instanceHandle) {
  auto* node = find(tag);
  if (node == nullptr || instanceHandle == nullptr) {
    return;
  }
  if (node->instanceHandle == instanceHandle) {
    return;
  }
  if (node->hasEventTarget && operations_.unregisterEventTarget) {
    operations_.unregisterEventTarget(surfaceId_, tag);
    node->hasEventTarget = false;
  }
  node->instanceHandle = std::move(instanceHandle);
  if (operations_.registerEventTarget) {
    operations_.registerEventTarget(surfaceId_, tag, node->instanceHandle);
    node->hasEventTarget = true;
  }
}

uint64_t LoomRenderer::identityOf(Tag tag) const {
  const auto* node = find(tag);
  if (node != nullptr) {
    return node->identity;
  }
  const auto* leaf = findRawText(tag);
  return leaf == nullptr ? 0 : leaf->identity;
}

void LoomRenderer::setIdentity(Tag tag, uint64_t identity) {
  if (auto* node = find(tag); node != nullptr) {
    node->identity = identity;
  } else if (auto* leaf = findRawText(tag); leaf != nullptr) {
    leaf->identity = identity;
  }
}

void LoomRenderer::captureRemovedMountedEdges(
    const TagMap<uint64_t>& selectedIdentities) {
  TagHashSet visited;
  LoomFunction<void(Tag)> visit = [&](Tag parentTag) {
    if (!visited.insert(parentTag).second) {
      return;
    }
    const auto* parent = find(parentTag);
    if (parent == nullptr) {
      return;
    }
    for (const auto childTag : parent->children) {
      visit(childTag);
    }
    const auto selected = selectedIdentities.find(parentTag);
    if (selected != selectedIdentities.end() &&
        selected->second == parent->identity) {
      return;
    }
    const auto& mounted = parent->mountedChildren;
    for (size_t index = mounted.size(); index-- > 0;) {
      const auto childTag = mounted[index];
      // Tags are 32-bit, so the pair fits one key and the lookup stays O(1).
      const auto edgeKey = (static_cast<uint64_t>(parentTag) << 32) |
          static_cast<uint64_t>(childTag);
      if (removedMountedEdgeKeys_.insert(edgeKey).second) {
        removedMountedEdges_.push_back({parentTag, childTag, index});
      }
    }
  };
  if (rootTag_ != 0) {
    visit(rootTag_);
  }
}


void LoomRenderer::captureRemovedMountedEdgesFrom(
    const TagMap<uint64_t>& keptIdentities,
    const std::vector<Tag>& removalRoots) {
  // Same per-node rule and children-first order as the whole-tree walk above,
  // restricted to the subtrees that can actually lose nodes. A kept node ends
  // the walk: its subtree is unchanged, or it is a selected draft whose own
  // removed children are listed as roots separately.
  TagHashSet visited;
  const auto visit = [&](const auto& self, Tag parentTag) -> void {
    const auto* parent = find(parentTag);
    if (parent == nullptr || !visited.insert(parentTag).second) {
      return;
    }
    const auto kept = keptIdentities.find(parentTag);
    if (kept != keptIdentities.end() && kept->second == parent->identity) {
      return;
    }
    for (const auto childTag : parent->children) {
      self(self, childTag);
    }
    const auto& mounted = parent->mountedChildren;
    for (size_t index = mounted.size(); index-- > 0;) {
      const auto childTag = mounted[index];
      const auto edgeKey = (static_cast<uint64_t>(parentTag) << 32) |
          static_cast<uint64_t>(childTag);
      if (removedMountedEdgeKeys_.insert(edgeKey).second) {
        removedMountedEdges_.push_back({parentTag, childTag, index});
      }
    }
  };
  for (const auto root : removalRoots) {
    visit(visit, root);
  }
}

void LoomRenderer::collectLayoutNodes(
    Node& node,
    LayoutParent parentView,
    bool ancestorOffsetChanged,
    bool hiddenAbove,
    bool forceDescend) {
  node.layoutVisitStamp = commitStamp_;
  layoutNodes_.push_back(&node);
  layoutNodeParents_.push_back(parentView);
  // A layout-only view is flattened away, and a hoisting view is mounted as
  // a leaf, so their children are positioned in the host parent through them:
  // if one moved, all of them moved there too. A host view resets that, since
  // its children are positioned inside it. A view that started or stopped
  // hoisting moved its children to another host view.
  const bool passesThrough = node.layoutOnlyNode || node.hoistsChildren;
  bool offsetChanged = node.hoistFlipped;
  node.hoistFlipped = false;
  if (passesThrough && node.yogaNode != nullptr) {
    constexpr float epsilon = 0.01f;
    offsetChanged = offsetChanged || ancestorOffsetChanged ||
        !node.hasMountedLayout ||
        std::abs(YGNodeLayoutGetLeft(node.yogaNode) - node.mountedLeft) >
            epsilon ||
        std::abs(YGNodeLayoutGetTop(node.yogaNode) - node.mountedTop) > epsilon;
  } else if (node.virtualNode) {
    offsetChanged = offsetChanged || ancestorOffsetChanged;
  }
  auto childParentView = (!node.virtualNode && !passesThrough)
      ? LayoutParent{node.tag, 0, 0}
      : parentView;
  if (node.roleContentsBox && !node.virtualNode && !passesThrough &&
      node.yogaNode != nullptr) {
    // Its view sits at its children's bounding box: they are placed relative to that corner.
    const auto box = contentsBoxFrame(node);
    childParentView.offsetX = YGNodeLayoutGetLeft(node.yogaNode) - box.origin.x;
    childParentView.offsetY = YGNodeLayoutGetTop(node.yogaNode) - box.origin.y;
    constexpr float epsilon = 0.01f;
    offsetChanged = offsetChanged || !node.hasMountedLayout ||
        std::abs(box.origin.x - node.mountedLeft) > epsilon ||
        std::abs(box.origin.y - node.mountedTop) > epsilon;
  }
  // Fabric never reads layout below a `display: none` node: YogaLayoutableShadowNode::layout
  // only descends into a child whose display is not None. Yoga zeroes a hidden subtree, so
  // visiting it would report zero sizes (and zero-size `onLayout` events) to everything inside,
  // which a virtualized list answers by drawing every row at the top. A hidden node with a view
  // of its own hides its whole subtree natively, so nothing below it is visited and every
  // descendant keeps its last frame. A hidden flattened wrapper has no view, so the views its
  // children mount into the host are visited (to be hidden, see `emitLayout`) but not the
  // subtrees inside them.
  const bool hiddenHere = hiddenAbove || node.displayNone;
  if (hiddenHere && !passesThrough && !node.virtualNode) {
    return;
  }
  // A paragraph has no Yoga children (its inline views are laid out on their own), yet they still have to be
  // reached and emitted; so the whole text subtree is visited whenever the paragraph has attachments. Plain text
  // paragraphs are not forced, so they take the same path as before.
  // A LeafYogaNode component's children are detached roots too: its own new layout says nothing about theirs.
  const bool force = forceDescend || node.roleCompatLeaf || node.customLayout ||
      (node.textRoot && node.text && node.text->attachments);
  for (const Tag childTag : node.children) {
    auto* child = find(childTag);
    if (child == nullptr) {
      continue;
    }
    if (child->yogaNode == nullptr && !(force && child->virtualNode)) {
      continue;
    }
    // Yoga only re-lays out dirty nodes and the children of nodes it laid out,
    // flagging exactly those with a new layout; anything else kept its frame.
    if (force || fullPrepare_ || offsetChanged ||
        child->visitedStamp == commitStamp_ ||
        (child->yogaNode != nullptr &&
         YGNodeGetHasNewLayout(child->yogaNode))) {
      collectLayoutNodes(
          *child,
          childParentView,
          offsetChanged,
          hiddenHere,
          force && child->virtualNode);
    }
  }
}

void LoomRenderer::cloneNodeWithNewProps(
    Tag tag,
    const folly::dynamic& propsPatch) {
  cloneNodeWithNewProps(tag, hoistedProps(propsPatch));
}

void LoomRenderer::cloneNodeWithNewProps(Tag tag, const LoomProps& propsPatch) {
  if (auto* leaf = findRawText(tag); leaf != nullptr) {
    if (const auto* text = propsPatch.get(LoomKey::Text); text != nullptr) {
      leaf->text = text->isString() ? text->getString() : std::string{};
      markTextDirty(leaf->parent);
    }
    return;
  }
  if (auto* node = find(tag); node != nullptr) {
    patchProps(*node, propsPatch);
  }
}


bool LoomRenderer::offscreenHidden(Tag tag) const {
  const auto* node = find(tag);
  return node != nullptr && node->offscreenHidden;
}

void LoomRenderer::setOffscreenHidden(Tag tag, bool hidden) {
  auto* node = find(tag);
  if (node == nullptr || node->offscreenHidden == hidden) {
    return;
  }
  node->offscreenHidden = hidden;
  node->displayNone =
      hidden || node->enums.display == loom_enum::Display_None;
  node->styleDirty = true;
  // Everything below is read again when the node is shown (see `collectLayoutNodes`).
  node->hoistFlipped = true;
  markNeedsPrepare(*node);
  if (!node->displayNone) {
    revealDeferred(*node);
  }
}

bool LoomRenderer::extendProps(Node& node, const LoomProps& patch, LoomProps& add) {
  const bool hasState = node.cold != nullptr && node.cold->libraries != nullptr;
  if (!hasState && !LoomLibraries::touches(patch)) {
    return false;
  }
  auto& cold = node.ensureCold();
  if (cold.libraries == nullptr) {
    cold.libraries = std::make_unique<LoomNodeLibraries>();
  }
  const double width = maxWidth_ > 0 ? maxWidth_ : minWidth_;
  const double height = maxHeight_ > 0 ? maxHeight_ : minHeight_;
  loom::Environment env;
  env.windowWidth = static_cast<float>(width);
  env.windowHeight = static_cast<float>(height);
  const auto media = LoomMediaState::current();
  env.dark = media.colorScheme == 2;
  env.reduceMotion = media.reduceMotion;
  return LoomLibraries::extend(
      *cold.libraries,
      surfaceId_,
      node.tag,
      node.componentName.str(),
      std::string(),
      node.props,
      patch,
      env,
      add);
}

void LoomRenderer::patchProps(
    Node& node,
    const LoomProps& propsPatch) {
  if (libraryChanges_ != nullptr) {
    std::vector<LoomPropKey> keys;
    keys.reserve(propsPatch.size());
    for (const auto& entry : propsPatch) {
      keys.push_back(entry.key);
    }
    libraryChanges_->updated.emplace_back(node.tag, std::move(keys));
  }
  LoomProps extended;
  const LoomProps* effective = &propsPatch;
  if (LoomLibraries::active()) {
    LoomProps add;
    if (extendProps(node, propsPatch, add)) {
      extended = propsPatch;
      extended.merge(add);
      effective = &extended;
    }
  }
  const LoomProps& hoisted = *effective;
  // A patch of paint-only keys (the allow-list the paint-only commit uses)
  // affects neither Yoga style nor text, so re-parsing the node's whole style
  // and invalidating text would change nothing: skip both. The node conditions
  // are the ones `tryCommitPaintOnlyProps` requires for the same guarantee.
  const bool paintOnly = !node.virtualNode && !node.layoutOnlyNode &&
      !node.componentRoles.isParagraph() &&
      isConservativePaintOnlyPatch(hoisted);
  if (!nativeWrite_ && operations_.rewriteTextProps && node.componentRoles.isParagraph()) {
    if (auto rewritten = operations_.rewriteTextProps(node.tag, node.props, hoisted)) {
      mergeProps(node, *rewritten);
      refreshStyle(node);
      markTextDirty(node.tag);
      return;
    }
  }
  mergedLayoutShape_ = false;
  mergeProps(node, hoisted);
  if (!paintOnly) {
    // The style is derived from the layout keys alone; `display: contents` also reads the other props.
    if (mergedLayoutShape_ || node.enums.display == loom_enum::Display_Contents) {
      refreshStyle(node);
    }
    markTextDirty(node.tag);
  }
}


void LoomRenderer::setChildren(
    Tag parentTag,
    const std::vector<Tag>& children) {
  auto* parent = find(parentTag);
  if (parent == nullptr) {
    return;
  }
  // The common case is an unchanged list (the root on every commit, a parent
  // cloned for a child's sake). The current list is already normalized, so an
  // identical request needs no hash set, no copy and no work.
  if (parent->children == children) {
    return;
  }
  std::vector<Tag> normalizedChildren;
  normalizedChildren.reserve(children.size());
  // Most lists are short: a scan of the kept children is cheaper than a hash
  // set, which cost a bucket array and an entry per child per call.
  constexpr size_t kScanLimit = 16;
  const bool hashed = children.size() > kScanLimit;
  TagHashSet selectedChildren;
  if (hashed) {
    selectedChildren.reserve(children.size());
  }
  const auto isSelected = [&](Tag tag) {
    return hashed ? selectedChildren.count(tag) != 0
                  : std::find(
                        normalizedChildren.begin(),
                        normalizedChildren.end(),
                        tag) != normalizedChildren.end();
  };
  for (const Tag childTag : children) {
    if (childTag == parentTag || !exists(childTag) ||
        (hashed ? !selectedChildren.insert(childTag).second
                : isSelected(childTag))) {
      continue;
    }
    normalizedChildren.push_back(childTag);
  }
  if (parent->children == normalizedChildren) {
    return;
  }
  // The children both lists start and end with keep their parent and their text: only the rest is visited.
  auto& previous = parent->children;
  const size_t common = std::min(previous.size(), normalizedChildren.size());
  size_t first = 0;
  while (first < common && previous[first] == normalizedChildren[first]) {
    ++first;
  }
  size_t last = 0;
  while (last < common - first &&
         previous[previous.size() - 1 - last] == normalizedChildren[normalizedChildren.size() - 1 - last]) {
    ++last;
  }
  for (size_t index = first; index < previous.size() - last; ++index) {
    const Tag childTag = previous[index];
    if (!isSelected(childTag)) {
      if (parentOfAny(childTag) == parentTag) {
        if (auto* child = find(childTag); child != nullptr) {
          child->parent = 0;
          noteOrphanCandidate(childTag);
        } else if (auto* leaf = findRawText(childTag); leaf != nullptr) {
          leaf->parent = 0;
          noteOrphanCandidate(childTag);
        }
      }
    }
  }
  parent->children.assign(normalizedChildren.begin(), normalizedChildren.end());
  parent->childrenDirty = true;
  markNeedsPrepare(*parent);
  for (size_t index = first; index < normalizedChildren.size() - last; ++index) {
    const Tag childTag = normalizedChildren[index];
    auto* child = find(childTag);
    auto* rawText = findRawText(childTag);
    if (child == nullptr && rawText == nullptr) {
      continue;
    }
    if (parentOfAny(childTag) != parentTag) {
      if (child != nullptr) {
        detachFromParent(*child);
      } else {
        detachRawTextFromParent(*rawText);
      }
    }
    if (child != nullptr) {
      const bool attached = child->parent != parentTag;
      child->parent = parentTag;
      if (attached) {
        // Its context (inside text, host parent) may differ under the new
        // parent; re-prepare it rather than trust the cached answers.
        child->preparedOnce = false;
        markNeedsPrepare(*child);
      }
    } else {
      rawText->parent = parentTag;
    }
    markTextDirty(childTag);
  }
  markTextDirty(parentTag);
}

void LoomRenderer::setNativeProps(
    Tag tag,
    const folly::dynamic& propsPatch) {
  setNativeProps(tag, hoistedProps(propsPatch));
}

void LoomRenderer::setNativeProps(Tag tag, const LoomProps& propsPatch) {
  auto* node = find(tag);
  if (node == nullptr) {
    return;
  }
  NativeWriteScope nativeWrite(*this); // not React's write: its keys keep React's value for a snapshot
  // Native Animated drives one of these per animated node per frame, so a patch
  // the paint-only path accepts must not pay a full commit. That path merges the
  // props exactly as `patchProps` does and skips re-parsing Yoga style and text,
  // which is sound because its allow-list holds only keys that affect neither -
  // for the nodes it accepts, `refreshStyle` and `markTextDirty` would both be
  // no-ops, so the resulting node state and emitted batch are unchanged.
  //
  // Anything else takes the same path a props diff from React takes, so a patch
  // applied from JS and a patch applied by a commit cannot leave different state
  // behind.
  if (tryCommitPaintOnlyProps({{tag, propsPatch}})) {
    return;
  }
  patchProps(*node, propsPatch);
  commit();
}

void LoomRenderer::bindSignal(
    Tag tag,
    const std::string& key,
    uint32_t signalId) {
  signalTable_.bind(tag, key, signalId);
}

void LoomRenderer::unbindSignals(Tag tag) {
  signalTable_.unbindTag(tag);
}

void LoomRenderer::setSignals(uint32_t signalId, LoomValue value) {
  std::vector<std::pair<uint32_t, LoomValue>> values;
  values.emplace_back(signalId, std::move(value));
  setSignalValues(std::move(values));
}

void LoomRenderer::setSignalValues(
    std::vector<std::pair<uint32_t, LoomValue>> values) {
  for (auto& [signalId, value] : values) {
    signalTable_.set(signalId, std::move(value));
  }
  auto patches = signalTable_.takePending();
  if (patches.empty()) {
    return;
  }
  // A signal bound as a text child is bound to the raw text leaf (key "text"):
  // the leaf's content changes in place and the paragraph is measured again by
  // the commit below, exactly as for a JS `OP_TEXT`.
  bool textChanged = false;
  for (auto it = patches.begin(); it != patches.end();) {
    if (findRawText(it->first) != nullptr) {
      if (const auto* text = it->second.get(LoomKey::Text); text != nullptr) {
        updateRawText(
            it->first,
            text->isString() ? text->getString()
                             : (text->isNumber() ? text->toDynamic().asString() : std::string()));
        textChanged = true;
      }
      it = patches.erase(it);
    } else {
      ++it;
    }
  }
  // The common case: every bound path is a paint-only key, so the value reaches
  // its view with no layout, no text work and no batch of its own.
  if (!patches.empty() && !textChanged && tryCommitPaintOnlyProps(patches)) {
    return;
  }
  // Not eligible right now (a node gone or layout-only, a layout or text path,
  // a pending commit): the same path a props patch from React takes, in one
  // native commit and with no JS commit.
  for (const auto& [tag, patch] : patches) {
    if (auto* node = find(tag); node != nullptr) {
      patchProps(*node, patch);
    }
  }
  commit();
}

void LoomRenderer::completeRoot(
    Tag containerTag,
    const std::vector<Tag>& children) {
  completeRoot(containerTag, children, true);
}

bool LoomRenderer::applyComponentState(const StateUpdate& update) {
  if (update.family == nullptr || !isSurfaceActive()) {
    return false;
  }
  auto* node = find(update.family->getTag());
  if (node == nullptr || node->compatNode() == nullptr ||
      !node->compatNode()->updateState(update)) {
    return false;
  }
  // The new revision ran `adopt`, which may have changed the node's Yoga
  // style; the commit re-copies it, lays out and publishes the new state
  // together with the layout it caused.
  markNeedsPrepare(*node);
  commit();
  return true;
}

void LoomRenderer::completeRoot(
    Tag containerTag,
    const std::vector<Tag>& children,
    bool runCommit) {
  rootTag_ = containerTag;
  if (find(rootTag_) == nullptr) {
    createNode(rootTag_, kRootComponentName, LoomProps());
  }
  auto* root = find(rootTag_);
  if (root == nullptr) {
    return;
  }
  root->hostOwned = true;
  // The root's children are authoritative and come straight from React, so the
  // surface does not depend on the tag bookkeeping to find its own children.
  setChildren(rootTag_, children);
  if (runCommit) {
    commit();
  }
}

bool LoomRenderer::hasSameInstanceHandle(
    Tag tag,
    const InstanceHandle::Shared& handle) const {
  const auto* node = find(tag);
  return node != nullptr && node->instanceHandle == handle;
}

void LoomRenderer::foldPaintProps(
    const std::vector<std::pair<Tag, LoomProps>>& patches) {
  NativeWriteScope nativeWrite(*this);
  for (const auto& [tag, merged] : patches) {
    auto* node = find(tag);
    if (node == nullptr || !node->hostCreated) {
      continue;
    }
    // No refreshStyle, no markTextDirty and no emission: none of these keys is
    // visible to Yoga and the host already applied the values to the native
    // view (design §3.2). `mergeProps` still marks the node props-dirty, so the
    // next real commit ships the merged set, exactly as a normal patch would.
    const bool touchesElevation = merged.contains(LoomKey::Elevation);
    const bool wasElevated = touchesElevation &&
        numberProp(node->props, LoomKey::Elevation).value_or(0) != 0;
    mergeProps(*node, merged);
    // A paint key can change whether children are hoisted: this node's
    // opacity or transform (it forms a stacking context or stops), or its
    // elevation (an order key for the ancestors' decision). Rare, so such a
    // frame simply takes a commit; `mergeProps` already marked the path.
    if (node->orderChain ||
        (touchesElevation &&
         wasElevated !=
             (numberProp(node->props, LoomKey::Elevation).value_or(0) != 0))) {
      foldNeedsCommit_ = true;
    }
  }
}

void LoomRenderer::applyAnimationFrame(
    const std::vector<std::pair<Tag, LoomProps>>& paintPatches,
    const std::vector<std::pair<Tag, LoomProps>>& layoutPatches) {
  NativeWriteScope nativeWrite(*this);
  foldNeedsCommit_ = false;
  foldPaintProps(paintPatches);
  if (layoutPatches.empty() && !foldNeedsCommit_) {
    return;
  }
  foldNeedsCommit_ = false;
  for (const auto& [tag, patch] : layoutPatches) {
    auto* node = find(tag);
    if (node == nullptr) {
      continue;
    }
    if (const auto* measured = patch.get(LoomKey::LoomMeasuredSize); measured != nullptr) {
      // A host-measured size lives on the node, apart from its props: React's commits cannot undo it.
      LoomMeasuredSize size;
      const auto read = [measured](const char* key) -> std::optional<float> {
        const auto* value = measured->get(key);
        return value != nullptr && value->isNumber()
            ? std::optional<float>(static_cast<float>(value->asDouble()))
            : std::nullopt;
      };
      size.width = read("width");
      size.height = read("height");
      size.minWidth = read("minWidth");
      setMeasuredSize(tag, size);
      if (patch.size() == 1) {
        continue;
      }
      LoomProps rest = patch;
      rest.erase(LoomKey::LoomMeasuredSize);
      patchProps(*node, rest);
      continue;
    }
    // A layout key needs the style rebuild and the text invalidation every
    // other prop write gets, and `commit()` coalesces the layout of every node
    // it reaches into a single batch — which is what makes this one commit per
    // frame however many nodes are animating (design §5.2).
    patchProps(*node, patch);
  }
  // The batch this commit flushes is an animation frame (LoomMountBatch).
  animationFrameCommit_ = true;
  commit();
  animationFrameCommit_ = false;
}

LoomProps LoomRenderer::measuredSizeToPatch(const LoomMeasuredSize& size) {
  auto* measured = new LoomObject();
  if (size.width) {
    measured->items.emplace_back("width", static_cast<double>(*size.width));
  }
  if (size.height) {
    measured->items.emplace_back("height", static_cast<double>(*size.height));
  }
  if (size.minWidth) {
    measured->items.emplace_back("minWidth", static_cast<double>(*size.minWidth));
  }
  LoomProps patch;
  patch.set(LoomKey::LoomMeasuredSize, LoomValue::adopt(measured));
  return patch;
}

bool LoomRenderer::setMeasuredSize(Tag tag, const LoomMeasuredSize& size) {
  auto* node = find(tag);
  if (node == nullptr || node->virtualNode) {
    return false;
  }
  const auto current = node->cold != nullptr ? node->cold->measured : std::nullopt;
  if (current == (size.empty() ? std::nullopt : std::optional(size))) {
    return true;
  }
  if (size.empty()) {
    node->cold->measured.reset();
  } else {
    node->ensureCold().measured = size;
  }
  node->shape.reset();
  refreshStyle(*node);
  markNeedsPrepare(*node);
  return true;
}

bool LoomRenderer::tryCommitPaintOnlyProps(
    const std::vector<std::pair<Tag, LoomProps>>& patches) {
  if (patches.empty() || insideCommit_ || !isSurfaceActive() ||
      !pendingOperations_.operations.empty() || !stateUpdates_.empty() ||
      !layoutEvents_.empty() || !textLayoutEvents_.empty() ||
      !removedMountedEdges_.empty()) {
    return false;
  }

  std::vector<Tag> changedTags;
  TagHashSet seenChangedTags;
  for (const auto& [tag, patch] : patches) {
    const auto* node = find(tag);
    // An `orderChain` node's opacity can move it between hoisting its
    // children and keeping them, which needs the mounting diff.
    if (node == nullptr || !node->hostCreated || node->hostOwned ||
        node->virtualNode || node->layoutOnlyNode || node->orderChain ||
        node->componentRoles.isParagraph() ||
        !isConservativePaintOnlyPatch(patch) ||
        paintPatchMayFlatten(*node, patch)) {
      return false;
    }
    if (seenChangedTags.insert(tag).second) {
      changedTags.push_back(tag);
    }
  }

  insideCommit_ = true;
  try {
    // All patches were validated before mutation. Keep the full merged props
    // contract for Java, but do not reparse Yoga style, text, or layout.
    for (const auto& [tag, patch] : patches) {
      auto* node = find(tag);
      mergeProps(*node, patch);
    }
    for (const auto tag : changedTags) {
      if (auto* node = find(tag); node != nullptr) {
        emitUpdateProps(*node);
      }
    }
    if (!pendingOperations_.operations.empty() && operations_.applyBatch) {
      operations_.applyBatch(surfaceId_, std::move(pendingOperations_));
    }
    pendingOperations_.clear();
    insideCommit_ = false;
    if (!isSurfaceActive()) {
      commitPending_ = false;
      return true;
    }
    if (commitPending_) {
      commitPending_ = false;
      commit();
    } else if (operations_.commitFinished) {
      operations_.commitFinished(surfaceId_);
    }
    return true;
  } catch (const std::exception& error) {
    insideCommit_ = false;
    failSurface(error.what());
    throw;
  } catch (...) {
    insideCommit_ = false;
    failSurface("unknown exception during paint-only direct commit");
    throw;
  }
}

void LoomRenderer::dispatchCommand(
    Tag tag,
    const std::string& commandName,
    const folly::dynamic& args) {
  if (operations_.dispatchCommand) {
    operations_.dispatchCommand(surfaceId_, tag, commandName, args);
  }
}

void LoomRenderer::sendAccessibilityEvent(
    Tag tag,
    const std::string& eventType) {
  if (operations_.sendAccessibilityEvent) {
    operations_.sendAccessibilityEvent(surfaceId_, tag, eventType);
  }
}

void LoomRenderer::setIsJSResponder(
    Tag tag,
    bool isJSResponder,
    bool blockNativeResponder) {
  if (operations_.setIsJSResponder) {
    operations_.setIsJSResponder(
        surfaceId_, tag, isJSResponder, blockNativeResponder);
  }
}

InstanceHandle::Shared LoomRenderer::instanceHandle(Tag tag) const {
  const auto* node = find(tag);
  return node == nullptr ? nullptr : node->instanceHandle;
}

SurfaceId LoomRenderer::surfaceId() const {
  return surfaceId_;
}

Tag LoomRenderer::rootTag() const {
  return rootTag_;
}

// Memory slack: a commit that touched a huge tree leaves capacity behind in
// scratch buffers and bucket arrays. Release it once the live size is far
// below it, so a long-lived app that returns to a small screen goes back to a
// small footprint. The thresholds keep steady-state commits allocation free.
void LoomRenderer::releaseSlack() {
  trimScratch(orphanCandidates_);
  // Removal scratch is empty here and only a large unmount makes it large; such
  // a burst is rare, so its storage is not kept for the next one.
  if (removedMountedEdges_.capacity() > 1024) {
    std::vector<RemovedMountedEdge>().swap(removedMountedEdges_);
    EdgeSet().swap(removedMountedEdgeKeys_);
  }
  if (removedNodeTags_.capacity() > 1024) {
    std::vector<Tag>().swap(removedNodeTags_);
    TagHashSet().swap(removedNodeTagSet_);
  }
  trimScratch(scratchMounted_);
  if (scratchStationary_.bucket_count() > 512 &&
      scratchStationary_.size() * 8 < scratchStationary_.bucket_count()) {
    EdgeSet().swap(scratchStationary_);
  }
  const auto shrinkTable = [](auto& table) {
    const auto buckets = table.bucket_count();
    if (buckets > 1024 && table.size() * 8 < buckets) {
      size_t target = 64;
      while (target < table.size() * 2) {
        target <<= 1;
      }
      table.rehash(target);
    }
  };
  shrinkTable(nodes_);
  shrinkTable(rawTextLeaves_);
  trimScratch(layoutNodes_);
  trimScratch(layoutNodeParents_);
}

} // namespace facebook::react
#endif // LOOM_RENDERER
