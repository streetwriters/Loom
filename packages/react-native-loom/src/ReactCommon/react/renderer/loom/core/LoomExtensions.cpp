/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomExtensions.h"

#include "LoomRenderer.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_set>

namespace facebook::react {

namespace loom_extension_detail {

/**
 * Definitions by key, settled once registration is over: a table is never changed after it is published (a later
 * registration publishes a new one and leaves the old for readers still using it), so reads take no lock.
 */
struct Table {
  std::vector<const LoomExtensions::Prop*> byKey;
  std::unordered_map<std::string, std::string> propOwner;
  std::unordered_set<std::string> extensions;
  bool anyExpanding{false};
  std::vector<loom::MessageHandlerFn> channels;
  std::vector<loom::AfterLayoutFn> channelAfter;
  std::unordered_set<std::string> propDiffComponents;
  std::unordered_map<std::string, loom::VirtualizedContainer> virtualizedContainers;
  std::unordered_map<std::string, int> channelIndex;
  std::unordered_map<std::string, std::string> channelOwner;
  std::unordered_map<std::string, loom::JsCallableFn> functions;
  std::unordered_map<std::string, std::string> functionOwner;
  std::vector<loom::NodesDeletedFn> nodesDeleted;
  std::vector<loom::AfterLayoutFn> afterLayout;
};

std::mutex gMutex;
std::deque<LoomExtensions::Prop> gProps;
std::atomic<const Table*> gTable{nullptr};
std::atomic<bool> gActive{false};
std::atomic<bool> gFrozen{false};
std::atomic<bool> gWantsNodesDeleted{false};
std::atomic<bool> gWantsAfterLayout{false};

} // namespace loom_extension_detail

using namespace loom_extension_detail;

namespace loom::internal {

std::string extensionRegister(ExtensionSpec&& spec) {
  return LoomExtensions::registerExtension(std::move(spec));
}

} // namespace loom::internal

bool LoomExtensions::Prop::appliesTo(const std::string& component) const {
  if (spec.components.empty()) {
    return true;
  }
  return std::find(spec.components.begin(), spec.components.end(), component) != spec.components.end();
}

bool LoomExtensions::active() {
  return gActive.load(std::memory_order_relaxed);
}

const LoomExtensions::Prop* LoomExtensions::find(LoomPropKey key) {
  const auto* table = gTable.load(std::memory_order_acquire);
  return table != nullptr && key < table->byKey.size() ? table->byKey[key] : nullptr;
}

bool LoomExtensions::touches(const LoomProps& props) {
  for (const auto& entry : props) {
    if (LoomPropKeys::has(entry.key, kLoomKeyExtension)) {
      return true;
    }
  }
  return false;
}

std::string LoomExtensions::registerExtension(loom::internal::ExtensionSpec&& spec) {
  std::lock_guard lock(gMutex);
  if (gFrozen.load(std::memory_order_relaxed)) {
    return "Loom: the extension '" + spec.name +
        "' is defined after Loom started. Extensions are defined before the first React instance starts: from a feature "
        "package's registration or from a library's own startup.";
  }
  const auto* current = gTable.load(std::memory_order_acquire);
  auto next = current != nullptr ? std::make_unique<Table>(*current) : std::make_unique<Table>();
  if (!next->extensions.insert(spec.name).second) {
    return "Loom: the extension '" + spec.name + "' is defined twice.";
  }
  for (const auto& required : spec.requiredExtensions) {
    if (next->extensions.count(required) == 0) {
      return "Loom: the extension '" + spec.name + "' needs the extension '" + required + "', which is not defined.";
    }
  }
  std::unordered_set<std::string> names;
  for (const auto& prop : spec.props) {
    if (!names.insert(prop.name).second) {
      return "Loom: the extension '" + spec.name + "' defines the prop '" + prop.name + "' twice.";
    }
    if (const auto owner = next->propOwner.find(prop.name); owner != next->propOwner.end() && !prop.takesOver) {
      return "Loom: the prop '" + prop.name + "' is defined by the extensions '" + owner->second + "' and '" +
          spec.name + "'. The later one takes it over with takesOver().";
    }
    if (const auto key = LoomPropKeys::find(prop.name); key != 0 && key < LoomKey::FixedCount) {
      return "Loom: the extension '" + spec.name + "' defines '" + prop.name + "', which is a React Native prop.";
    }
  }
  for (const auto& [name, fn] : spec.channels) {
    if (const auto owner = next->channelOwner.find(name); owner != next->channelOwner.end()) {
      return "Loom: the channel '" + name + "' is defined by the extensions '" + owner->second + "' and '" + spec.name + "'.";
    }
  }
  for (const auto& [name, fn] : spec.functions) {
    if (const auto owner = next->functionOwner.find(name); owner != next->functionOwner.end()) {
      return "Loom: the function '" + name + "' is defined by the extensions '" + owner->second + "' and '" + spec.name + "'.";
    }
  }
  for (auto& [name, fn] : spec.channels) {
    next->channelIndex[name] = static_cast<int>(next->channels.size());
    next->channels.push_back(std::move(fn));
    next->channelAfter.emplace_back();
    next->channelOwner[name] = spec.name;
  }
  for (auto& [name, fn] : spec.afterMessages) {
    const auto found = next->channelIndex.find(name);
    if (found == next->channelIndex.end()) {
      return "Loom: the extension '" + spec.name + "' runs code after the messages of the channel '" + name + "', which no extension defines.";
    }
    next->channelAfter[static_cast<size_t>(found->second)] = std::move(fn);
  }
  for (auto& [name, fn] : spec.functions) {
    next->functions[name] = std::move(fn);
    next->functionOwner[name] = spec.name;
  }
  for (auto& [component, container] : spec.virtualizedContainers) {
    next->virtualizedContainers[component] = std::move(container);
  }
  for (auto& component : spec.propDiffComponents) {
    next->propDiffComponents.insert(component);
  }
  for (auto& fn : spec.nodesDeleted) {
    next->nodesDeleted.push_back(std::move(fn));
  }
  for (auto& fn : spec.afterLayout) {
    next->afterLayout.push_back(std::move(fn));
  }
  gWantsNodesDeleted.store(!next->nodesDeleted.empty(), std::memory_order_relaxed);
  gWantsAfterLayout.store(!next->afterLayout.empty(), std::memory_order_relaxed);
  for (auto& prop : spec.props) {
    const auto key = LoomPropKeys::idOf(prop.name);
    uint32_t flags = 0;
    if (prop.expand || prop.onAdded || prop.onChanged || prop.onRemoved) {
      flags |= kLoomKeyExtension;
      next->anyExpanding = true;
    }
    if (prop.affectsLayout) {
      flags |= kLoomKeyLayoutShape;
    }
    if (prop.repaintOnly) {
      flags |= kLoomKeyPaintLane | kLoomKeyAnimPaint;
    }
    if (!prop.needsNativeView) {
      flags |= kLoomKeyPaintWithoutView;
    } else if (prop.onAdded || prop.onChanged || prop.onRemoved) {
      flags |= kLoomKeyKeepsView;
    }
    LoomPropKeys::addFlags(key, flags);
    next->propOwner[prop.name] = spec.name;
    if (next->byKey.size() <= key) {
      next->byKey.resize(static_cast<size_t>(key) + 1, nullptr);
    }
    auto& stored = gProps.emplace_back();
    stored.spec = std::move(prop);
    stored.key = key;
    next->byKey[key] = &stored;
  }
  gActive.store(next->anyExpanding, std::memory_order_relaxed);
  gTable.store(next.release(), std::memory_order_release);
  return {};
}

namespace {
void registerFeaturesOnce() {
  static std::once_flag registered;
  std::call_once(registered, [] { loomRegisterFeatures(); });
}
} // namespace

void LoomExtensions::freeze() {
  registerFeaturesOnce();
  gFrozen.store(true, std::memory_order_relaxed);
}

void LoomExtensions::reset() {
  std::lock_guard lock(gMutex);
  gTable.store(nullptr, std::memory_order_release);
  gActive.store(false, std::memory_order_relaxed);
  gFrozen.store(false, std::memory_order_relaxed);
  gWantsNodesDeleted.store(false, std::memory_order_relaxed);
  gWantsAfterLayout.store(false, std::memory_order_relaxed);
}

bool LoomExtensions::extend(
    LoomNodeExtensions& state,
    SurfaceId surface,
    Tag tag,
    const std::string& component,
    const LoomProps& nodeProps,
    const LoomProps& patch,
    const loom::Environment& env,
    LoomProps& add) {
  bool any = false;
  const loom::NodeRef node{surface, tag};

  // A key the element now sets itself is its own again; one an `Over` expansion owns is set back.
  if (!state.owner.empty()) {
    for (const auto& entry : patch) {
      const auto owner = state.owner.find(entry.key);
      if (owner == state.owner.end()) {
        continue;
      }
      if (!owner->second.over) {
        state.owner.erase(owner);
        continue;
      }
      const auto emitted = state.emitted.find(owner->second.source);
      if (emitted != state.emitted.end()) {
        if (const auto* value = emitted->second.get(entry.key)) {
          add.set(entry.key, *value);
          any = true;
        }
      }
    }
  }

  for (const auto& entry : patch) {
    if (!LoomPropKeys::has(entry.key, kLoomKeyExtension)) {
      continue;
    }
    const auto* prop = find(entry.key);
    if (prop == nullptr || !prop->appliesTo(component)) {
      continue;
    }
    const auto& spec = prop->spec;
    const auto* before = nodeProps.get(entry.key);
    const bool had = before != nullptr && !before->isNull();
    const bool has = !entry.value.isNull();
    if (has && had) {
      if (*before == entry.value) {
        continue;
      }
      if (spec.onChanged) {
        spec.onChanged(node, *before, entry.value);
      }
    } else if (has) {
      if (spec.onAdded) {
        spec.onAdded(node, entry.value);
      }
    } else if (had && spec.onRemoved) {
      spec.onRemoved(node);
    }
    if (!spec.expand) {
      continue;
    }

    loom::ExpandedProps emit;
    if (has) {
      spec.expand(entry.value, env, emit);
    }
    const LoomProps& next = emit.props();
    LoomProps& previous = state.emitted[entry.key];
    for (const auto& old : previous) {
      if (next.contains(old.key)) {
        continue;
      }
      const auto owner = state.owner.find(old.key);
      if (owner != state.owner.end() && owner->second.source == entry.key) {
        add.set(old.key, nullptr);
        state.owner.erase(owner);
        any = true;
      }
    }
    const bool over = spec.precedence == loom::Precedence::AboveElementProps;
    for (const auto& emitted : next) {
      if (!over) {
        const auto* existing = nodeProps.get(emitted.key);
        const bool explicitlySet = patch.contains(emitted.key) ||
            (existing != nullptr && !existing->isNull() && state.owner.find(emitted.key) == state.owner.end());
        if (explicitlySet) {
          continue;
        }
      }
      add.set(emitted.key, emitted.value);
      state.owner[emitted.key] = {entry.key, over};
      any = true;
    }
    previous = next;
  }
  return any;
}

namespace {

/** The `NodeTree` of one surface over its renderer. */
class RendererTreeAccess final : public loom::internal::NodeTreeAccess {
 public:
  RendererTreeAccess(LoomExtensionSurface& surface, LoomRenderer& renderer) : surface_(surface), renderer_(renderer) {}

  SurfaceId surface() const override {
    return surface_.surface;
  }
  Tag rootTag() const override {
    return renderer_.rootTag();
  }
  bool componentNameOf(Tag tag, std::string& name) const override {
    return renderer_.componentNameOf(tag, name);
  }
  const loom::Props* propsOf(Tag tag) const override {
    return renderer_.propsOf(tag);
  }
  std::vector<Tag> childrenOf(Tag tag) const override {
    return renderer_.childrenOf(tag);
  }
  bool layoutSizeOf(Tag tag, float& width, float& height) const override {
    return renderer_.layoutSizeOf(tag, width, height);
  }
  bool layoutIsRtl(Tag tag) const override {
    return renderer_.layoutIsRtl(tag);
  }
  bool measureSubtree(Tag tag, float crossSize, bool horizontal, float& width, float& height) override {
    return renderer_.layoutRow(tag, crossSize, horizontal, width, height);
  }
  void updateProps(Tag tag, const loom::Props& patch) override {
    renderer_.cloneNodeWithNewProps(tag, patch);
  }
  void setText(Tag tag, std::string text) override {
    renderer_.updateRawText(tag, std::move(text));
  }
  bool removeChild(Tag parent, Tag child) override {
    return renderer_.removeChildTag(parent, child);
  }
  void sendEvent(Tag tag, const std::string& name, folly::dynamic payload) override {
    renderer_.emitEvent(tag, name, std::move(payload));
  }
  std::vector<Tag> takeRestoredChildren(Tag tag) override {
    return renderer_.takeRestoredChildren(tag);
  }
  void applyChanges() override {
    const auto root = renderer_.rootTag();
    renderer_.completeRoot(root, renderer_.childrenOf(root));
  }
  std::shared_ptr<void> surfaceState(const std::string& key, const std::function<std::shared_ptr<void>()>& make) override {
    auto& slot = surface_.state[key];
    if (slot == nullptr) {
      slot = make();
    }
    return slot;
  }
  loom::CommitThreadPoster commitThreadPoster() override {
    std::weak_ptr<LoomExtensionSurface> weak = surface_.weak_from_this();
    return [weak](std::function<void(loom::NodeTree&)> task) {
      const auto surface = weak.lock();
      if (surface == nullptr || !surface->submit) {
        return;
      }
      surface->submit([weak, task = std::move(task)] {
        const auto surface = weak.lock();
        if (surface == nullptr || surface->renderer == nullptr) {
          return;
        }
        RendererTreeAccess access(*surface, *surface->renderer);
        loom::NodeTree tree(access);
        task(tree);
      });
    };
  }

 private:
  LoomExtensionSurface& surface_;
  LoomRenderer& renderer_;
};

} // namespace

int LoomExtensions::channelIndex(const std::string& name) {
  const auto* table = gTable.load(std::memory_order_acquire);
  if (table == nullptr) {
    return -1;
  }
  const auto found = table->channelIndex.find(name);
  return found == table->channelIndex.end() ? -1 : found->second;
}

void LoomExtensions::deliver(
    int index,
    LoomExtensionSurface& surface,
    LoomRenderer& renderer,
    const loom::ChannelMessage& message) {
  const auto* table = gTable.load(std::memory_order_acquire);
  if (table == nullptr || index < 0 || static_cast<size_t>(index) >= table->channels.size()) {
    return;
  }
  RendererTreeAccess access(surface, renderer);
  loom::NodeTree tree(access);
  table->channels[static_cast<size_t>(index)](tree, message);
}

void LoomExtensions::deliverAll(
    LoomExtensionSurface& surface,
    LoomRenderer& renderer,
    const std::vector<std::pair<int32_t, loom::ChannelMessage>>& messages) {
  if (messages.empty()) {
    return;
  }
  const auto* table = gTable.load(std::memory_order_acquire);
  if (table == nullptr) {
    return;
  }
  RendererTreeAccess access(surface, renderer);
  loom::NodeTree tree(access);
  std::vector<int32_t> touched;
  for (const auto& [index, message] : messages) {
    if (index < 0 || static_cast<size_t>(index) >= table->channels.size()) {
      continue;
    }
    table->channels[static_cast<size_t>(index)](tree, message);
    if (std::find(touched.begin(), touched.end(), index) == touched.end()) {
      touched.push_back(index);
    }
  }
  for (const auto index : touched) {
    if (table->channelAfter[static_cast<size_t>(index)]) {
      table->channelAfter[static_cast<size_t>(index)](tree);
    }
  }
}

void LoomExtensions::withTree(
    LoomExtensionSurface& surface,
    LoomRenderer& renderer,
    const std::function<void(loom::NodeTree&)>& work) {
  RendererTreeAccess access(surface, renderer);
  loom::NodeTree tree(access);
  work(tree);
}

void LoomExtensions::attach(LoomExtensionSurface& surface, LoomRenderer& renderer) {
  surface.renderer = &renderer;
  if (!gWantsAfterLayout.load(std::memory_order_relaxed) || surface.afterLayoutRenderer == &renderer) {
    return;
  }
  surface.afterLayoutRenderer = &renderer;
  renderer.setExtensionAfterCommit([weak = surface.weak_from_this(), &renderer] {
    const auto surface = weak.lock();
    const auto* table = gTable.load(std::memory_order_acquire);
    if (surface == nullptr || table == nullptr) {
      return;
    }
    RendererTreeAccess access(*surface, renderer);
    loom::NodeTree tree(access);
    for (const auto& fn : table->afterLayout) {
      fn(tree);
    }
  });
}

const loom::VirtualizedContainer* LoomExtensions::virtualizedContainer(const std::string& component) {
  const auto* table = gTable.load(std::memory_order_acquire);
  if (table == nullptr) {
    return nullptr;
  }
  const auto found = table->virtualizedContainers.find(component);
  return found == table->virtualizedContainers.end() ? nullptr : &found->second;
}

bool LoomExtensions::takesPropDiffs(const std::string& component) {
  const auto* table = gTable.load(std::memory_order_acquire);
  return table != nullptr && table->propDiffComponents.count(component) != 0;
}

bool LoomExtensions::wantsNodesDeleted() {
  return gWantsNodesDeleted.load(std::memory_order_relaxed);
}

void LoomExtensions::nodesDeleted(
    LoomExtensionSurface& surface,
    LoomRenderer& renderer,
    const std::vector<Tag>& tags) {
  const auto* table = gTable.load(std::memory_order_acquire);
  if (table == nullptr) {
    return;
  }
  RendererTreeAccess access(surface, renderer);
  loom::NodeTree tree(access);
  for (const auto& fn : table->nodesDeleted) {
    fn(tree, tags);
  }
}

bool LoomExtensions::callFunction(const std::string& name, const std::vector<LoomValue>& args, LoomValue& result) {
  // JavaScript can call a function before the first renderer starts.
  registerFeaturesOnce();
  const auto* table = gTable.load(std::memory_order_acquire);
  if (table == nullptr) {
    return false;
  }
  const auto found = table->functions.find(name);
  if (found == table->functions.end()) {
    return false;
  }
  result = found->second(args);
  return true;
}

void LoomExtensions::nodeDeleted(
    SurfaceId surface,
    Tag tag,
    const std::string& component,
    const LoomProps& nodeProps) {
  const loom::NodeRef node{surface, tag};
  for (const auto& entry : nodeProps) {
    if (entry.value.isNull() || !LoomPropKeys::has(entry.key, kLoomKeyExtension)) {
      continue;
    }
    const auto* prop = find(entry.key);
    if (prop != nullptr && prop->spec.onRemoved && prop->appliesTo(component)) {
      prop->spec.onRemoved(node);
    }
  }
}

} // namespace facebook::react
