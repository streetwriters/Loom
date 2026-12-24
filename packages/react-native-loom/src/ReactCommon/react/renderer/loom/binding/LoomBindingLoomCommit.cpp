/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// LoomBinding: `loomCommit`, the entry point of the JS renderer's commit buffer.
//
// Read on the JS thread (JSI only for the side entries), then applied through
// the core API on the worker, or inline for a small commit, exactly as a
// `completeRoot` is today. Nothing here touches JSI off the JS thread.

#include "LoomBindingInternals.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include "../core/LoomMarks.h"

#include <algorithm>
#include <map>
#include <mutex>
#include "LoomCommitApply.h"
#include "LoomCommitProfile.h"
#include "LoomCommitReader.h"

#if LOOM_RENDERER
namespace facebook::react {

namespace {
const char* const kOpNames[loom_commit::OpcodeCount] = {
    "", "defineKey", "defineType", "defineString", "defineStyle", "create",
    "createText", "update", "text", "append", "insert", "remove", "hide", "unhide", "adopt", "defineTemplate",
    "instantiate", "defineChannel", "channel"};
// Running totals over every profiled commit (not just the recent ones), reset when read.
struct StatTotals {
  struct Field {
    double sum{0};
    double max{0};
    double count{0};
  };
  std::mutex mutex;
  std::map<std::string, Field> fields;
  void add(const char* name, double value) {
    std::lock_guard lock(mutex);
    auto& field = fields[name];
    field.sum += value;
    field.max = std::max(field.max, value);
    field.count += 1;
  }
};
StatTotals& statTotals() {
  static StatTotals totals;
  return totals;
}
} // namespace

void LoomBinding::loomCommit(
    jsi::Runtime& rt,
    const jsi::Value* arguments,
    size_t count) {
  // loomCommit(rootTag, defsBuffer, defsLength, opsBuffer, opsLength, side)
  const auto entryStart = std::chrono::steady_clock::now();
  requireArguments(rt, "loomCommit", 6, count);
  const auto surface = surfaceIdFromValue(rt, arguments[0]);
  auto defsBuffer = arguments[1].asObject(rt).getArrayBuffer(rt);
  const auto defsLength = static_cast<size_t>(arguments[2].asNumber());
  auto opsBuffer = arguments[3].asObject(rt).getArrayBuffer(rt);
  const auto opsLength = static_cast<size_t>(arguments[4].asNumber());
  if (defsLength * sizeof(double) > defsBuffer.size(rt) ||
      opsLength * sizeof(double) > opsBuffer.size(rt)) {
    throw jsi::JSError(rt, "loomCommit: a length is larger than its buffer");
  }
  auto side = arguments[5].asObject(rt).asArray(rt);

  // The renderer of a surface is created by its first commit, as `publishWorkerCommit` does.
  (void)renderer(surface);
  const auto afterRenderer = std::chrono::steady_clock::now();
  std::shared_ptr<LoomRenderer> owner;
  std::shared_ptr<SurfaceToken> token;
  {
    std::lock_guard state(stateMutex_);
    const auto found = renderers_.find(surface);
    const auto surfaceToken = surfaceTokens_.find(surface);
    if (found == renderers_.end() || surfaceToken == surfaceTokens_.end() ||
        !surfaceToken->second->active) {
      owner = nullptr;
    } else {
      owner = found->second;
      token = surfaceToken->second;
    }
  }
  if (owner == nullptr) {
    // The surface is gone, so its ops have nowhere to go; its definitions are shared by every surface and are kept.
    if (defsLength > 0) {
      if (loomCommitTables_ == nullptr) {
        loomCommitTables_ = std::make_shared<loom_commit::Tables>();
      }
      (void)loom_commit::readCommit(
          rt,
          *loomCommitTables_,
          surface,
          reinterpret_cast<const double*>(defsBuffer.data(rt)),
          defsLength,
          nullptr,
          0,
          side,
          nextDraftIdentity_,
          nullptr,
          nullptr);
    }
    return;
  }
  // First commit: React only renders once startup has finished. Resolving here
  // also seeds the text capability answer from the UI thread.
  (void)platformUIExecutor();
  const auto afterExecutor = std::chrono::steady_clock::now();

  if (loomCommitTables_ == nullptr) {
    loomCommitTables_ = std::make_shared<loom_commit::Tables>();
  }
  std::shared_ptr<loom_commit::SurfaceState> surfaceState;
  {
    std::lock_guard state(stateMutex_);
    auto& slot = loomSurfaceStates_[surface];
    if (slot == nullptr) {
      slot = std::make_shared<loom_commit::SurfaceState>();
    }
    surfaceState = slot;
  }
  if (surfaceState->libraries == nullptr) {
    surfaceState->libraries = std::make_shared<LoomLibrarySurface>();
    surfaceState->libraries->surface = surface;
    surfaceState->libraries->submit = [this, token](LoomFunction<void()> work) {
      submitWorkerOperation(token, LoomWorker::Task(std::move(work)), LoomFunction<void()>{}, false, true, false);
    };
    std::lock_guard state(stateMutex_);
    librarySurfaces_[surface] = surfaceState->libraries;
  }
  std::shared_ptr<loom_commit::Stats> statsOwner;
  loom_commit::Stats* stats = nullptr;
  if (LoomWorkerProfile::enabled()) {
    statsOwner = std::make_shared<loom_commit::Stats>();
    stats = statsOwner.get();
  }
  // Components with a descriptor of their own get their props parsed while the commit is read.
  std::shared_ptr<LoomCompat> compat;
  {
    std::lock_guard state(stateMutex_);
    compat = compat_;
  }
  {
    std::vector<Tag> dropped;
    {
      std::lock_guard lock(loomCommitTables_->droppedMutex);
      dropped.swap(loomCommitTables_->dropped);
    }
    for (const auto tag : dropped) {
      loomCommitTables_->compatNodes.erase(tag);
    }
  }
  loom_commit::CompatContext compatContext{
      compat.get(),
      [this](const std::shared_ptr<const std::string>& name) { return compatDescriptorFor(name); },
      &loomCommitTables_->compatNodes};
  const auto readStart = std::chrono::steady_clock::now();
  auto commit = std::make_shared<loom_commit::Commit>(loom_commit::readCommit(
      rt,
      *loomCommitTables_,
      surface,
      reinterpret_cast<const double*>(defsBuffer.data(rt)),
      defsLength,
      reinterpret_cast<const double*>(opsBuffer.data(rt)),
      opsLength,
      side,
      nextDraftIdentity_,
      stats,
      &compatContext));
  if (stats != nullptr) {
    stats->readMs = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - readStart)
                        .count();
  }
  if (statsOwner != nullptr) {
    std::lock_guard lock(loomCommitStatsMutex_);
    loomCommitStatsLog_.push_back(statsOwner);
    if (loomCommitStatsLog_.size() > 64) {
      loomCommitStatsLog_.pop_front();
    }
  }
  if (commit->ops.empty() && commit->channelOps.empty()) {
    return;
  }

  // Text is measured on the worker only when the host can do that; a commit
  // whose props reach host text state is computed on the UI thread.
  bool unsafeTextProps = false;
  if (commit->hasText) {
    for (const auto& entry : commit->entries) {
      if (entry.kind == loom_commit::Kind::Side && propsContainTextEffects(entry.value)) {
        unsafeTextProps = true;
        break;
      }
    }
  }
  const bool textSafe = !commit->hasText || canMeasureTextOnWorker();
  const bool forceSync = forceNextCommitSync_ ||
      (commit->hasText && (!textSafe || unsafeTextProps));
  forceNextCommitSync_ = false;

  // Readers that look a node up before its commit is mounted find it here.
  {
    std::lock_guard state(stateMutex_);
    auto& submitted = submittedIdentities_[surface];
    if (commit->ops.size() > 16) {
      submitted.reserve(submitted.size() + commit->ops.size());
    }
    for (const auto& op : commit->ops) {
      if (op.code == loom_commit::Opcode::Create ||
          op.code == loom_commit::Opcode::CreateText ||
          op.code == loom_commit::Opcode::Adopt) {
        submitted[op.tag] = op.identity;
        if (op.inlineText) {
          submitted[op.tag + 2] = op.textIdentity;
        }
      }
    }
  }
  // What animations staged while React built this commit (`stageCommitAnimationProps`): taken here, so
  // no later commit can apply them.
  auto animationProps = takeCommitAnimationProps(surface);
  auto documentHandle = takePendingDocumentHandle(surface);

  const bool animationFrame = AnimationFrameWork::active();
  const double units = 1.0 + static_cast<double>(commit->ops.size()) +
      (commit->hasText ? 4.0 : 0.0);
  const bool smallCommit = units <= kInlineMaxUnits;
  const bool inlineEligible = !forceSync &&
      (LoomSettings::enabled(LoomSettingId::InlineCommits) ||
       (smallCommit &&
        smallCommitMs_.load(std::memory_order_relaxed) < kInlineBudgetMs));

  auto identities = std::make_shared<TagMap<uint64_t>>();
  auto removedTags = std::make_shared<std::vector<Tag>>();
  auto fullIdentities = std::make_shared<bool>(false);
  auto result = std::make_shared<loom_commit::ApplyResult>();
  auto applied = [this, token, identities, removedTags, fullIdentities] {
    applyPublishedIdentities(
        token,
        *identities,
        std::vector<std::shared_ptr<DraftNode>>{},
        *fullIdentities ? nullptr : removedTags.get());
  };
  auto tables = loomCommitTables_;
  auto state = surfaceState;
  auto compute = LoomWorker::Task([this,
                                   owner,
                                   commit,
                                   tables,
                                   state,
                                   statsOwner,
                                   result,
                                   identities,
                                   removedTags,
                                   fullIdentities,
                                   documentHandle,
                                   animationProps,
                                   animationFrame,
                                   forceSync,
                                   smallCommit,
                                   publishIdentities = applied] {
    const auto computeStart = std::chrono::steady_clock::now();
    const bool fullCommit =
        owner->nextCommitIsFull() || documentHandle != nullptr;
    owner->setAnimationFrameCommit(animationFrame);
    loom_commit::Stats applied;
    loom_commit::applyCommit(
        *owner,
        *state,
        *commit,
        *result,
        statsOwner != nullptr ? &applied : nullptr,
        animationProps.get());
    if (statsOwner != nullptr) {
      std::lock_guard lock(loomCommitStatsMutex_);
      statsOwner->applyMs = applied.applyMs;
      statsOwner->nodesCreated = applied.nodesCreated;
      statsOwner->nodesUpdated = applied.nodesUpdated;
      statsOwner->nodesRemoved = applied.nodesRemoved;
      statsOwner->createPropsMs = applied.createPropsMs;
      statsOwner->createNodeMs = applied.createNodeMs;
      statsOwner->updateMs = applied.updateMs;
      statsOwner->childrenMs = applied.childrenMs;
      statsOwner->commitMs = applied.commitMs;
    }
    if (statsOwner != nullptr) {
      auto& totals = statTotals();
      totals.add("applyMs", applied.applyMs);
      totals.add("createPropsMs", applied.createPropsMs);
      totals.add("createNodeMs", applied.createNodeMs);
      totals.add("updateMs", applied.updateMs);
      totals.add("childrenMs", applied.childrenMs);
      totals.add("commitMs", applied.commitMs);
      totals.add("nodesCreated", applied.nodesCreated);
      totals.add("nodesUpdated", applied.nodesUpdated);
      totals.add("nodesRemoved", applied.nodesRemoved);
    }
    if (documentHandle != nullptr) {
      owner->setInstanceHandle(commit->surface, documentHandle);
    }
    owner->setAnimationFrameCommit(false);
    if (loom::internal::wantsLayoutCommitted(*apiInstance_)) {
      std::vector<Tag> changed;
      changed.reserve(commit->ops.size());
      for (const auto& op : commit->ops) {
        changed.push_back(op.tag);
      }
      std::sort(changed.begin(), changed.end());
      changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
      loom::internal::notifyLayoutCommitted(*apiInstance_, commit->surface, std::move(changed));
    }
    if (smallCommit) {
      const double ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - computeStart)
                            .count();
      const double previous = smallCommitMs_.load(std::memory_order_relaxed);
      smallCommitMs_.store(
          static_cast<float>(previous * 0.7 + ms * 0.3),
          std::memory_order_relaxed);
    }
    *removedTags = owner->takeDroppedTags();
    {
      std::lock_guard lock(tables->droppedMutex);
      tables->dropped.insert(tables->dropped.end(), removedTags->begin(), removedTags->end());
    }
    loom_commit::forgetNodes(*state, *removedTags);
    for (const auto& [tag, identity] : result->created) {
      (*identities)[tag] = identity;
    }
    if (fullCommit) {
      // A commit that walked the whole tree reports the whole live set.
      *fullIdentities = true;
      removedTags->clear();
      identities->clear();
      LoomFunction<void(Tag)> collect = [&](Tag tag) {
        if (identities->count(tag)) {
          return;
        }
        (*identities)[tag] = owner->identityOf(tag);
        if (const auto* children = owner->childrenOfRef(tag);
            children != nullptr) {
          for (const auto child : *children) {
            collect(child);
          }
        }
      };
      collect(owner->rootTag());
    }
    if (forceSync) {
      publishIdentities();
    }
  });
  if (observerSignals_.commit.before) {
    std::vector<Tag> parents;
    for (const auto& op : commit->ops) {
      if (op.code == loom_commit::Opcode::Append || op.code == loom_commit::Opcode::Insert ||
          op.code == loom_commit::Opcode::Remove) {
        parents.push_back(op.tag);
      } else if ((op.code == loom_commit::Opcode::Create || op.code == loom_commit::Opcode::CreateText) && op.a != 0) {
        parents.push_back(op.a);
      }
    }
    observerSignals_.commit.before(surface, parents);
  }
  const auto submitStart = std::chrono::steady_clock::now();
  submitWorkerOperation(
      token,
      std::move(compute),
      forceSync ? LoomFunction<void()>{} : std::move(applied),
      forceSync,
      true,
      inlineEligible,
      forceSync ? 0 : workerTaskFor(rt, *token));
  if (forceSync && worker_->onUIThread()) {
    worker_->synchronize();
  }
  if (observerSignals_.commit.after) {
    observerSignals_.commit.after(rt, surface);
  }
  if (statsOwner != nullptr) {
    const auto end = std::chrono::steady_clock::now();
    std::lock_guard lock(loomCommitStatsMutex_);
    statsOwner->submitMs = std::chrono::duration<double, std::milli>(end - submitStart).count();
    statsOwner->rendererMs = std::chrono::duration<double, std::milli>(afterRenderer - entryStart).count();
    statsOwner->executorMs = std::chrono::duration<double, std::milli>(afterExecutor - afterRenderer).count();
    statsOwner->entryMs = std::chrono::duration<double, std::milli>(readStart - entryStart).count();
    statsOwner->afterReadMs = std::chrono::duration<double, std::milli>(end - readStart).count() - statsOwner->readMs;
    auto& totals = statTotals();
    totals.add("readMs", statsOwner->readMs);
    totals.add("submitMs", statsOwner->submitMs);
    totals.add("entryMs", statsOwner->entryMs);
    totals.add("afterReadMs", statsOwner->afterReadMs);
    totals.add("defsSlots", statsOwner->defsSlots);
    totals.add("opsSlots", statsOwner->opsSlots);
    totals.add("sideEntries", statsOwner->sideEntries);
    for (int code = loom_commit::Create; code < loom_commit::OpcodeCount; code++) {
      totals.add(kOpNames[code], statsOwner->opsByCode[code]);
    }
  }
}

LoomBinding::NodeIdentity LoomBinding::resolveNodeIdentity(Tag tag, SurfaceId containerSurface) {
  NodeIdentity found;
  {
    std::lock_guard state(stateMutex_);
    // A replayed node is mounted with no identity until its adopting commit is applied; the identity
    // that commit registered when it was read (`submittedIdentities_`) is the one to use then.
    if (const auto mounted = mounted_.find(tag);
        mounted != mounted_.end() && mounted->second.identity != 0) {
      found.surface = mounted->second.token->surfaceId;
      found.identity = mounted->second.identity;
      found.token = mounted->second.token;
    } else {
      for (const auto& [surfaceId, submitted] : submittedIdentities_) {
        if (const auto entry = submitted.find(tag); entry != submitted.end()) {
          found.surface = surfaceId;
          found.identity = entry->second;
          break;
        }
      }
    }
  }
  if (found.identity == 0) {
    // A node no native view was published for (a flattened one) still has its place in the renderer's tree.
    if (const auto owner = rendererOwning(tag); owner != nullptr && owner->identityOf(tag) != 0) {
      found.surface = owner->surfaceId();
      found.identity = owner->identityOf(tag);
      found.token = tokenFor(found.surface);
    }
  }
  if (found.identity == 0 && containerSurface != 0) {
    // A live surface's view gets its identity with the commit that creates it; a stopped one's never does.
    auto token = tokenFor(containerSurface);
    if (!token->active) {
      found.surface = containerSurface;
      found.identity = ++nextDraftIdentity_;
      found.token = std::move(token);
    }
  }
  return found;
}

std::shared_ptr<LoomBinding::NodeRef> LoomBinding::makeLoomNodeRef(
    jsi::Runtime& rt,
    Tag tag,
    const std::string& componentName,
    const jsi::Value& fiber,
    SurfaceId containerSurface) {
  auto [surface, identity, token] = resolveNodeIdentity(tag, containerSurface);
  if (identity == 0) {
    return nullptr;
  }
  if (token == nullptr) {
    token = tokenFor(surface);
  }
  auto draft = std::make_shared<DraftNode>();
  draft->surfaceId = surface;
  draft->surfaceGeneration = token->generation;
  draft->identity = identity;
  draft->tag = tag;
  // What a library that turns the handle into a ShadowNode needs (see `handleShadowNode`).
  auto& interned = internedComponentNames_[componentName];
  if (interned == nullptr) {
    interned = std::make_shared<const std::string>(componentName);
  }
  draft->componentName = interned;
  classifyDraft(*draft);
  draft->compatDescriptor = compatDescriptorFor(interned);
  if (fiber.isObject()) {
    draft->instanceHandle = instanceHandleFromValue(rt, fiber, jsi::Value(static_cast<double>(tag)));
  }
  draft->committedSnapshot = true;
  draft->childrenExplicit = false;
  return std::make_shared<NodeRef>(surface, tag, std::move(token), std::move(draft));
}

jsi::Value LoomBinding::loomCommitStats(jsi::Runtime& rt) {
  std::deque<std::shared_ptr<loom_commit::Stats>> recent;
  {
    std::lock_guard lock(loomCommitStatsMutex_);
    recent.swap(loomCommitStatsLog_);
  }
  jsi::Array result(rt, recent.size());
  size_t index = 0;
  for (const auto& entry : recent) {
    std::lock_guard lock(loomCommitStatsMutex_);
    jsi::Object object(rt);
    object.setProperty(rt, "defsSlots", static_cast<double>(entry->defsSlots));
    object.setProperty(rt, "opsSlots", static_cast<double>(entry->opsSlots));
    object.setProperty(rt, "sideEntries", static_cast<double>(entry->sideEntries));
    object.setProperty(rt, "readMs", entry->readMs);
    object.setProperty(rt, "applyMs", entry->applyMs);
    object.setProperty(rt, "submitMs", entry->submitMs);
    object.setProperty(rt, "createPropsMs", entry->createPropsMs);
    object.setProperty(rt, "createNodeMs", entry->createNodeMs);
    object.setProperty(rt, "updateMs", entry->updateMs);
    object.setProperty(rt, "childrenMs", entry->childrenMs);
    object.setProperty(rt, "commitMs", entry->commitMs);
    object.setProperty(rt, "rendererMs", entry->rendererMs);
    object.setProperty(rt, "executorMs", entry->executorMs);
    object.setProperty(rt, "entryMs", entry->entryMs);
    object.setProperty(rt, "afterReadMs", entry->afterReadMs);
    object.setProperty(rt, "nodesCreated", static_cast<double>(entry->nodesCreated));
    object.setProperty(rt, "nodesUpdated", static_cast<double>(entry->nodesUpdated));
    object.setProperty(rt, "nodesRemoved", static_cast<double>(entry->nodesRemoved));
    jsi::Object ops(rt);
    for (int code = loom_commit::Create; code < loom_commit::OpcodeCount; code++) {
      ops.setProperty(rt, kOpNames[code], static_cast<double>(entry->opsByCode[code]));
    }
    object.setProperty(rt, "opsByCode", std::move(ops));
    result.setValueAtIndex(rt, index++, std::move(object));
  }
  // `totals`: {field: [sum, max, count]} over every commit since the last read.
  std::map<std::string, StatTotals::Field> totals;
  {
    auto& running = statTotals();
    std::lock_guard lock(running.mutex);
    totals.swap(running.fields);
  }
  jsi::Object totalsObject(rt);
  for (const auto& [name, field] : totals) {
    jsi::Array triple(rt, 3);
    triple.setValueAtIndex(rt, 0, field.sum);
    triple.setValueAtIndex(rt, 1, field.max);
    triple.setValueAtIndex(rt, 2, field.count);
    totalsObject.setProperty(rt, name.c_str(), std::move(triple));
  }
  result.setProperty(rt, "totals", std::move(totalsObject));
  return result;
}

} // namespace facebook::react
#endif // LOOM_RENDERER
