/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomLibraries.h"
#include <react/renderer/loom/core/LoomFunction.h>

#include "LoomInteraction.h"
#include "LoomMountHooks.h"
#include "LoomRenderer.h"

#include <react/renderer/loom/mounting/LoomMountBatch.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_set>

namespace facebook::react {

namespace loom_library_detail {

struct Commit {
  loom::internal::CommitSpec spec;
  std::vector<LoomPropKey> keys;
  std::vector<int> channels;
};

/**
 * Definitions by key, settled once registration is over: a table is never changed after it is published (a later
 * definition publishes a new one and leaves the old for readers still using it), so reads take no lock.
 */
struct Table {
  std::vector<const LoomLibraries::Prop*> byKey;
  std::unordered_map<std::string, std::string> propOwner;
  std::unordered_set<std::string> libraries;
  bool anyProps{false};
  std::vector<loom::ChannelHandler> channels;
  std::unordered_map<std::string, int> channelIndex;
  std::unordered_map<std::string, std::string> channelOwner;
  std::vector<Commit> commits;
  std::unordered_map<std::string, loom::ComponentTraits> traits;
  std::unordered_map<std::string, loom::LayoutFn> layouts;
  std::unordered_map<std::string, loom::Persistence> persistence;
  std::vector<LoomPropKey> layoutKeys;
  bool wantsPhase[6]{};
};

std::mutex gMutex;
std::deque<LoomLibraries::Prop> gProps;
std::atomic<const Table*> gTable{nullptr};
std::atomic<bool> gActive{false};
std::atomic<bool> gFrozen{false};
std::atomic<bool> gWantsChanges{false};
std::atomic<bool> gAnyLayouts{false};

const Table* table() {
  return gTable.load(std::memory_order_acquire);
}

size_t phaseIndex(loom::CommitPhase phase) {
  return static_cast<size_t>(phase);
}

} // namespace loom_library_detail

using namespace loom_library_detail;

namespace loom::internal {
std::string define(Definitions&& definitions) {
  return LoomLibraries::define(std::move(definitions));
}
} // namespace loom::internal

namespace loom {
std::optional<int> setting(std::string_view name) {
  char buffer[64];
  if (name.size() >= sizeof(buffer)) {
    return std::nullopt;
  }
  name.copy(buffer, name.size());
  buffer[name.size()] = '\0';
  const auto id = LoomSettings::find(buffer);
  if (id >= LoomSettingId::Count) {
    return std::nullopt;
  }
  return LoomSettings::compiledIn(id) ? LoomSettings::get(id) : 0;
}

Environment currentEnvironment() {
  const auto media = LoomMediaState::current();
  Environment env;
  env.dark = media.colorScheme == 2;
  env.reduceMotion = media.reduceMotion;
  return env;
}

namespace ValueTypes {
std::optional<PropValue> interpolate(PropKey key, const PropValue& from, const PropValue& to, double t) {
  const auto* type = LoomLibraries::valueTypeOf(key);
  if (type == nullptr || !type->interpolate) {
    return std::nullopt;
  }
  return type->interpolate(from, to, t);
}
std::optional<folly::dynamic> encode(PropKey key, const PropValue& value) {
  const auto* type = LoomLibraries::valueTypeOf(key);
  if (type == nullptr || !type->encode) {
    return std::nullopt;
  }
  return type->encode(value);
}
std::optional<PropValue> decode(PropKey key, const folly::dynamic& data) {
  const auto* type = LoomLibraries::valueTypeOf(key);
  if (type == nullptr || !type->decode) {
    return std::nullopt;
  }
  return type->decode(data);
}
} // namespace ValueTypes

void syncNextCommit() {
  LoomMountHooks::syncNextCommit();
}
void keepPreviousFrames(bool keep) {
  loomNextLayoutAnimationArmed().store(keep, std::memory_order_relaxed);
}
bool keepsPreviousFrames() {
  return loomNextLayoutAnimationArmed().load(std::memory_order_relaxed);
}
} // namespace loom

bool LoomLibraries::Prop::appliesTo(const std::string& component, const std::string& host) const {
  if (spec.components.empty()) {
    return true;
  }
  for (const auto& name : spec.components) {
    if (name == component || (!host.empty() && name == host)) {
      return true;
    }
  }
  return false;
}

bool LoomLibraries::active() {
  return gActive.load(std::memory_order_relaxed);
}

const LoomLibraries::Prop* LoomLibraries::find(LoomPropKey key) {
  const auto* current = table();
  return current != nullptr && key < current->byKey.size() ? current->byKey[key] : nullptr;
}

const loom::ValueType* LoomLibraries::valueTypeOf(LoomPropKey key) {
  const auto* prop = find(key);
  return prop != nullptr ? prop->spec.valueType.get() : nullptr;
}

bool LoomLibraries::touches(const LoomProps& props) {
  for (const auto& entry : props) {
    if (LoomPropKeys::has(entry.key, kLoomKeyLibrary)) {
      return true;
    }
  }
  return false;
}

namespace {

void installMountHooks(loom::internal::Definitions& definitions) {
  for (auto& callback : definitions.beforeMount) {
    LoomMountHooks::Hooks hooks;
    hooks.before = [callback = std::move(callback)](
                       LoomMountHost& host,
                       SurfaceId surface,
                       LoomMountBatch& batch,
                       const LoomLayoutAnimationGeometry* geometry) -> std::shared_ptr<void> {
      const loom::MountHost mountHost(host);
      loom::MountBatch view(&batch);
      const loom::MountGeometry mountGeometry(geometry);
      auto after = callback(mountHost, surface, view, mountGeometry);
      if (!after) {
        return nullptr;
      }
      return std::make_shared<LoomFunction<void()>>(std::move(after));
    };
    hooks.after = [](const std::shared_ptr<void>& token) {
      if (token != nullptr) {
        (*std::static_pointer_cast<LoomFunction<void()>>(token))();
      }
    };
    LoomMountHooks::add(std::move(hooks));
  }
  for (auto& callback : definitions.textPatches) {
    LoomMountHooks::Hooks hooks;
    hooks.rewriteTextProps = [callback = std::move(callback)](
                                 LoomMountHost& host,
                                 SurfaceId surface,
                                 Tag tag,
                                 const LoomProps& current,
                                 const LoomProps& patch) -> std::optional<LoomProps> {
      const loom::MountHost mountHost(host);
      auto rewritten = callback(
          mountHost,
          surface,
          tag,
          reinterpret_cast<const loom::Props&>(current),
          reinterpret_cast<const loom::Props&>(patch));
      if (!rewritten) {
        return std::nullopt;
      }
      return std::move(rewritten->internalProps());
    };
    LoomMountHooks::add(std::move(hooks));
  }
}

} // namespace

std::string LoomLibraries::define(loom::internal::Definitions&& spec) {
  std::lock_guard lock(gMutex);
  if (gFrozen.load(std::memory_order_relaxed)) {
    return "Loom: '" + spec.name +
        "' is defined after Loom started. Libraries define what they add before the first React instance starts: from "
        "a package's registration or from the library's own startup.";
  }
  const auto* current = table();
  auto next = current != nullptr ? std::make_unique<Table>(*current) : std::make_unique<Table>();
  if (!next->libraries.insert(spec.name).second) {
    return "Loom: '" + spec.name + "' is defined twice.";
  }
  std::unordered_set<std::string> names;
  for (const auto& prop : spec.props) {
    if (!names.insert(prop.name).second) {
      return "Loom: '" + spec.name + "' defines the prop '" + prop.name + "' twice.";
    }
    if (const auto owner = next->propOwner.find(prop.name); owner != next->propOwner.end() && !prop.takesOver) {
      return "Loom: the prop '" + prop.name + "' is defined by '" + owner->second + "' and '" + spec.name +
          "'. The later one takes it over with takesOver().";
    }
    if (const auto key = LoomPropKeys::find(prop.name); key != 0 && key < LoomKey::FixedCount) {
      return "Loom: '" + spec.name + "' defines '" + prop.name + "', which is a React Native prop.";
    }
  }
  for (const auto& [name, fn] : spec.channels) {
    if (const auto owner = next->channelOwner.find(name); owner != next->channelOwner.end()) {
      return "Loom: the channel '" + name + "' is defined by '" + owner->second + "' and '" + spec.name + "'.";
    }
  }
  for (const auto& [name, fn] : spec.layouts) {
    if (next->layouts.count(name) != 0) {
      return "Loom: the layout '" + name + "' is defined twice ('" + spec.name + "').";
    }
  }
  for (auto& [name, fn] : spec.channels) {
    next->channelIndex[name] = static_cast<int>(next->channels.size());
    next->channels.push_back(std::move(fn));
    next->channelOwner[name] = spec.name;
  }
  for (auto& commit : spec.commits) {
    Commit stored;
    for (const auto& key : commit.filter.keys) {
      stored.keys.push_back(LoomPropKeys::idOf(key));
    }
    for (const auto& channel : commit.filter.channels) {
      const auto found = next->channelIndex.find(channel);
      if (found == next->channelIndex.end()) {
        return "Loom: '" + spec.name + "' runs code after the messages of the channel '" + channel +
            "', which no library defines.";
      }
      stored.channels.push_back(found->second);
    }
    next->wantsPhase[phaseIndex(commit.phase)] = true;
    stored.spec = std::move(commit);
    next->commits.push_back(std::move(stored));
  }
  for (auto& [component, traits] : spec.traits) {
    next->traits[component] = std::move(traits);
  }
  for (auto& [name, fn] : spec.layouts) {
    next->layouts[name] = std::move(fn);
  }
  for (auto& [component, persistence] : spec.persistence) {
    next->persistence[component] = std::move(persistence);
  }
  for (auto& prop : spec.props) {
    const auto key = LoomPropKeys::idOf(prop.name);
    uint32_t flags = 0;
    if (prop.expand || prop.onChange || prop.valueType) {
      flags |= kLoomKeyLibrary;
      next->anyProps = true;
    }
    if (prop.layout) {
      flags |= kLoomKeyLayoutShape;
    }
    if (prop.selectsLayout) {
      flags |= kLoomKeySelectsLayout;
      next->layoutKeys.push_back(key);
    }
    if (prop.repaintOnly) {
      flags |= kLoomKeyPaintLane | kLoomKeyAnimPaint;
    }
    if (!prop.needsNativeView) {
      flags |= kLoomKeyPaintWithoutView;
    } else if (prop.onChange) {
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
  installMountHooks(spec);
  bool changes = false;
  for (const auto& commit : next->commits) {
    const auto phase = commit.spec.phase;
    changes = changes || phase == loom::CommitPhase::BeforeLayout || phase == loom::CommitPhase::LayoutDone ||
        phase == loom::CommitPhase::NodesDeleted || phase == loom::CommitPhase::MessagesDelivered;
  }
  gWantsChanges.store(changes, std::memory_order_relaxed);
  gAnyLayouts.store(!next->layouts.empty(), std::memory_order_relaxed);
  gActive.store(next->anyProps, std::memory_order_relaxed);
  gTable.store(next.release(), std::memory_order_release);
  return {};
}

void LoomLibraries::registerInstalled() {
  static std::once_flag registered;
  std::call_once(registered, [] {
    loomRegisterLayoutAnimation();
    loomRegisterFeatures();
  });
}

void LoomLibraries::freeze() {
  registerInstalled();
  gFrozen.store(true, std::memory_order_relaxed);
}

void LoomLibraries::reset() {
  std::lock_guard lock(gMutex);
  gTable.store(nullptr, std::memory_order_release);
  gActive.store(false, std::memory_order_relaxed);
  gFrozen.store(false, std::memory_order_relaxed);
  gWantsChanges.store(false, std::memory_order_relaxed);
  gAnyLayouts.store(false, std::memory_order_relaxed);
  LoomMountHooks::reset();
}

bool LoomLibraries::extend(
    LoomNodeLibraries& state,
    SurfaceId surface,
    Tag tag,
    const std::string& component,
    const std::string& host,
    const LoomProps& nodeProps,
    const LoomProps& patch,
    const loom::Environment& env,
    LoomProps& add) {
  bool any = false;
  const loom::NodeRef node{surface, tag};

  // A key the element now sets itself is its own again; one an `Above` expansion owns is set back.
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

  static const loom::PropValue kNull;
  for (const auto& entry : patch) {
    if (!LoomPropKeys::has(entry.key, kLoomKeyLibrary)) {
      continue;
    }
    const auto* prop = find(entry.key);
    if (prop == nullptr || !prop->appliesTo(component, host)) {
      continue;
    }
    const auto& spec = prop->spec;
    const auto& raw = reinterpret_cast<const loom::PropValue&>(entry.value);
    // A typed key keeps its parsed value; the node then compares and stores that.
    loom::PropValue parsed;
    const loom::PropValue* value = &raw;
    if (spec.valueType != nullptr && spec.valueType->parse && !raw.isNull()) {
      auto result = spec.valueType->parse(raw);
      parsed = result.has_value() ? std::move(*result) : loom::PropValue();
      add.set(entry.key, parsed.internalValue());
      any = true;
      value = &parsed;
    }
    const auto* beforeRaw = nodeProps.get(entry.key);
    const auto* before = reinterpret_cast<const loom::PropValue*>(beforeRaw);
    const bool had = before != nullptr && !before->isNull();
    const bool has = !value->isNull();
    if (has && had) {
      const bool same = spec.valueType != nullptr && spec.valueType->equal ? spec.valueType->equal(*before, *value)
                                                                            : *before == *value;
      if (same) {
        continue;
      }
    }
    if ((has || had) && spec.onChange) {
      spec.onChange(node, had ? *before : kNull, has ? *value : kNull);
    }
    if (!spec.expand) {
      continue;
    }

    loom::ExpandedProps emit;
    if (has) {
      spec.expand(*value, env, emit);
    }
    const LoomProps& next = emit.props().internalProps();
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
    const bool over = spec.precedence == loom::Precedence::Above;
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

void LoomLibraries::nodeDeleted(SurfaceId surface, Tag tag, const std::string& component, const LoomProps& nodeProps) {
  static const loom::PropValue kNull;
  const loom::NodeRef node{surface, tag};
  for (const auto& entry : nodeProps) {
    if (entry.value.isNull() || !LoomPropKeys::has(entry.key, kLoomKeyLibrary)) {
      continue;
    }
    const auto* prop = find(entry.key);
    if (prop != nullptr && prop->spec.onChange && prop->appliesTo(component, {})) {
      prop->spec.onChange(node, reinterpret_cast<const loom::PropValue&>(entry.value), kNull);
    }
  }
}

namespace {

/** The `NodeTree` of one surface over its renderer. */
class RendererTreeAccess final : public loom::internal::NodeTreeAccess {
 public:
  RendererTreeAccess(LoomLibrarySurface& surface, LoomRenderer& renderer) : surface_(surface), renderer_(renderer) {}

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
    return reinterpret_cast<const loom::Props*>(renderer_.propsOf(tag));
  }
  std::vector<Tag> childrenOf(Tag tag) const override {
    return renderer_.childrenOf(tag);
  }
  Tag parentOf(Tag tag) const override {
    return renderer_.parentOf(tag);
  }
  bool layoutSizeOf(Tag tag, float& width, float& height) const override {
    return renderer_.layoutSizeOf(tag, width, height);
  }
  bool frameOf(Tag tag, loom::Frame& frame) const override {
    return renderer_.layoutFrameOf(tag, frame.x, frame.y, frame.width, frame.height);
  }
  bool layoutIsRtl(Tag tag) const override {
    return renderer_.layoutIsRtl(tag);
  }
  bool measureSubtree(Tag tag, float crossSize, bool horizontal, float& width, float& height) override {
    return renderer_.layoutRow(tag, crossSize, horizontal, width, height);
  }
  bool measure(Tag tag, const loom::Constraints& c, loom::LayoutSize& size) override {
    return renderer_.measureDetached(tag, c.minWidth, c.maxWidth, c.minHeight, c.maxHeight, size.width, size.height);
  }
  void updateProps(Tag tag, const loom::Props& patch) override {
    renderer_.cloneNodeWithNewProps(tag, patch.internalProps());
  }
  void setText(Tag tag, std::string text) override {
    renderer_.updateRawText(tag, std::move(text));
  }
  bool insertChild(Tag parent, Tag child, Tag before) override {
    return renderer_.insertChildTag(parent, child, before);
  }
  bool removeChild(Tag parent, Tag child) override {
    return renderer_.removeChildTag(parent, child);
  }
  Tag instantiate(Tag templateTag) override {
    return renderer_.instantiateSubtree(templateTag);
  }
  bool detach(Tag tag) override {
    return renderer_.detachRetained(tag);
  }
  void release(Tag tag) override {
    renderer_.releaseRetained(tag);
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
  loom::CommitPoster poster() override {
    std::weak_ptr<LoomLibrarySurface> weak = surface_.weak_from_this();
    return [weak](LoomFunction<void(loom::NodeTree&)> task) {
      const auto surface = weak.lock();
      if (surface == nullptr || !surface->submit) {
        return;
      }
      surface->submit([weak, task = std::move(task)] {
        const auto surface = weak.lock();
        if (surface == nullptr) {
          return;
        }
        std::lock_guard guard(surface->mutex);
        if (surface->renderer == nullptr) {
          return;
        }
        RendererTreeAccess access(*surface, *surface->renderer);
        loom::NodeTree tree(access);
        task(tree);
      });
    };
  }

 private:
  LoomLibrarySurface& surface_;
  LoomRenderer& renderer_;
};

bool matchesComponent(const Commit& commit, LoomRenderer& renderer, Tag tag, std::string* known = nullptr) {
  if (commit.spec.filter.components.empty()) {
    return true;
  }
  std::string name;
  if (known != nullptr) {
    name = *known;
  } else if (!renderer.componentNameOf(tag, name)) {
    return false;
  }
  const auto& components = commit.spec.filter.components;
  return std::find(components.begin(), components.end(), name) != components.end();
}

/** The change set of `changes` that `commit`'s filter lets through; false when nothing matches and it has a filter. */
bool changeSetFor(const Commit& commit, LoomRenderer& renderer, const LoomCommitChanges& changes, loom::ChangeSet& out) {
  const bool filtered = !commit.spec.filter.components.empty() || !commit.keys.empty();
  const auto keyMatches = [&](const std::vector<LoomPropKey>& keys) {
    if (commit.keys.empty()) {
      return true;
    }
    for (const auto key : keys) {
      if (std::find(commit.keys.begin(), commit.keys.end(), key) != commit.keys.end()) {
        return true;
      }
    }
    return false;
  };
  const auto propsMatch = [&](Tag tag) {
    if (commit.keys.empty()) {
      return true;
    }
    const auto* props = renderer.propsOf(tag);
    if (props == nullptr) {
      return false;
    }
    for (const auto key : commit.keys) {
      if (props->contains(key)) {
        return true;
      }
    }
    return false;
  };
  for (const auto tag : changes.created) {
    if (matchesComponent(commit, renderer, tag) && propsMatch(tag)) {
      out.created.push_back(tag);
    }
  }
  for (const auto& [tag, keys] : changes.updated) {
    if (matchesComponent(commit, renderer, tag) && keyMatches(keys)) {
      out.updated.push_back({tag, keys});
    }
  }
  for (const auto tag : changes.moved) {
    if (matchesComponent(commit, renderer, tag) && propsMatch(tag)) {
      out.moved.push_back(tag);
    }
  }
  for (const auto& [tag, component] : changes.deleted) {
    auto name = component;
    if (matchesComponent(commit, renderer, tag, &name)) {
      out.deleted.push_back(tag);
    }
  }
  if (!filtered) {
    return true;
  }
  return !out.created.empty() || !out.updated.empty() || !out.moved.empty() || !out.deleted.empty();
}

void runPhase(
    loom::CommitPhase phase,
    LoomLibrarySurface& surface,
    LoomRenderer& renderer,
    const std::vector<int>* touchedChannels = nullptr) {
  const auto* current = table();
  if (current == nullptr || !current->wantsPhase[phaseIndex(phase)]) {
    return;
  }
  std::lock_guard guard(surface.mutex);
  static const LoomCommitChanges kNone;
  const auto* changes = renderer.libraryChanges();
  const auto& recorded = changes != nullptr ? *changes : kNone;
  RendererTreeAccess access(surface, renderer);
  loom::NodeTree tree(access);
  for (const auto& commit : current->commits) {
    if (commit.spec.phase != phase) {
      continue;
    }
    if (phase == loom::CommitPhase::MessagesDelivered && !commit.channels.empty()) {
      bool any = false;
      for (const auto channel : commit.channels) {
        any = any ||
            (touchedChannels != nullptr &&
             std::find(touchedChannels->begin(), touchedChannels->end(), channel) != touchedChannels->end());
      }
      if (!any) {
        continue;
      }
    }
    loom::ChangeSet set;
    if (phase == loom::CommitPhase::SurfaceStarted || phase == loom::CommitPhase::SurfaceStopped) {
      commit.spec.callback(tree, set);
      continue;
    }
    if (!changeSetFor(commit, renderer, recorded, set)) {
      continue;
    }
    if (phase == loom::CommitPhase::NodesDeleted && set.deleted.empty()) {
      continue;
    }
    commit.spec.callback(tree, set);
  }
}

} // namespace

int LoomLibraries::channelIndex(const std::string& name) {
  const auto* current = table();
  if (current == nullptr) {
    return -1;
  }
  const auto found = current->channelIndex.find(name);
  return found == current->channelIndex.end() ? -1 : found->second;
}

void LoomLibraries::deliver(
    int index,
    LoomLibrarySurface& surface,
    LoomRenderer& renderer,
    const loom::ChannelMessage& message) {
  const auto* current = table();
  if (current == nullptr || index < 0 || static_cast<size_t>(index) >= current->channels.size()) {
    return;
  }
  std::lock_guard guard(surface.mutex);
  RendererTreeAccess access(surface, renderer);
  loom::NodeTree tree(access);
  current->channels[static_cast<size_t>(index)](tree, message);
}

void LoomLibraries::deliverAll(
    LoomLibrarySurface& surface,
    LoomRenderer& renderer,
    const std::vector<std::pair<int32_t, loom::ChannelMessage>>& messages) {
  if (messages.empty()) {
    return;
  }
  const auto* current = table();
  if (current == nullptr) {
    return;
  }
  std::vector<int> touched;
  std::lock_guard guard(surface.mutex);
  {
    RendererTreeAccess access(surface, renderer);
    loom::NodeTree tree(access);
    for (const auto& [index, message] : messages) {
      if (index < 0 || static_cast<size_t>(index) >= current->channels.size()) {
        continue;
      }
      current->channels[static_cast<size_t>(index)](tree, message);
      if (std::find(touched.begin(), touched.end(), index) == touched.end()) {
        touched.push_back(index);
      }
    }
  }
  runPhase(loom::CommitPhase::MessagesDelivered, surface, renderer, &touched);
}

void LoomLibraries::withTree(
    LoomLibrarySurface& surface,
    LoomRenderer& renderer,
    const LoomFunction<void(loom::NodeTree&)>& work) {
  std::lock_guard guard(surface.mutex);
  RendererTreeAccess access(surface, renderer);
  loom::NodeTree tree(access);
  work(tree);
}

void LoomLibraries::attach(LoomLibrarySurface& surface, LoomRenderer& renderer) {
  surface.renderer = &renderer;
  const auto* current = table();
  if (current == nullptr || surface.hookedRenderer == &renderer) {
    return;
  }
  surface.hookedRenderer = &renderer;
  if (gWantsChanges.load(std::memory_order_relaxed)) {
    renderer.recordLibraryChanges(true);
  }
  std::weak_ptr<LoomLibrarySurface> weak = surface.weak_from_this();
  if (current->wantsPhase[phaseIndex(loom::CommitPhase::BeforeLayout)]) {
    renderer.setLibraryBeforeLayout([weak, &renderer] {
      if (const auto locked = weak.lock()) {
        runPhase(loom::CommitPhase::BeforeLayout, *locked, renderer);
      }
    });
  }
  if (current->wantsPhase[phaseIndex(loom::CommitPhase::LayoutDone)] ||
      current->wantsPhase[phaseIndex(loom::CommitPhase::NodesDeleted)] || gWantsChanges.load(std::memory_order_relaxed)) {
    renderer.setLibraryAfterCommit([weak, &renderer] {
      const auto locked = weak.lock();
      if (locked == nullptr) {
        return;
      }
      runPhase(loom::CommitPhase::LayoutDone, *locked, renderer);
      runPhase(loom::CommitPhase::NodesDeleted, *locked, renderer);
      renderer.clearLibraryChanges();
    });
  }
  if (!surface.started) {
    surface.started = true;
    runPhase(loom::CommitPhase::SurfaceStarted, surface, renderer);
  }
}

void LoomLibraries::detach(LoomLibrarySurface& surface) {
  std::lock_guard guard(surface.mutex);
  if (surface.renderer != nullptr && surface.started) {
    runPhase(loom::CommitPhase::SurfaceStopped, surface, *surface.renderer);
  }
  surface.state.clear();
  surface.renderer = nullptr;
  surface.hookedRenderer = nullptr;
  surface.started = false;
}

bool LoomLibraries::wantsChanges() {
  return gWantsChanges.load(std::memory_order_relaxed);
}

bool LoomLibraries::takesPropDiffs(const std::string& component) {
  const auto* current = table();
  if (current == nullptr) {
    return false;
  }
  const auto found = current->traits.find(component);
  return found != current->traits.end() && found->second.takesPropDiffs;
}

const loom::Persistence* LoomLibraries::persistence(const std::string& component) {
  const auto* current = table();
  if (current == nullptr) {
    return nullptr;
  }
  const auto found = current->persistence.find(component);
  return found == current->persistence.end() ? nullptr : &found->second;
}

bool LoomLibraries::anyLayouts() {
  return gAnyLayouts.load(std::memory_order_relaxed);
}

const loom::LayoutFn* LoomLibraries::layoutOf(const std::string& component, const LoomProps& props) {
  const auto* current = table();
  if (current == nullptr || current->layouts.empty()) {
    return nullptr;
  }
  for (const auto key : current->layoutKeys) {
    if (const auto* value = props.get(key); value != nullptr && value->isString()) {
      if (const auto found = current->layouts.find(value->getString()); found != current->layouts.end()) {
        return &found->second;
      }
    }
  }
  const auto traits = current->traits.find(component);
  if (traits == current->traits.end() || traits->second.layout.empty()) {
    return nullptr;
  }
  const auto found = current->layouts.find(traits->second.layout);
  return found == current->layouts.end() ? nullptr : &found->second;
}

} // namespace facebook::react
