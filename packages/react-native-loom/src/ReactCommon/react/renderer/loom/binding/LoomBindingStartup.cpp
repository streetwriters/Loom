/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// LoomBinding: first-screen snapshots (@react-native-loom/startup): the replay at surface start, the capture, the
// hydration mirror and the JavaScript functions of them.

#include "LoomBindingInternals.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include "LoomCommitFormat.h"

#include "../core/LoomMarks.h"
#include "../core/LoomSnapshot.h"
#include "../core/LoomInput.h"
#include "../core/LoomSources.h"
#include "../core/LoomStyleMath.h"
#include <jsi/JSIDynamic.h>
#include "../core/LoomLibraries.h"
#include <react/renderer/runtimescheduler/LoomFrameMonitor.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>

#include <cstdio>
#include <future>
#include <unordered_set>

#if LOOM_RENDERER
namespace facebook::react {

namespace {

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
  LoomFunction<folly::dynamic(Tag)> build = [&](Tag tag) -> folly::dynamic {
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
  LoomMarks::trace("replay start", "binding=" + std::to_string(reinterpret_cast<uintptr_t>(this) & 0xffffff) + " surface=" + std::to_string(surfaceId) + " appKey=" + appKey);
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
      LoomMarks::trace("replayed?", "binding=" + std::to_string(reinterpret_cast<uintptr_t>(this) & 0xffffff) + " surface=" + std::to_string(surfaceId) + " no-state");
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
  LoomMarks::trace("replay cleared", "binding=" + std::to_string(reinterpret_cast<uintptr_t>(this) & 0xffffff) + " surface=" + std::to_string(surfaceId));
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
    LoomMarks::trace(
        "capture",
        "surface=" + std::to_string(surfaceId) + " route=" + routeKey + " appKey=" +
            (key != surfaceAppKeys_.end() ? "'" + appKey + "'" : std::string("unknown")));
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

void LoomBinding::disableSnapshotRoute(SurfaceId surfaceId, const std::string& reason) {
  // A surface that failed after a snapshot replay must never replay it again: the next launch is
  // a normal one (and its capture writes a fresh snapshot).
  if (const auto route = snapshotRouteFor(surfaceId); !route.empty()) {
    LoomSnapshotStore::shared().disable(route);
    LoomMarks::trace("replay surface failed", "route disabled route=" + route + " reason=" + reason);
  }
}

std::pair<size_t, uint64_t> LoomBinding::snapshotStoredSize() {
  return LoomSnapshotStore::shared().storedSize();
}

std::optional<jsi::Value> LoomBinding::startupHostMethod(
    jsi::Runtime& runtime,
    const jsi::PropNameID& name,
    const std::string& method) {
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
  return std::nullopt;
}

} // namespace facebook::react
#endif // LOOM_RENDERER
