/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// The library API (react/loom/Loom.h) on top of Loom's renderer: reads and prop writes go through
// LoomBinding's `api*` entry points; frame and commit notifications are fed by LoomBinding.cpp.

// Only the Loom renderer build has the library API; a loom.renderer=false build compiles this file empty.
#if LOOM_RENDERER

#include "../../../loom/Loom.h"
#include <react/renderer/loom/core/LoomFunction.h>

#include <cmath>

#include <react/renderer/animationbackend/LoomAnimatedProps.h>
#include <react/renderer/loom/binding/LoomBinding.h>
#include <react/renderer/loom/core/LoomInteraction.h>
#include <react/renderer/runtimescheduler/LoomFrameMonitor.h>
#include <react/renderer/loom/core/LoomSources.h>
#include <algorithm>
#include <react/renderer/loom/core/LoomValues.h>
#include <react/renderer/loom/host/LoomHost.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <glog/logging.h>

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "LoomApiInternal.h"

namespace facebook::react::loom {

namespace internal {

// ---- Instance ---------------------------------------------------------------------------------------

std::shared_ptr<Instance> Instance::in(const ContextContainer& container) {
  if (auto found = container.find<std::shared_ptr<Instance>>(kContextKey)) {
    return *found;
  }
  // `insert` keeps an existing entry, so two threads racing here end up with the same instance.
  container.insert(kContextKey, std::make_shared<Instance>());
  return container.at<std::shared_ptr<Instance>>(kContextKey);
}

void Instance::attach(std::weak_ptr<LoomBinding::Lifetime> lifetime) {
  std::lock_guard lock(bindingMutex_);
  lifetime_ = std::move(lifetime);
}

void Instance::detach(const LoomBinding::Lifetime* lifetime) {
  bool mine = false;
  {
    std::lock_guard lock(bindingMutex_);
    if (lifetime_.lock().get() == lifetime) {
      lifetime_.reset();
      mine = true;
    }
  }
  if (mine) {
    end();
  }
}

uint64_t Instance::own(uint64_t atEpoch, LoomFunction<void()> release) {
  std::lock_guard lock(ownedMutex_);
  if (atEpoch != epoch.load(std::memory_order_acquire)) {
    return 0;
  }
  const auto token = nextOwned_++;
  owned_.emplace(token, std::move(release));
  return token;
}

void Instance::disown(uint64_t atEpoch, uint64_t token) {
  LoomFunction<void()> release;
  {
    std::lock_guard lock(ownedMutex_);
    if (atEpoch != epoch.load(std::memory_order_acquire)) {
      return;
    }
    const auto found = owned_.find(token);
    if (found == owned_.end()) {
      return;
    }
    release = std::move(found->second);
    owned_.erase(found);
  }
  release();
}

void Instance::end() {
  std::unordered_map<uint64_t, LoomFunction<void()>> owned;
  {
    std::lock_guard lock(ownedMutex_);
    owned = std::move(owned_);
    owned_.clear();
    epoch.fetch_add(1, std::memory_order_acq_rel);
  }
  // The table lets go first, so hooks hear their last demand change; the library's own registrations follow.
  LoomSources::shared().endInstance();
  LoomValues::shared().endInstance();
  for (auto& [token, release] : owned) {
    release();
  }
}

std::optional<LoomMeasuredSize> initialMeasuredSize(
    Instance& instance,
    const std::string& componentName,
    const LoomProps& props) {
  if (instance.measuredSizeProviderCount.load(std::memory_order_relaxed) == 0) {
    return std::nullopt;
  }
  Renderer::TypedMeasuredSizeProvider provider;
  {
    std::lock_guard lock(instance.mutex);
    const auto it = instance.measuredSizeProviders.find(componentName);
    if (it == instance.measuredSizeProviders.end()) {
      return std::nullopt;
    }
    provider = it->second;
  }
  const auto size = provider(reinterpret_cast<const Props&>(props));
  if (!size.has_value()) {
    return std::nullopt;
  }
  LoomMeasuredSize measured;
  measured.width = size->width;
  measured.height = size->height;
  measured.minWidth = size->minWidth;
  return measured;
}

bool Instance::withBinding(const LoomFunction<void(LoomBinding&)>& body) const {
  std::shared_ptr<LoomBinding::Lifetime> lifetime;
  {
    std::lock_guard lock(bindingMutex_);
    lifetime = lifetime_.lock();
  }
  if (lifetime == nullptr) {
    return false;
  }
  std::shared_lock gate(lifetime->gate);
  if (lifetime->binding == nullptr) {
    return false;
  }
  body(*lifetime->binding);
  return true;
}

namespace {

bool libraryVersionSupported(int libraryApiVersion) {
  if (libraryApiVersion >= LOOM_API_MIN_SUPPORTED_VERSION && libraryApiVersion <= LOOM_API_VERSION) {
    return true;
  }
  static std::once_flag logged;
  std::call_once(logged, [libraryApiVersion] {
    LOG(ERROR) << "Loom: a library was compiled against Loom API " << libraryApiVersion
               << ", but this Loom provides API " << LOOM_API_MIN_SUPPORTED_VERSION << ".." << LOOM_API_VERSION
               << ". loom::Renderer::from returns nullopt for it; update the library.";
  });
  return false;
}

} // namespace

std::shared_ptr<Instance> instanceFrom(jsi::Runtime& runtime, int libraryApiVersion) {
  if (!libraryVersionSupported(libraryApiVersion)) {
    return nullptr;
  }
  auto binding = std::dynamic_pointer_cast<LoomBinding>(UIManagerBinding::getBinding(runtime));
  return binding == nullptr ? nullptr : binding->apiInstance();
}

std::shared_ptr<Instance> instanceFrom(const ContextContainer& contextContainer, int libraryApiVersion) {
  if (!libraryVersionSupported(libraryApiVersion) || LoomHost::findIn(contextContainer) == nullptr) {
    return nullptr;
  }
  return Instance::in(contextContainer);
}

// ---- Native values ------------------------------------------------------------------------------------

Scope scopeOf(const std::shared_ptr<Instance>& instance) {
  return {instance, instance == nullptr ? 0 : instance->epoch.load(std::memory_order_acquire)};
}

bool live(const Scope& scope) {
  return scope.instance != nullptr && scope.instance->epoch.load(std::memory_order_acquire) == scope.epoch;
}

void disown(const Scope& scope, uint64_t token) {
  if (scope.instance != nullptr && token != 0) {
    scope.instance->disown(scope.epoch, token);
  }
}

bool sourceCreate(const Scope& scope, const std::string& name, uint8_t channels, bool typed, SourceInfo& out) {
  if (!live(scope)) {
    return false;
  }
  const auto named = LoomSources::shared().registerNamed(name, channels, typed);
  if (!named) {
    return false;
  }
  out = {named->id, named->channels};
  return true;
}

bool sourceFind(const Scope& scope, const std::string& name, bool typed, SourceInfo& out) {
  if (!live(scope)) {
    return false;
  }
  const auto named = LoomSources::shared().findNamed(name);
  if (!named || named->typed != typed) {
    return false;
  }
  out = {named->id, named->channels};
  return true;
}

void sourcePublish(const Scope& scope, uint32_t id, uint8_t channel, double value) {
  if (live(scope)) {
    LoomSources::shared().publish(id, channel, value);
  }
}

void sourcePublishAll(const Scope& scope, uint32_t id, const double* values, size_t count) {
  if (!live(scope)) {
    return;
  }
  std::vector<std::pair<uint8_t, double>> batch;
  batch.reserve(count);
  for (size_t channel = 0; channel < count && channel < 255; channel++) {
    batch.emplace_back(static_cast<uint8_t>(channel), values[channel]);
  }
  LoomSources::shared().publishBatch(id, batch.data(), batch.size(), false, true);
}

double sourceRead(const Scope& scope, uint32_t id, uint8_t channel) {
  return live(scope) ? LoomSources::shared().read(id, channel) : 0;
}

void sourceSettle(const Scope& scope, uint32_t id, uint8_t channel, const SettleSpec& spec) {
  if (!live(scope)) {
    return;
  }
  LoomSources::Settle settle;
  settle.to = spec.to;
  settle.velocity = spec.velocity;
  settle.stiffness = spec.stiffness;
  settle.damping = spec.damping;
  settle.mass = spec.mass;
  settle.snap = spec.snap;
  LoomSources::shared().settle(id, channel, std::move(settle));
}

void sourceHalt(const Scope& scope, uint32_t id, uint8_t channel) {
  if (live(scope)) {
    LoomSources::shared().halt(id, channel);
  }
}

uint64_t sourceDemand(const Scope& scope, uint32_t id, std::function<void(bool)> hook, bool onUIThread) {
  if (!live(scope)) {
    return 0;
  }
  const auto token = LoomSources::shared().addDemandHook(id, std::move(hook), onUIThread);
  return scope.instance->own(scope.epoch, [token] { LoomSources::shared().removeDemandHook(token); });
}

uint64_t kindDefine(
    const Scope& scope,
    const std::string& name,
    uint8_t channels,
    std::function<void(Tag, SourceInfo)> attach,
    std::function<void(Tag)> detach,
    bool onUIThread) {
  if (!live(scope) || name.empty() || name.rfind("loom.", 0) == 0) {
    return 0;
  }
  auto& sources = LoomSources::shared();
  const auto kind = sources.registerKind(name, channels);
  LoomSources::KindHooks hooks;
  hooks.onUIThread = onUIThread;
  hooks.attach = [attach = std::move(attach), kind](Tag tag, uint32_t id) {
    if (attach) {
      attach(tag, SourceInfo{id, LoomSources::shared().kindChannels(kind)});
    }
  };
  hooks.detach = [detach = std::move(detach)](Tag tag, uint32_t) {
    if (detach) {
      detach(tag);
    }
  };
  const auto token = sources.addKindHooks(kind, std::move(hooks));
  return scope.instance->own(scope.epoch, [token] { LoomSources::shared().removeKindHooks(token); });
}

std::shared_ptr<void> expressionCompile(const Scope& scope, const folly::dynamic& spec) {
  return live(scope) ? LoomSources::compile(spec) : nullptr;
}

double expressionValue(const Scope& scope, const std::shared_ptr<void>& compiled) {
  return live(scope) ? LoomSources::shared().valueOf(compiled) : 0;
}

std::vector<std::pair<uint32_t, uint8_t>> expressionInputs(const std::shared_ptr<void>& compiled) {
  return LoomSources::inputsOf(compiled);
}

folly::dynamic expressionSpec(const std::shared_ptr<void>& compiled) {
  return LoomSources::specOf(compiled);
}

uint64_t expressionObserve(
    const Scope& scope,
    const std::shared_ptr<void>& compiled,
    std::function<void(double)> callback,
    bool onUIThread) {
  if (!live(scope)) {
    return 0;
  }
  const auto id =
      LoomSources::shared().observe(std::static_pointer_cast<LoomSources::Compiled>(compiled), std::move(callback), onUIThread);
  return scope.instance->own(scope.epoch, [id] { LoomSources::shared().unobserve(id); });
}

void valuePublish(const Scope& scope, uint32_t id, uint8_t channel, PropValue value) {
  if (live(scope)) {
    LoomValues::shared().publish(id, channel, value.internalValue());
  }
}

PropValue valueRead(const Scope& scope, uint32_t id, uint8_t channel) {
  return live(scope) ? PropValue(LoomValues::shared().read(id, channel)) : PropValue();
}

std::shared_ptr<void> valueCompile(const Scope& scope, const folly::dynamic& spec) {
  return live(scope) ? std::static_pointer_cast<void>(LoomValues::compile(spec)) : nullptr;
}

PropValue valueEvaluate(const Scope& scope, const std::shared_ptr<void>& compiled) {
  return live(scope) ? PropValue(LoomValues::shared().valueOf(std::static_pointer_cast<LoomValues::Compiled>(compiled)))
                     : PropValue();
}

std::vector<std::pair<uint32_t, uint8_t>> valueInputs(const std::shared_ptr<void>& compiled) {
  return LoomValues::inputsOf(std::static_pointer_cast<LoomValues::Compiled>(compiled));
}

folly::dynamic valueSpec(const std::shared_ptr<void>& compiled) {
  return LoomValues::specOf(std::static_pointer_cast<LoomValues::Compiled>(compiled));
}

uint64_t valueObserve(
    const Scope& scope,
    const std::shared_ptr<void>& compiled,
    std::function<void(const PropValue&)> callback,
    bool onUIThread) {
  if (!live(scope)) {
    return 0;
  }
  const auto id = LoomValues::shared().observe(
      std::static_pointer_cast<LoomValues::Compiled>(compiled),
      [callback = std::move(callback)](const LoomValue& value) { callback(reinterpret_cast<const PropValue&>(value)); },
      onUIThread);
  return scope.instance->own(scope.epoch, [id] { LoomValues::shared().unobserve(id); });
}

uint64_t valueBind(const Scope& scope, Tag tag, std::vector<std::pair<std::string, std::shared_ptr<void>>> entries) {
  if (!live(scope)) {
    return 0;
  }
  std::vector<std::pair<std::string, std::shared_ptr<LoomValues::Compiled>>> typed;
  for (auto& [name, compiled] : entries) {
    typed.emplace_back(std::move(name), std::static_pointer_cast<LoomValues::Compiled>(compiled));
  }
  const auto token = LoomValues::shared().bind(tag, std::move(typed));
  return scope.instance->own(scope.epoch, [token] { LoomValues::shared().unbind(token); });
}

uint64_t bindingCreate(const Scope& scope, Tag tag, const folly::dynamic& spec) {
  if (!live(scope)) {
    return 0;
  }
  auto& sources = LoomSources::shared();
  const auto owner = sources.newOwner();
  try {
    sources.bind(tag, spec, owner);
  } catch (const std::invalid_argument&) {
    return 0;
  }
  return scope.instance->own(scope.epoch, [tag, owner] { LoomSources::shared().unbind(tag, owner); });
}

// ---- Notifications from the renderer ------------------------------------------------------------------

bool wantsLayoutCommitted(const Instance& instance) {
  return instance.commitCount.load(std::memory_order_relaxed) > 0 ||
      instance.frameCount.load(std::memory_order_relaxed) > 0;
}

void notifyLayoutCommitted(Instance& instance, SurfaceId surfaceId, std::vector<Tag> changed) {
  std::vector<Renderer::CommitListener> targets;
  {
    std::lock_guard lock(instance.mutex);
    if (instance.frameCount.load(std::memory_order_relaxed) > 0) {
      instance.changedSinceFrame[surfaceId].insert(changed.begin(), changed.end());
    }
    targets.reserve(instance.commit.size());
    for (const auto& entry : instance.commit) {
      targets.push_back(entry.second);
    }
  }
  for (const auto& target : targets) {
    target(surfaceId, changed);
  }
}

void runBeforeFrame(Instance& instance, SurfaceId surfaceId) {
  if (instance.beforeCount.load(std::memory_order_relaxed) == 0) {
    return;
  }
  std::vector<LoomFunction<void()>> due;
  {
    std::lock_guard lock(instance.mutex);
    auto entry = instance.beforeFrame.find(surfaceId);
    if (entry == instance.beforeFrame.end()) {
      return;
    }
    due = std::move(entry->second);
    instance.beforeFrame.erase(entry);
    instance.beforeCount.fetch_sub(static_cast<int>(due.size()), std::memory_order_relaxed);
  }
  for (const auto& callback : due) {
    callback();
  }
}

void notifyFrameApplied(Instance& instance, SurfaceId surfaceId) {
  if (instance.frameCount.load(std::memory_order_relaxed) == 0) {
    return;
  }
  FrameInfo info;
  info.surfaceId = surfaceId;
  info.frameTime = std::chrono::steady_clock::now();
  std::vector<Renderer::FrameListener> targets;
  {
    std::lock_guard lock(instance.mutex);
    if (auto changed = instance.changedSinceFrame.find(surfaceId); changed != instance.changedSinceFrame.end()) {
      info.changed.assign(changed->second.begin(), changed->second.end());
      instance.changedSinceFrame.erase(changed);
    }
    targets.reserve(instance.frame.size());
    for (const auto& entry : instance.frame) {
      targets.push_back(entry.second);
    }
  }
  for (const auto& target : targets) {
    target(info);
  }
}

void releaseSurface(Instance& instance, SurfaceId surfaceId) {
  std::lock_guard lock(instance.mutex);
  instance.changedSinceFrame.erase(surfaceId);
  if (auto entry = instance.beforeFrame.find(surfaceId); entry != instance.beforeFrame.end()) {
    instance.beforeCount.fetch_sub(static_cast<int>(entry->second.size()), std::memory_order_relaxed);
    instance.beforeFrame.erase(entry);
  }
}

} // namespace internal

namespace {

LayoutMetrics toLayoutMetrics(const LoomRenderer::Metrics& metrics) {
  LayoutMetrics layoutMetrics;
  layoutMetrics.frame.origin = {metrics.x, metrics.y};
  layoutMetrics.frame.size = {metrics.width, metrics.height};
  return layoutMetrics;
}

} // namespace

// ---- Reads ------------------------------------------------------------------------------------------

namespace {

/** Runs `read` against the surface's renderer in the reads' mode; false when it could not. */
bool readSurface(
    const internal::Instance& instance,
    bool synced,
    SurfaceId surfaceId,
    const LoomFunction<void(const LoomRenderer&, const LoomBinding::SurfaceConstraints&)>& read) {
  bool ran = false;
  instance.withBinding([&](LoomBinding& binding) { ran = binding.apiRead(surfaceId, synced, read); });
  return ran;
}

} // namespace

std::optional<SurfaceId> Reads::surfaceOf(Tag tag) const {
  std::vector<SurfaceId> surfaces;
  instance_->withBinding([&](LoomBinding& binding) {
    binding.apiForEachSurface([&](SurfaceId surfaceId) { surfaces.push_back(surfaceId); });
  });
  for (const auto surfaceId : surfaces) {
    bool found = false;
    readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
      found = renderer.exists(tag);
    });
    if (found) {
      return surfaceId;
    }
  }
  return std::nullopt;
}

std::optional<Size> Reads::surfaceSize(SurfaceId surfaceId) const {
  std::optional<Size> size;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints& constraints) {
    // The root's laid-out size, as Fabric reports a surface's layout size: a
    // surface sized to its content has no bounded maximum to report.
    LoomRenderer::Metrics root;
    if (const auto rootTag = renderer.rootTag(); rootTag != 0 &&
        renderer.metricsRelativeTo(rootTag, 0, root, /*includeTransform*/ false, /*includeScroll*/ false) &&
        std::isfinite(root.width) && std::isfinite(root.height)) {
      size = Size{root.width, root.height};
      return;
    }
    size = Size{constraints.maxWidth, constraints.maxHeight};
  });
  return size;
}

std::optional<bool> Reads::hasNode(SurfaceId surfaceId, Tag tag) const {
  std::optional<bool> found;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    found = renderer.exists(tag);
  });
  return found;
}

std::optional<folly::dynamic> Reads::props(SurfaceId surfaceId, Tag tag) const {
  std::optional<folly::dynamic> result;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    if (auto info = renderer.fabricNodeInfo(tag); info.has_value() && info->props != nullptr) {
      result = info->props->toDynamic();
    }
  });
  return result;
}

std::optional<Props> Reads::typedProps(SurfaceId surfaceId, Tag tag) const {
  std::optional<Props> result;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    if (auto info = renderer.fabricNodeInfo(tag); info.has_value() && info->props != nullptr) {
      result = Props(*info->props);
    }
  });
  return result;
}

std::optional<LayoutMetrics> Reads::layoutRelativeTo(SurfaceId surfaceId, Tag tag, std::optional<Tag> ancestor) const {
  std::optional<LayoutMetrics> result;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    LoomRenderer::Metrics metrics;
    if (renderer.metricsRelativeTo(tag, ancestor.value_or(0), metrics)) {
      result = toLayoutMetrics(metrics);
    }
  });
  return result;
}

std::optional<LayoutMetrics> Reads::layout(SurfaceId surfaceId, Tag tag) const {
  std::optional<LayoutMetrics> result;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    LoomRenderer::Metrics metrics;
    const auto parentTag = renderer.parentOf(tag);
    if (parentTag != 0 &&
        renderer.metricsRelativeTo(tag, parentTag, metrics, /*includeTransform*/ false, /*includeScroll*/ false)) {
      result = toLayoutMetrics(metrics);
    }
  });
  return result;
}

std::optional<std::string> Reads::componentName(SurfaceId surfaceId, Tag tag) const {
  std::optional<std::string> result;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    if (renderer.exists(tag)) {
      result = renderer.componentName(tag);
    }
  });
  return result;
}

std::optional<std::vector<Tag>> Reads::children(SurfaceId surfaceId, Tag tag) const {
  std::optional<std::vector<Tag>> result;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    if (renderer.exists(tag)) {
      result = renderer.childrenOf(tag);
    }
  });
  return result;
}

std::optional<Tag> Reads::parent(SurfaceId surfaceId, Tag tag) const {
  std::optional<Tag> result;
  readSurface(*instance_, synced_, surfaceId, [&](const LoomRenderer& renderer, const LoomBinding::SurfaceConstraints&) {
    if (renderer.exists(tag)) {
      if (auto parentTag = renderer.parentOf(tag); parentTag != 0) {
        result = parentTag;
      }
    }
  });
  return result;
}

// ---- Renderer ----------------------------------------------------------------------------------------

void Renderer::forEachSurface(const std::function<void(SurfaceId)>& visit) const {
  std::vector<SurfaceId> surfaces;
  instance_->withBinding([&](LoomBinding& binding) {
    binding.apiForEachSurface([&](SurfaceId surfaceId) { surfaces.push_back(surfaceId); });
  });
  // Outside the binding's gate: `visit` may call back into this handle.
  for (const auto surfaceId : surfaces) {
    visit(surfaceId);
  }
}

std::optional<SurfaceId> Renderer::surfaceOf(Tag tag) const {
  std::optional<SurfaceId> result;
  instance_->withBinding([&](LoomBinding& binding) { result = binding.apiSurfaceOf(tag); });
  return result;
}

void Renderer::updateProps(SurfaceId surfaceId, Tag tag, folly::dynamic props) const {
  instance_->withBinding([&](LoomBinding& binding) { binding.apiUpdateProps(surfaceId, tag, LoomProps::hoisted(props)); });
}

void Renderer::updateProps(SurfaceId surfaceId, Tag tag, Props props) const {
  instance_->withBinding(
      [&](LoomBinding& binding) { binding.apiUpdateProps(surfaceId, tag, std::move(props.internalProps())); });
}

void Renderer::updateAnimatedProps(SurfaceId surfaceId, Tag tag, AnimatedPropBag props) const {
  updateAnimatedProps(surfaceId, tag, Props(loomPropsFromAnimatedProps(props)));
}

void Renderer::updateAnimatedProps(SurfaceId surfaceId, Tag tag, Props props) const {
  // Nothing but Loom writes a library's props to the view (unlike the platform animation backend, which
  // applies paint itself): a one-view frame.
  const std::vector<std::pair<Tag, Props>> frame{{tag, std::move(props)}};
  updateAnimatedFrame(surfaceId, frame);
}

void Renderer::updateAnimatedFrame(SurfaceId surfaceId, const std::vector<std::pair<Tag, Props>>& frame) const {
  if (frame.empty()) {
    return;
  }
  instance_->withBinding([&](LoomBinding& binding) {
    binding.apiAnimatedFrame(surfaceId, reinterpret_cast<const std::vector<std::pair<Tag, LoomProps>>&>(frame));
  });
}

bool Renderer::updateNativeProps(SurfaceId surfaceId, Tag tag, folly::dynamic props) const {
  bool accepted = false;
  instance_->withBinding([&](LoomBinding& binding) {
    accepted = binding.apiRecordNativeProps(surfaceId, tag, LoomProps::hoisted(props), /*knownPaint=*/false, /*viewApplied=*/false);
  });
  return accepted;
}

bool Renderer::updateNativeProps(SurfaceId surfaceId, Tag tag, Props props) const {
  bool accepted = false;
  instance_->withBinding([&](LoomBinding& binding) {
    accepted = binding.apiRecordNativeProps(
        surfaceId, tag, std::move(props.internalProps()), /*knownPaint=*/false, /*viewApplied=*/false);
  });
  return accepted;
}

bool Renderer::setMeasuredSize(SurfaceId surfaceId, Tag tag, const MeasuredSize& size) const {
  bool accepted = false;
  LoomMeasuredSize measured;
  measured.width = size.width;
  measured.height = size.height;
  measured.minWidth = size.minWidth;
  instance_->withBinding([&](LoomBinding& binding) { accepted = binding.apiSetMeasuredSize(surfaceId, tag, measured); });
  return accepted;
}

Subscription Renderer::setInitialMeasuredSize(std::string componentName, MeasuredSizeProvider provider) const {
  // React Native's form: the node's props are converted for this provider only.
  return setInitialMeasuredSizeTyped(
      std::move(componentName),
      [provider = std::move(provider)](const Props& props) { return provider(props.toDynamic()); });
}

Subscription Renderer::setInitialMeasuredSizeTyped(
    std::string componentName,
    TypedMeasuredSizeProvider provider) const {
  auto& instance = *instance_;
  {
    std::lock_guard lock(instance.mutex);
    if (instance.measuredSizeProviders.insert_or_assign(componentName, std::move(provider)).second) {
      instance.measuredSizeProviderCount.fetch_add(1, std::memory_order_relaxed);
    }
  }
  return Subscription([weak = std::weak_ptr<internal::Instance>(instance_), componentName = std::move(componentName)] {
    if (auto instance = weak.lock()) {
      std::lock_guard lock(instance->mutex);
      if (instance->measuredSizeProviders.erase(componentName) != 0) {
        instance->measuredSizeProviderCount.fetch_sub(1, std::memory_order_relaxed);
      }
    }
  });
}

Subscription Renderer::onFrameApplied(FrameListener listener) const {
  auto& instance = *instance_;
  uint64_t id;
  {
    std::lock_guard lock(instance.mutex);
    id = instance.next++;
    instance.frame.emplace(id, std::move(listener));
    instance.frameCount.fetch_add(1, std::memory_order_relaxed);
  }
  return Subscription([weak = std::weak_ptr<internal::Instance>(instance_), id] {
    if (auto instance = weak.lock()) {
      std::lock_guard lock(instance->mutex);
      if (instance->frame.erase(id) != 0) {
        instance->frameCount.fetch_sub(1, std::memory_order_relaxed);
      }
    }
  });
}

Subscription Renderer::onLayoutCommitted(CommitListener listener) const {
  auto& instance = *instance_;
  uint64_t id;
  {
    std::lock_guard lock(instance.mutex);
    id = instance.next++;
    instance.commit.emplace(id, std::move(listener));
    instance.commitCount.fetch_add(1, std::memory_order_relaxed);
  }
  return Subscription([weak = std::weak_ptr<internal::Instance>(instance_), id] {
    if (auto instance = weak.lock()) {
      std::lock_guard lock(instance->mutex);
      if (instance->commit.erase(id) != 0) {
        instance->commitCount.fetch_sub(1, std::memory_order_relaxed);
      }
    }
  });
}

void Renderer::beforeNextFrame(SurfaceId surfaceId, std::function<void()> callback) const {
  auto& instance = *instance_;
  std::lock_guard lock(instance.mutex);
  instance.beforeFrame[surfaceId].push_back(std::move(callback));
  instance.beforeCount.fetch_add(1, std::memory_order_relaxed);
}

bool Renderer::updateState(SurfaceId surfaceId, Tag tag, const StateUpdate& update) const {
  if (update.family == nullptr || update.family->getSurfaceId() != surfaceId || update.family->getTag() != tag) {
    return false;
  }
  bool delivered = false;
  instance_->withBinding([&](LoomBinding& binding) { delivered = binding.apiUpdateState(surfaceId, update); });
  return delivered;
}

// ---- Expression tables, signals ------------------------------------------------------------------------

} // namespace facebook::react::loom

namespace facebook::react {

/** The part of `LoomSources` an expression table evaluates through. */
struct LoomSourcesAccess {
  using Expr = LoomSources::Expr;
  static uint32_t parse(const folly::dynamic& value, std::vector<Expr>& nodes, std::vector<uint64_t>& sources) {
    return LoomSources::parse(value, nodes, sources);
  }
  static double evaluate(const LoomSources& sources, const std::vector<Expr>& nodes, uint32_t index) {
    return sources.evaluate(nodes, index, true);
  }
  static bool stepFollowers(const std::vector<Expr>& nodes, double dt) {
    return LoomSources::stepFollowers(nodes, dt);
  }
  static const double*& ext() {
    return LoomSources::ext_;
  }
  static std::mutex& mutex(LoomSources& sources) {
    return sources.mutex_;
  }
  static void retain(LoomSources& sources, const std::vector<uint64_t>& keys) {
    sources.retainSources(keys);
  }
  static void release(LoomSources& sources, const std::vector<uint64_t>& keys) {
    sources.releaseSources(keys);
  }
  static void markUsed() {
    LoomSources::used_.store(true, std::memory_order_relaxed);
  }
};

} // namespace facebook::react

namespace facebook::react::loom {

namespace {

struct TableImpl {
  std::vector<LoomSourcesAccess::Expr> nodes;
  std::vector<uint64_t> sources;
  bool motion{false};
  std::atomic<int> active{0};
};

TableImpl& implOf(const std::shared_ptr<void>& impl) {
  return *static_cast<TableImpl*>(impl.get());
}

/** One process-wide source-change listener, fanned out to every `onSourceChanged` callback. */
struct SourceListeners {
  std::mutex mutex;
  uint64_t next{1};
  std::shared_ptr<const std::vector<std::pair<uint64_t, std::function<void(uint64_t)>>>> callbacks =
      std::make_shared<std::vector<std::pair<uint64_t, std::function<void(uint64_t)>>>>();
  bool installed{false};
};

SourceListeners& sourceListeners() {
  static auto* listeners = new SourceListeners();
  return *listeners;
}

} // namespace

ExpressionTable::ExpressionTable() : impl_(std::make_shared<TableImpl>()) {}
ExpressionTable::~ExpressionTable() = default;
ExpressionTable::ExpressionTable(ExpressionTable&& other) noexcept : impl_(std::move(other.impl_)) {
  other.impl_ = std::make_shared<TableImpl>();
}
ExpressionTable& ExpressionTable::operator=(ExpressionTable&& other) noexcept {
  if (this != &other) {
    impl_ = std::move(other.impl_);
    other.impl_ = std::make_shared<TableImpl>();
  }
  return *this;
}

int32_t ExpressionTable::add(const folly::dynamic& spec, std::string* error) {
  auto& table = implOf(impl_);
  if (table.active > 0) {
    // Sources an active table reads are wanted from the start; a table is filled before it is activated.
    if (error != nullptr) {
      *error = "an active expression table takes no new expressions";
    }
    return -1;
  }
  int32_t index = -1;
  try {
    index = static_cast<int32_t>(LoomSourcesAccess::parse(spec, table.nodes, table.sources));
  } catch (const std::exception& e) {
    if (error != nullptr) {
      *error = e.what();
    }
    return -1;
  }
  for (const auto& node : table.nodes) {
    table.motion = table.motion || node.op == LoomSourcesAccess::Expr::Op::Timing ||
        node.op == LoomSourcesAccess::Expr::Op::Spring;
  }
  LoomSourcesAccess::markUsed();
  return index;
}

const std::vector<uint64_t>& ExpressionTable::sourceKeys() const {
  return implOf(impl_).sources;
}

bool ExpressionTable::hasMotion() const {
  return implOf(impl_).motion;
}

Subscription ExpressionTable::activate() const {
  auto impl = std::static_pointer_cast<TableImpl>(impl_);
  impl->active.fetch_add(1, std::memory_order_relaxed);
  if (!impl->sources.empty()) {
    LoomSourcesAccess::retain(LoomSources::shared(), impl->sources);
  }
  return Subscription([impl] {
    impl->active.fetch_sub(1, std::memory_order_relaxed);
    if (!impl->sources.empty()) {
      LoomSourcesAccess::release(LoomSources::shared(), impl->sources);
    }
  });
}

ExpressionTable::Reader::Reader(const ExpressionTable& table, const double* context)
    : table_(&table), previous_(LoomSourcesAccess::ext()), locked_(true) {
  LoomSourcesAccess::mutex(LoomSources::shared()).lock();
  LoomSourcesAccess::ext() = context;
}

ExpressionTable::Reader::Reader(Reader&& other) noexcept
    : table_(other.table_), previous_(other.previous_), locked_(other.locked_) {
  other.locked_ = false;
}

ExpressionTable::Reader::~Reader() {
  if (locked_) {
    LoomSourcesAccess::ext() = previous_;
    LoomSourcesAccess::mutex(LoomSources::shared()).unlock();
  }
}

void ExpressionTable::Reader::setContext(const double* context) {
  LoomSourcesAccess::ext() = context;
}

double ExpressionTable::Reader::value(int32_t index) const {
  const auto& table = implOf(table_->impl_);
  if (index < 0 || static_cast<size_t>(index) >= table.nodes.size()) {
    return 0;
  }
  return LoomSourcesAccess::evaluate(LoomSources::shared(), table.nodes, static_cast<uint32_t>(index));
}

bool ExpressionTable::Reader::step(double seconds) const {
  const auto& table = implOf(table_->impl_);
  return table.motion && LoomSourcesAccess::stepFollowers(table.nodes, seconds);
}

bool ExpressionTable::Reader::moving() const {
  const auto& table = implOf(table_->impl_);
  if (!table.motion) {
    return false;
  }
  for (const auto& node : table.nodes) {
    if (node.follow.moving) {
      return true;
    }
  }
  return false;
}

ExpressionTable::Reader ExpressionTable::read(const double* context) const {
  return Reader(*this, context);
}

Subscription ExpressionTable::onSourceChanged(std::function<void(uint64_t)> callback) {
  auto& listeners = sourceListeners();
  uint64_t id = 0;
  {
    std::lock_guard lock(listeners.mutex);
    id = listeners.next++;
    auto next = std::make_shared<std::vector<std::pair<uint64_t, std::function<void(uint64_t)>>>>(*listeners.callbacks);
    next->emplace_back(id, std::move(callback));
    std::atomic_store(&listeners.callbacks, std::shared_ptr<const std::vector<std::pair<uint64_t, std::function<void(uint64_t)>>>>(next));
    if (!listeners.installed) {
      listeners.installed = true;
      LoomSources::setChangeListener([](uint64_t key) {
        const auto callbacks = std::atomic_load(&sourceListeners().callbacks);
        for (const auto& [ignored, fn] : *callbacks) {
          fn(key);
        }
      });
    }
  }
  return Subscription([id] {
    auto& listeners = sourceListeners();
    std::lock_guard lock(listeners.mutex);
    auto next = std::make_shared<std::vector<std::pair<uint64_t, std::function<void(uint64_t)>>>>(*listeners.callbacks);
    next->erase(
        std::remove_if(next->begin(), next->end(), [id](const auto& entry) { return entry.first == id; }), next->end());
    std::atomic_store(&listeners.callbacks, std::shared_ptr<const std::vector<std::pair<uint64_t, std::function<void(uint64_t)>>>>(next));
  });
}

namespace Signals {
void set(uint32_t id, double value) {
  LoomSources::shared().signalSet(id, value);
}
Subscription onDemand(uint32_t id, std::function<void(bool)> hook, Thread thread) {
  const auto token =
      LoomSources::shared().addDemandHook(LoomSources::kSignalBase | id, std::move(hook), thread == Thread::UI);
  return Subscription([token] { LoomSources::shared().removeDemandHook(token); });
}
} // namespace Signals

Subscription onDisplayFrame(std::function<void(double)> callback) {
  const auto id = LoomDisplayLink::add(std::move(callback));
  return Subscription([id] { LoomDisplayLink::remove(id); });
}

bool isBound(Tag tag, PropKey key) {
  return LoomSources::used() && LoomSources::shared().owns(tag, key);
}

void reportScroll(Tag scrollTag, double x, double y) {
  loom_sources::scrolled(scrollTag, x, y);
}

namespace internal {
std::optional<int> settingNamed(const Scope& scope, std::string_view name) {
  return live(scope) ? loom::setting(name) : std::nullopt;
}

std::shared_ptr<void> expressionCompileValue(const Scope& scope, const PropValue& spec) {
  return live(scope) ? LoomSources::compile(spec.toDynamic()) : nullptr;
}
} // namespace internal

} // namespace facebook::react::loom

#endif // LOOM_RENDERER
