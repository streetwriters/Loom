/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomFabricBridge.h"

#include <react/renderer/bridging/bridging.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>

#if LOOM_RENDERER
#include <glog/logging.h>
#include <react/renderer/components/root/RootShadowNode.h>
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawProps.h>
#include <react/renderer/core/ShadowNodeFragment.h>

#include <react/renderer/loom/core/LoomFunction.h>
#include <unordered_set>
#include <vector>

#include "LoomBinding.h"
#endif

namespace facebook::react {

namespace {
thread_local LoomRawPropsCapture* activeRawPropsCapture = nullptr;
} // namespace

LoomRawPropsCapture* loomActiveRawPropsCapture() {
  return activeRawPropsCapture;
}

void loomRecordRawProps(
    LoomRawPropsCapture& capture,
    const Props* props,
    folly::dynamic rawProps) {
  capture.rawProps[props] = std::move(rawProps);
}

LoomRawPropsCaptureScope::LoomRawPropsCaptureScope(
    LoomRawPropsCapture& capture)
    : previous_(activeRawPropsCapture) {
  activeRawPropsCapture = &capture;
}

LoomRawPropsCaptureScope::~LoomRawPropsCaptureScope() {
  activeRawPropsCapture = previous_;
}

std::shared_ptr<const ShadowNode> loomShadowNodeFromJs(
    jsi::Runtime& rt,
    const jsi::Object& object) {
#if LOOM_RENDERER
  return LoomBinding::shadowNodeFromJs(rt, object);
#else
  (void)rt;
  (void)object;
  return nullptr;
#endif
}

#if LOOM_RENDERER

namespace {

LayoutMetrics layoutMetricsFrom(const LoomRenderer::Metrics& metrics) {
  LayoutMetrics layoutMetrics;
  layoutMetrics.frame.origin = {metrics.x, metrics.y};
  layoutMetrics.frame.size = {metrics.width, metrics.height};
  return layoutMetrics;
}

} // namespace

void installLoomFabricBridge() {
  loomShadowTreeCommitInterceptor().store(
      &LoomBinding::commitOnDemand, std::memory_order_release);
  loomShadowTreeNotifyInterceptor().store(
      &LoomBinding::layoutAnimationFrame, std::memory_order_release);
}

void loomRecordAnimationProps(Tag tag, LoomProps props, bool viewApplied) {
  LoomBinding::recordAnimationProps(tag, std::move(props), viewApplied);
}

void loomRecordAnimatedText(Tag tag, std::string text, LoomValue prop) {
  LoomBinding::recordAnimatedText(tag, std::move(text), std::move(prop));
}

void loomApplyPaintFrame(std::vector<std::pair<Tag, LoomProps>> frame) {
  LoomBinding::applyPaintFrame(frame);
  LoomBinding::recordPaintFrame(frame);
}

void loomFlushAnimationFrames() {
  LoomBinding::flushAnimationFrames();
}

void loomStageCommitAnimationProps(SurfaceId surfaceId, Tag tag, const folly::dynamic& props) {
  LoomBinding::stageCommitAnimationProps(surfaceId, tag, LoomProps::hoisted(props));
}

void LoomBinding::synchronizeForFabricRead() {
  // A read sees the layout of every submitted commit, not its mount (Fabric reads the committed revision).
  // Off the UI thread it waits for those computes only. On the UI thread it applies what is computed; the
  // read then waits for a compute in progress (`lockGateOnUI`). With JavaScript on the UI thread the caller
  // is JavaScript asking for its own commits, so it computes them all.
  if (worker_->onUIThread()) {
    if (LoomWorker::javaScriptOnUIThread()) {
      worker_->synchronize();
    } else {
      worker_->applyReady();
    }
    return;
  }
  if (!worker_->awaitComputed()) {
    worker_->synchronize();
  }
}

struct LoomBinding::FabricSource {
  struct Node {
    const std::string* componentName{nullptr};
    const LoomProps* props{nullptr};
    uint64_t propsGeneration{0};
    uint64_t identity{0};
    Tag parent{0};
    const ComponentDescriptor* compatDescriptor{nullptr};
    Props::Shared compatProps;
  };
  const LoomRenderer& renderer;
  virtual ~FabricSource() = default;
  explicit FabricSource(const LoomRenderer& renderer) : renderer(renderer) {}
  virtual bool node(Tag tag, Node& out) const = 0;
  /** False for a published view: what it says may be older than what JavaScript has. */
  virtual bool latest() const = 0;
  virtual Tag rootTag() const = 0;
  virtual InstanceHandle::Shared instanceHandle(Tag tag) const = 0;
  virtual const std::vector<Tag>* children(Tag tag) const = 0;
  virtual bool metrics(Tag tag, Tag ancestorTag, LoomRenderer::Metrics& out, bool includeTransform, bool includeScroll)
      const = 0;
};

struct LoomBinding::LiveFabricSource final : FabricSource {
  using FabricSource::FabricSource;
  bool node(Tag tag, Node& out) const override {
    const auto info = renderer.fabricNodeInfo(tag);
    if (!info.has_value()) {
      return false;
    }
    out.componentName = info->componentName;
    out.props = info->props;
    out.propsGeneration = info->propsGeneration;
    out.identity = info->identity;
    out.parent = info->parent;
    if (info->compat != nullptr) {
      out.compatDescriptor = &info->compat->shadowNode().getComponentDescriptor();
      out.compatProps = info->compat->shadowNode().getProps();
    }
    return true;
  }
  bool latest() const override {
    return true;
  }
  Tag rootTag() const override {
    return renderer.rootTag();
  }
  InstanceHandle::Shared instanceHandle(Tag tag) const override {
    return renderer.instanceHandle(tag);
  }
  const std::vector<Tag>* children(Tag tag) const override {
    return renderer.childrenOfRef(tag);
  }
  bool metrics(Tag tag, Tag ancestorTag, LoomRenderer::Metrics& out, bool includeTransform, bool includeScroll)
      const override {
    return renderer.metricsRelativeTo(tag, ancestorTag, out, includeTransform, includeScroll);
  }
};

struct LoomBinding::PublishedFabricSource final : FabricSource {
  const LoomRenderer::PublishedView& view;
  PublishedFabricSource(const LoomRenderer& renderer, const LoomRenderer::PublishedView& view)
      : FabricSource(renderer), view(view) {}
  bool node(Tag tag, Node& out) const override {
    const auto* record = view.find(tag);
    if (record == nullptr) {
      return false;
    }
    out.componentName = &record->componentName;
    out.props = &record->props;
    out.propsGeneration = record->propsGeneration;
    out.identity = record->identity;
    out.parent = record->parent;
    out.compatDescriptor = record->compatDescriptor;
    out.compatProps = record->compatProps;
    return true;
  }
  bool latest() const override {
    return false;
  }
  Tag rootTag() const override {
    return view.rootTag;
  }
  /** Instance handles are JavaScript references, which a published view does not keep. */
  InstanceHandle::Shared instanceHandle(Tag) const override {
    return nullptr;
  }
  const std::vector<Tag>* children(Tag tag) const override {
    const auto* record = view.find(tag);
    return record == nullptr ? nullptr : &record->children;
  }
  bool metrics(Tag tag, Tag ancestorTag, LoomRenderer::Metrics& out, bool includeTransform, bool includeScroll)
      const override {
    return renderer.metricsFromPublished(view, tag, ancestorTag, out, includeTransform, includeScroll);
  }
};

void LoomBinding::readForFabric(
    const std::shared_ptr<LoomRenderer>& renderer,
    const LoomFunction<void()>& live,
    const LoomFunction<void(const LoomRenderer::PublishedView&)>& published) {
  if (!worker_->onUIThread() || LoomWorker::javaScriptOnUIThread()) {
    worker_->readBetweenComputes(live);
    return;
  }
  if (worker_->readLatest(live)) {
    return;
  }
  if (auto view = publishedView(renderer)) {
    published(*view);
  }
}

namespace {
bool sameOwner(const std::weak_ptr<const LoomRenderer>& entry, const std::shared_ptr<LoomRenderer>& renderer) {
  return !entry.owner_before(renderer) && !renderer.owner_before(entry);
}
} // namespace

void LoomBinding::publishSurface(const std::shared_ptr<LoomRenderer>& renderer) {
  const auto surfaceId = renderer->surfaceId();
  std::lock_guard publishing(publishMutex_);
  for (;;) {
    std::vector<Tag> held;
    {
      std::lock_guard lock(fabricFamiliesMutex_);
      familiesAdded_.erase(surfaceId);
      const auto families = fabricFamilies_.find(surfaceId);
      if (families != fabricFamilies_.end()) {
        held.reserve(families->second.size());
        for (const auto& entry : families->second) {
          held.push_back(entry.first);
        }
      }
    }
    std::shared_ptr<const LoomRenderer::PublishedView> previous;
    {
      std::lock_guard lock(publishedMutex_);
      const auto it = published_.find(surfaceId);
      if (held.empty()) {
        if (it != published_.end() && sameOwner(it->second.renderer, renderer)) {
          published_.erase(it);
        }
        return;
      }
      if (it != published_.end() && sameOwner(it->second.renderer, renderer)) {
        previous = it->second.view;
      }
    }
    auto view = renderer->publish(held, previous);
    // Stored only while the surface still has families: a stop erases them before it erases its view. A family
    // handed out while this ran is published by another pass, still between the same computes.
    std::lock_guard families(fabricFamiliesMutex_);
    if (!fabricFamilies_.contains(surfaceId)) {
      return;
    }
    {
      std::lock_guard lock(publishedMutex_);
      published_[surfaceId] = PublishedEntry{renderer, std::move(view)};
    }
    if (!familiesAdded_.contains(surfaceId)) {
      return;
    }
  }
}

void LoomBinding::publishHeld() {
  if (LoomWorker::javaScriptOnUIThread() || !hasFabricFamilies_.load(std::memory_order_acquire)) {
    return;
  }
  std::vector<SurfaceId> surfaces;
  {
    std::lock_guard lock(fabricFamiliesMutex_);
    surfaces.reserve(fabricFamilies_.size());
    for (const auto& entry : fabricFamilies_) {
      surfaces.push_back(entry.first);
    }
  }
  {
    std::lock_guard lock(publishedMutex_);
    for (auto it = published_.begin(); it != published_.end();) {
      it = std::find(surfaces.begin(), surfaces.end(), it->first) == surfaces.end() ? published_.erase(it)
                                                                                     : std::next(it);
    }
  }
  for (const auto surfaceId : surfaces) {
    if (auto renderer = findRenderer(surfaceId)) {
      publishSurface(renderer);
    }
  }
}

void LoomBinding::publishIfFamiliesAdded(const std::shared_ptr<LoomRenderer>& renderer) {
  if (LoomWorker::javaScriptOnUIThread()) {
    return;
  }
  {
    std::lock_guard lock(fabricFamiliesMutex_);
    if (!familiesAdded_.contains(renderer->surfaceId())) {
      return;
    }
  }
  publishSurface(renderer);
}

std::shared_ptr<const LoomRenderer::PublishedView> LoomBinding::publishedView(
    const std::shared_ptr<LoomRenderer>& renderer) {
  std::lock_guard lock(publishedMutex_);
  const auto it = published_.find(renderer->surfaceId());
  return it == published_.end() || !sameOwner(it->second.renderer, renderer) ? nullptr : it->second.view;
}

ShadowNodeFamily::Shared LoomBinding::fabricFamilyLocked(
    const ComponentDescriptor& descriptor,
    SurfaceId surfaceId,
    Tag tag,
    uint64_t identity,
    const InstanceHandle::Shared& instanceHandle,
    bool latest) {
  // Released families are destroyed here when this runs on the JS thread (see
  // header); Reanimated also calls in from the UI thread, which must not.
  if (LoomWorker::javaScriptOnUIThread() || !worker_->onUIThread()) {
    releasedFabricFamilies_.clear();
  }
  if (!latest) {
    // A published view may be older than the entry: an entry with another identity is newer, never replaced.
    if (const auto families = fabricFamilies_.find(surfaceId); families != fabricFamilies_.end()) {
      if (const auto found = families->second.find(tag);
          found != families->second.end() && found->second.family != nullptr &&
          &found->second.family->getComponentDescriptor() == &descriptor) {
        return found->second.family;
      }
    }
    return descriptor.createFamily(
        ShadowNodeFamilyFragment{.tag = tag, .surfaceId = surfaceId, .instanceHandle = instanceHandle});
  }
  hasFabricFamilies_.store(true, std::memory_order_release);
  auto& entry = fabricFamilies_[surfaceId][tag];
  if (entry.family != nullptr && entry.identity == identity &&
      &entry.family->getComponentDescriptor() == &descriptor) {
    return entry.family;
  }
  if (entry.family != nullptr) {
    releasedFabricFamilies_.push_back(std::move(entry.family));
  }
  auto family = descriptor.createFamily(
      ShadowNodeFamilyFragment{
          .tag = tag,
          .surfaceId = surfaceId,
          .instanceHandle = instanceHandle});
  familiesAdded_.insert(surfaceId);
  entry = FabricFamily{};
  entry.family = family;
  entry.identity = identity;
  return family;
}

void LoomBinding::releaseFabricFamilies(
    SurfaceId surfaceId,
    const std::vector<Tag>* removedTags,
    const TagMap<uint64_t>& identities) {
  std::lock_guard lock(fabricFamiliesMutex_);
  auto families = fabricFamilies_.find(surfaceId);
  if (families == fabricFamilies_.end()) {
    return;
  }
  auto release = [&](TagMap<FabricFamily>::iterator it) {
    releasedFabricFamilies_.push_back(std::move(it->second.family));
    return families->second.erase(it);
  };
  if (removedTags != nullptr) {
    for (const auto tag : *removedTags) {
      if (auto it = families->second.find(tag); it != families->second.end()) {
        release(it);
      }
    }
    return;
  }
  for (auto it = families->second.begin(); it != families->second.end();) {
    it = identities.find(it->first) == identities.end() ? release(it)
                                                         : std::next(it);
  }
}

std::shared_ptr<const ShadowNode> LoomBinding::shadowNodeFromJs(
    jsi::Runtime& runtime,
    const jsi::Object& object) {
  if (!object.isHostObject<NodeRef>(runtime)) {
    return nullptr;
  }
  auto ref = object.getHostObject<NodeRef>(runtime);
  if (ref == nullptr || ref->tag == 0 || ref->draft == nullptr ||
      ref->draft->componentName == nullptr) {
    return nullptr;
  }
  {
    // The node handed out last time, while nothing it was made from changed: no lookups.
    std::lock_guard lock(ref->fabricNodeLock);
    if (ref->fabricNode != nullptr && ref->surfaceToken != nullptr &&
        ref->surfaceToken->active.load(std::memory_order_acquire) &&
        ref->fabricNodeIdentity == ref->draft->identity &&
        ref->fabricNodeCompatProps == ref->draft->compatProps.get()) {
      return ref->fabricNode;
    }
  }
  std::shared_ptr<const ShadowNode> result;
  const bool surfaceLive = withSurfaceRenderer(
      ref->surfaceId,
      [&](LoomBinding& binding, const std::shared_ptr<LoomRenderer>& liveRenderer) {
        result = binding.handleShadowNode(*ref);
        // A node handed out after the last compute ended is published now, for the UI thread's reads of it.
        if (!LoomWorker::javaScriptOnUIThread()) {
          const auto publish = [&] { binding.publishIfFamiliesAdded(liveRenderer); };
          if (binding.worker_->onUIThread()) {
            binding.worker_->readLatest(publish);
          } else {
            binding.worker_->readBetweenComputes(publish);
          }
        }
      });
  if (!surfaceLive) {
    // The handle outlived its surface. Fabric's nodes are plain objects that outlive theirs, and a library that
    // still holds one (Reanimated, from a frame on the UI thread) must not find it unusable: an update to a
    // node that is no longer mounted does nothing.
    withAnyBinding([&](LoomBinding& binding) {
      result = binding.handleShadowNode(*ref, false);
      return result != nullptr;
    });
  }
  return result;
}

std::shared_ptr<const ShadowNode> LoomBinding::handleShadowNode(
    const NodeRef& ref,
    bool surfaceLive) {
  if (compat_ == nullptr) {
    return nullptr;
  }
  const auto& draft = *ref.draft;
  const auto* descriptor = draft.compatDescriptor != nullptr
      ? draft.compatDescriptor
      : compat_->registeredDescriptorFor(*draft.componentName);
  if (descriptor == nullptr) {
    return nullptr;
  }
  ShadowNodeFamily::Shared family;
  Props::Shared props;
  {
    std::lock_guard lock(fabricFamiliesMutex_);
    family = surfaceLive
        ? fabricFamilyLocked(
              *descriptor, ref.surfaceId, ref.tag, draft.identity,
              draft.instanceHandle)
        : descriptor->createFamily(ShadowNodeFamilyFragment{
              .tag = ref.tag,
              .surfaceId = ref.surfaceId,
              .instanceHandle = draft.instanceHandle});
    if (draft.compatDescriptor != nullptr && draft.compatProps != nullptr) {
      props = draft.compatProps;
    } else {
      auto& cached = handleProps_[descriptor];
      if (cached == nullptr) {
        // The node stands for a view Loom mounts, so it says it forms one:
        // libraries check this to warn about views that may be flattened.
        PropsParserContext context{ref.surfaceId, compat_->contextContainer()};
        cached = descriptor->cloneProps(
            context,
            nullptr,
            RawProps(folly::dynamic::object("collapsable", false)));
      }
      props = cached;
    }
  }
  if (surfaceLive) {
    std::lock_guard lock(ref.fabricNodeLock);
    if (ref.fabricNode != nullptr && &ref.fabricNode->getFamily() == family.get() &&
        ref.fabricNode->getProps() == props) {
      return ref.fabricNode;
    }
  }
  auto state = descriptor->createInitialState(props, family);
  std::shared_ptr<const ShadowNode> node = descriptor->createShadowNode(
      ShadowNodeFragment{.props = props, .state = state}, family);
  if (surfaceLive) {
    std::lock_guard lock(ref.fabricNodeLock);
    ref.fabricNode = node;
    ref.fabricNodeIdentity = draft.identity;
    ref.fabricNodeCompatProps = draft.compatProps.get();
  }
  return node;
}

std::shared_ptr<ShadowNode> LoomBinding::fabricNodeFrom(
    const FabricSource& source,
    Tag tag,
    std::shared_ptr<const std::vector<std::shared_ptr<const ShadowNode>>>
        children) {
  if (compat_ == nullptr) {
    return nullptr;
  }
  FabricSource::Node info;
  if (!source.node(tag, info)) {
    return nullptr;
  }
  const ComponentDescriptor* descriptor = info.compatDescriptor;
  Props::Shared props = info.compatProps;
  if (descriptor == nullptr) {
    descriptor = compat_->registeredDescriptorFor(*info.componentName);
    props = nullptr;
  }
  if (descriptor == nullptr) {
    return nullptr;
  }
  const auto surfaceId = source.renderer.surfaceId();
  ShadowNodeFamily::Shared family;
  {
    std::lock_guard lock(fabricFamiliesMutex_);
    family = fabricFamilyLocked(
        *descriptor,
        surfaceId,
        tag,
        info.identity,
        source.instanceHandle(tag),
        source.latest());
    if (props == nullptr) {
      // A published read caches nothing: an entry it would fill may be a newer node's.
      FabricFamily transient;
      auto& entry = source.latest() ? fabricFamilies_[surfaceId][tag] : transient;
      if (entry.props != nullptr &&
          entry.propsGeneration == info.propsGeneration &&
          entry.propsDescriptor == descriptor) {
        props = entry.props;
      } else {
        PropsParserContext context{surfaceId, compat_->contextContainer()};
        try {
          props = descriptor->cloneProps(
              // The compatibility boundary (cached by props generation below).
              context, nullptr, RawProps(info.props->toDynamic()));
        } catch (const std::exception& error) {
          LOG(WARNING) << "Loom compat: cannot parse props of "
                       << *info.componentName << ": " << error.what();
          props = descriptor->cloneProps(
              context, nullptr, RawProps(folly::dynamic::object()));
        }
        entry.props = props;
        entry.propsGeneration = info.propsGeneration;
        entry.propsDescriptor = descriptor;
      }
    }
  }
  auto state = descriptor->createInitialState(props, family);
  auto node = children != nullptr
      ? descriptor->createShadowNode(
            ShadowNodeFragment{
                .props = props, .children = children, .state = state},
            family)
      : descriptor->createShadowNode(
            ShadowNodeFragment{.props = props, .state = state}, family);
  if (auto* layoutable = dynamic_cast<LayoutableShadowNode*>(node.get())) {
    LoomRenderer::Metrics metrics;
    if (source.metrics(
            tag,
            info.parent == source.rootTag() ? 0 : info.parent,
            metrics,
            /*includeTransform=*/false,
            /*includeScroll=*/false)) {
      layoutable->setLayoutMetrics(layoutMetricsFrom(metrics));
    }
  }
  return node;
}

std::shared_ptr<const ShadowNode> LoomBinding::newestShadowNode(
    const ShadowNode& shadowNode) {
  const auto surfaceId = shadowNode.getSurfaceId();
  const auto tag = shadowNode.getTag();
  if (tag == surfaceId) {
    // The surface root is the shadow tree's own.
    return nullptr;
  }
  std::shared_ptr<const ShadowNode> result;
  withSurfaceRenderer(
      surfaceId,
      [&](LoomBinding& binding,
          const std::shared_ptr<LoomRenderer>& liveRenderer) {
        binding.synchronizeForFabricRead();
        binding.readForFabric(
            liveRenderer,
            [&] {
              result = binding.fabricNodeFrom(LiveFabricSource(*liveRenderer), tag, nullptr);
              binding.publishIfFamiliesAdded(liveRenderer);
            },
            [&](const LoomRenderer::PublishedView& view) {
              result = binding.fabricNodeFrom(PublishedFabricSource(*liveRenderer, view), tag, nullptr);
            });
      });
  return result;
}

std::optional<LayoutMetrics> LoomBinding::relativeLayoutMetrics(
    const ShadowNode& shadowNode,
    const ShadowNode* ancestorShadowNode,
    LayoutableShadowNode::LayoutInspectingPolicy policy) {
  const auto surfaceId = shadowNode.getSurfaceId();
  std::optional<LayoutMetrics> result;
  withSurfaceRenderer(
      surfaceId,
      [&](LoomBinding& binding,
          const std::shared_ptr<LoomRenderer>& liveRenderer) {
        binding.synchronizeForFabricRead();
        const auto ancestorTag = ancestorShadowNode == nullptr ||
                ancestorShadowNode->getTag() == surfaceId
            ? Tag{0}
            : ancestorShadowNode->getTag();
        const auto read = [&](const FabricSource& source) {
          LoomRenderer::Metrics metrics;
          if (!source.metrics(shadowNode.getTag(), ancestorTag, metrics, policy.includeTransform, true)) {
            result = EmptyLayoutMetrics;
            return;
          }
          if (ancestorTag == 0 && policy.includeViewportOffset) {
            const auto constraints = binding.constraintsFor(surfaceId);
            metrics.x += constraints.viewportOffsetX;
            metrics.y += constraints.viewportOffsetY;
          }
          result = layoutMetricsFrom(metrics);
        };
        if (!binding.worker_->onUIThread() && !binding.worker_->onComputingThread()) {
          // The scroll offsets are read first, from the UI thread, with the gate released: the UI thread may be
          // waiting for it.
          auto gate = binding.worker_->readLock();
          LoomRenderer::LiveReadScope liveReads(*liveRenderer, shadowNode.getTag(), false, nullptr, &gate, true);
          read(LiveFabricSource(*liveRenderer));
          return;
        }
        binding.readForFabric(
            liveRenderer,
            [&] { read(LiveFabricSource(*liveRenderer)); },
            [&](const LoomRenderer::PublishedView& view) { read(PublishedFabricSource(*liveRenderer, view)); });
      });
  return result;
}

bool LoomBinding::apiRead(
    SurfaceId surfaceId,
    bool synced,
    const LoomFunction<void(const LoomRenderer&, const SurfaceConstraints&)>&
        read) {
  auto liveRenderer = findRenderer(surfaceId);
  if (liveRenderer == nullptr) {
    return false;
  }
  if (synced) {
    // A synced read sees the animated paint the views show: fold it in a job of the surface first.
    bool ledger = false;
    {
      std::lock_guard state(stateMutex_);
      const auto it = paintLedger_.find(surfaceId);
      ledger = it != paintLedger_.end() && !it->second.empty();
    }
    if (auto token = ledger ? tokenFor(surfaceId) : nullptr) {
      submitWorkerOperation(std::move(token), [] {}, nullptr, /*synchronous=*/false);
    }
  }
  const auto body = [&] {
    read(*liveRenderer, constraintsFor(surfaceId));
  };
  return synced ? worker_->readSynced(body) : worker_->readLatest(body);
}

void LoomBinding::apiUpdateProps(
    SurfaceId surfaceId,
    Tag tag,
    LoomProps props) {
  auto liveRenderer = findRenderer(surfaceId);
  if (liveRenderer == nullptr) {
    return;
  }
  // Staging needs the node's identity, from the renderer. Off the UI thread that waits at most for a compute in
  // progress. The UI thread does not wait for one (it may be waiting for this thread): the compute in progress
  // stages the props as it ends (`stagePendingApiProps`), with the node a wait would have found.
  std::optional<uint64_t> identity;
  const auto live = [&] {
    if (liveRenderer->exists(tag)) {
      identity = liveRenderer->identityOf(tag);
    }
  };
  if (!worker_->onUIThread() || LoomWorker::javaScriptOnUIThread()) {
    worker_->readBetweenComputes(live);
  } else if (!worker_->readLatest(live)) {
    {
      std::lock_guard lock(pendingApiPropsMutex_);
      pendingApiProps_.push_back({surfaceId, tag, std::move(props)});
      hasPendingApiProps_.store(true, std::memory_order_release);
    }
    // The compute may have ended before the push: then staged here, or on the UI thread once the gate is free.
    stagePendingApiPropsOnUI();
    return;
  }
  if (!identity.has_value()) {
    return;
  }
  stageNativeProps(tag, *identity, tokenFor(surfaceId), std::move(props));
}

void LoomBinding::stagePendingApiProps() {
  if (!hasPendingApiProps_.load(std::memory_order_acquire)) {
    return;
  }
  std::vector<PendingApiProps> pending;
  {
    std::lock_guard lock(pendingApiPropsMutex_);
    pending.swap(pendingApiProps_);
    hasPendingApiProps_.store(false, std::memory_order_relaxed);
  }
  for (auto& entry : pending) {
    const auto renderer = findRenderer(entry.surfaceId);
    if (renderer == nullptr || !renderer->exists(entry.tag)) {
      continue;
    }
    if (auto token = tokenFor(entry.surfaceId)) {
      stageNativeProps(entry.tag, renderer->identityOf(entry.tag), std::move(token), std::move(entry.props));
    }
  }
}

void LoomBinding::stagePendingApiPropsOnUI() {
  if (hasPendingApiProps_.load(std::memory_order_acquire)) {
    worker_->readLatestOrNotify([this] { stagePendingApiProps(); });
  }
}

std::optional<ShadowTreeCommitStatus> LoomBinding::commitOnDemand(
    const ShadowTree& shadowTree,
    const ShadowTreeCommitTransaction& transaction) {
  std::optional<ShadowTreeCommitStatus> result;
  withSurfaceRenderer(
      shadowTree.getSurfaceId(),
      [&](LoomBinding& binding,
          const std::shared_ptr<LoomRenderer>& liveRenderer) {
        {
          std::lock_guard lock(binding.fabricFamiliesMutex_);
          if (!binding.fabricFamilies_.contains(shadowTree.getSurfaceId())) {
            return;
          }
        }
        binding.synchronizeForFabricRead();
        // The renderer is read between computes; released before the transaction, which runs caller code.
        LoomComputeGateLock computeGate;
        std::shared_ptr<const LoomRenderer::PublishedView> view;
        if (binding.worker_->onComputingThread()) {
          // Reads its own compute.
        } else if (!binding.worker_->onUIThread()) {
          computeGate = binding.worker_->readLock();
        } else if (LoomWorker::javaScriptOnUIThread()) {
          binding.worker_->lockGateOnUI(computeGate);
        } else {
          computeGate = binding.worker_->tryReadLock();
          if (!computeGate.owns_lock()) {
            view = binding.publishedView(liveRenderer);
            if (view == nullptr) {
              return;
            }
          }
        }
        if (view != nullptr) {
          result = binding.commitOnDemandImpl(
              PublishedFabricSource(*liveRenderer, *view), computeGate, shadowTree, transaction);
        } else {
          result = binding.commitOnDemandImpl(LiveFabricSource(*liveRenderer), computeGate, shadowTree, transaction);
        }
      });
  return result;
}

std::optional<ShadowTreeCommitStatus> LoomBinding::commitOnDemandImpl(
    const FabricSource& source,
    LoomComputeGateLock& computeGate,
    const ShadowTree& shadowTree,
    const ShadowTreeCommitTransaction& transaction) {
  const auto surfaceId = shadowTree.getSurfaceId();
  std::vector<Tag> held;
  {
    std::lock_guard lock(fabricFamiliesMutex_);
    auto families = fabricFamilies_.find(surfaceId);
    if (families == fabricFamilies_.end()) {
      return std::nullopt;
    }
    for (const auto& [tag, entry] : families->second) {
      held.push_back(tag);
    }
  }
  if (held.empty()) {
    return std::nullopt;
  }
  const auto rootTag = source.rootTag();

  // The held nodes and every ancestor up to the surface root; a node that is
  // no longer attached to the root is left out.
  std::unordered_set<Tag> included;
  std::vector<Tag> chain;
  for (const auto tag : held) {
    chain.clear();
    auto current = tag;
    bool attached = false;
    while (current != 0) {
      if (current == rootTag || included.contains(current)) {
        attached = true;
        break;
      }
      FabricSource::Node info;
      if (!source.node(current, info) || info.identity == 0) {
        break;
      }
      chain.push_back(current);
      current = info.parent;
    }
    if (attached) {
      included.insert(chain.begin(), chain.end());
    }
  }
  if (included.empty()) {
    return std::nullopt;
  }

  // Built bottom-up, children in the renderer's order.
  std::unordered_map<Tag, std::shared_ptr<const ShadowNode>> built;
  TagMap<uint64_t> identities;
  LoomFunction<std::shared_ptr<const ShadowNode>(Tag)> build =
      [&](Tag tag) -> std::shared_ptr<const ShadowNode> {
    auto children =
        std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>();
    if (const auto* childTags = source.children(tag)) {
      for (const auto child : std::vector<Tag>(*childTags)) {
        if (included.contains(child)) {
          if (auto node = build(child)) {
            children->push_back(std::move(node));
          }
        }
      }
    }
    auto node = fabricNodeFrom(source, tag, std::move(children));
    if (node != nullptr) {
      built.emplace(tag, node);
      FabricSource::Node info;
      source.node(tag, info);
      identities[tag] = info.identity;
    }
    return node;
  };

  auto rootChildren =
      std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>();
  if (const auto* childTags = source.children(rootTag)) {
    for (const auto child : std::vector<Tag>(*childTags)) {
      if (included.contains(child)) {
        if (auto node = build(child)) {
          rootChildren->push_back(std::move(node));
        }
      }
    }
  }
  if (built.empty()) {
    return std::nullopt;
  }
  if (computeGate.owns_lock()) {
    computeGate.unlock();
  }

  const auto currentRoot = shadowTree.getCurrentRevision().rootShadowNode;
  auto partialRoot = std::static_pointer_cast<const RootShadowNode>(
      currentRoot->ShadowNode::clone(
          {.props = ShadowNodeFragment::propsPlaceholder(),
           .children = rootChildren}));

  LoomRawPropsCapture capture;
  RootShadowNode::Unshared newRoot;
  {
    LoomRawPropsCaptureScope scope(capture);
    newRoot = transaction(*partialRoot);
  }
  if (newRoot == nullptr) {
    return ShadowTreeCommitStatus::Cancelled;
  }

  // The props the transaction changed, as the raw props it applied.
  std::vector<std::pair<Tag, folly::dynamic>> patches;
  LoomFunction<void(const ShadowNode&)> collect = [&](const ShadowNode& node) {
    for (const auto& child : node.getChildren()) {
      auto previous = built.find(child->getTag());
      if (previous == built.end()) {
        continue;
      }
      if (child == previous->second) {
        continue;
      }
      if (child->getProps() != previous->second->getProps()) {
        auto raw = capture.rawProps.find(child->getProps().get());
        if (raw != capture.rawProps.end() && raw->second.isObject() &&
            !raw->second.empty()) {
          patches.emplace_back(child->getTag(), std::move(raw->second));
        }
      }
      collect(*child);
    }
  };
  collect(*newRoot);
  if (patches.empty()) {
    return std::nullopt;
  }

  auto token = tokenFor(surfaceId);
  for (auto& [tag, props] : patches) {
    stageNativeProps(tag, identities[tag], token, LoomProps::hoisted(props));
  }
  return ShadowTreeCommitStatus::Succeeded;
}

#else // LOOM_RENDERER

void loomStageCommitAnimationProps(SurfaceId, Tag, const folly::dynamic&) {}

#endif // LOOM_RENDERER

} // namespace facebook::react
