/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */


// LoomBinding: the JavaScript host object (`nativeFabricUIManager`).

#include "LoomBindingInternals.h"
#include "LoomCommitFormat.h"
#include "LoomTransitions.h"

#include "../core/LoomMarks.h"
#include "../core/LoomPaint.h"
#include "../core/LoomSnapshot.h"
#include "../core/LoomInput.h"
#include "../core/LoomSources.h"
#include "../core/LoomStyleMath.h"
#include "../core/LoomViewTransitions.h"
#include <jsi/JSIDynamic.h>
#include "../list/LoomListController.h"
#include <react/renderer/runtimescheduler/LoomFrameMonitor.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>

#include <cstdio>
#include <future>
#include <unordered_set>

#if LOOM_RENDERER
namespace facebook::react {

namespace {

/**
 * A signal value from JS, in the form the commit buffer writes: a number (a colour is an int), a
 * string, a boolean, null (a reset), or an array or plain object of those (a transform, a shadow
 * offset). JS only sends what it processed and checked; anything else converts to null.
 */
LoomValue signalValueFromJs(jsi::Runtime& rt, const jsi::Value& value) {
  if (value.isNumber()) {
    return value.asNumber();
  }
  if (value.isString()) {
    return LoomValue(value.asString(rt).utf8(rt));
  }
  if (value.isBool()) {
    return value.getBool();
  }
  if (value.isObject()) {
    return LoomValue::fromJsi(rt, value);
  }
  return nullptr;
}

/**
 * The hydration mirror as JS reads it: an array of `[tag, jsType, propsHash, text|null, children]`,
 * children nested the same way. Only the fields `canHydrate*` and `Adopt` need.
 */
folly::dynamic mirrorToDynamic(const SnapshotMirror& mirror) {
  std::unordered_map<Tag, const SnapshotNode*> byTag;
  byTag.reserve(mirror.nodes.size());
  for (const auto& node : mirror.nodes) {
    byTag[node.tag] = &node;
  }
  std::function<folly::dynamic(Tag)> build = [&](Tag tag) -> folly::dynamic {
    const auto found = byTag.find(tag);
    if (found == byTag.end()) {
      return nullptr;
    }
    const auto& node = *found->second;
    auto children = folly::dynamic::array();
    for (const auto child : node.children) {
      children.push_back(build(child));
    }
    auto entry = folly::dynamic::array();
    entry.push_back(static_cast<int64_t>(node.tag));
    entry.push_back(node.jsType);
    entry.push_back(node.nativeType);
    entry.push_back(static_cast<int64_t>(node.propsHash));
    entry.push_back(node.isText ? folly::dynamic(node.text) : folly::dynamic(nullptr));
    entry.push_back(std::move(children));
    if (!node.shellId.empty() || node.boundaryOpen != 0 || node.boundaryClose != 0) {
      auto placeholders = folly::dynamic::array();
      for (const auto tag : node.shellPlaceholders) {
        placeholders.push_back(static_cast<int64_t>(tag));
      }
      entry.push_back(std::move(placeholders));
      // [open, close]: the Suspense boundaries that open before / close after this node.
      entry.push_back(folly::dynamic::array(node.boundaryOpen, node.boundaryClose));
    }
    return entry;
  };
  auto root = folly::dynamic::array();
  for (const auto child : mirror.rootChildren) {
    root.push_back(build(child));
  }
  return root;
}

} // namespace

void LoomBinding::storeHydrationMirror(SurfaceId surfaceId, SnapshotMirror mirror) {
  std::lock_guard lock(snapshotMutex_);
  hydrationMirrors_[surfaceId] = std::move(mirror);
}

std::optional<SnapshotMirror> LoomBinding::takeHydrationMirror(SurfaceId surfaceId) {
  std::lock_guard lock(snapshotMutex_);
  const auto mirror = hydrationMirrors_.find(surfaceId);
  if (mirror == hydrationMirrors_.end()) {
    return std::nullopt;
  }
  auto taken = std::move(mirror->second);
  hydrationMirrors_.erase(mirror);
  return taken;
}

std::mutex LoomBinding::pendingReplaysMutex_;
std::vector<LoomBinding::PendingSnapshotReplay> LoomBinding::pendingReplays_;

void LoomBinding::startSnapshotReplay(UIManager& manager, SurfaceId surfaceId, std::string appKey) {
  if (surfaceId == 0) {
    return;
  }
  size_t bindings = 0;
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    if (auto* binding = lifetime->binding;
        binding != nullptr && &binding->getUIManager() == &manager) {
      LoomMarks::trace(
          "startSurface hook",
          "surface=" + std::to_string(surfaceId) + " binding=found");
      binding->startSnapshotReplayInternal(surfaceId, std::move(appKey));
      return;
    }
    bindings++;
  }
  // The surface can start before the JS runtime installs the binding (iOS bridgeless): keep the
  // request; the binding drains it when it is constructed, still before JS renders.
  {
    std::lock_guard lock(pendingReplaysMutex_);
    if (pendingReplays_.size() >= kMaxPendingSnapshotReplays) {
      pendingReplays_.erase(pendingReplays_.begin());
    }
    pendingReplays_.push_back({&manager, surfaceId, std::move(appKey)});
    char buffer[128];
    std::snprintf(
        buffer,
        sizeof(buffer),
        "queued surface=%zu manager=%p",
        pendingReplays_.size(),
        static_cast<void*>(&manager));
    LoomMarks::trace("startSurface hook", buffer);
  }
  LoomMarks::trace(
      "startSurface hook",
      "surface=" + std::to_string(surfaceId) + " binding=pending bindings=" +
          std::to_string(bindings));
}

void LoomBinding::forgetPendingSnapshotReplay(SurfaceId surfaceId) {
  std::lock_guard lock(pendingReplaysMutex_);
  for (auto it = pendingReplays_.begin(); it != pendingReplays_.end();) {
    if (it->surfaceId == surfaceId) {
      it = pendingReplays_.erase(it);
    } else {
      ++it;
    }
  }
}

void LoomBinding::drainPendingSnapshotReplays() {
  std::vector<PendingSnapshotReplay> mine;
  std::string trace;
  {
    std::lock_guard lock(pendingReplaysMutex_);
    size_t mismatchedManagers = 0;
    auto* const manager = &getUIManager();
    for (auto it = pendingReplays_.begin(); it != pendingReplays_.end();) {
      // The surface id is what identifies the replay; a different manager pointer is recorded
      // (one process can hand the binding a scheduler whose UIManager is not the one the surface
      // started on) but must not drop the request.
      if (it->manager != manager) {
        mismatchedManagers++;
      }
      char buffer[96];
      std::snprintf(
          buffer,
          sizeof(buffer),
          "%s surface=%u entryManager=%p manager=%p",
          it->manager == manager ? "match" : "manager-mismatch",
          static_cast<unsigned>(it->surfaceId),
          static_cast<void*>(it->manager),
          static_cast<void*>(manager));
      trace += std::string(trace.empty() ? "" : " | ") + buffer;
      mine.push_back(*it);
      it = pendingReplays_.erase(it);
    }
    if (mine.empty()) {
      return;
    }
    char head[96];
    std::snprintf(
        head,
        sizeof(head),
        "total=%zu matched=%zu managerMismatch=%zu ",
        mine.size(),
        mine.size(),
        mismatchedManagers);
    trace = std::string(head) + trace;
  }
  LoomMarks::trace("drain pending", trace);
  for (const auto& entry : mine) {
    startSnapshotReplayInternal(entry.surfaceId, entry.appKey);
  }
}

size_t LoomBinding::pendingReplayCount() {
  std::lock_guard lock(pendingReplaysMutex_);
  return pendingReplays_.size();
}

void LoomBinding::snapshotTrace(std::string message) {
  LoomMarks::trace("js", message);
}

void LoomBinding::startSnapshotReplayInternal(SurfaceId surfaceId, std::string appKey) {
  {
    // Every surface start records its app key (a capture stores it), before any gating.
    std::lock_guard lock(snapshotMutex_);
    surfaceAppKeys_[surfaceId] = appKey;
  }
  if (LoomSettings::get(LoomSettingId::Snapshot) == 0) {
    LoomMarks::trace(
        "replay skipped", "surface=" + std::to_string(surfaceId) + " reason=setting-off");
    return;
  }
  if (!LoomReplayGate::claimFirstSurface(LoomReplayGate::processClaim(), surfaceId)) {
    // Activity recreation, a warm start, a dev reload or a second surface: the process already
    // claimed its first surface, so only a cold start's first screen replays.
    LoomMarks::trace(
        "replay skipped", "surface=" + std::to_string(surfaceId) + " reason=not-first-surface");
    return;
  }
  {
    std::lock_guard lock(snapshotMutex_);
    auto& state = snapshotReplays_[surfaceId];
    if (!state.gate.begin()) {
      LoomMarks::trace(
          "replay skipped", "surface=" + std::to_string(surfaceId) + " reason=already-started");
      return; // one replay per surface start; a stop clears the state
    }
  }
  auto& store = LoomSnapshotStore::shared();
  const auto env = store.env();
  const auto loadStart = std::chrono::steady_clock::now();
  // The preload (started at install, or earlier) has usually parsed it already; a miss loads here.
  auto snapshot = store.takePreloaded(store.launchKey(), env);
  if (!snapshot.has_value()) {
    snapshot = store.load(store.launchKey(), env);
  }
  const auto loadMs = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - loadStart)
                          .count();
  LoomMarks::mark(LoomMarks::kLoadDone);
  LoomMarks::trace(
      "load",
      std::string(snapshot.has_value() ? "hit" : "miss") + " load_ms=" +
          std::to_string(static_cast<int>(loadMs)) + " outcome=" + store.lastOutcome() + " route=" +
          (snapshot.has_value() ? snapshot->routeKey : std::string("none")));
  if (snapshot.has_value() && !LoomReplayGate::appKeyMatches(snapshot->appKey, appKey)) {
    // Another app's (module's) snapshot under the same launch key: a miss, and the file stays.
    LoomMarks::trace(
        "load", "miss reason=app-key snapshot=" + snapshot->appKey + " surface=" + appKey);
    snapshot.reset();
  }
  if (!snapshot.has_value()) {
    const bool routeDisabled = store.lastOutcome() == "route-disabled";
    std::lock_guard lock(snapshotMutex_);
    auto& state = snapshotReplays_[surfaceId];
    state.routeDisabled = routeDisabled;
    state.gate.skip();
    return;
  }
  // The replay is the surface's first work: create its renderer now, as the first commit would.
  auto owner = renderer(surfaceId);
  std::shared_ptr<SurfaceToken> token;
  {
    std::lock_guard state(stateMutex_);
    const auto surface = surfaceTokens_.find(surfaceId);
    if (owner == nullptr || surface == surfaceTokens_.end() || !surface->second->active) {
      LoomMarks::trace(
          "replay skipped",
          "surface=" + std::to_string(surfaceId) + " reason=" +
              (owner == nullptr ? "no-renderer" : "no-surface"));
      std::lock_guard lock(snapshotMutex_);
      snapshotReplays_[surfaceId].gate.skip();
      return;
    }
    token = surface->second;
  }
  auto result = std::make_shared<std::promise<void>>();
  {
    std::lock_guard lock(snapshotMutex_);
    snapshotReplays_[surfaceId].done = result->get_future().share();
  }
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [this, owner, surfaceId, snapshot = std::move(*snapshot), result] {
    LoomMarks::mark(LoomMarks::kReplayBegin);
    const auto replayStart = std::chrono::steady_clock::now();
    bool hydrated = false;
    bool threw = false;
    // Set once JS was told the replay hydrates: from then on JS renders against the mirror.
    bool released = false;
    auto dropTree = [owner] {
      try {
        owner->setChildren(owner->rootTag(), {});
        owner->reflow();
      } catch (...) {
        // The surface is in trouble either way; the JS commit that follows starts from scratch.
      }
    };
    auto finish = LoomReplayGate::Finish::Failed;
    try {
      // The surface id is the root tag (a renderer created for the replay has rootTag() == 0).
      owner->buildSnapshotReplay(
          snapshot, LoomRenderer::kReplayTagOffset, static_cast<Tag>(surfaceId));
      auto mirror = owner->takeHydrationMirror();
      if (mirror.has_value()) {
        // Hydration compares a JS props digest per node: a node the capture has no record for cannot
        // be hydrated (its type and digest are unknown), so the replay is dropped as a whole.
        bool complete = true;
        const bool tracing = LoomMarks::traceEnabled();
        int reported = 0;
        for (const auto& node : mirror->nodes) {
          if (!node.isText && node.nativeType.empty() && node.jsType.empty()) {
            complete = false;
            if (!tracing) {
              break;
            }
            if (reported < 5) {
              reported++;
              Tag parent = 0;
              for (const auto& other : mirror->nodes) {
                for (const auto child : other.children) {
                  if (child == node.tag) {
                    parent = other.tag;
                    break;
                  }
                }
                if (parent != 0) {
                  break;
                }
              }
              LoomMarks::trace(
                  "no JS record",
                  "tag=" + std::to_string(node.tag) + " component=" + node.componentName +
                      " nativeType=" + node.nativeType + " jsType=" + node.jsType +
                      " children=" + std::to_string(node.children.size()) +
                      " parent=" + std::to_string(parent));
            }
          }
        }
        if (!complete) {
          // JS renders a full tree of its own: the replayed one must not stay beside it.
          LoomMarks::trace("replay dropped", "reason=incomplete-mirror");
        }
        if (complete) {
          LoomMarks::trace(
              "mirror handed",
              "roots=" + std::to_string(mirror->rootChildren.size()) + " nodes=" +
                  std::to_string(mirror->nodes.size()));
          storeHydrationMirror(surfaceId, std::move(*mirror));
          hydrated = true;
        }
      }
      rememberSnapshotRoute(surfaceId, snapshot.routeKey);
      {
        std::lock_guard lock(snapshotMutex_);
        const auto state = snapshotReplays_.find(surfaceId);
        if (state != snapshotReplays_.end()) {
          finish = state->second.gate.finish(hydrated);
          if (finish == LoomReplayGate::Finish::ClearTree) {
            hydrationMirrors_.erase(surfaceId);
          }
        }
      }
      if (finish == LoomReplayGate::Finish::Done) {
        // JS has the mirror and the outcome: it renders while the root's first commit (layout and mount)
        // runs below. Its commits queue behind this job on the worker, so none applies before the mount.
        released = true;
        result->set_value();
      }
      owner->completeSnapshotReplay();
    } catch (const std::exception& error) {
      LOG(WARNING) << "Loom snapshots: replay failed (" << error.what() << "); a normal launch";
      threw = true;
    } catch (...) {
      LOG(WARNING) << "Loom snapshots: replay failed; a normal launch";
      threw = true;
    }
    if (threw && released) {
      // JS is already hydrating this tree: its commits lay out and mount it again. The route must not
      // replay on the next launches.
      if (!snapshot.routeKey.empty()) {
        LoomSnapshotStore::shared().disable(snapshot.routeKey);
      }
      LoomMarks::trace("replay mount failed", "route disabled route=" + snapshot.routeKey);
    } else if (threw) {
      // A half-built tree has no owner: drop whatever reached the root and commit the empty tree.
      dropTree();
      std::lock_guard lock(snapshotMutex_);
      const auto state = snapshotReplays_.find(surfaceId);
      if (state != snapshotReplays_.end()) {
        state->second.gate.fail();
        hydrationMirrors_.erase(surfaceId);
      }
    } else if (finish == LoomReplayGate::Finish::ClearTree) {
      // JS stopped waiting, or the tree cannot be hydrated: drop it here, in the same job, so the
      // clear lands (the worker applies jobs in order) before JS's first commit.
      dropTree();
    }
    const auto replayMs = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - replayStart)
                              .count();
    LoomMarks::trace(
        "replay",
        "done nodes=" + std::to_string(snapshot.nodes.size()) + " ms=" +
            std::to_string(static_cast<int>(replayMs)) + " hydration=" +
            (released ? "yes" : "no"));
    LoomMarks::mark(LoomMarks::kReplayEnd);
    if (!released) {
      result->set_value();
    }
  };
  job->applied = [] {};
  submitWorkerJob(std::move(token), std::move(job));
}

bool LoomBinding::snapshotReplayed(SurfaceId surfaceId) {
  // The surface can start before this binding exists (iOS bridgeless). This is the first call JS
  // makes on a replayed surface, so the queue is drained here — before React's first commit — and
  // the replay starts with a fully constructed binding (worker_, renderer, lifetime).
  drainPendingSnapshotReplays();
  std::shared_future<void> pending;
  {
    std::lock_guard lock(snapshotMutex_);
    const auto state = snapshotReplays_.find(surfaceId);
    if (state == snapshotReplays_.end()) {
      return false; // the setting is off, or this surface was started without a replay
    }
    if (state->second.gate.phase() == LoomReplayGate::Phase::InFlight) {
      pending = state->second.done;
    } else {
      return state->second.gate.replayed();
    }
  }
  if (!pending.valid()) {
    return false;
  }
  // The job only runs one replay; waiting here is bounded by it, never by JS or layout work.
  if (pending.wait_for(std::chrono::seconds(4)) != std::future_status::ready) {
    LOG(WARNING) << "Loom snapshots: the replay did not finish in time; starting without it";
    // The job clears its tree when it ends, so JS's full render never sits beside it.
    std::lock_guard lock(snapshotMutex_);
    const auto state = snapshotReplays_.find(surfaceId);
    if (state != snapshotReplays_.end()) {
      state->second.gate.timeout();
    }
    return false;
  }
  std::lock_guard lock(snapshotMutex_);
  const auto state = snapshotReplays_.find(surfaceId);
  return state != snapshotReplays_.end() && state->second.gate.replayed();
}

void LoomBinding::clearSnapshotReplay(SurfaceId surfaceId) {
  std::lock_guard lock(snapshotMutex_);
  snapshotReplays_.erase(surfaceId);
  hydrationMirrors_.erase(surfaceId);
  snapshotRoutes_.erase(surfaceId);
  surfaceAppKeys_.erase(surfaceId);
}

bool LoomBinding::hasHydrationMirror(SurfaceId surfaceId) const {
  std::lock_guard lock(snapshotMutex_);
  return hydrationMirrors_.find(surfaceId) != hydrationMirrors_.end();
}

void LoomBinding::rememberSnapshotRoute(SurfaceId surfaceId, std::string routeKey) {
  std::lock_guard lock(snapshotMutex_);
  snapshotRoutes_[surfaceId] = std::move(routeKey);
}

std::string LoomBinding::snapshotRouteFor(SurfaceId surfaceId) const {
  std::lock_guard lock(snapshotMutex_);
  const auto route = snapshotRoutes_.find(surfaceId);
  return route == snapshotRoutes_.end() ? std::string{} : route->second;
}

void LoomBinding::snapshotCapture(
    SurfaceId surfaceId,
    std::string routeKey,
    folly::dynamic records,
    int64_t maxAgeMs) {
  if (LoomSettings::get(LoomSettingId::Snapshot) == 0 || routeKey.empty()) {
    return; // the setting went off between arming and the capture call (a policy no-op)
  }
  std::shared_ptr<LoomRenderer> owner;
  std::shared_ptr<SurfaceToken> token;
  {
    std::lock_guard state(stateMutex_);
    const auto renderer = renderers_.find(surfaceId);
    const auto surface = surfaceTokens_.find(surfaceId);
    if (renderer == renderers_.end() || surface == surfaceTokens_.end() ||
        !surface->second->active) {
      return;
    }
    owner = renderer->second;
    token = surface->second;
  }
  std::string appKey;
  {
    std::lock_guard lock(snapshotMutex_);
    const auto key = surfaceAppKeys_.find(surfaceId);
    if (key != surfaceAppKeys_.end()) {
      appKey = key->second;
    }
  }
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [owner,
                  appKey = std::move(appKey),
                  routeKey = std::move(routeKey),
                  records = std::move(records),
                  maxAgeMs] {
    auto& store = LoomSnapshotStore::shared();
    // The shell roots the JS capture reported ([tag, type, nativeType, hash, text, {id, color}]):
    // the export needs them before it walks the tree, to replace each region.
    std::vector<SnapshotShell> shells;
    // A `<LoomSnapshotSplash>` root (record[9]): a replayed launch never renders it, so it is not stored.
    std::unordered_set<Tag> excluded;
    if (records.isArray()) {
      for (const auto& record : records) {
        if (record.isArray() && record.size() > 9 && record[9].isBool() && record[9].getBool() &&
            (record[0].isInt() || record[0].isNumber())) {
          excluded.insert(static_cast<Tag>(record[0].asInt()));
        }
      }
    }
    if (records.isArray()) {
      for (const auto& record : records) {
        if (record.isArray() && record.size() > 5 && record[5].isObject() &&
            (record[0].isInt() || record[0].isNumber())) {
          SnapshotShell shell;
          shell.tag = static_cast<Tag>(record[0].asInt());
          if (const auto* id = record[5].get_ptr("id"); id != nullptr && id->isString()) {
            shell.id = id->getString();
          }
          if (const auto* color = record[5].get_ptr("color"); color != nullptr) {
            if (color->isNumber()) {
              shell.color = static_cast<int64_t>(color->asInt());
            } else if (color->isObject()) {
              shell.color = *color; // PlatformColor / DynamicColorIOS: native resolves it per theme
            }
          }
          shells.push_back(std::move(shell));
        }
      }
    }
    auto snapshot = owner->exportSnapshot(owner->rootTag(), shells, excluded);
    snapshot.routeKey = routeKey;
    snapshot.appKey = appKey;
    const auto env = store.env();
    snapshot.appVersion = env.appVersion;
    snapshot.buildNumber = env.buildNumber;
    snapshot.scheme = env.scheme;
    snapshot.variant = store.effectiveVariant();
    snapshot.locale = env.locale;
    snapshot.width = env.width;
    snapshot.height = env.height;
    snapshot.fontScale = env.fontScale;
    snapshot.osVersion = env.osVersion;
    snapshot.maxAgeMs = maxAgeMs > 0 ? maxAgeMs : Snapshot{}.maxAgeMs;
    if (snapshot.capturedAtMs == 0) {
      snapshot.capturedAtMs = snapshotNowMs();
    }
    // The JS records carry what the native tree never sees: the JS host type and the JS-form props
    // digest hydration compares.
    std::unordered_map<Tag, const folly::dynamic*> byTag;
    if (records.isArray()) {
      for (const auto& record : records) {
        // JS numbers arrive as doubles (jsi::dynamicFromValue): `isInt()` is false for every tag and
        // digest, which silently skipped the whole record list.
        if (record.isArray() && record.size() >= 3 &&
            (record[0].isInt() || record[0].isNumber())) {
          byTag[static_cast<Tag>(record[0].asInt())] = &record;
        }
      }
    }
    for (auto& node : snapshot.nodes) {
      const auto found = byTag.find(node.tag);
      if (found == byTag.end()) {
        continue;
      }
      const auto& record = *found->second;
      if (record.size() > 1 && record[1].isString()) {
        node.jsType = record[1].getString();
      }
      if (record.size() > 2 && record[2].isString()) {
        node.nativeType = record[2].getString();
      }
      if (record.size() > 3 && (record[3].isInt() || record[3].isNumber())) {
        node.propsHash = static_cast<uint32_t>(record[3].asInt());
      }
      if (record.size() > 7 && record[6].isNumber() && record[7].isNumber()) {
        node.boundaryOpen = static_cast<uint8_t>(record[6].asInt());
        node.boundaryClose = static_cast<uint8_t>(record[7].asInt());
      }
      // Props a snapshot cannot carry (a native object such as an image handle): the replay shows the view
      // without them, and hydration writes them (the JS digest of this node never matches, LoomSnapshot `digestOf`).
      if (record.size() > 8 && record[8].isArray() && node.props.isObject()) {
        for (const auto& key : record[8]) {
          if (key.isString()) {
            node.props.erase(key.getString());
          }
        }
      }
    }
    store.save(snapshot, store.launchKey());
  };
  job->applied = [] {};
  submitWorkerJob(std::move(token), std::move(job));
}

void LoomBinding::snapshotDisable(std::string routeKey) {
  LoomSnapshotStore::shared().disable(routeKey);
}

bool LoomBinding::snapshotCaptures(SurfaceId surfaceId) {
  std::lock_guard lock(snapshotMutex_);
  const auto state = snapshotReplays_.find(surfaceId);
  return state == snapshotReplays_.end() || !state->second.routeDisabled;
}

void LoomBinding::snapshotMismatch(SurfaceId surfaceId) {
  const auto routeKey = snapshotRouteFor(surfaceId);
  if (routeKey.empty()) {
    return;
  }
  LoomSnapshotStore::shared().recordMismatch(routeKey);
}

void LoomBinding::snapshotHydrated(SurfaceId surfaceId) {
  const auto routeKey = snapshotRouteFor(surfaceId);
  if (routeKey.empty()) {
    return;
  }
  LoomSnapshotStore::shared().recordHydrated(routeKey);
  LoomMarks::mark(LoomMarks::kHydrateEnd);
}

void LoomBinding::submitSignalJob(
    SurfaceId surfaceId,
    std::function<void(LoomRenderer&)> work) {
  std::shared_ptr<LoomRenderer> owner;
  std::shared_ptr<SurfaceToken> token;
  {
    std::lock_guard state(stateMutex_);
    const auto renderer = renderers_.find(surfaceId);
    const auto surface = surfaceTokens_.find(surfaceId);
    if (surface == surfaceTokens_.end() || !surface->second->active) {
      return;
    }
    if (renderer == renderers_.end()) {
      // The first render binds before the first commit creates the renderer: kept for it.
      pendingSignalJobs_[surfaceId].push_back(std::move(work));
      return;
    }
    owner = renderer->second;
    token = surface->second;
  }
  auto job = std::make_unique<LoomWorker::Job>();
  job->compute = [owner, work = std::move(work)] { work(*owner); };
  job->applied = [] {};
  submitWorkerJob(std::move(token), std::move(job));
}

#pragma mark - JS API

jsi::Value LoomBinding::get(
    jsi::Runtime& runtime,
    const jsi::PropNameID& name) {
#if LOOM_PROFILE
  // The JS-side cached Fabric host functions use this opt-in marker to measure
  // complete JS→JSI-call elapsed time. It is set only in diagnostic builds.
  runtime.global().setProperty(
      runtime, "__LOOM_PROFILE", true);
#endif
  const auto method = name.utf8(runtime);

  // Read once at module load by the Lists override: JavaScript shares the main
  // thread with the UI, so long synchronous render passes block frames.
  if (method == "loomJsOnMain") {
    return jsi::Value(LoomWorker::javaScriptOnUIThread());
  }

  // `Loom` (react-native-loom): the runtime settings registry. The wrapper reads
  // it once and keeps the object.
  if (method == "loomSettings") {
    constexpr bool kWorker = true;
    return jsi::Object::createFromHostObject(
        runtime,
        std::make_shared<LoomSettingsHostObject>(
            LoomWorker::javaScriptOnUIThread(), kWorker));
  }

  // Read once at module load by the React renderer override: lets it use the
  // host operations only this renderer guarantees (updating a raw text node in
  // place, for one).
  if (method == "loomRenderer") {
    return jsi::Value(true);
  }

  // Native signals (LoomSignalTable): the keys a signal may own. Read once by
  // LoomBind.js, which decides from it whether a bound value can skip the commit.
  if (method == "loomSignalKeys") {
    const auto& keys = LoomSignalTable::paintKeys();
    jsi::Array all(runtime, keys.size());
    size_t index = 0;
    for (const auto& key : keys) {
      all.setValueAtIndex(
          runtime, index++, jsi::String::createFromUtf8(runtime, key));
    }
    return std::move(all);
  }
  if (method == "loomSnapshotTrace") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotTrace", 1, count);
          snapshotTrace(stringFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotCapture") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        4,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotCapture", 4, count);
          auto surface = surfaceIdFromValue(rt, arguments[0]);
          auto routeKey = stringFromValue(rt, arguments[1]);
          auto records = jsi::dynamicFromValue(rt, arguments[2]);
          auto maxAgeMs = static_cast<int64_t>(arguments[3].asNumber());
          snapshotCapture(surface, std::move(routeKey), std::move(records), maxAgeMs);
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotSplash") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [](jsi::Runtime& rt,
           const jsi::Value&,
           const jsi::Value* arguments,
           size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotSplash", 2, count);
          if (LoomSettings::get(LoomSettingId::Snapshot) != 0) {
            LoomSnapshotStore::shared().captureSplash(
                static_cast<Tag>(arguments[0].asNumber()), jsi::dynamicFromValue(rt, arguments[1]));
          }
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotDisable") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotDisable", 1, count);
          snapshotDisable(stringFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  // Development tools: what the snapshot store holds, and deleting one route's file.
  if (method == "loomSnapshotList") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [](jsi::Runtime& rt,
           const jsi::Value&,
           const jsi::Value*,
           size_t) -> jsi::Value {
          return jsi::valueFromDynamic(
              rt, LoomSnapshotStore::shared().describe());
        });
  }
  if (method == "loomSnapshotDelete") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [](jsi::Runtime& rt,
           const jsi::Value&,
           const jsi::Value* arguments,
           size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotDelete", 1, count);
          LoomSnapshotStore::shared().remove(stringFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotClearAll") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          LoomSnapshotStore::shared().clearAll();
          return jsi::Value::undefined();
        });
  }
  // Modules JS evaluates ahead of the first render (integration/launchModules.js).
  if (method == "loomLaunchModules") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          return jsi::String::createFromUtf8(rt, LoomSnapshotStore::shared().launchModules());
        });
  }
  if (method == "loomSetLaunchModules") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [](jsi::Runtime& rt,
           const jsi::Value&,
           const jsi::Value* arguments,
           size_t count) -> jsi::Value {
          requireArguments(rt, "loomSetLaunchModules", 1, count);
          LoomSnapshotStore::shared().setLaunchModules(stringFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotSetVariant") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [](jsi::Runtime& rt,
           const jsi::Value&,
           const jsi::Value* arguments,
           size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotSetVariant", 1, count);
          LoomSnapshotStore::shared().setVariant(stringFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotInvalidate") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [](jsi::Runtime& rt,
           const jsi::Value&,
           const jsi::Value* arguments,
           size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotInvalidate", 1, count);
          LoomSnapshotStore::shared().invalidate(stringFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomHydrationTree") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomHydrationTree", 1, count);
          const auto surface = surfaceIdFromValue(rt, arguments[0]);
          const auto mirror = takeHydrationMirror(surface);
          if (!mirror.has_value()) {
            return jsi::Value::null();
          }
          return jsi::valueFromDynamic(rt, mirrorToDynamic(*mirror));
        });
  }
  if (method == "loomSnapshotMismatch") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotMismatch", 2, count);
          snapshotMismatch(surfaceIdFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotHydrated") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotHydrated", 1, count);
          snapshotHydrated(surfaceIdFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSnapshotCaptures") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotCaptures", 1, count);
          return jsi::Value(snapshotCaptures(surfaceIdFromValue(rt, arguments[0])));
        });
  }
  if (method == "loomSnapshotReplayed") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSnapshotReplayed", 1, count);
          return jsi::Value(snapshotReplayed(surfaceIdFromValue(rt, arguments[0])));
        });
  }
  if (method == "loomSignalBind") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        4,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSignalBind", 4, count);
          auto surface = surfaceIdFromValue(rt, arguments[0]);
          auto tag = tagFromValue(arguments[1]);
          auto key = stringFromValue(rt, arguments[2]);
          auto signalId = static_cast<uint32_t>(arguments[3].asNumber());
          submitSignalJob(
              surface,
              [tag, key = std::move(key), signalId](LoomRenderer& renderer) {
                renderer.bindSignal(tag, key, signalId);
              });
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSignalUnbind") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSignalUnbind", 2, count);
          auto surface = surfaceIdFromValue(rt, arguments[0]);
          auto tag = tagFromValue(arguments[1]);
          submitSignalJob(surface, [tag](LoomRenderer& renderer) {
            renderer.unbindSignals(tag);
          });
          return jsi::Value::undefined();
        });
  }
  // `[signalId, value, signalId, value, ...]` for one surface: every signal written in a tick, applied
  // as one native commit (the JS side sends them together).
  if (method == "loomSignalSetMany") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSignalSetMany", 2, count);
          auto surface = surfaceIdFromValue(rt, arguments[0]);
          auto pairs = arguments[1].asObject(rt).asArray(rt);
          std::vector<std::pair<uint32_t, LoomValue>> values;
          const auto length = pairs.length(rt);
          for (size_t index = 0; index + 1 < length; index += 2) {
            values.emplace_back(
                static_cast<uint32_t>(pairs.getValueAtIndex(rt, index).asNumber()),
                signalValueFromJs(rt, pairs.getValueAtIndex(rt, index + 1)));
          }
          submitSignalJob(
              surface, [values = std::move(values)](LoomRenderer& renderer) {
                renderer.setSignalValues(values);
              });
          return jsi::Value::undefined();
        });
  }
  if (method == "loomListCellKey") {
    // LoomList: the item a cell shows now, read before an event reaches the cell (the catch-up render).
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [](jsi::Runtime& rt,
           const jsi::Value&,
           const jsi::Value* arguments,
           size_t count) -> jsi::Value {
          requireArguments(rt, "loomListCellKey", 2, count);
          const auto key = loom_list::ListInbox::get().cellKey(
              static_cast<Tag>(arguments[0].asNumber()),
              static_cast<uint32_t>(arguments[1].asNumber()));
          return jsi::Value(static_cast<double>(key));
        });
  }
  if (method == "loomSignalSet") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        3,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomSignalSet", 3, count);
          auto surface = surfaceIdFromValue(rt, arguments[0]);
          auto signalId = static_cast<uint32_t>(arguments[1].asNumber());
          auto value = signalValueFromJs(rt, arguments[2]);
          submitSignalJob(
              surface, [signalId, value = std::move(value)](
                           LoomRenderer& renderer) {
                renderer.setSignals(signalId, value);
              });
          return jsi::Value::undefined();
        });
  }

  // React Native's Pressability and other legacy UIManager call sites still
  // measure by React tag through FabricUIManager.measure(). In Loom renderer
  // mode, findShadowNodeByTag_DEPRECATED returns a NodeRef, but falling through
  // to UIManagerBinding::get would measure the backing shadow-tree snapshot.
  // That snapshot does not include the live native scroll offset, so responder
  // regions drift out of alignment as soon as a ScrollView moves.
  if (method == "measure" || method == "measureInWindow" ||
      method == "measureLayout") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        method == "measureLayout" ? 4 : 2,
        [this, method](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          return getDirectDOM(rt, method, arguments, count);
        });
  }

  // `measureText(surfaceId, text, props, maxWidth, numberOfLines)`: the size the platform text layout gives a
  // paragraph, through the same text services a mounted `Text` is measured with. `props` are host-ready text
  // props (style flattened, colors processed). Returns `{width, height, truncated}`; throws with the reason when
  // the text cannot be measured.
  if (method == "loomMeasureText") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        5,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          if (count < 3 || !arguments[0].isNumber() || !arguments[1].isString()) {
            throw jsi::JSError(rt, "measureText: expected (surfaceId, text, props, maxWidth?, numberOfLines?)");
          }
          auto* services = text();
          if (services == nullptr) {
            throw jsi::JSError(
                rt,
                "measureText: the Loom renderer has no text services yet. Call it after the app's first render.");
          }
          const auto surfaceId = static_cast<SurfaceId>(arguments[0].asNumber());
          const auto props = LoomProps::hoisted(rt, arguments[2]);
          const float maxWidth = count > 3 && arguments[3].isNumber()
              ? static_cast<float>(arguments[3].asNumber())
              : std::numeric_limits<float>::infinity();
          const int lines = count > 4 && arguments[4].isNumber()
              ? static_cast<int>(arguments[4].asNumber())
              : 0;

          ParagraphAttributes paragraph;
          auto attributes = services->parseTextAttributes(
              surfaceId, "RCTText", props, TextAttributes::defaultTextAttributes(), paragraph);
          auto fragment = AttributedString::Fragment{};
          fragment.string = arguments[1].getString(rt).utf8(rt);
          fragment.textAttributes = attributes;
          AttributedString attributed;
          attributed.appendFragment(std::move(fragment));
          attributed.setBaseTextAttributes(attributes);

          const Size minimum{0, 0};
          const Size maximum{maxWidth > 0 ? maxWidth : std::numeric_limits<float>::infinity(),
                             std::numeric_limits<float>::infinity()};
          auto measure = [&](int maximumLines) {
            auto limited = paragraph;
            limited.maximumNumberOfLines = maximumLines;
            return services->measureText(surfaceId, attributed, limited, minimum, maximum);
          };
          const auto size = measure(lines);
          if (!size.has_value()) {
            throw jsi::JSError(
                rt,
                "measureText: the platform text layout could not measure this text (surface " +
                    std::to_string(surfaceId) + " is not running).");
          }
          bool truncated = false;
          if (lines > 0) {
            const auto full = measure(0);
            truncated = full.has_value() && full->height > size->height + 0.5f;
          }
          auto result = jsi::Object(rt);
          result.setProperty(rt, "width", static_cast<double>(size->width));
          result.setProperty(rt, "height", static_cast<double>(size->height));
          result.setProperty(rt, "truncated", truncated);
          return result;
        });
  }

  // LoomPerformance (LoomPerformance.js): the release frame monitor and launch timings.
  if (method == "loomFrameMonitor") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* arguments, size_t count) -> jsi::Value {
          if (count < 1 || !arguments[0].isNumber()) {
            throw jsi::JSError(rt, "loomFrameMonitor: expected a budget in milliseconds (0 stops it)");
          }
          if (!LoomDisplayLink::hasDriver()) {
            return jsi::Value(false);
          }
          LoomFrameMonitor::shared().configure(arguments[0].asNumber());
          return jsi::Value(true);
        });
  }
  if (method == "loomTakeLongFrames") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          uint32_t dropped = 0;
          const auto frames = LoomFrameMonitor::shared().take(dropped);
          static const char* kPhases[] = {"javascript", "commit", "mount", "replay"};
          auto list = jsi::Array(rt, frames.size());
          for (size_t i = 0; i < frames.size(); ++i) {
            const auto& frame = frames[i];
            auto entry = jsi::Object(rt);
            entry.setProperty(rt, "at", frame.atMs);
            entry.setProperty(rt, "duration", frame.durationMs);
            auto phases = jsi::Object(rt);
            double attributed = 0;
            for (int p = 0; p < static_cast<int>(LoomPhase::Count); ++p) {
              phases.setProperty(rt, kPhases[p], frame.phaseMs[p]);
              attributed += frame.phaseMs[p];
            }
            phases.setProperty(rt, "other", std::max(0.0, frame.durationMs - attributed));
            entry.setProperty(rt, "phases", phases);
            list.setValueAtIndex(rt, i, entry);
          }
          auto result = jsi::Object(rt);
          result.setProperty(rt, "frames", list);
          result.setProperty(rt, "dropped", static_cast<double>(dropped));
          return result;
        });
  }
  // Native signal sources (LoomSources): a view that produces one, and a view whose paint is computed from them.
  if (method == "loomSourceAttach") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 3, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 3 || !args[0].isNumber() || !args[1].isNumber() || !args[2].isNumber()) {
            throw jsi::JSError(rt, "loomSourceAttach: expected (tag, sourceId, kind) numbers");
          }
          LoomSources::shared().attach(
              static_cast<Tag>(args[0].asNumber()),
              static_cast<uint32_t>(args[1].asNumber()),
              static_cast<uint32_t>(args[2].asNumber()));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceDetach") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 1, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 1 || !args[0].isNumber()) {
            throw jsi::JSError(rt, "loomSourceDetach: expected a tag");
          }
          const auto tag = static_cast<Tag>(args[0].asNumber());
          if (count > 1 && args[1].isNumber()) {
            LoomSources::shared().detach(tag, static_cast<uint32_t>(args[1].asNumber()));
          } else {
            LoomSources::shared().detach(tag);
          }
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceBind") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber() || !args[1].isObject()) {
            throw jsi::JSError(rt, "loomSourceBind: expected (tag, {props, transform})");
          }
          try {
            LoomSources::shared().bind(static_cast<Tag>(args[0].asNumber()), jsi::dynamicFromValue(rt, args[1]));
          } catch (const std::invalid_argument& error) {
            throw jsi::JSError(rt, std::string("Loom: a native value expression is malformed: ") + error.what());
          }
          return jsi::Value::undefined();
        });
  }
  if (method == "loomPaintSignal") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber() || !args[1].isNumber()) {
            throw jsi::JSError(rt, "loomPaintSignal: expected (signalId, number)");
          }
          LoomSources::shared().signalSet(static_cast<uint32_t>(args[0].asNumber()), args[1].asNumber());
          return jsi::Value::undefined();
        });
  }
  if (method == "loomPaintHits") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 0, [](jsi::Runtime&, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          // A press on a paint shape with handlers runs `global.__loomPaintHit(kind, ids, x, y)` on the JS thread.
          LoomPaint::setHitHandler([](Tag, int kind, std::vector<int> ids, double x, double y) {
            for (const auto& lifetime : bindingSnapshot()) {
              std::shared_lock lock(lifetime->gate);
              auto* binding = lifetime->binding;
              if (binding == nullptr || !binding->runtimeExecutor_) {
                continue;
              }
              binding->runtimeExecutor_([kind, ids = std::move(ids), x, y](jsi::Runtime& runtime) {
                auto hook = runtime.global().getProperty(runtime, "__loomPaintHit");
                if (!hook.isObject() || !hook.asObject(runtime).isFunction(runtime)) {
                  return;
                }
                jsi::Array list(runtime, ids.size());
                for (size_t i = 0; i < ids.size(); ++i) {
                  list.setValueAtIndex(runtime, i, static_cast<double>(ids[i]));
                }
                hook.asObject(runtime).asFunction(runtime).call(runtime, static_cast<double>(kind), list, x, y);
              });
              return;
            }
          });
          return jsi::Value::undefined();
        });
  }
  if (method == "loomPaintExport") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 7, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 7 || !args[0].isNumber() || !args[1].isObject() || !args[2].isNumber() || !args[3].isNumber() ||
              !args[4].isNumber() || !args[5].isString() || !args[6].isNumber()) {
            throw jsi::JSError(rt, "loomPaintExport: expected (id, program, width, height, scale, format, quality)");
          }
          const auto id = static_cast<uint32_t>(args[0].asNumber());
          const double width = args[2].asNumber();
          const double height = args[3].asNumber();
          const double scale = args[4].asNumber();
          std::vector<float> frame;
          try {
            LoomPaint::shared().evaluate(jsi::dynamicFromValue(rt, args[1]), width, height, 0, frame);
          } catch (const std::invalid_argument& error) {
            throw jsi::JSError(rt, std::string("Loom: a paint program is malformed: ") + error.what());
          }
          const double bleedX = frame.size() > 4 ? frame[2] + frame[4] : 0;
          const double bleedY = frame.size() > 4 ? frame[1] + frame[3] : 0;
          const int pixelWidth = std::max(1, static_cast<int>(std::lround((width + bleedX) * scale)));
          const int pixelHeight = std::max(1, static_cast<int>(std::lround((height + bleedY) * scale)));
          LoomPaint::shared().exportImage(
              std::move(frame),
              pixelWidth,
              pixelHeight,
              scale,
              args[5].asString(rt).utf8(rt),
              args[6].asNumber(),
              [id](bool ok, std::string result) {
                for (const auto& lifetime : bindingSnapshot()) {
                  std::shared_lock lock(lifetime->gate);
                  auto* binding = lifetime->binding;
                  if (binding == nullptr || !binding->runtimeExecutor_) {
                    continue;
                  }
                  binding->runtimeExecutor_([id, ok, result](jsi::Runtime& runtime) {
                    auto hook = runtime.global().getProperty(runtime, "__loomPaintExported");
                    if (hook.isObject() && hook.asObject(runtime).isFunction(runtime)) {
                      hook.asObject(runtime).asFunction(runtime).call(
                          runtime, static_cast<double>(id), ok, jsi::String::createFromUtf8(runtime, result));
                    }
                  });
                  return;
                }
              });
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceRegister") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isString() || !args[1].isNumber()) {
            throw jsi::JSError(rt, "loomSourceRegister: expected (name, channels)");
          }
          const auto channels = args[1].asNumber();
          if (!(channels >= 1 && channels <= 255)) {
            throw jsi::JSError(rt, "loomSourceRegister: a source has 1 to 255 channels");
          }
          const auto sourceName = args[0].asString(rt).utf8(rt);
          const auto named = LoomSources::shared().registerNamed(sourceName, static_cast<uint8_t>(channels));
          if (!named) {
            throw jsi::JSError(
                rt, "loomSourceRegister: '" + sourceName + "' already exists with another channel count; name yours vendor.library.thing");
          }
          return static_cast<double>(named->id);
        });
  }
  if (method == "loomSourceSet") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 3, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 3 || !args[0].isNumber() || !args[1].isNumber() || !args[2].isNumber()) {
            throw jsi::JSError(rt, "loomSourceSet: expected (sourceId, channel, value)");
          }
          LoomSources::shared().publish(
              static_cast<uint32_t>(args[0].asNumber()),
              static_cast<uint8_t>(args[1].asNumber()),
              args[2].asNumber());
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceRead") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber() || !args[1].isNumber()) {
            throw jsi::JSError(rt, "loomSourceRead: expected (sourceId, channel)");
          }
          return LoomSources::shared().read(
              static_cast<uint32_t>(args[0].asNumber()), static_cast<uint8_t>(args[1].asNumber()));
        });
  }
  if (method == "loomSourceWatch") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber()) {
            throw jsi::JSError(rt, "loomSourceWatch: expected (watchId, expression)");
          }
          try {
            LoomSources::shared().watch(static_cast<uint32_t>(args[0].asNumber()), jsi::dynamicFromValue(rt, args[1]));
          } catch (const std::invalid_argument& error) {
            throw jsi::JSError(rt, std::string("Loom: a native value expression is malformed: ") + error.what());
          }
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceUnwatch") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 1, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 1 || !args[0].isNumber()) {
            throw jsi::JSError(rt, "loomSourceUnwatch: expected a watch id");
          }
          LoomSources::shared().unwatch(static_cast<uint32_t>(args[0].asNumber()));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomViewTransitionBegin" || method == "loomViewTransitionEnd") {
    const bool begin = method == "loomViewTransitionBegin";
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [begin](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber() || !args[1].isObject()) {
            throw jsi::JSError(rt, "loomViewTransition: expected (surfaceId, [[name, tag, className], ...])");
          }
          auto list = args[1].asObject(rt).asArray(rt);
          std::vector<LoomViewTransitions::Entry> entries;
          entries.reserve(list.size(rt));
          for (size_t i = 0; i < list.size(rt); i++) {
            auto item = list.getValueAtIndex(rt, i).asObject(rt).asArray(rt);
            LoomViewTransitions::Entry entry;
            entry.name = item.getValueAtIndex(rt, 0).asString(rt).utf8(rt);
            entry.tag = static_cast<Tag>(item.getValueAtIndex(rt, 1).asNumber());
            const auto className = item.getValueAtIndex(rt, 2);
            if (className.isString()) {
              entry.className = className.asString(rt).utf8(rt);
            }
            if (item.size(rt) > 3) {
              if (const auto timing = item.getValueAtIndex(rt, 3); timing.isObject()) {
                auto values = timing.asObject(rt).asArray(rt);
                if (values.size(rt) == 6) {
                  entry.duration = values.getValueAtIndex(rt, 0).asNumber() / 1000.0;
                  entry.delay = values.getValueAtIndex(rt, 1).asNumber() / 1000.0;
                  for (size_t k = 0; k < 4; k++) {
                    entry.easing[k] = values.getValueAtIndex(rt, 2 + k).asNumber();
                  }
                }
              }
            }
            entries.push_back(std::move(entry));
          }
          const auto surface = static_cast<SurfaceId>(args[0].asNumber());
          if (begin) {
            LoomViewTransitions::begin(surface, std::move(entries));
          } else {
            LoomViewTransitions::end(surface, std::move(entries));
          }
          return jsi::Value::undefined();
        });
  }
  if (method == "loomScreenSnapshotHas") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 1, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 1 || !args[0].isString()) {
            throw jsi::JSError(rt, "loomScreenSnapshotHas: expected a screen id");
          }
          auto& store = LoomSnapshotStore::shared();
          const auto key = "screen:" + args[0].asString(rt).utf8(rt);
          return jsi::Value(!store.disabled(key) && store.load(key, store.env()).has_value());
        });
  }
  if (method == "loomScreenSnapshotShow" || method == "loomScreenSnapshotCapture") {
    const bool show = method == "loomScreenSnapshotShow";
    return jsi::Function::createFromHostFunction(
        runtime, name, 3, [this, show](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 3 || !args[0].isNumber() || !args[1].isNumber() || !args[2].isString()) {
            throw jsi::JSError(rt, "loomScreenSnapshot: expected (surfaceId, tag, screen id)");
          }
          const auto surface = static_cast<SurfaceId>(args[0].asNumber());
          const auto tag = static_cast<Tag>(args[1].asNumber());
          const auto key = "screen:" + args[2].asString(rt).utf8(rt);
          onSurfaceWorker(surface, [show, tag, key](LoomRenderer& renderer) {
            auto& store = LoomSnapshotStore::shared();
            if (show) {
              if (const auto snapshot = store.load(key, store.env())) {
                renderer.showScreenSnapshot(tag, *snapshot);
              }
              return;
            }
            auto snapshot = renderer.exportScreen(tag);
            if (snapshot.nodes.empty()) {
              return;
            }
            const auto env = store.env();
            snapshot.routeKey = key;
            snapshot.appVersion = env.appVersion;
            snapshot.buildNumber = env.buildNumber;
            snapshot.scheme = env.scheme;
            snapshot.variant = store.effectiveVariant();
            snapshot.locale = env.locale;
            snapshot.width = env.width;
            snapshot.height = env.height;
            snapshot.fontScale = env.fontScale;
            snapshot.osVersion = env.osVersion;
            snapshot.capturedAtMs = snapshotNowMs();
            store.save(snapshot, key);
          });
          return jsi::Value::undefined();
        });
  }
  if (method == "loomEnv") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 0, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          const auto env = loom_style_math::Env::current();
          auto values = jsi::Array(rt, 5);
          values.setValueAtIndex(rt, 0, env.safeTop);
          values.setValueAtIndex(rt, 1, env.safeRight);
          values.setValueAtIndex(rt, 2, env.safeBottom);
          values.setValueAtIndex(rt, 3, env.safeLeft);
          values.setValueAtIndex(rt, 4, env.keyboard);
          return values;
        });
  }
  if (method == "loomSourceKind") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isString() || !args[1].isNumber()) {
            throw jsi::JSError(rt, "loomSourceKind: expected (name, channels)");
          }
          const auto channels = args[1].asNumber();
          if (!(channels >= 1 && channels <= 255)) {
            throw jsi::JSError(rt, "loomSourceKind: channels must be 1 to 255");
          }
          return static_cast<double>(LoomSources::shared().registerKind(args[0].asString(rt).utf8(rt), static_cast<uint8_t>(channels)));
        });
  }
  if (method == "loomSourceSettle") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 3, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 3 || !args[0].isNumber() || !args[1].isNumber() || !args[2].isObject()) {
            throw jsi::JSError(rt, "loomSourceSettle: expected (sourceId, channel, {to, velocity, stiffness, damping, mass, snap})");
          }
          const auto spec = jsi::dynamicFromValue(rt, args[2]);
          LoomSources::Settle settle;
          const auto number = [&spec](const char* key, double fallback) {
            const auto* value = spec.get_ptr(key);
            return value != nullptr && value->isNumber() ? value->asDouble() : fallback;
          };
          settle.to = number("to", settle.to);
          settle.velocity = number("velocity", settle.velocity);
          settle.stiffness = number("stiffness", settle.stiffness);
          settle.damping = number("damping", settle.damping);
          settle.mass = number("mass", settle.mass);
          if (const auto* snap = spec.get_ptr("snap"); snap != nullptr && snap->isArray()) {
            for (const auto& item : *snap) {
              if (item.isNumber()) {
                settle.snap.push_back(item.asDouble());
              }
            }
          }
          LoomSources::shared().settle(
              static_cast<uint32_t>(args[0].asNumber()), static_cast<uint8_t>(args[1].asNumber()), std::move(settle));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceHalt") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber() || !args[1].isNumber()) {
            throw jsi::JSError(rt, "loomSourceHalt: expected (sourceId, channel)");
          }
          LoomSources::shared().halt(static_cast<uint32_t>(args[0].asNumber()), static_cast<uint8_t>(args[1].asNumber()));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceRelease") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber() || !args[1].isObject()) {
            throw jsi::JSError(rt, "loomSourceRelease: expected (sourceId, {stiffness, damping, mass, snapX, snapY})");
          }
          const auto spec = jsi::dynamicFromValue(rt, args[1]);
          LoomInput::Release release;
          const auto number = [&spec](const char* key, double fallback) {
            const auto* value = spec.get_ptr(key);
            return value != nullptr && value->isNumber() ? value->asDouble() : fallback;
          };
          const auto points = [&spec](const char* key) {
            std::vector<double> out;
            if (const auto* value = spec.get_ptr(key); value != nullptr && value->isArray()) {
              for (const auto& item : *value) {
                if (item.isNumber()) {
                  out.push_back(item.asDouble());
                }
              }
            }
            return out;
          };
          release.stiffness = number("stiffness", release.stiffness);
          release.damping = number("damping", release.damping);
          release.mass = number("mass", release.mass);
          release.snapX = points("snapX");
          release.snapY = points("snapY");
          if (const auto* stay = spec.get_ptr("stay"); stay != nullptr && stay->isBool()) {
            release.stay = stay->asBool();
          }
          LoomInput::shared().setRelease(static_cast<uint32_t>(args[0].asNumber()), std::move(release));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomSourceUnbind") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 1, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 1 || !args[0].isNumber()) {
            throw jsi::JSError(rt, "loomSourceUnbind: expected a tag");
          }
          LoomSources::shared().unbind(static_cast<Tag>(args[0].asNumber()));
          return jsi::Value::undefined();
        });
  }
  if (method == "loomEnableProblemReports") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 0, [](jsi::Runtime&, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          LoomBinding::problemReports_.store(true, std::memory_order_relaxed);
          return jsi::Value::undefined();
        });
  }
  if (method == "loomMemoryCounters") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 0, [this](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          size_t views = 0;
          size_t nodes = 0;
          size_t textAttributes = 0;
          {
            std::lock_guard state(stateMutex_);
            views = mounted_.size();
            for (const auto& [surfaceId, renderer] : renderers_) {
              nodes += renderer->nodeCountStat();
              textAttributes += renderer->textAttributesStat();
            }
          }
          const auto [snapshotFiles, snapshotBytes] = LoomSnapshotStore::shared().storedSize();
          auto result = jsi::Object(rt);
          result.setProperty(rt, "views", static_cast<double>(views));
          result.setProperty(rt, "pooledViews", static_cast<double>(host_ != nullptr ? host_->pooledViewCount() : 0));
          result.setProperty(rt, "nodes", static_cast<double>(nodes));
          result.setProperty(rt, "textAttributes", static_cast<double>(textAttributes));
          result.setProperty(rt, "snapshotFiles", static_cast<double>(snapshotFiles));
          result.setProperty(rt, "snapshotBytes", static_cast<double>(snapshotBytes));
          return result;
        });
  }
  if (method == "loomLaunchMark") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 1, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 1 || !args[0].isString()) {
            throw jsi::JSError(rt, "loomLaunchMark: expected (name: string)");
          }
          const auto mark = args[0].asString(rt).utf8(rt);
          LoomLaunchTimings::record(mark.c_str());
          return jsi::Value::undefined();
        });
  }
  if (method == "loomLaunchTimings") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          auto result = jsi::Object(rt);
          for (const auto& [mark, ms] : LoomLaunchTimings::all()) {
            if (ms >= 0) {
              result.setProperty(rt, mark.c_str(), ms);
            }
          }
          return result;
        });
  }

  if (method == "unstable_forceNextCommitSync") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [this](jsi::Runtime&, const jsi::Value&, const jsi::Value*, size_t) {
          forceNextCommitSync_ = true;
          return jsi::Value::undefined();
        });
  }
  if (method == "configureNextLayoutAnimation") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        3,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* args,
            size_t count) {
          // The next commit that creates, lays out or removes views animates by `config`; its `onAnimationDidEnd`
          // runs on the JavaScript thread when the animations have ended. The callback stays in a JS-side map, so
          // that no `jsi::Function` is held or released off the JS thread.
          forceNextCommitSync_ = true;
          LoomTransitions::NextAnimation next;
          if (count < 1 || !args[0].isObject() ||
              !LoomTransitions::parseNext(jsi::dynamicFromValue(rt, args[0]), next)) {
            return jsi::Value::undefined();
          }
          static std::atomic<uint32_t> nextEndId{0};
          const uint32_t id = ++nextEndId;
          if (count > 1 && args[1].isObject() && args[1].asObject(rt).isFunction(rt)) {
            auto holder = rt.global().getProperty(rt, "__loomLayoutAnimationEnds");
            if (!holder.isObject()) {
              rt.global().setProperty(rt, "__loomLayoutAnimationEnds", jsi::Object(rt));
              holder = rt.global().getProperty(rt, "__loomLayoutAnimationEnds");
            }
            holder.asObject(rt).setProperty(rt, std::to_string(id).c_str(), args[1]);
            next.onEnd = [id]() {
              for (const auto& lifetime : bindingSnapshot()) {
                std::shared_lock lock(lifetime->gate);
                auto* binding = lifetime->binding;
                if (binding == nullptr || !binding->runtimeExecutor_) {
                  continue;
                }
                binding->runtimeExecutor_([id](jsi::Runtime& runtime) {
                  auto ends = runtime.global().getProperty(runtime, "__loomLayoutAnimationEnds");
                  if (!ends.isObject()) {
                    return;
                  }
                  const auto key = std::to_string(id);
                  auto holderObject = ends.asObject(runtime);
                  auto callback = holderObject.getProperty(runtime, key.c_str());
                  holderObject.setProperty(runtime, key.c_str(), jsi::Value::undefined());
                  if (callback.isObject() && callback.asObject(runtime).isFunction(runtime)) {
                    callback.asObject(runtime).asFunction(runtime).call(runtime);
                  }
                });
                return;
              }
            };
          }
          transitions().armNext(std::move(next));
          return jsi::Value::undefined();
        });
  }

  if (method == "createNode") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        5,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "createNode", 5, count);
          auto surface = surfaceIdFromValue(rt, arguments[2]);
          LOOM_HOST_CALL_SCOPE(
              profile, *this, surface, ProfiledHostMethod::CreateNode);
          auto tag = tagFromValue(arguments[0]);
          auto token = tokenFor(surface);
          auto draft = std::make_shared<DraftNode>();
          draft->surfaceId = surface;
          draft->surfaceGeneration = token->generation;
          draft->identity = ++nextDraftIdentity_;
          draft->tag = tag;
          const auto componentName = stringFromValue(rt, arguments[1]);
          // One shared name per component type instead of an allocation per
          // node; React only creates a handful of distinct host types.
          auto& interned = internedComponentNames_[componentName];
          if (interned == nullptr) {
            interned = std::make_shared<const std::string>(componentName);
          }
          draft->componentName = interned;
          classifyDraft(*draft);
          draft->compatDescriptor = compatDescriptorFor(interned);
          const auto rawText = draft->roles.isRawText()
              ? rawTextFromValue(rt, arguments[3])
              : std::nullopt;
          if (rawText.has_value()) {
            draft->initialRawText =
                std::make_shared<const std::string>(*rawText);
          } else {
            // Unknown raw-text props retain the general conversion path so
            // future host props are not silently discarded.
            draft->initialProps = LoomProps::hoisted(rt, arguments[3]);
          }
          draft->hasInitialProps = true;
          if (draft->compatDescriptor != nullptr) {
            parseCompatProps(rt, *draft, arguments[3]);
          }
          draft->instanceHandle =
              instanceHandleFromValue(rt, arguments[4], arguments[0]);
          return jsi::Object::createFromHostObject(
              rt,
              std::make_shared<NodeRef>(
                  surface, tag, std::move(token), std::move(draft)));
        });
  }

  if (method == "cloneNode") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "cloneNode", 1, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref == nullptr) {
            return jsi::Value::null();
          }
          LOOM_HOST_CALL_SCOPE(
              profile, *this, ref->surfaceId, ProfiledHostMethod::CloneNode);
          auto draft = cloneDraft(ref);
          return jsi::Object::createFromHostObject(
              rt, makeNodeRef(*ref, std::move(draft)));
        });
  }

  // React's `cloneHiddenInstance`: the same version, hidden by an offscreen
  // boundary. Not a props patch, so committing the source version again
  // restores it without undoing anything.
  if (method == "cloneNodeHidden") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "cloneNodeHidden", 1, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref == nullptr) {
            return jsi::Value::null();
          }
          LOOM_HOST_CALL_SCOPE(
              profile, *this, ref->surfaceId, ProfiledHostMethod::CloneNode);
          auto draft = cloneDraft(ref);
          if (draft != nullptr) {
            draft->offscreenHidden = true;
          }
          return jsi::Object::createFromHostObject(
              rt, makeNodeRef(*ref, std::move(draft)));
        });
  }

  if (method == "cloneNodeWithNewProps") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "cloneNodeWithNewProps", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref == nullptr) {
            return jsi::Value::null();
          }
          LOOM_HOST_CALL_SCOPE(
              profile,
              *this,
              ref->surfaceId,
              ProfiledHostMethod::CloneNodeWithNewProps);
          auto draft = cloneDraft(ref);
          auto patch = std::make_shared<PropsPatch>();
          if (isRawTextRef(*ref)) {
            patch->rawText = rawTextFromValue(rt, arguments[1]);
          }
          if (!patch->rawText.has_value()) {
            patch->props = LoomProps::hoisted(rt, arguments[1]);
            patch->unsafeText = propsContainTextEffects(patch->props);
            if (draft->compatDescriptor != nullptr) {
              parseCompatProps(rt, *draft, arguments[1]);
            }
          }
          linkPendingPatches(*draft, *patch);
          draft->propsTail = std::move(patch);
          return jsi::Object::createFromHostObject(
              rt, makeNodeRef(*ref, std::move(draft)));
        });
  }

  if (method == "cloneNodeWithNewChildren") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "cloneNodeWithNewChildren", 1, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref == nullptr) {
            return jsi::Value::null();
          }
          LOOM_HOST_CALL_SCOPE(
              profile,
              *this,
              ref->surfaceId,
              ProfiledHostMethod::CloneNodeWithNewChildren);
          auto draft = cloneDraft(ref, true);
          if (count > 1 && arguments[1].isObject()) {
            auto set = arguments[1].asObject(rt).getHostObject<ChildSet>(rt);
            if (set != nullptr) {
              for (const auto& child : set->nodes) {
                if (child != nullptr && child->draft != nullptr &&
                    child->surfaceToken == ref->surfaceToken) {
                  draft->children->push_back(child->draft);
                }
              }
            }
          }
          return jsi::Object::createFromHostObject(
              rt, makeNodeRef(*ref, std::move(draft)));
        });
  }

  if (method == "cloneNodeWithNewChildrenAndProps") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "cloneNodeWithNewChildrenAndProps", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref == nullptr) {
            return jsi::Value::null();
          }
          LOOM_HOST_CALL_SCOPE(
              profile,
              *this,
              ref->surfaceId,
              ProfiledHostMethod::CloneNodeWithNewChildrenAndProps);
          // The host API allows both arities:
          //   cloneNodeWithNewChildrenAndProps(node, props)
          //   cloneNodeWithNewChildrenAndProps(node, children, props)
          // Without a children argument the children are dropped, exactly as
          // the shadow-tree path does.
          const bool hasChildren = count == 3;
          auto draft = cloneDraft(ref, true);
          if (hasChildren) {
            auto set = arguments[1].asObject(rt).getHostObject<ChildSet>(rt);
            if (set != nullptr) {
              for (const auto& child : set->nodes) {
                if (child != nullptr && child->draft != nullptr &&
                    child->surfaceToken == ref->surfaceToken) {
                  draft->children->push_back(child->draft);
                }
              }
            }
          }
          auto patch = std::make_shared<PropsPatch>();
          const auto& propsValue = arguments[hasChildren ? 2 : 1];
          if (isRawTextRef(*ref)) {
            patch->rawText = rawTextFromValue(rt, propsValue);
          }
          if (!patch->rawText.has_value()) {
            patch->props = LoomProps::hoisted(rt, propsValue);
            patch->unsafeText = propsContainTextEffects(patch->props);
            if (draft->compatDescriptor != nullptr) {
              parseCompatProps(rt, *draft, propsValue);
            }
          }
          linkPendingPatches(*draft, *patch);
          draft->propsTail = std::move(patch);
          return jsi::Object::createFromHostObject(
              rt, makeNodeRef(*ref, std::move(draft)));
        });
  }

  // Loom: clone a parent whose host children are the same nodes in the same
  // order, swapping in the new versions of only the children React cloned.
  // React calls this instead of cloneNodeWithNewChildren(AndProps) plus one
  // appendChild per child. Returns null when the source version does not hold
  // an explicit child list, or a changed child is not one of its children, and
  // React then takes the regular path.
  //   cloneNodeReplacingChildren(node, changedChildren, propsOrNull)
  if (method == "cloneNodeReplacingChildren") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        3,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "cloneNodeReplacingChildren", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref == nullptr || ref->draft == nullptr ||
              !ref->draft->childrenExplicit ||
              ref->draft->retainedLiveChildren != nullptr) {
            return jsi::Value::null();
          }
          LOOM_HOST_CALL_SCOPE(
              profile,
              *this,
              ref->surfaceId,
              ProfiledHostMethod::CloneNodeWithNewChildren);
          // The changed children arrive as null (none), a single node (the
          // common case, no array to build or read through JSI), or an array.
          std::vector<std::shared_ptr<DraftNode>> changed;
          const auto acceptChild = [&](const jsi::Value& value) {
            auto child = nodeRef(rt, value);
            if (child == nullptr || child->draft == nullptr ||
                child->surfaceToken != ref->surfaceToken) {
              return false;
            }
            changed.push_back(child->draft);
            return true;
          };
          if (arguments[1].isObject()) {
            auto object = arguments[1].asObject(rt);
            if (object.isHostObject(rt)) {
              if (!acceptChild(arguments[1])) {
                return jsi::Value::null();
              }
            } else if (object.isArray(rt)) {
              auto changedArray = object.getArray(rt);
              const auto changedCount = changedArray.size(rt);
              changed.reserve(changedCount);
              for (size_t index = 0; index < changedCount; ++index) {
                if (!acceptChild(changedArray.getValueAtIndex(rt, index))) {
                  return jsi::Value::null();
                }
              }
            } else {
              return jsi::Value::null();
            }
          } else if (!arguments[1].isNull() && !arguments[1].isUndefined()) {
            return jsi::Value::null();
          }
          const auto& sourceChildren = *ref->draft->children;
          std::shared_ptr<std::vector<std::shared_ptr<DraftNode>>> children;
          if (!changed.empty()) {
            children =
                std::make_shared<std::vector<std::shared_ptr<DraftNode>>>(
                    sourceChildren);
            size_t replaced = 0;
            if (changed.size() <= 8) {
              for (auto& slot : *children) {
                if (slot == nullptr) {
                  continue;
                }
                for (const auto& next : changed) {
                  if (slot->tag == next->tag) {
                    slot = next;
                    ++replaced;
                    break;
                  }
                }
              }
            } else {
              TagMap<size_t> changedIndex;
              changedIndex.reserve(changed.size());
              for (size_t index = 0; index < changed.size(); ++index) {
                changedIndex.emplace(changed[index]->tag, index);
              }
              for (auto& slot : *children) {
                if (slot == nullptr) {
                  continue;
                }
                const auto found = changedIndex.find(slot->tag);
                if (found != changedIndex.end()) {
                  slot = changed[found->second];
                  ++replaced;
                }
              }
            }
            if (replaced != changed.size()) {
              return jsi::Value::null();
            }
          }
          auto draft = cloneDraft(ref);
          if (draft == nullptr) {
            return jsi::Value::null();
          }
          if (children != nullptr) {
            draft->children = std::move(children);
          }
          if (count > 2 && arguments[2].isObject()) {
            auto patch = std::make_shared<PropsPatch>();
            patch->props = LoomProps::hoisted(rt, arguments[2]);
            patch->unsafeText = propsContainTextEffects(patch->props);
            if (draft->compatDescriptor != nullptr) {
              parseCompatProps(rt, *draft, arguments[2]);
            }
            linkPendingPatches(*draft, *patch);
            draft->propsTail = std::move(patch);
          }
          return jsi::Object::createFromHostObject(
              rt, makeNodeRef(*ref, std::move(draft)));
        });
  }

  // In-place updates (see `pendingPatches_`).
  //   loomPatchNode(node, payload): payload is a props diff, or a string for
  //   a raw text node. Returns true when recorded.
  if (method == "loomPatchNode") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomPatchNode", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref == nullptr || ref->draft == nullptr) {
            return jsi::Value(false);
          }
          PendingPatch patch;
          patch.tag = ref->tag;
          patch.identity = ref->draft->identity;
          if (arguments[1].isString()) {
            patch.rawText = arguments[1].asString(rt).utf8(rt);
          } else if (arguments[1].isObject()) {
            patch.props = LoomProps::hoisted(rt, arguments[1]);
          } else {
            return jsi::Value(false);
          }
          pendingPatches_[ref->surfaceId].push_back(std::move(patch));
          return jsi::Value(true);
        });
  }
  //   loomFlushPatches(surfaceId)
  if (method == "loomFlushPatches") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "loomFlushPatches", 1, count);
          flushPendingPatches(surfaceIdFromValue(rt, arguments[0]));
          return jsi::Value::undefined();
        });
  }

  if (method == "createChildSet") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t)
            -> jsi::Value {
          auto set = std::make_shared<ChildSet>();
#if LOOM_PROFILE
          const auto start = std::chrono::steady_clock::now();
          set->createdAt = start;
          set->createdAtEpochNanoseconds =
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count();
          set->createCallNanoseconds = static_cast<uint64_t>(
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::steady_clock::now() - start)
                  .count());
#endif
          return jsi::Object::createFromHostObject(rt, std::move(set));
        });
  }

  if (method == "appendChildToSet") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "appendChildToSet", 2, count);
          auto set = arguments[0].asObject(rt).getHostObject<ChildSet>(rt);
          auto child = nodeRef(rt, arguments[1]);
          if (set != nullptr && child != nullptr && child->draft != nullptr) {
#if LOOM_PROFILE
            auto generation = profileCommitGeneration_[child->surfaceId];
            if (generation == 0) {
              generation = 1;
              profileCommitGeneration_[child->surfaceId] = generation;
            }
            auto& hostProfile = profileHostCalls_[child->surfaceId][generation];
            if (hostProfile.firstHostCallEpochNanoseconds == 0) {
              hostProfile.firstHostCallEpochNanoseconds =
                  set->createdAtEpochNanoseconds;
              hostProfile.firstHostCallSteadyNanoseconds =
                  std::chrono::duration_cast<std::chrono::nanoseconds>(
                      set->createdAt.time_since_epoch())
                      .count();
            }
            LOOM_HOST_CALL_SCOPE(
                profile,
                *this,
                child->surfaceId,
                ProfiledHostMethod::AppendChildToSet);
#endif
            if (set->surfaceToken == nullptr) {
              set->surfaceToken = child->surfaceToken;
              set->surfaceId = child->surfaceId;
            }
            if (set->surfaceToken == child->surfaceToken) {
              set->nodes.push_back(std::move(child));
            }
          }
          return jsi::Value::undefined();
        });
  }

  if (method == "appendChild") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "appendChild", 2, count);
          auto parent = nodeRef(rt, arguments[0]);
          auto child = nodeRef(rt, arguments[1]);
          if (parent != nullptr && child != nullptr &&
              parent->draft != nullptr && child->draft != nullptr &&
              parent->surfaceToken == child->surfaceToken) {
            LOOM_HOST_CALL_SCOPE(
                profile,
                *this,
                parent->surfaceId,
                ProfiledHostMethod::AppendChild);
            if (parent->draft->published)
              parent->draft = cloneDraft(parent);
            auto& draft = *parent->draft;
            if (!draft.childrenExplicit) {
              worker_->synchronize();
              std::vector<RetainedLiveChild> currentChildren;
              const auto owner = findRenderer(parent->surfaceId);
              if (owner != nullptr &&
                  owner->identityOf(parent->tag) == draft.identity) {
                for (const auto childTag : owner->childrenOf(parent->tag)) {
                  currentChildren.push_back(
                      {childTag, owner->identityOf(childTag)});
                }
              }
              draft.children =
                  std::make_shared<std::vector<std::shared_ptr<DraftNode>>>();
              draft.retainedLiveChildren =
                  std::make_shared<const std::vector<RetainedLiveChild>>(
                      std::move(currentChildren));
              draft.childrenExplicit = true;
            } else if (draft.children.use_count() != 1) {
              draft.children =
                  std::make_shared<std::vector<std::shared_ptr<DraftNode>>>(
                      *draft.children);
            }
            draft.children->push_back(child->draft);
          }
          return jsi::Value::undefined();
        });
  }

  if (method == "completeRoot") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "completeRoot", 2, count);
          auto surface = surfaceIdFromValue(rt, arguments[0]);
          [[maybe_unused]] uint64_t generation = 0;
#if LOOM_PROFILE
          generation = profileCommitGeneration_[surface];
          if (generation == 0) {
            generation = 1;
          }
          auto& currentHostProfiles = profileHostCalls_[surface];
          HostProfile hostProfile;
          if (auto existing = currentHostProfiles.find(generation);
              existing != currentHostProfiles.end()) {
            hostProfile = std::move(existing->second);
            currentHostProfiles.erase(existing);
          }
          if (hostProfile.firstHostCallEpochNanoseconds == 0) {
            hostProfile.firstHostCallEpochNanoseconds =
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count();
          }
          profileCommitGeneration_[surface] = generation + 1;
          const auto completeRootStart = std::chrono::steady_clock::now();
          const auto completeRootStartSteadyNanoseconds =
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  completeRootStart.time_since_epoch())
                  .count();
          const auto hostCallsToCompleteRootMs =
              hostProfile.firstHostCallSteadyNanoseconds == 0
              ? 0.0
              : std::max(
                    0.0,
                    (completeRootStartSteadyNanoseconds -
                     hostProfile.firstHostCallSteadyNanoseconds) /
                        1.0e6);
#endif
          auto set = arguments[1].asObject(rt).getHostObject<ChildSet>(rt);
          auto token = tokenFor(surface);
          if (set != nullptr && set->surfaceToken != nullptr &&
              set->surfaceToken != token) {
            throw jsi::JSError(
                rt, "completeRoot received a stale or foreign child set");
          }
          const auto selectedRoots = set == nullptr
              ? std::vector<std::shared_ptr<NodeRef>>{}
              : set->nodes;
#if LOOM_PROFILE
          if (set != nullptr) {
            const auto createChildSetIndex =
                static_cast<size_t>(ProfiledHostMethod::CreateChildSet);
            ++hostProfile.methods[createChildSetIndex].calls;
            hostProfile.methods[createChildSetIndex].totalNanoseconds +=
                set->createCallNanoseconds;
          }
          const auto completeRootProfileIndex =
              static_cast<size_t>(ProfiledHostMethod::CompleteRoot);
          ++hostProfile.methods[completeRootProfileIndex].calls;
#endif
          // In-place patches recorded by this commit go first, so they are
          // never queued behind (or merged into) the structural commit.
          flushPendingPatches(surface);
          const bool forceSync = forceNextCommitSync_ ||
              (count > 2 && arguments[2].isBool() && arguments[2].getBool());
          forceNextCommitSync_ = false;
          publishWorkerCommit(surface, selectedRoots, forceSync);
#if LOOM_PROFILE
          hostProfile.methods[completeRootProfileIndex].totalNanoseconds +=
              static_cast<uint64_t>(
                  std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now() - completeRootStart)
                      .count());
          if (LoomWorkerProfile::enabled()) {
            const auto method =
                [&hostProfile](
                    ProfiledHostMethod value) -> const HostMethodStats& {
              return hostProfile.methods[static_cast<size_t>(value)];
            };
            const auto methodMs = [](const HostMethodStats& stats) {
              return static_cast<double>(stats.totalNanoseconds) / 1.0e6;
            };
            loomLog(
                LoomLogLevel::Profile,
                "LoomHostProfile",
                "surface=%d gen=%llu firstHostToCompleteRootMs=%.3f "
                "createNode=%llu/%.3f clone=%llu/%.3f cloneProps=%llu/%.3f "
                "cloneChildren=%llu/%.3f cloneChildrenProps=%llu/%.3f "
                "createSet=%llu/%.3f appendSet=%llu/%.3f appendChild=%llu/%.3f "
                "completeRoot=%llu/%.3f",
                static_cast<int>(surface),
                static_cast<unsigned long long>(generation),
                hostCallsToCompleteRootMs,
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::CreateNode).calls),
                methodMs(method(ProfiledHostMethod::CreateNode)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::CloneNode).calls),
                methodMs(method(ProfiledHostMethod::CloneNode)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::CloneNodeWithNewProps).calls),
                methodMs(method(ProfiledHostMethod::CloneNodeWithNewProps)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::CloneNodeWithNewChildren).calls),
                methodMs(method(ProfiledHostMethod::CloneNodeWithNewChildren)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::CloneNodeWithNewChildrenAndProps)
                        .calls),
                methodMs(
                    method(ProfiledHostMethod::CloneNodeWithNewChildrenAndProps)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::CreateChildSet).calls),
                methodMs(method(ProfiledHostMethod::CreateChildSet)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::AppendChildToSet).calls),
                methodMs(method(ProfiledHostMethod::AppendChildToSet)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::AppendChild).calls),
                methodMs(method(ProfiledHostMethod::AppendChild)),
                static_cast<unsigned long long>(
                    method(ProfiledHostMethod::CompleteRoot).calls),
                methodMs(method(ProfiledHostMethod::CompleteRoot)));
          }
#endif
          return jsi::Value::undefined();
        });
  }

  // The JS renderer's commit buffer (see LoomBindingLoomCommit.cpp).
  if (method == "loomCommit") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        6,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          static bool firstCommit = true;
          if (firstCommit) {
            firstCommit = false;
            LoomLaunchTimings::record("first_commit");
          }
          loomCommit(rt, arguments, count);
          return jsi::Value::undefined();
        });
  }

  if (method == "loomProtocolVersion") {
    return jsi::Value(loom_commit::kProtocolVersion);
  }

  // Per-commit numbers of the recent loomCommit calls; only filled when the
  // worker is profiled (`Loom.profileWorker`), empty otherwise.
  if (method == "loomCommitStats") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        0,
        [this](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t)
            -> jsi::Value { return loomCommitStats(rt); });
  }

  // `loomNode(tag)`: the JS renderer's lazy node handle. It never waits for the
  // worker: native consumers resolve the live node on their own thread.
  if (method == "loomNode") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        3,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          // loomNode(tag, componentName, fiber)
          requireArguments(rt, "loomNode", 3, count);
          auto ref = makeLoomNodeRef(
              rt,
              tagFromValue(arguments[0]),
              stringFromValue(rt, arguments[1]),
              arguments[2]);
          return ref == nullptr ? jsi::Value::null()
                                : jsi::Object::createFromHostObject(rt, std::move(ref));
        });
  }

  if (method == "findShadowNodeByTag_DEPRECATED") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          worker_->synchronize();
          requireArguments(rt, "findShadowNodeByTag_DEPRECATED", 1, count);
          auto tag = tagFromValue(arguments[0]);
          auto owner = rendererOwning(tag);
          if (owner == nullptr) {
            return jsi::Value::null();
          }
          auto token = tokenFor(owner->surfaceId());
          auto draft = std::make_shared<DraftNode>();
          draft->surfaceId = owner->surfaceId();
          draft->surfaceGeneration = token->generation;
          draft->identity = owner->identityOf(tag);
          draft->tag = tag;
          draft->componentName =
              std::make_shared<const std::string>(owner->componentName(tag));
          classifyDraft(*draft);
          draft->instanceHandle = owner->instanceHandle(tag);
          draft->committedSnapshot = true;
          draft->childrenExplicit = false;
          return jsi::Object::createFromHostObject(
              rt, makeNodeRef(owner->surfaceId(), tag, std::move(draft)));
        });
  }

  if (method == "setNativeProps") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          requireArguments(rt, "setNativeProps", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref != nullptr) {
            setWorkerNativeProps(*ref, LoomProps::hoisted(rt, arguments[1]));
          }
          return jsi::Value::undefined();
        });
  }

  if (method == "dispatchCommand") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        3,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
requireArguments(rt, "dispatchCommand", 3, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref != nullptr) {
            // Ordered after the commits the worker already owns instead of
            // blocking this thread on them: the guard reads the renderer's node
            // registry, which the worker mutates while it computes.
            auto commandName = stringFromValue(rt, arguments[1]);
            auto commandArgs = commandArgsFromValue(rt, arguments[2]);
            submitOrderedUIEffect(
                ref->surfaceId,
                [this,
                 surfaceId = ref->surfaceId,
                 ref,
                 commandName = std::move(commandName),
                 commandArgs = std::move(commandArgs)] {
                  auto owner = findRenderer(surfaceId);
                  if (owner != nullptr && isLiveNodeRef(*ref)) {
                    owner->dispatchCommand(
                        ref->tag, commandName, commandArgs);
                  }
                });
          }
          return jsi::Value::undefined();
        });
  }

  if (method == "sendAccessibilityEvent") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
requireArguments(rt, "sendAccessibilityEvent", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref != nullptr) {
            auto eventType = stringFromValue(rt, arguments[1]);
            submitOrderedUIEffect(
                ref->surfaceId,
                [this,
                 surfaceId = ref->surfaceId,
                 ref,
                 eventType = std::move(eventType)] {
                  auto owner = findRenderer(surfaceId);
                  if (owner != nullptr && isLiveNodeRef(*ref)) {
                    owner->sendAccessibilityEvent(ref->tag, eventType);
                  }
                });
          }
          return jsi::Value::undefined();
        });
  }

  if (method == "setIsJSResponder") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        3,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
requireArguments(rt, "setIsJSResponder", 3, count);
          auto ref = nodeRef(rt, arguments[0]);
          if (ref != nullptr) {
            // Called on every touch grant, so blocking here stalled the
            // responder handoff behind whatever the worker was computing.
            const auto isJSResponder = arguments[1].getBool();
            const auto blockNativeResponder = arguments[2].getBool();
            submitOrderedUIEffect(
                ref->surfaceId,
                [this,
                 surfaceId = ref->surfaceId,
                 ref,
                 isJSResponder,
                 blockNativeResponder] {
                  auto owner = findRenderer(surfaceId);
                  if (owner != nullptr && isLiveNodeRef(*ref)) {
                    owner->setIsJSResponder(
                        ref->tag, isJSResponder, blockNativeResponder);
                  }
                });
          }
          return jsi::Value::undefined();
        });
  }

  if (method == "getRelativeLayoutMetrics") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          worker_->synchronize();
          requireArguments(rt, "getRelativeLayoutMetrics", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          auto ancestorRef = nodeRef(rt, arguments[1]);

          LoomRenderer::Metrics metrics;
          auto owner = ref == nullptr ? nullptr : rendererOwning(ref->tag);
          const auto ancestorTag =
              ancestorRef == nullptr ? 0 : ancestorRef->tag;
          if (owner == nullptr ||
              !owner->metricsRelativeTo(ref->tag, ancestorTag, metrics)) {
            metrics = LoomRenderer::Metrics{};
          }

          auto result = jsi::Object(rt);
          result.setProperty(rt, "left", metrics.x);
          result.setProperty(rt, "top", metrics.y);
          result.setProperty(rt, "width", metrics.width);
          result.setProperty(rt, "height", metrics.height);
          return result;
        });
  }

  if (method == "getBoundingClientRect") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          worker_->synchronize();
          requireArguments(rt, "getBoundingClientRect", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          const bool includeTransform = arguments[1].getBool();

          LoomRenderer::Metrics metrics;
          if (ref == nullptr ||
              !windowMetrics(ref->tag, metrics, includeTransform)) {
            return jsi::Value::undefined();
          }

          return jsi::Array::createWithElements(
              rt,
              jsi::Value{rt, static_cast<double>(metrics.x)},
              jsi::Value{rt, static_cast<double>(metrics.y)},
              jsi::Value{rt, static_cast<double>(metrics.width)},
              jsi::Value{rt, static_cast<double>(metrics.height)});
        });
  }

  if (method == "measureInstance") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          worker_->synchronize();
          requireArguments(rt, "measureInstance", 1, count);
          auto ref = nodeRef(rt, arguments[0]);

          LoomRenderer::Metrics metrics;
          if (ref != nullptr) {
            windowMetrics(ref->tag, metrics);
          }

          auto result = jsi::Object(rt);
          result.setProperty(rt, "x", metrics.x);
          result.setProperty(rt, "y", metrics.y);
          result.setProperty(rt, "width", metrics.width);
          result.setProperty(rt, "height", metrics.height);
          return result;
        });
  }

  if (method == "compareDocumentPosition") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        2,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          // Document order is the renderer's own tree: wait for the compute of every submitted
          // commit, not for the UI thread to mount it (as the NativeDOM tree readers do).
          std::shared_lock<std::shared_mutex> computedReadGate;
          if (worker_->computesAhead() && !worker_->onUIThread() && worker_->awaitComputed()) {
            computedReadGate = worker_->readLock();
          } else {
            worker_->synchronize();
          }
          requireArguments(rt, "compareDocumentPosition", 2, count);
          auto ref = nodeRef(rt, arguments[0]);
          auto otherRef = nodeRef(rt, arguments[1]);

          auto owner = ref == nullptr ? nullptr : rendererOwning(ref->tag);
          if (owner == nullptr || otherRef == nullptr ||
              !owner->exists(otherRef->tag)) {
            return jsi::Value{
                rt, static_cast<double>(kDocumentPositionDisconnected)};
          }
          return jsi::Value{
              rt,
              static_cast<double>(
                  owner->compareDocumentPosition(ref->tag, otherRef->tag))};
        });
  }

  if (method == "findNodeAtPoint") {
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        4,
        [this](
            jsi::Runtime& rt,
            const jsi::Value&,
            const jsi::Value* arguments,
            size_t count) -> jsi::Value {
          worker_->synchronize();
          requireArguments(rt, "findNodeAtPoint", 4, count);
          auto ref = nodeRef(rt, arguments[0]);
          auto callback = arguments[3].getObject(rt).getFunction(rt);

          auto owner = ref == nullptr ? nullptr : rendererOwning(ref->tag);
          if (owner == nullptr) {
            callback.call(rt, jsi::Value::null());
            return jsi::Value::undefined();
          }

          const auto hit = owner->findNodeAtPoint(
              ref->tag,
              static_cast<float>(arguments[1].getNumber()),
              static_cast<float>(arguments[2].getNumber()));
          auto handle = hit == 0 ? nullptr : owner->instanceHandle(hit);
          if (handle == nullptr) {
            callback.call(rt, jsi::Value::null());
            return jsi::Value::undefined();
          }

          // The handle is stored weak, so it has to be retained to be handed
          // back to JavaScript - the same dance the shadow-tree binding does.
          EventTarget target(handle, ref->surfaceId);
          target.setEnabled(true);
          target.retain(rt);
          auto instanceHandle = target.getInstanceHandle(rt);
          target.release(rt);

          callback.call(rt, std::move(instanceHandle));
          return jsi::Value::undefined();
        });
  }

  if (method == "applyViewTransitionName" ||
      method == "cancelViewTransitionName" ||
      method == "restoreViewTransitionName") {
    // View transitions are driven from shadow nodes, which do not exist in
    // this mode. Answering with a no-op keeps a node-taking method from
    // throwing; there is nothing meaningful to apply.
    return jsi::Function::createFromHostFunction(
        runtime,
        name,
        1,
        [](jsi::Runtime&, const jsi::Value&, const jsi::Value*, size_t)
            -> jsi::Value { return jsi::Value::undefined(); });
  }

  // Nothing that takes a node is left: event handler registration, layout
  // animation configuration and the event priority constants are all
  // node-free.
  return UIManagerBinding::get(runtime, name);
}

} // namespace facebook::react
#endif // LOOM_RENDERER
