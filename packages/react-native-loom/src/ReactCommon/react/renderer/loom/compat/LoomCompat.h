/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <atomic>

#if LOOM_RENDERER

#include <react/renderer/loom/core/LoomFunction.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <folly/dynamic.h>
#include <react/renderer/componentregistry/ComponentDescriptorRegistry.h>
#include <react/renderer/core/ComponentDescriptor.h>
#include <react/renderer/core/InstanceHandle.h>
#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/core/LayoutContext.h>
#include <react/renderer/core/LayoutMetrics.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/core/ShadowNode.h>
#include <react/renderer/core/State.h>
#include <react/renderer/core/StateUpdate.h>
#include <react/utils/ContextContainer.h>
#include <yoga/Yoga.h>

namespace facebook::react {

/**
 * Loom's Fabric compatibility layer, contract 1 (see .local/compat-audit/DESIGN.md):
 * components whose registered ComponentDescriptor carries its own C++ logic
 * (custom state, `adopt`/`adjustLayoutWithState`, `measureContent`, a
 * hand-written ShadowNode) are backed by a real ShadowNode, so that logic runs
 * exactly as in Fabric. Everything else - core components Loom renders itself
 * and plain codegen components - never gets one.
 *
 * One instance per binding, shared by its surfaces' renderers.
 */
class LoomCompat {
 public:
  explicit LoomCompat(std::shared_ptr<const ContextContainer> contextContainer);

  /**
   * The descriptor that backs `componentName` (a React view name) when that
   * component needs a compat node, otherwise null. Classified once per name,
   * then a cached lookup. Thread-safe.
   */
  const ComponentDescriptor* descriptorFor(const std::string& componentName);

  /**
   * The registered descriptor of any component (the registry's fallback for
   * one it does not know), for building the Fabric node a library asks for.
   * Null until the registry is published. Thread-safe.
   */
  const ComponentDescriptor* registeredDescriptorFor(
      const std::string& componentName);

  const ContextContainer& contextContainer() const {
    return *contextContainer_;
  }

  /**
   * Whether a node of `componentName` styled `display: contents` still mounts a view. Fabric
   * force-flattens such a node (ShadowNodeTraits::ForceFlattenView) unless its ShadowNode clears
   * that trait, as gesture-handler's RNGestureHandlerDetector does: it mounts a view sized to the
   * bounding box of its children and attaches its handlers to it. Only components with a compat
   * descriptor can opt out. Probed once per name with a throwaway ShadowNode. Thread-safe.
   */
  bool keepsViewWithDisplayContents(const std::string& componentName);

  /** The descriptor of a library component that is the child of a component reading its children's props; null for Loom's own components. */
  const ComponentDescriptor* childDescriptorFor(const std::string& componentName);

  /** Builds the stand-in ShadowNodes of `LoomCompatNode::setHostedChildren`. */
  const ComponentDescriptor& hostedChildDescriptor();

 private:
  std::shared_ptr<const ComponentDescriptorRegistry> registry();
  const ComponentDescriptor* classify(const std::string& componentName);

  std::shared_ptr<const ContextContainer> contextContainer_;
  std::mutex mutex_;
  std::shared_ptr<const ComponentDescriptorRegistry> registry_;
  /** Null for a component that does not need a compat node. */
  std::unordered_map<std::string, const ComponentDescriptor*> cache_;
  std::unordered_map<std::string, bool> keepsContentsView_;
  std::unique_ptr<ComponentDescriptor> hostedChildDescriptor_;
};

/**
 * One Loom node's real ShadowNode: props parsed by its own descriptor, its own
 * family and state, `adopt` run on every revision. It has no children: Loom
 * lays the node out in its own Yoga tree using the Yoga style this ShadowNode
 * resolved, calls `measureContent` from Loom's measure function, and tells a
 * childless component its result (`layout`). Confined to the renderer's thread.
 */
class LoomCompatNode {
 public:
  LoomCompatNode(
      std::shared_ptr<LoomCompat> compat,
      const ComponentDescriptor& descriptor,
      Tag tag,
      SurfaceId surfaceId,
      InstanceHandle::Shared instanceHandle,
      const folly::dynamic& props);

  /**
   * Same, with props the descriptor already parsed. The JS thread parses them
   * from the JSI value as Fabric does, so props that only exist as JS values
   * (host objects, functions) reach the component intact.
   */
  LoomCompatNode(
      std::shared_ptr<LoomCompat> compat,
      const ComponentDescriptor& descriptor,
      Tag tag,
      SurfaceId surfaceId,
      InstanceHandle::Shared instanceHandle,
      Props::Shared props);

  /** Whether `setHostedChildren` gave it children to lay out. */
  bool hostsChildren() const {
    return !hostedChildren_.empty();
  }

  /** Re-parses the merged props through the descriptor (runs `adopt`). */
  void updateProps(const folly::dynamic& props);
  /** Adopts props the descriptor already parsed. */
  void updateProps(Props::Shared props);

  /**
   * Applies a state update addressed to this node's family, as
   * `UIManager::updateState` does. False when the update is for another family
   * or its callback declined.
   */
  bool updateState(const StateUpdate& update);

  const ShadowNode& shadowNode() const {
    return *node_;
  }
  std::shared_ptr<const ShadowNode> shadowNodePtr() const {
    return node_;
  }
  /** Changes, to a value no node has had, whenever the ShadowNode is replaced: it stands for its content. */
  uint64_t revision() const {
    return revision_;
  }
  const State::Shared& state() const {
    return node_->getState();
  }
  const ShadowNodeFamily& family() const {
    return node_->getFamily();
  }
  /** The ShadowNode's own resolved Yoga node (style only; never laid out). */
  YGNodeConstRef yogaNode() const;
  /** The component measures its own content (`MeasurableYogaNode`). */
  bool measurable() const;
  Size measure(
      const LayoutContext& layoutContext,
      const LayoutConstraints& layoutConstraints) const;

  /**
   * Stores the layout Loom computed and runs the component's own `layout`, as Fabric does after Yoga: it may publish
   * the result outside the tree, or derive state from it. Only for a node without React children, which this
   * ShadowNode does not have and an override may rely on. True when the state changed.
   */
  bool layout(const LayoutContext& layoutContext, const LayoutMetrics& layoutMetrics);

  /**
   * Runs `adopt` again if a component's `layout` ran with a new result since this last did: `adopt` may read what that
   * one published (a portal, its host's size). Fabric runs it on every clone, so whenever anything inside the node
   * changes. True when it changed the node's Yoga style; anything else it did is dropped.
   */
  bool readopt();

  /**
   * One React child of a `LeafYogaNode` component, which lays its children out itself (Fabric's
   * `layoutTree` on each child): its own min/max point style (NaN when unset), which is all a
   * component reads from the child's props to constrain it.
   */
  struct HostedChild {
    Tag tag;
    Float minWidth;
    Float maxWidth;
    Float minHeight;
    Float maxHeight;
    /** A childless child that is a compat component itself: its own ShadowNode stands in, as a library reads its props from it. */
    std::shared_ptr<const ShadowNode> content;
  };
  /** Lays the child's subtree out within the constraints, as Fabric's `measure` does, and returns its size. */
  using HostedLayout = LoomFunction<Size(Tag, const LayoutConstraints&)>;
  /**
   * Gives the ShadowNode one stand-in child per hosted child, whose `measure` calls `layout`.
   * Nothing is rebuilt while the children and their min/max style stay the same. True when they
   * changed, so the component's measurement is stale.
   */
  bool setHostedChildren(const std::vector<HostedChild>& children, const HostedLayout& layout);

  /**
   * Runs the ShadowNode's `layout` at `size`, as Fabric does after Yoga laid it out: a component
   * that derives its state from its children and frame (a text view) publishes it there. Runs only
   * when its props, children or size changed since the last run, so the state it sets does not
   * lay it out again.
   */
  void layout(const LayoutContext& layoutContext, Size size);

  /** Loom props generation this ShadowNode was last cloned from. */
  uint64_t propsGeneration{0};
  /** The state changed since the host last received it. */
  bool stateDirty{true};

 private:
  /** Bumped when props or hosted children change, not when state does. */
  uint64_t layoutStamp_{1};
  uint64_t laidOutStamp_{0};
  Size laidOutSize_{-1, -1};
  std::shared_ptr<LoomCompat> compat_;
  const ComponentDescriptor& descriptor_;
  static uint64_t nextRevision() {
    static std::atomic<uint64_t> revisions{0};
    return revisions.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  /** Counts the `layout` calls, of every surface, that had a new result. */
  static std::atomic<uint64_t>& layouts() {
    static std::atomic<uint64_t> count{0};
    return count;
  }

  std::shared_ptr<const ShadowNode> node_;
  uint64_t revision_{0};
  uint64_t adoptedAtLayout_{layouts().load(std::memory_order_acquire)};
  std::vector<HostedChild> hostedChildren_;
};

} // namespace facebook::react

#endif // LOOM_RENDERER
