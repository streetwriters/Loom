/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

/**
 * Extending Loom (LOOM_API_VERSION 1): an extension adds props and style keys to React Native's host components,
 * and says what each one does at every stage. Nothing in Loom's core names an extension's props.
 *
 *   loom::defineExtension("css", [](loom::Extension& ext) {
 *     ext.defineProp("css")
 *         .expand([](const loom::PropValue& css, const loom::Environment& env, loom::ExpandedProps& expanded) {
 *           if (const auto* background = css.get("background")) {
 *             expanded.set(loom::Key::BackgroundColor, *background);
 *           }
 *         });
 *   });
 *
 * - `expand` turns the prop's value into other props and style keys (typed, no strings or `folly::dynamic`), on the
 *   commit thread, before layout, so what it emits lays out in the same commit and takes part in transitions, `when`,
 *   state styles and native values like any style key. Emitted keys sit under the props the element sets itself
 *   (`Precedence::BelowElementProps`, the default) or over them (`Precedence::AboveElementProps`); removing the prop, or an expansion that no longer
 *   emits a key, resets what it had emitted.
 * - `onAdded`, `onChanged` and `onRemoved` run on the commit thread when the prop is first set, changes, or is gone (its
 *   value null, or its node deleted).
 * - `needsNativeView(false)`, `affectsLayout(true)` and `repaintOnly()` tell Loom what the prop does to a node: a view
 *   whose only special props are such props can still be flattened away; a layout prop dirties Yoga; a visual prop
 *   takes the fast paint-only commit and animation lanes.
 *
 * Definitions are process-wide and made before the first React instance starts (the generated registration of
 * `loom.extensions` does it); a definition made later, or a second definition of one prop that does not say
 * `takesOver()`, is refused with a message that names both.
 *
 * A prop is also defined in JavaScript (`defineProp`) so that React passes it; an extension with no native part
 * expands in JavaScript alone.
 */

#include <deque>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <folly/dynamic.h>

#include <react/loom/LoomTypes.h>
#include <react/renderer/core/ReactPrimitives.h>

namespace facebook::react::loom {

/** What an expansion may read. Window sizes are in DIP. */
struct Environment {
  float windowWidth{0};
  float windowHeight{0};
  float fontScale{1};
  bool dark{false};
};

/** Where an expansion's output goes. */
class ExpandedProps {
 public:
  void set(PropKey key, PropValue value) {
    props_.set(key, std::move(value));
  }
  void set(std::string_view name, PropValue value) {
    props_.set(PropKeys::idOf(name), std::move(value));
  }
  const Props& props() const {
    return props_;
  }

 private:
  Props props_;
};

/** The node a hook runs for. */
struct NodeRef {
  SurfaceId surface{0};
  Tag tag{0};
};

/** Whether the props an expansion produces lose to the props the element sets itself, or win over them. */
enum class Precedence : uint8_t { BelowElementProps, AboveElementProps };

using ExpandFn = std::function<void(const PropValue& value, const Environment& env, ExpandedProps& emit)>;
using PropAddedFn = std::function<void(const NodeRef& node, const PropValue& value)>;
using PropChangedFn = std::function<void(const NodeRef& node, const PropValue& from, const PropValue& to)>;
using PropRemovedFn = std::function<void(const NodeRef& node)>;

/**
 * A message from JavaScript on a channel (`defineChannel` in JavaScript, `Extension::channel` here): numbers and typed
 * values, in the order JavaScript wrote them, delivered with the commit that carries them.
 */
struct ChannelMessage {
  Tag tag{0};
  std::vector<double> words;
  std::vector<PropValue> values;
};

/** A laid-out size in DIP. */
struct LayoutSize {
  float width{0};
  float height{0};
};

class NodeTree;
/** Runs a task on a surface's commit thread, in order with its commits. Any thread; does nothing once the surface is gone. */
using CommitThreadPoster = std::function<void(std::function<void(NodeTree&)>)>;

namespace internal {
/** What Loom provides behind `NodeTree`. */
class NodeTreeAccess {
 public:
  virtual ~NodeTreeAccess() = default;
  virtual SurfaceId surface() const = 0;
  virtual Tag rootTag() const = 0;
  virtual bool componentNameOf(Tag tag, std::string& name) const = 0;
  virtual const Props* propsOf(Tag tag) const = 0;
  virtual std::vector<Tag> childrenOf(Tag tag) const = 0;
  virtual bool layoutSizeOf(Tag tag, float& width, float& height) const = 0;
  /** True when Yoga resolved the node's layout direction to right-to-left (its own `direction`, else its parent's). */
  virtual bool layoutIsRtl(Tag) const {
    return false;
  }
  virtual bool measureSubtree(Tag tag, float crossSize, bool horizontal, float& width, float& height) = 0;
  virtual void updateProps(Tag tag, const Props& patch) = 0;
  virtual void setText(Tag tag, std::string text) = 0;
  virtual bool removeChild(Tag parent, Tag child) = 0;
  virtual void sendEvent(Tag tag, const std::string& name, folly::dynamic payload) = 0;
  virtual void applyChanges() = 0;
  virtual std::vector<Tag> takeRestoredChildren(Tag tag) = 0;
  virtual std::shared_ptr<void> surfaceState(const std::string& key, const std::function<std::shared_ptr<void>()>& make) = 0;
  virtual CommitThreadPoster commitThreadPoster() = 0;
};
} // namespace internal

/**
 * The node tree of one surface, on its commit thread: what a channel handler or a hook works with. It is valid only
 * inside the callback it was given to; keep a `poster()` to come back later, from any thread.
 */
class NodeTree {
 public:
  explicit NodeTree(internal::NodeTreeAccess& access) : access_(access) {}

  SurfaceId surface() const {
    return access_.surface();
  }
  /** The surface's root node. */
  Tag rootTag() const {
    return access_.rootTag();
  }
  /** The node's component name (`View`, `Paragraph`, ...), or nullopt for a node that does not exist. */
  std::optional<std::string> componentNameOf(Tag tag) const {
    std::string name;
    return access_.componentNameOf(tag, name) ? std::optional<std::string>(std::move(name)) : std::nullopt;
  }
  /** The node's props, merged, or null for a node that does not exist; valid until the node changes. */
  const Props* propsOf(Tag tag) const {
    return access_.propsOf(tag);
  }
  std::vector<Tag> childrenOf(Tag tag) const {
    return access_.childrenOf(tag);
  }
  /** The node's laid-out size, or nullopt before its first layout. */
  bool isRtl(Tag tag) const {
    return access_.layoutIsRtl(tag);
  }
  std::optional<LayoutSize> layoutSizeOf(Tag tag) const {
    LayoutSize size;
    return access_.layoutSizeOf(tag, size.width, size.height) ? std::optional<LayoutSize>(size) : std::nullopt;
  }
  /**
   * Lays one subtree out on its own, `crossSize` wide (or tall when `horizontal`), and returns the size it takes: what
   * a container that places its children itself needs to know before it places them. Props patched since the last
   * commit are taken into account. Nullopt for a subtree that has not been through a commit yet.
   */
  std::optional<LayoutSize> measureSubtree(Tag tag, float crossSize, bool horizontal) {
    LayoutSize size;
    return access_.measureSubtree(tag, crossSize, horizontal, size.width, size.height) ? std::optional<LayoutSize>(size)
                                                                                         : std::nullopt;
  }
  /** Patches a node's props as a React update would (extension props expand). Takes effect at `commit()`. */
  void updateProps(Tag tag, const Props& patch) {
    access_.updateProps(tag, patch);
  }
  void setText(Tag tag, std::string text) {
    access_.setText(tag, std::move(text));
  }
  /** Takes `child` out of `parent`'s children. False when it was not one. */
  bool removeChild(Tag parent, Tag child) {
    return access_.removeChild(parent, child);
  }
  /** Sends the node's event handler an event (`name`, as `topAcmeEvent`), as a native event would. */
  void sendEvent(Tag tag, const std::string& name, folly::dynamic payload) {
    access_.sendEvent(tag, name, std::move(payload));
  }
  /** Lays out and mounts what changed: one batch for everything patched since the last commit. */
  void applyChanges() {
    access_.applyChanges();
  }
  /**
   * The children of `tag` that came from a restored snapshot and have not been replaced by real ones yet; they are
   * handed over once, and the caller removes or replaces them.
   */
  std::vector<Tag> takeRestoredChildren(Tag tag) {
    return access_.takeRestoredChildren(tag);
  }
  /** Per-surface state of an extension: made on first use, kept for the surface's life, shared by every callback. */
  template <class T>
  T& surfaceState(const std::string& key) {
    auto state = access_.surfaceState(key, [] { return std::static_pointer_cast<void>(std::make_shared<T>()); });
    return *static_cast<T*>(state.get());
  }
  /** A way back to this surface's commit thread from another thread, for work that starts elsewhere (a scroll). */
  CommitThreadPoster commitThreadPoster() {
    return access_.commitThreadPoster();
  }

 private:
  internal::NodeTreeAccess& access_;
};

using MessageHandlerFn = std::function<void(NodeTree& tree, const ChannelMessage& message)>;
using NodesDeletedFn = std::function<void(NodeTree& tree, const std::vector<Tag>& deleted)>;
using AfterLayoutFn = std::function<void(NodeTree& tree)>;
/** A function JavaScript calls synchronously (`loomFunction` in JavaScript): any thread JavaScript runs on. */
using JsCallableFn = std::function<PropValue(const std::vector<PropValue>& args)>;

/**
 * A component whose children the extension places at content positions and scrolls natively, and replaces with its own
 * once it runs (a list). A launch snapshot keeps the children that show in its viewport, at their viewport positions,
 * leaves `hostProps` out, and hands the restored children to the extension (`NodeTree::takeRestoredChildren`).
 */
struct VirtualizedContainer {
  /** The container's native scroll offset, or 0. */
  std::function<double(Tag)> scrollOffset;
  /** The props the extension writes on the view itself (content size, offsets): a snapshot does not keep them. */
  std::vector<std::string> hostProps;
};

namespace internal {

struct PropSpec {
  std::string name;
  /** Component names as Loom's nodes carry them; empty for every host component. */
  std::vector<std::string> components;
  bool needsNativeView{true};
  bool affectsLayout{false};
  bool repaintOnly{false};
  Precedence precedence{Precedence::BelowElementProps};
  /** Takes over a prop another extension defined (the later definition wins) instead of being refused. */
  bool takesOver{false};
  ExpandFn expand;
  PropAddedFn onAdded;
  PropChangedFn onChanged;
  PropRemovedFn onRemoved;
};

struct ExtensionSpec {
  std::string name;
  std::vector<std::string> requiredExtensions;
  std::deque<PropSpec> props;
  std::vector<std::pair<std::string, MessageHandlerFn>> channels;
  std::vector<std::pair<std::string, AfterLayoutFn>> afterMessages;
  std::vector<std::string> propDiffComponents;
  std::vector<std::pair<std::string, VirtualizedContainer>> virtualizedContainers;
  std::vector<std::pair<std::string, JsCallableFn>> functions;
  std::vector<NodesDeletedFn> nodesDeleted;
  std::vector<AfterLayoutFn> afterLayout;
};

/** Registers an extension. Returns an empty string, or why it was refused. Exported by Loom. */
std::string extensionRegister(ExtensionSpec&& spec);

/** Queues `name(args)` for the JavaScript thread of the app's renderer. Exported by Loom. */
void emitToJs(const std::string& name, std::vector<PropValue> args);

} // namespace internal

/**
 * Tells JavaScript something happened (a press on a shape, a finished export): runs the handler registered with
 * `onNativeEvent(name, handler)` in JavaScript, on the JavaScript thread. Any thread; does nothing before JavaScript
 * runs.
 */
inline void emitToJs(const std::string& name, std::vector<PropValue> args = {}) {
  internal::emitToJs(name, std::move(args));
}

/** One prop of an extension; each call returns the builder, so definitions chain. */
class PropDefinition {
 public:
  /** Only these components (the names Loom's nodes carry, like `View` or `Paragraph`); the default is every host component. */
  PropDefinition& on(std::initializer_list<std::string> components) {
    spec_.components.assign(components.begin(), components.end());
    return *this;
  }
  /** False: a view whose only special props are this one can still be flattened away. */
  PropDefinition& needsNativeView(bool value) {
    spec_.needsNativeView = value;
    return *this;
  }
  /** True: a change dirties the node's layout. */
  PropDefinition& affectsLayout(bool value) {
    spec_.affectsLayout = value;
    return *this;
  }
  /** True for a prop whose changes only repaint (a color, an opacity, a transform): they take the fast paint-only paths. */
  PropDefinition& repaintOnly(bool value = true) {
    spec_.repaintOnly = value;
    return *this;
  }
  /** Whether the props an expansion produces lose to the element's own props (the default) or win over them. */
  PropDefinition& precedence(Precedence value) {
    spec_.precedence = value;
    return *this;
  }
  /** This definition takes over the prop of another extension; the app that installed both owns the choice. */
  PropDefinition& takesOver(bool value = true) {
    spec_.takesOver = value;
    return *this;
  }
  PropDefinition& expand(ExpandFn fn) {
    spec_.expand = std::move(fn);
    return *this;
  }
  PropDefinition& onAdded(PropAddedFn fn) {
    spec_.onAdded = std::move(fn);
    return *this;
  }
  PropDefinition& onChanged(PropChangedFn fn) {
    spec_.onChanged = std::move(fn);
    return *this;
  }
  PropDefinition& onRemoved(PropRemovedFn fn) {
    spec_.onRemoved = std::move(fn);
    return *this;
  }

 private:
  friend class Extension;
  explicit PropDefinition(internal::PropSpec& spec) : spec_(spec) {}
  internal::PropSpec& spec_;
};

/** What an extension defines. */
class Extension {
 public:
  /** A prop (or a key inside `style`: Loom hoists the style, so they are one kind) with this name. */
  PropDefinition defineProp(std::string name) {
    spec_.props.emplace_back();
    spec_.props.back().name = std::move(name);
    return PropDefinition(spec_.props.back());
  }
  /**
   * A channel of ordered messages from JavaScript (`defineChannel(name)`): `handler` runs on the commit thread, after
   * the commit's node ops and before its layout, in the order JavaScript sent the messages.
   */
  void messageChannel(std::string name, MessageHandlerFn handler) {
    spec_.channels.emplace_back(std::move(name), std::move(handler));
  }
  /**
   * A component (its host name, `AcmeListView`) whose view takes only the props that changed on an update, not all of
   * them: for a view whose props Loom patches often (a list's offset), each patch then writes only what moved.
   */
  void takesPropDiffs(std::string component) {
    spec_.propDiffComponents.push_back(std::move(component));
  }
  /** Declares `component` a virtualized container (see `VirtualizedContainer`). */
  void virtualizedContainer(std::string component, VirtualizedContainer container) {
    spec_.virtualizedContainers.emplace_back(std::move(component), std::move(container));
  }
  /** Runs once per commit, after the last message the commit carried on channel `name` (and before its layout). */
  void afterMessages(std::string name, AfterLayoutFn fn) {
    spec_.afterMessages.emplace_back(std::move(name), std::move(fn));
  }
  /** A function JavaScript calls synchronously with `callNativeFunction(name)`. */
  void callableFromJs(std::string name, JsCallableFn fn) {
    spec_.functions.emplace_back(std::move(name), std::move(fn));
  }
  /** Runs when nodes are deleted (their tags); the nodes are gone from the tree. */
  void onNodesDeleted(NodesDeletedFn fn) {
    spec_.nodesDeleted.push_back(std::move(fn));
  }
  /** Runs after each commit's layout is applied, on the commit thread. */
  void afterEachLayout(AfterLayoutFn fn) {
    spec_.afterLayout.push_back(std::move(fn));
  }
  /** Another extension that has to be defined before this one. */
  void requireExtension(std::string name) {
    spec_.requiredExtensions.push_back(std::move(name));
  }

 private:
  friend std::string defineExtension(std::string name, const std::function<void(Extension&)>& define);
  internal::ExtensionSpec spec_;
};

/**
 * Defines an extension: `define` describes it, and Loom registers it. Returns an empty string, or why it was
 * refused (a prop another extension defines, a missing requirement, a definition made after Loom started).
 */
inline std::string defineExtension(std::string name, const std::function<void(Extension&)>& define) {
  Extension extension;
  extension.spec_.name = std::move(name);
  define(extension);
  return internal::extensionRegister(std::move(extension.spec_));
}

} // namespace facebook::react::loom
