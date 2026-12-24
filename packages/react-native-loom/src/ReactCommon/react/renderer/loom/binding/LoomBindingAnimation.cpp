/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */


// LoomBinding: native props, the animation lane (per-frame animated writes) and layout
// animation frames.

#include <react/renderer/loom/core/LoomStyleMath.h>
#include <react/renderer/loom/core/LoomFunction.h>
#include "LoomBindingInternals.h"
#include <react/renderer/loom/core/LoomSources.h>

#include <react/renderer/runtimescheduler/RuntimeScheduler.h>

#include <algorithm>
#include <limits>
#include <mutex>
#include <unordered_map>

#if LOOM_RENDERER
namespace facebook::react {

bool LoomBinding::layoutAnimationFrame(SurfaceId surfaceId) {
  auto driver = loomLayoutAnimationDriver(surfaceId);
  if (driver == nullptr) {
    return false;
  }
  return withSurfaceRenderer(
      surfaceId,
      [&](LoomBinding& binding,
          const std::shared_ptr<LoomRenderer>& liveRenderer) {
        LoomMountBatch batch;
        batch.animationFrame = true;
        // Outside a commit the geometry answers only host queries, so it reads nothing a compute writes.
        const RendererGeometry geometry(*liveRenderer, /*inCommit*/ false);
        driver->frame(surfaceId, batch, geometry);
        if (batch.operations.empty() && batch.texts.empty()) {
          return;
        }
        binding.publishTexts(surfaceId, batch);
        loom::internal::runBeforeFrame(*binding.apiInstance(), surfaceId);
        binding.host()->applyBatch(surfaceId, std::move(batch));
        loom::internal::notifyFrameApplied(*binding.apiInstance(), surfaceId);
      });
}

void LoomBinding::publishTexts(SurfaceId surfaceId, LoomMountBatch& batch) {
  const auto naturalWidth = [&](const LoomTextContent& content) -> std::optional<Float> {
    constexpr auto kUnbounded = std::numeric_limits<Float>::infinity();
    auto* services = text();
    const auto size = services == nullptr
        ? std::nullopt
        : services->measureText(
              surfaceId, *content.string, content.paragraphAttributes, Size{0, 0}, Size{kUnbounded, kUnbounded});
    return size ? std::optional<Float>(size->width) : std::nullopt;
  };
  // Sizes in between wrap where one of their ends does.
  const LoomFunction<bool(const LoomTextContent&)> unwrapped = [&](const LoomTextContent& content) {
    if (content.unwrapped < 0) {
      if (content.inBetween) {
        content.unwrapped = unwrapped(*content.to) && (!content.from || unwrapped(*content.from)) ? 1 : 0;
        content.from = nullptr;
        content.to = nullptr;
      } else {
        const auto width = naturalWidth(content);
        content.unwrapped = width && *width <= content.box.width + 1 ? 1 : 0;
      }
    }
    return content.unwrapped == 1;
  };
  for (const auto& [tag, content] : batch.texts) {
    auto box = content->box;
    // Glyph advances do not grow in proportion to the font size: lines that fit at both ends can be a little wider than
    // the box in between, and must not wrap there.
    if (content->inBetween && unwrapped(*content)) {
      if (const auto width = naturalWidth(*content)) {
        box.width = std::max(box.width, *width);
      }
    }
    LoomTextStateUpdate update;
    update.surfaceId = surfaceId;
    update.tag = tag;
    update.kind = content->kind;
    update.attributedString = content->string;
    update.paragraphAttributes = content->paragraphAttributes;
    update.prepared = content->prepared;
    if (!LoomPlatformTraits::current().hasPreparedTextLayout) {
      // Such a host draws only the lines that fit in the box.
      box.height = std::max(box.height, content->fullHeight);
    } else if (!update.prepared.valid) {
      if (auto* services = text()) {
        update.prepared = services->prepareTextForMount(
            surfaceId, *content->string, content->paragraphAttributes, box, box);
      }
    }
    update.prepared.size = box;
    host_->updateTextState(update);
  }
  batch.texts.clear();
}

bool LoomBinding::recordMeasuredSize(
    SurfaceId surfaceId,
    Tag tag,
    LoomMeasuredSize size) {
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding != nullptr && binding->apiSetMeasuredSize(surfaceId, tag, size)) {
      return true;
    }
  }
  return false;
}

void LoomBinding::recordNativeProps(Tag tag, folly::dynamic props) {
  recordNativePropsImpl(tag, LoomProps::hoisted(props), false);
}

void LoomBinding::recordNativeProps(Tag tag, LoomProps props) {
  recordNativePropsImpl(tag, std::move(props), false);
}

void LoomBinding::recordNativePaintProps(Tag tag, folly::dynamic paint) {
  recordNativePropsImpl(tag, LoomProps::fromDynamic(paint), true);
}

void LoomBinding::recordNativePaintProps(Tag tag, LoomProps paint) {
  recordNativePropsImpl(tag, std::move(paint), true);
}

void LoomBinding::recordAnimationProps(
    Tag tag,
    LoomProps props,
    bool viewApplied) {
  recordNativePropsImpl(tag, std::move(props), viewApplied, viewApplied);
}

void LoomBinding::recordAnimatedText(Tag tag, std::string text, LoomValue prop) {
  // Tag only, like the platform's view writes: the binding that has the tag mounted takes it.
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding != nullptr && binding->recordAnimatedTextHere(tag, text, prop)) {
      return;
    }
  }
}

bool LoomBinding::recordAnimatedTextHere(Tag tag, std::string& text, LoomValue& prop) {
  std::shared_ptr<SurfaceToken> token;
  std::shared_ptr<LoomRenderer> renderer;
  uint64_t identity = 0;
  {
    std::lock_guard state(stateMutex_);
    const auto mounted = mounted_.find(tag);
    if (mounted == mounted_.end() || !mounted->second.token->active) {
      return false;
    }
    token = mounted->second.token;
    identity = mounted->second.identity;
    const auto owner = renderers_.find(token->surfaceId);
    if (owner == renderers_.end()) {
      return false;
    }
    renderer = owner->second;
  }
  // Text is measured: it takes a job (layout, then mount), never the synchronous paint lane.
  submitWorkerOperation(
      std::move(token), [renderer, tag, identity, text = std::move(text), prop = std::move(prop)]() mutable {
        if (renderer->identityOf(tag) == identity) {
          renderer->setAnimatedText(tag, std::move(text), prop);
        }
      });
  return true;
}

void LoomBinding::stageCommitAnimationProps(SurfaceId surfaceId, Tag tag, LoomProps props) {
  if (props.empty()) {
    return;
  }
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding != nullptr && binding->stageCommitAnimationPropsHere(surfaceId, tag, props)) {
      return;
    }
  }
}

bool LoomBinding::stageCommitAnimationPropsHere(SurfaceId surfaceId, Tag tag, LoomProps& props) {
  std::lock_guard state(stateMutex_);
  if (renderers_.find(surfaceId) == renderers_.end()) {
    return false;
  }
  // Several stages of one tag before its commit (a transition and an animation) add up, the latest winning.
  commitAnimationProps_[surfaceId][tag].merge(props);
  return true;
}

std::shared_ptr<const TagMap<LoomProps>> LoomBinding::takeCommitAnimationProps(SurfaceId surfaceId) {
  std::lock_guard state(stateMutex_);
  const auto staged = commitAnimationProps_.find(surfaceId);
  if (staged == commitAnimationProps_.end()) {
    return nullptr;
  }
  auto taken = std::make_shared<const TagMap<LoomProps>>(std::move(staged->second));
  commitAnimationProps_.erase(staged);
  return taken;
}

TagMap<LoomProps> LoomBinding::takeCommitAnimationProps(
    SurfaceId surfaceId,
    const std::vector<PendingPatch>& patches) {
  TagMap<LoomProps> taken;
  std::lock_guard state(stateMutex_);
  const auto staged = commitAnimationProps_.find(surfaceId);
  if (staged == commitAnimationProps_.end()) {
    return taken;
  }
  for (const auto& patch : patches) {
    if (const auto entry = staged->second.find(patch.tag); entry != staged->second.end()) {
      taken.emplace(patch.tag, std::move(entry->second));
      staged->second.erase(entry);
    }
  }
  if (staged->second.empty()) {
    commitAnimationProps_.erase(staged);
  }
  return taken;
}

void LoomBinding::recordInteraction(Tag tag, LoomStateKind kind, bool on) {
  if (!loomQueryKeysUsed()) {
    return; // no style declares a state
  }
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding != nullptr && binding->recordInteractionHere(tag, kind, on)) {
      return;
    }
  }
}

bool LoomBinding::recordInteractionHere(Tag tag, LoomStateKind kind, bool on) {
  std::shared_ptr<SurfaceToken> token;
  std::shared_ptr<LoomRenderer> renderer;
  {
    std::lock_guard state(stateMutex_);
    const auto mounted = mounted_.find(tag);
    if (mounted == mounted_.end() || !mounted->second.token->active) {
      return false;
    }
    token = mounted->second.token;
    const auto owner = renderers_.find(token->surfaceId);
    if (owner == renderers_.end()) {
      return false;
    }
    renderer = owner->second;
  }
  submitWorkerOperation(std::move(token), [renderer, tag, kind, on]() { renderer->setInteraction(tag, kind, on); });
  return true;
}

void LoomBinding::recordMediaState(LoomMediaState media) {
  if (!LoomMediaState::set(media) || !loomQueryKeysUsed()) {
    return;
  }
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding == nullptr) {
      continue;
    }
    std::vector<std::pair<std::shared_ptr<SurfaceToken>, std::shared_ptr<LoomRenderer>>> targets;
    {
      std::lock_guard state(binding->stateMutex_);
      for (const auto& [surfaceId, renderer] : binding->renderers_) {
        const auto token = binding->surfaceTokens_.find(surfaceId);
        if (token != binding->surfaceTokens_.end() && token->second->active) {
          targets.emplace_back(token->second, renderer);
        }
      }
    }
    for (auto& [token, renderer] : targets) {
      binding->submitWorkerOperation(std::move(token), [renderer = renderer]() { renderer->refreshQueries(); });
    }
  }
}

void LoomBinding::recordEnv(uint8_t changed) {
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding == nullptr) {
      continue;
    }
    std::vector<std::pair<std::shared_ptr<SurfaceToken>, std::shared_ptr<LoomRenderer>>> targets;
    {
      std::lock_guard state(binding->stateMutex_);
      for (const auto& [surfaceId, renderer] : binding->renderers_) {
        const auto token = binding->surfaceTokens_.find(surfaceId);
        if (token != binding->surfaceTokens_.end() && token->second->active) {
          targets.emplace_back(token->second, renderer);
        }
      }
    }
    for (auto& [token, renderer] : targets) {
      binding->submitWorkerOperation(
          std::move(token), [renderer = renderer, changed]() { renderer->refreshEnv(changed); });
    }
  }
}

void LoomBinding::onSurfaceWorker(SurfaceId surface, LoomFunction<void(LoomRenderer&)> work) {
  std::shared_ptr<SurfaceToken> token;
  std::shared_ptr<LoomRenderer> renderer;
  {
    std::lock_guard state(stateMutex_);
    const auto found = renderers_.find(surface);
    const auto surfaceToken = surfaceTokens_.find(surface);
    if (found == renderers_.end() || surfaceToken == surfaceTokens_.end() || !surfaceToken->second->active) {
      return;
    }
    renderer = found->second;
    token = surfaceToken->second;
  }
  submitWorkerOperation(std::move(token), [renderer, work = std::move(work)]() { work(*renderer); });
}

std::atomic<bool> LoomBinding::problemReports_{false};

void LoomBinding::installSourceHooks() {
  static std::once_flag once;
  std::call_once(once, [] {
    LoomSources::setApplier([](LoomSources::Frame frame, bool onUIThread) {
      if (onUIThread) {
        LoomBinding::recordPaintFrame(frame);
        LoomBinding::applyPaintFrame(std::move(frame));
        return;
      }
      // From the worker (a sticky view laid out again): the UI thread applies it.
      for (const auto& lifetime : bindingSnapshot()) {
        std::shared_lock lock(lifetime->gate);
        if (auto* binding = lifetime->binding; binding != nullptr && binding->host_ != nullptr) {
          if (auto executor = binding->host_->uiExecutor()) {
            executor([frame = std::move(frame)]() mutable {
              LoomBinding::recordPaintFrame(frame);
              LoomBinding::applyPaintFrame(std::move(frame));
            });
          }
          return;
        }
      }
    });
    // A source moves every frame: only the latest lengths of each view wait for the worker, sent once per drain.
    LoomSources::setLayoutApplier([](LoomSources::Frame frame) {
      static std::mutex mutex;
      static std::unordered_map<Tag, LoomProps> pending;
      static bool scheduled = false;
      {
        std::lock_guard lock(mutex);
        for (auto& [tag, props] : frame) {
          pending[tag] = std::move(props);
        }
        if (scheduled) {
          return;
        }
        scheduled = true;
      }
      auto take = [] {
        std::lock_guard lock(mutex);
        scheduled = false;
        LoomSources::Frame out(pending.begin(), pending.end());
        pending.clear();
        return out;
      };
      // A job dropped before it ran (its surface stopped) leaves the lengths to the next frame's job.
      struct Scheduled {
        bool taken{false};
        ~Scheduled() {
          if (!taken) {
            std::lock_guard lock(mutex);
            scheduled = false;
          }
        }
      };
      bool sent = false;
      for (const auto& lifetime : bindingSnapshot()) {
        std::shared_lock lock(lifetime->gate);
        auto* binding = lifetime->binding;
        if (binding == nullptr) {
          continue;
        }
        std::vector<std::pair<std::shared_ptr<SurfaceToken>, std::shared_ptr<LoomRenderer>>> targets;
        {
          std::lock_guard state(binding->stateMutex_);
          for (const auto& [surfaceId, renderer] : binding->renderers_) {
            const auto token = binding->surfaceTokens_.find(surfaceId);
            if (token != binding->surfaceTokens_.end() && token->second->active) {
              targets.emplace_back(token->second, renderer);
            }
          }
        }
        if (targets.empty()) {
          continue;
        }
        auto renderers = std::make_shared<std::vector<std::shared_ptr<LoomRenderer>>>();
        for (auto& target : targets) {
          renderers->push_back(target.second);
        }
        auto job = [renderers, take, drain = std::make_shared<Scheduled>()]() {
          drain->taken = true;
          const auto patches = take();
          for (const auto& renderer : *renderers) {
            renderer->applySourceLayout(patches);
          }
        };
        binding->submitWorkerOperation(std::move(targets.front().first), std::move(job));
        sent = true;
        break;
      }
      if (!sent) {
        take();
      }
    });
    // Watched native values changed: one JS task drains every change queued until it runs.
    LoomSources::setWatchNotifier([] {
      for (const auto& lifetime : bindingSnapshot()) {
        std::shared_lock lock(lifetime->gate);
        auto* binding = lifetime->binding;
        if (binding == nullptr || !binding->runtimeExecutor_) {
          continue;
        }
        binding->runtimeExecutor_([](jsi::Runtime& runtime) {
          const auto changes = LoomSources::shared().takeWatchChanges();
          if (changes.empty()) {
            return;
          }
          auto hook = runtime.global().getProperty(runtime, "__loomSourceChanged");
          if (!hook.isObject() || !hook.asObject(runtime).isFunction(runtime)) {
            return;
          }
          auto list = jsi::Array(runtime, changes.size() * 2);
          for (size_t i = 0; i < changes.size(); i++) {
            list.setValueAtIndex(runtime, i * 2, static_cast<double>(changes[i].first));
            list.setValueAtIndex(runtime, i * 2 + 1, changes[i].second);
          }
          hook.asObject(runtime).asFunction(runtime).call(runtime, list);
        });
        return;
      }
      LoomSources::shared().takeWatchChanges();
    });
    loom_style_math::Env::setListener([](uint8_t changed) { LoomBinding::recordEnv(changed); });
    loom_style_math::Env::setKeyboardRequester([] { LoomSources::shared().trackKeyboard(); });
    LoomSources::setStuckReporter(
        [](Tag tag, bool stuck) { LoomBinding::recordInteraction(tag, LoomStateKind::Stuck, stuck); });
  });
}

bool LoomBinding::reportViewProblem(Tag tag, const std::string& message, bool isError) {
  if (!problemReports_.load(std::memory_order_relaxed)) {
    return false;
  }
  const auto bindings = bindingSnapshot();
  LoomBinding* target = nullptr;
  for (const auto& lifetime : bindings) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding == nullptr || !binding->runtimeExecutor_) {
      continue;
    }
    std::lock_guard state(binding->stateMutex_);
    if (target == nullptr || binding->mounted_.count(tag) != 0) {
      target = binding;
    }
  }
  if (target == nullptr) {
    return false;
  }
  for (const auto& lifetime : bindings) {
    std::shared_lock lock(lifetime->gate);
    if (lifetime->binding != target) {
      continue;
    }
    target->runtimeExecutor_([tag, message, isError](jsi::Runtime& runtime) {
      auto hook = runtime.global().getProperty(runtime, "__loomReportNativeProblem");
      if (hook.isObject() && hook.asObject(runtime).isFunction(runtime)) {
        hook.asObject(runtime).asFunction(runtime).call(
            runtime, jsi::Value(static_cast<double>(tag)), jsi::String::createFromUtf8(runtime, message), isError);
      }
    });
    return true;
  }
  return false;
}

namespace loom_diagnostics {
bool reportViewProblem(Tag tag, const std::string& message, bool isError) {
  return LoomBinding::reportViewProblem(tag, message, isError);
}
} // namespace loom_diagnostics

namespace loom_interaction {
void setState(Tag tag, LoomStateKind kind, bool on) {
  LoomBinding::recordInteraction(tag, kind, on);
}
void setMedia(LoomMediaState state) {
  LoomBinding::recordMediaState(state);
}
void setSafeArea(double top, double right, double bottom, double left) {
  auto env = loom_style_math::Env::current();
  env.safeTop = top;
  env.safeRight = right;
  env.safeBottom = bottom;
  env.safeLeft = left;
  loom_style_math::Env::set(env);
  LoomSources::shared().setSafeArea(top, right, bottom, left);
}
} // namespace loom_interaction

void LoomBinding::applyPaintFrame(std::vector<std::pair<Tag, LoomProps>> frame) {
  const auto bindings = bindingSnapshot();
  if (bindings.size() == 1) {
    std::shared_lock lock(bindings.front()->gate);
    if (auto* binding = bindings.front()->binding) {
      binding->host_->updateViewPropsBatch(frame);
    }
    return;
  }
  // Several bindings (several React instances): each writes the views it has mounted.
  for (const auto& lifetime : bindings) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding == nullptr) {
      continue;
    }
    std::vector<std::pair<Tag, LoomProps>> own;
    {
      std::lock_guard state(binding->stateMutex_);
      for (const auto& entry : frame) {
        if (binding->mounted_.count(entry.first) != 0) {
          own.push_back(entry);
        }
      }
    }
    if (!own.empty()) {
      binding->host_->updateViewPropsBatch(own);
    }
  }
}

void LoomBinding::recordPaintFrame(const std::vector<std::pair<Tag, LoomProps>>& frame) {
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    if (auto* binding = lifetime->binding) {
      binding->recordPaintFrameHere(frame);
    }
  }
}

void LoomBinding::recordPaintFrameHere(const std::vector<std::pair<Tag, LoomProps>>& frame) {
  // Text nodes and views not mounted yet keep the general per-tag path.
  std::vector<std::pair<Tag, LoomProps>> general;
  std::vector<SurfaceId> surfaces;
  {
    std::lock_guard state(stateMutex_);
    // A frame's views are almost always on one surface: its renderer and ledger are looked up once.
    std::optional<SurfaceId> lastSurface;
    LoomRenderer* renderer = nullptr;
    TagMap<PaintLedgerEntry>* ledger = nullptr;
    for (const auto& [tag, props] : frame) {
      const auto mounted = mounted_.find(tag);
      if (mounted == mounted_.end()) {
        continue; // not this binding's view
      }
      if (!mounted->second.token->active) {
        continue;
      }
      const auto surfaceId = mounted->second.token->surfaceId;
      if (lastSurface != surfaceId) {
        lastSurface = surfaceId;
        const auto owner = renderers_.find(surfaceId);
        renderer = owner == renderers_.end() ? nullptr : owner->second.get();
        ledger = renderer == nullptr ? nullptr : &paintLedger_[surfaceId];
      }
      if (renderer == nullptr) {
        continue;
      }
      if (renderer->isTextNode(tag)) {
        general.emplace_back(tag, props);
        continue;
      }
      auto& entry = (*ledger)[tag];
      if (entry.identity != mounted->second.identity) {
        entry.identity = mounted->second.identity;
        entry.props = props;
      } else if (entry.props.sameKeys(props)) {
        entry.props.assignValues(props); // in place: a running animation allocates nothing here
      } else {
        entry.props.merge(props);
      }
      if (std::find(surfaces.begin(), surfaces.end(), surfaceId) == surfaces.end()) {
        surfaces.push_back(surfaceId);
      }
    }
  }
  for (auto& [tag, props] : general) {
    recordNativePropsHere(std::nullopt, tag, props, /*knownPaint=*/true, /*viewApplied=*/true);
  }
  // The views show this frame now: library frame listeners hear of it as of a batch.
  for (const auto surfaceId : surfaces) {
    loom::internal::notifyFrameApplied(*apiInstance_, surfaceId);
  }
}

void LoomBinding::foldPaintLedger(SurfaceId surfaceId) {
  TagMap<PaintLedgerEntry> entries;
  std::shared_ptr<LoomRenderer> renderer;
  {
    std::lock_guard state(stateMutex_);
    const auto ledger = paintLedger_.find(surfaceId);
    if (ledger == paintLedger_.end() || ledger->second.empty()) {
      return;
    }
    entries = std::move(ledger->second);
    ledger->second.clear();
    const auto owner = renderers_.find(surfaceId);
    if (owner == renderers_.end()) {
      return;
    }
    renderer = owner->second;
  }
  std::vector<std::pair<Tag, LoomProps>> patches;
  patches.reserve(entries.size());
  for (auto& [tag, entry] : entries) {
    if (renderer->identityOf(tag) == entry.identity) {
      patches.emplace_back(tag, std::move(entry.props));
    }
  }
  // As a frame fold did: no style rebuild, no text work, no emission; the nodes are marked so the
  // job's commit (or the next one) carries the values.
  renderer->foldPaintProps(patches);
}

void LoomBinding::recordNativePropsImpl(
    Tag tag,
    LoomProps props,
    bool knownPaint,
    bool viewApplied) {
  // The platform's tag-only entry points (`synchronouslyUpdateViewOnUIThread` and friends) carry no
  // surface: the binding that has the tag mounted takes it.
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    auto* binding = lifetime->binding;
    if (binding != nullptr &&
        binding->recordNativePropsHere(
            std::nullopt, tag, props, knownPaint, viewApplied)) {
      return;
    }
  }
}

bool LoomBinding::apiRecordNativeProps(
    SurfaceId surfaceId,
    Tag tag,
    LoomProps props,
    bool knownPaint,
    bool viewApplied) {
  return recordNativePropsHere(surfaceId, tag, props, knownPaint, viewApplied);
}

void LoomBinding::apiAnimatedFrame(
    SurfaceId surfaceId,
    const std::vector<std::pair<Tag, LoomProps>>& frame) {
  std::vector<std::pair<Tag, LoomProps>> paint;
  std::vector<size_t> general;
  if (!worker_->onUIThread()) {
    // Views are written on the UI thread only: the lane keeps these for the frame that writes them.
    for (const auto& [tag, props] : frame) {
      auto copy = props;
      recordNativePropsHere(surfaceId, tag, copy, /*knownPaint=*/false, /*viewApplied=*/false);
    }
    return;
  }
  paint.reserve(frame.size());
  {
    std::lock_guard state(stateMutex_);
    const auto owner = renderers_.find(surfaceId);
    for (size_t index = 0; index < frame.size(); ++index) {
      const auto& [tag, props] = frame[index];
      const auto mounted = mounted_.find(tag);
      bool direct = owner != renderers_.end() && mounted != mounted_.end() &&
          mounted->second.token->active && mounted->second.token->surfaceId == surfaceId &&
          !props.empty() && !owner->second->isTextNode(tag);
      for (const auto& entry : props) {
        if (!direct) {
          break;
        }
        direct = LoomPropKeys::has(entry.key, kLoomKeyAnimPaint);
      }
      if (direct) {
        paint.emplace_back(tag, props); // shares the caller's list: a reference count
      } else {
        general.push_back(index);
      }
    }
  }
  for (const auto index : general) {
    auto copy = frame[index].second;
    recordNativePropsHere(
        surfaceId, frame[index].first, copy, /*knownPaint=*/false, /*viewApplied=*/false);
  }
  if (!paint.empty()) {
    host_->updateViewPropsBatch(paint);
    recordPaintFrameHere(paint);
  }
}

bool LoomBinding::apiSetMeasuredSize(
    SurfaceId surfaceId,
    Tag tag,
    const LoomMeasuredSize& size) {
  uint64_t identity = 0;
  {
    std::lock_guard state(stateMutex_);
    if (const auto mounted = mounted_.find(tag);
        mounted != mounted_.end() && mounted->second.token->active &&
        mounted->second.token->surfaceId == surfaceId) {
      identity = mounted->second.identity;
    } else if (const auto surface = submittedIdentities_.find(surfaceId);
               surface != submittedIdentities_.end()) {
      const auto submitted = surface->second.find(tag);
      if (submitted == surface->second.end()) {
        return false;
      }
      identity = submitted->second;
    } else {
      return false;
    }
  }
  ClassifiedAnimatedProps classified;
  classified.layout = LoomRenderer::measuredSizeToPatch(size);
  writeAnimatedProps(
      surfaceId,
      tag,
      identity,
      std::move(classified),
      /*applyPaintToView=*/false,
      /*viewAlreadyApplied=*/true);
  return true;
}

bool LoomBinding::recordNativePropsHere(
    std::optional<SurfaceId> surfaceId,
    Tag tag,
    LoomProps& props,
    bool knownPaint,
    bool viewApplied) {
  if (replayingNativePropsTag_ == tag && replayingNativeProps_ &&
      (props.sharesWith(*replayingNativeProps_) || props == *replayingNativeProps_)) {
    // The replay of an overlay re-entering through the platform's view write.
    return false;
  }
  // The UI thread reaches this while JS may be writing the same maps.
  std::lock_guard state(stateMutex_);
  const auto mounted = mounted_.find(tag);
  std::shared_ptr<SurfaceToken> token;
  uint64_t identity = 0;
  bool pending = false;
  if (mounted != mounted_.end() && mounted->second.token->active) {
    token = mounted->second.token;
    identity = mounted->second.identity;
    if (surfaceId.has_value() && token->surfaceId != *surfaceId) {
      return false;
    }
  } else if (surfaceId.has_value()) {
    // A node a submitted commit created is not mounted yet: its write is kept for it rather than
    // dropped, so the caller does not have to retry on every frame.
    const auto surface = submittedIdentities_.find(*surfaceId);
    const auto tokenIt = surfaceTokens_.find(*surfaceId);
    if (surface == submittedIdentities_.end() || tokenIt == surfaceTokens_.end() ||
        !tokenIt->second->active) {
      return false;
    }
    const auto submitted = surface->second.find(tag);
    if (submitted == surface->second.end()) {
      return false;
    }
    token = tokenIt->second;
    identity = submitted->second;
    pending = true;
  } else {
    return false;
  }
  auto owner = renderers_.find(token->surfaceId);
  if (owner == renderers_.end()) {
    return false;
  }
  ClassifiedAnimatedProps classified;
  bool isText = owner->second->isTextNode(tag);
  if (knownPaint) {
    if (!isText) {
      classified.paint = std::move(props);
    }
  } else {
    classified = classifyAnimatedProps(props);
    isText = isText || classified.text;
  }
  if (isText) {
    // Font and text keys drive measurement, and any key on a paragraph or raw
    // text node can, which the synchronous lane must not do: the whole payload
    // keeps the ordinary per-call path (design §3.2, "Text").
    stageNativeProps(tag, identity, token, std::move(props));
    return true;
  }
  if (pending) {
    // Layout keys reach the node through the frame; paint keys wait as an overlay that the first
    // batch to create the view replays (nothing may write a view that does not exist yet).
    if (!classified.paint.empty()) {
      const auto surface = token->surfaceId;
      auto& overlay = nativePropsOverlays_[surface][tag];
      if (overlay.identity != identity) {
        overlay.props.clear();
      }
      overlay.props.merge(classified.paint);
      overlay.surfaceId = surface;
      overlay.identity = identity;
      // Not zero: the animation lane erases zero-sequence overlays when a frame it carried is applied.
      overlay.sequence = ++nativePropsSequence_;
      classified.paint.clear();
    }
    if (classified.layout.empty()) {
      return true;
    }
  }
  // The platform's synchronous update has already put these values on the
  // view, or (`!viewApplied`) the lane writes them itself.
  // Views are written on the UI thread only: off it, a write the platform has not applied is kept
  // for the frame, which writes it on the UI thread (`write.view`).
  writeAnimatedProps(
      token->surfaceId,
      tag,
      identity,
      std::move(classified),
      /*applyPaintToView=*/!viewApplied && worker_->onUIThread(),
      /*viewAlreadyApplied=*/viewApplied);
  return true;
}

std::optional<LoomProps> LoomBinding::stageNativeProps(
    Tag tag,
    uint64_t identity,
    std::shared_ptr<SurfaceToken> token,
    LoomProps props) {
  std::unique_lock state(stateMutex_);
  auto owner = renderers_.find(token->surfaceId);
  if (owner == renderers_.end() || !token->active)
    return std::nullopt;
  // Shared, immutable: the overlay, the worker job and the caller hold the same list.
  const LoomProps payload = std::move(props);
  auto sequence = ++nativePropsSequence_;
  // Read the surface before the token is handed to the worker: the operation
  // takes it by value, so `token` is empty from here on while the completion
  // callback below still needs the id.
  const auto surfaceId = token->surfaceId;
  auto& overlay = nativePropsOverlays_[surfaceId][tag];
  if (overlay.identity != identity)
    overlay.props.clear();
  overlay.props.merge(payload);
  overlay.surfaceId = surfaceId;
  overlay.identity = identity;
  overlay.sequence = sequence;
  auto rendererOwner = owner->second;
  state.unlock();
  submitWorkerOperation(
      std::move(token),
      [rendererOwner, tag, identity, payload] {
        if (rendererOwner->identityOf(tag) == identity)
          rendererOwner->setNativeProps(tag, payload);
      },
      [this, surfaceId, tag, sequence] {
        std::lock_guard state(stateMutex_);
        auto surfaceIt = nativePropsOverlays_.find(surfaceId);
        if (surfaceIt == nativePropsOverlays_.end())
          return;
        auto it = surfaceIt->second.find(tag);
        if (it != surfaceIt->second.end() && it->second.sequence == sequence)
          surfaceIt->second.erase(it);
      });
  return payload;
}

// ---------------------------------------------------------------------------
// Animation fast lane.
//
// Every animated prop write lands here instead of becoming its own worker job:
// writes are coalesced per frame and per tag, paint keys reach the native view
// immediately, and one flush per frame either borrows the renderer while the
// worker is idle or joins the single animation job the surface may have queued.
// ---------------------------------------------------------------------------

namespace {
// The synchronous lane may borrow the renderer only while its measured cost
// stays inside the frame budget (design §5.7). 2 ms is the documented default
// for a 120 Hz display; a surface that exceeds it for three frames in a row
// hands its layout work to the coalesced async job instead, and returns to the
// synchronous lane only after a probe measures it calm again.
constexpr double kAnimationLaneBudgetMicros = 2000.0;
constexpr int kAnimationLaneOverBudgetFrames = 3;
constexpr int kAnimationLaneProbeFrames = 30;

// The patches are consumed: a tag with nothing merged yet (the common case, one
// write per node per frame) takes the patch whole instead of copying it key by
// key.
void mergePatchesInto(
    TagMap<LoomProps>& target,
    std::vector<std::pair<Tag, LoomProps>>& patches) {
  for (auto& entry : patches) {
    auto [it, inserted] = target.try_emplace(entry.first);
    if (inserted) {
      it->second = std::move(entry.second);
    } else {
      it->second.merge(entry.second);
    }
  }
}
} // namespace

bool LoomBinding::AnimationFrame::merge(
    std::vector<std::pair<Tag, LoomProps>>& paintPatches,
    std::vector<std::pair<Tag, LoomProps>>& layoutPatches,
    std::vector<std::pair<Tag, LoomProps>>& viewPatches) {
  std::lock_guard lock(mutex);
  if (claimed)
    return false;
  mergePatchesInto(paint, paintPatches);
  mergePatchesInto(layout, layoutPatches);
  mergePatchesInto(view, viewPatches);
  // The tags are recorded as they arrive, not when the frame is taken: the
  // applied callback that drops their paint overlays can run before the compute
  // does (a synchronous job applies first, then computes).
  for (const auto& entry : paintPatches)
    tags.push_back(entry.first);
  for (const auto& entry : layoutPatches)
    tags.push_back(entry.first);
  return true;
}

bool LoomBinding::AnimationFrame::take(
    std::vector<std::pair<Tag, LoomProps>>& paintPatches,
    std::vector<std::pair<Tag, LoomProps>>& layoutPatches,
    std::vector<std::pair<Tag, LoomProps>>& viewPatches) {
  std::lock_guard lock(mutex);
  if (claimed)
    return false;
  claimed = true;
  paintPatches.reserve(paint.size());
  for (auto& entry : paint) {
    paintPatches.emplace_back(entry.first, std::move(entry.second));
  }
  layoutPatches.reserve(layout.size());
  for (auto& entry : layout) {
    layoutPatches.emplace_back(entry.first, std::move(entry.second));
  }
  viewPatches.reserve(view.size());
  for (auto& entry : view) {
    viewPatches.emplace_back(entry.first, std::move(entry.second));
  }
  return true;
}

void LoomBinding::writeAnimatedProps(
    SurfaceId surfaceId,
    Tag tag,
    uint64_t identity,
    ClassifiedAnimatedProps classified,
    bool applyPaintToView,
    bool viewAlreadyApplied) {
  std::unique_lock state(stateMutex_);
  auto& write = animationFrameBuffer_[surfaceId][tag];
  if (write.identity != identity) {
    write.view.clear();
    // A different draft owns the tag now, so nothing collected for the previous
    // one may survive into this frame.
    write.paint.clear();
    write.layout.clear();
    write.text = false;
    write.identity = identity;
  }
  // Paint that no view has seen yet is written to it when the frame is
  // applied. A write the platform already applied (Native Animated) or that
  // this call applies right now is not repeated: re-sending it cost a second
  // dynamic -> NativeMap -> Java round trip per node per frame.
  if (!applyPaintToView && !viewAlreadyApplied) {
    write.view.merge(classified.paint);
  }
  write.layout.merge(classified.layout);
  write.text = write.text || classified.text;
  if (classified.paint.empty()) {
    // After the lock and the last use of `write`: a host may run the posted flush at once, and the
    // flush takes this buffer entry.
    state.unlock();
    scheduleAnimationFlush();
    return;
  }
  // Paint keys are the part a later batch could revert, so they stay as the
  // replayable overlay until the frame that carries them is folded. `sequence`
  // stays 0: no staged operation owns this entry, the lane erases it itself.
  auto& overlay = nativePropsOverlays_[surfaceId][tag];
  if (overlay.identity != identity) {
    overlay.props.clear();
  }
  // The common case (the previous frame's overlay was folded and erased) shares the frame's list.
  overlay.props.merge(classified.paint);
  overlay.surfaceId = surfaceId;
  overlay.identity = identity;
  overlay.sequence = 0;
  // The frame's copy is the last use of the classified keys unless they are
  // about to be written to the view below.
  if (write.paint.empty() && !applyPaintToView) {
    write.paint = std::move(classified.paint);
  } else {
    write.paint.merge(classified.paint);
  }
  // The view write is a Java call that re-enters `recordNativeProps`.
  state.unlock();
  if (applyPaintToView) {
    applyAnimatedPaintToView(tag, classified.paint);
  }
  scheduleAnimationFlush();
}

void LoomBinding::applyAnimatedPaintToView(
    Tag tag,
    const LoomProps& props) {
  if (props.empty()) {
    return;
  }
  const auto previousTag = replayingNativePropsTag_;
  const auto* previousProps = replayingNativeProps_;
  replayingNativePropsTag_ = tag;
  replayingNativeProps_ = &props;
  try {
    host_->updateViewProps(tag, props);
  } catch (...) {
    replayingNativePropsTag_ = previousTag;
    replayingNativeProps_ = previousProps;
    throw;
  }
  replayingNativePropsTag_ = previousTag;
  replayingNativeProps_ = previousProps;
}

void LoomBinding::erasePaintOverlays(
    SurfaceId surfaceId,
    const std::vector<Tag>& tags) {
  std::lock_guard state(stateMutex_);
  auto surfaceIt = nativePropsOverlays_.find(surfaceId);
  if (surfaceIt == nativePropsOverlays_.end()) {
    return;
  }
  for (const auto tag : tags) {
    auto it = surfaceIt->second.find(tag);
    // Only entries this lane owns (`sequence == 0`); a staged operation's entry
    // is erased by its own completion callback.
    if (it != surfaceIt->second.end() && it->second.sequence == 0) {
      surfaceIt->second.erase(it);
    }
  }
}

void LoomBinding::recordAnimationLaneCost(
    SurfaceId surfaceId,
    double micros) {
  std::lock_guard state(stateMutex_);
  auto& stats = animationLaneStats_[surfaceId];
  stats.emaMicros =
      stats.emaMicros <= 0 ? micros : stats.emaMicros * 0.8 + micros * 0.2;
  if (stats.asyncMode) {
    // Only a probe reports a cost while the surface is in the async lane; the
    // measurement is what decides whether it may come back.
    if (stats.emaMicros < kAnimationLaneBudgetMicros / 2) {
      stats.asyncMode = false;
      stats.overBudgetFrames = 0;
    }
    return;
  }
  if (stats.emaMicros > kAnimationLaneBudgetMicros) {
    if (++stats.overBudgetFrames >= kAnimationLaneOverBudgetFrames) {
      stats.asyncMode = true;
      stats.overBudgetFrames = 0;
    }
    return;
  }
  stats.overBudgetFrames = 0;
}

bool LoomBinding::animationLaneAllowsSync(SurfaceId surfaceId) {
  std::lock_guard state(stateMutex_);
  const auto iterator = animationLaneStats_.find(surfaceId);
  if (iterator == animationLaneStats_.end() || !iterator->second.asyncMode) {
    return true;
  }
  // One probe every `kAnimationLaneProbeFrames` frames measures whether the
  // surface has calmed down; without a measurement there is no way back.
  return ++iterator->second.asyncProbeCounter % kAnimationLaneProbeFrames == 0;
}

void LoomBinding::traceAnimationLane(
    SurfaceId surfaceId,
    bool synchronous,
    double micros,
    size_t nodes) {
#if LOOM_PROFILE
  if (!LoomWorkerProfile::enabled()) {
    return;
  }
  loomLog(
      LoomLogLevel::Profile,
      "LoomAnimLane",
      "sync=%d cost=%.0fus nodes=%lu surface=%d",
      synchronous ? 1 : 0,
      micros,
      static_cast<unsigned long>(nodes),
      static_cast<int>(surfaceId));
#else
  (void)surfaceId;
  (void)synchronous;
  (void)micros;
  (void)nodes;
#endif
}

void LoomBinding::flushAnimationFrames() {
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    if (auto* binding = lifetime->binding) {
      binding->flushOwnAnimationFrames();
    }
  }
}

namespace {
std::atomic<uint64_t> inputSentCount{0};
std::atomic<uint64_t> inputHandledCount{0};
// How long JavaScript takes to answer input: a moving average (a quarter of each new sample), so one
// slow answer does not stop the waits and a run of them does within two or three events.
std::atomic<int64_t> inputAnswerNanos{0};
} // namespace

uint64_t LoomBinding::noteInputSent() {
  return inputSentCount.fetch_add(1, std::memory_order_acq_rel) + 1;
}

void LoomBinding::noteInputHandled(uint64_t sequence, std::chrono::nanoseconds took) {
  const int64_t average = inputAnswerNanos.load(std::memory_order_relaxed);
  inputAnswerNanos.store(average + (took.count() - average) / 4, std::memory_order_relaxed);
  uint64_t seen = inputHandledCount.load(std::memory_order_acquire);
  while (seen < sequence &&
         !inputHandledCount.compare_exchange_weak(seen, sequence, std::memory_order_acq_rel)) {
  }
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    if (auto* binding = lifetime->binding) {
      binding->worker_->notifyWaiters();
    }
  }
}

void LoomBinding::inputSent(RuntimeScheduler* scheduler) {
  const auto sequence = noteInputSent();
  if (scheduler == nullptr) {
    noteInputHandled(sequence, std::chrono::nanoseconds(0));
    return;
  }
  // Same priority as the event beat's task and queued after it, so it runs once the handlers, their
  // microtasks and React's synchronous render and commit are done.
  const auto sentAt = std::chrono::steady_clock::now();
  scheduler->scheduleWork([sequence, sentAt](jsi::Runtime&) {
    noteInputHandled(sequence, std::chrono::steady_clock::now() - sentAt);
  });
}

int LoomBinding::waitForInputResponse(
    std::chrono::steady_clock::time_point frameTime,
    std::chrono::nanoseconds framePeriod) {
  const auto budget = framePeriod / 2;
  return waitForInputResponseUntil(frameTime + budget, budget);
}

int LoomBinding::waitForInputResponseUntil(
    std::chrono::steady_clock::time_point deadline,
    std::chrono::nanoseconds budget) {
  const uint64_t target = inputSentCount.load(std::memory_order_acquire);
  if (inputHandledCount.load(std::memory_order_acquire) >= target) {
    return 0;
  }
  if (std::chrono::nanoseconds(inputAnswerNanos.load(std::memory_order_relaxed)) > budget) {
    return 3;
  }
  bool handled = true;
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    if (auto* binding = lifetime->binding) {
      handled = binding->worker_->synchronizeUntil(deadline, [target] {
        return inputHandledCount.load(std::memory_order_acquire) >= target;
      }) && handled;
    }
  }
  return handled ? 1 : 2;
}

void LoomBinding::applyResultsUntil(std::chrono::steady_clock::time_point deadline) {
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    if (auto* binding = lifetime->binding) {
      binding->worker_->synchronizeUntil(deadline, [] { return true; });
    }
  }
}

void LoomBinding::flushOwnAnimationFrames() {
  // A flush is happening: the next write posts a new one if nothing flushes it first.
  animationFlushPosted_.store(false, std::memory_order_relaxed);
  std::vector<SurfaceId> surfaceIds;
  {
    std::lock_guard state(stateMutex_);
    surfaceIds.reserve(animationFrameBuffer_.size());
    for (const auto& entry : animationFrameBuffer_) {
      surfaceIds.push_back(entry.first);
    }
  }
  for (const auto surfaceId : surfaceIds) {
    flushAnimationFrame(surfaceId);
  }
}

void LoomBinding::scheduleAnimationFlush() {
  if (animationFlushPosted_.exchange(true, std::memory_order_relaxed)) {
    return; // One flush is already on its way.
  }
  auto executor = platformUIExecutor();
  if (!executor) {
    animationFlushPosted_.store(false, std::memory_order_relaxed);
    return;
  }
  executor([weakLifetime = std::weak_ptr<Lifetime>(lifetime_)] {
    if (auto lifetime = weakLifetime.lock()) {
      std::shared_lock gate(lifetime->gate);
      if (auto* binding = lifetime->binding) {
        binding->flushOwnAnimationFrames();
      }
    }
  });
}

void LoomBinding::flushAnimationFrame(SurfaceId surfaceId) {
  std::unique_lock state(stateMutex_);
  auto bufferIt = animationFrameBuffer_.find(surfaceId);
  if (bufferIt == animationFrameBuffer_.end() || bufferIt->second.empty()) {
    return;
  }
  // Take the writes before applying anything: folding paint props re-enters this
  // map through the synchronous-update delegate, and those nested writes belong
  // to the next frame, not this one.
  auto writes = std::move(bufferIt->second);
  animationFrameBuffer_.erase(bufferIt);
  std::vector<std::pair<Tag, LoomProps>> paintPatches;
  std::vector<std::pair<Tag, LoomProps>> layoutPatches;
  std::vector<std::pair<Tag, LoomProps>> viewPatches;
  bool needsAsync = false;
  for (auto& entry : writes) {
    auto& write = entry.second;
    const auto mounted = mounted_.find(entry.first);
    bool current = mounted != mounted_.end() &&
        mounted->second.identity == write.identity;
    if (!current) {
      // A node a submitted commit created and the UI has not mounted yet.
      if (const auto surface = submittedIdentities_.find(surfaceId);
          surface != submittedIdentities_.end()) {
        const auto submitted = surface->second.find(entry.first);
        current = submitted != surface->second.end() &&
            submitted->second == write.identity;
      }
    }
    if (!current) {
      continue; // The node is gone or the tag was reused: this write is stale.
    }
    needsAsync = needsAsync || write.text;
    if (!write.paint.empty()) {
      paintPatches.emplace_back(entry.first, std::move(write.paint));
    }
    if (!write.layout.empty()) {
      layoutPatches.emplace_back(entry.first, std::move(write.layout));
    }
    if (!write.view.empty()) {
      viewPatches.emplace_back(entry.first, std::move(write.view));
    }
  }
  state.unlock();
  if (paintPatches.empty() && layoutPatches.empty()) {
    return;
  }
  deferAnimationFrame(
      surfaceId, paintPatches, layoutPatches, viewPatches, needsAsync);
}

void LoomBinding::deferAnimationFrame(
    SurfaceId surfaceId,
    std::vector<std::pair<Tag, LoomProps>>& paintPatches,
    std::vector<std::pair<Tag, LoomProps>>& layoutPatches,
    std::vector<std::pair<Tag, LoomProps>>& viewPatches,
    bool needsAsync) {
  std::unique_lock state(stateMutex_);
  if (auto pending = pendingAnimationFrames_.find(surfaceId);
      pending != pendingAnimationFrames_.end()) {
    // The queued job has not started, so the newer frame replaces its payload
    // instead of appending a second job (design §5.4).
    if (pending->second->merge(paintPatches, layoutPatches, viewPatches)) {
      return;
    }
  }
  auto rendererIt = renderers_.find(surfaceId);
  if (rendererIt == renderers_.end()) {
    return;
  }
  auto rendererOwner = rendererIt->second;
  auto tokenIt = surfaceTokens_.find(surfaceId);
  if (tokenIt == surfaceTokens_.end() || !tokenIt->second->active) {
    return;
  }
  auto token = tokenIt->second;
  // Only a frame that has to run Yoga (or text measurement) is subject to the
  // adaptive budget: a paint-only frame is a merge plus an immediate view write
  // either way, so it always takes the synchronous path when the worker is idle
  // (design §5.2 and §5.7).
  const bool hasLayoutOrText = !layoutPatches.empty() || needsAsync;
  const auto inPlatformAnimation = LoomPlatformTraits::current().inPlatformAnimation;
  const bool joinsPlatformAnimation =
      hasLayoutOrText && inPlatformAnimation != nullptr && worker_->onUIThread() && inPlatformAnimation();
  const bool synchronous =
      !hasLayoutOrText || joinsPlatformAnimation || animationLaneAllowsSync(surfaceId);
  auto frame = std::make_shared<AnimationFrame>();
  frame->merge(paintPatches, layoutPatches, viewPatches);
  // With JS off the UI thread `writeAnimatedProps` cannot write paint keys to
  // the views as they arrive, so the frame writes them when it is taken (at
  // compute time, so a frame merged into a pending job writes its latest
  // values). A synchronous job computes on the UI thread and writes there; an
  // async one computes on the worker and leaves the write to `applied`, which
  // for async jobs runs on the UI thread after compute. (For synchronous jobs
  // `applied` runs before compute, so it cannot do the write itself.)
  auto paintForView = LoomWorker::javaScriptOnUIThread()
      ? nullptr
      : std::make_shared<std::vector<std::pair<Tag, LoomProps>>>();
  auto job = std::make_unique<LoomWorker::Job>();
  job->synchronous = synchronous;
  // A view command applied by the worker (a JS `blur`) can open the platform animation: the frame
  // then mounts before that apply returns, still inside the animation.
  job->insideApply = joinsPlatformAnimation;
  // A paint-only frame reaches the views without a mount batch, so it reports the applied frame to
  // library listeners itself (`onFrameApplied`); a frame with layout does through its batch. Set by
  // compute, read by `applied` (after compute for async jobs).
  auto paintOnlyFrame = std::make_shared<bool>(false);
  job->compute = [this, surfaceId, rendererOwner, frame, paintForView, paintOnlyFrame] {
    std::vector<std::pair<Tag, LoomProps>> framePaint;
    std::vector<std::pair<Tag, LoomProps>> frameLayout;
    std::vector<std::pair<Tag, LoomProps>> frameView;
    if (!frame->take(framePaint, frameLayout, frameView)) {
      return;
    }
    *paintOnlyFrame = frameLayout.empty();
    if (paintForView) {
      if (worker_->onUIThread()) {
        for (const auto& [tag, paint] : frameView) {
          applyAnimatedPaintToView(tag, paint);
        }
      } else {
        *paintForView = std::move(frameView);
      }
    }
    rendererOwner->applyAnimationFrame(framePaint, frameLayout);
    if (*paintOnlyFrame && worker_->onUIThread()) {
      // Computed on the UI thread (a synchronous job): the views were written just above.
      loom::internal::notifyFrameApplied(*apiInstance_, surfaceId);
    }
  };
  job->applied = [this, surfaceId, frame, paintForView, paintOnlyFrame,
                  synchronous] {
    if (paintForView) {
      for (const auto& [tag, paint] : *paintForView) {
        applyAnimatedPaintToView(tag, paint);
      }
    }
    if (!synchronous && *paintOnlyFrame) {
      // Computed on the worker; the views were written just above, on the UI thread.
      loom::internal::notifyFrameApplied(*apiInstance_, surfaceId);
    }
    std::vector<Tag> tags;
    {
      std::lock_guard lock(frame->mutex);
      tags = frame->tags;
    }
    erasePaintOverlays(surfaceId, tags);
    std::lock_guard state(stateMutex_);
    if (auto pending = pendingAnimationFrames_.find(surfaceId);
        pending != pendingAnimationFrames_.end() && pending->second == frame) {
      pendingAnimationFrames_.erase(pending);
    }
  };
  pendingAnimationFrames_[surfaceId] = frame;
  // A synchronous job may apply right here and call back into this binding.
  state.unlock();
  if (!synchronous) {
    submitWorkerJob(token, std::move(job));
    return;
  }
  const auto start = LoomWorkerProfile::Clock::now();
  bool ranSynchronously = false;
  submitWorkerJob(token, std::move(job), &ranSynchronously);
  if (!ranSynchronously) {
    // The worker was busy, so this frame is the pending job now: its cost is
    // measured by whoever ends up running it, not here.
    if (joinsPlatformAnimation) {
      worker_->synchronize();
    }
    return;
  }
  const auto micros = LoomWorkerProfile::ms(
                         start, LoomWorkerProfile::Clock::now()) *
      1000.0;
  recordAnimationLaneCost(surfaceId, micros);
  traceAnimationLane(
      surfaceId, true, micros, paintPatches.size() + layoutPatches.size());
}

void LoomBinding::setWorkerNativeProps(
    const NodeRef& ref,
    LoomProps props) {
  if (!ref.draft || !ref.surfaceToken->active)
    return;
  // View writes are Java calls that only the UI thread may make. Off the UI
  // thread the props still reach the view: the animation frame is flushed and
  // applied there, and a staged text/layout write replays on the UI thread.
  const bool onUIThread = worker_->onUIThread();
  std::unique_lock state(stateMutex_);
  const auto mounted = mounted_.find(ref.tag);
  const bool isMounted = mounted != mounted_.end() &&
      mounted->second.identity == ref.draft->identity;
  bool isSubmitted = false;
  if (auto surfaceIdentities = submittedIdentities_.find(ref.surfaceId);
      surfaceIdentities != submittedIdentities_.end()) {
    const auto submitted = surfaceIdentities->second.find(ref.tag);
    isSubmitted = submitted != surfaceIdentities->second.end() &&
        submitted->second == ref.draft->identity;
  }
  if (!isMounted && !isSubmitted)
    return;
  if (isMounted) {
    const auto rendererIt = renderers_.find(ref.surfaceId);
    auto classified = classifyAnimatedProps(props);
    if (!classified.text &&
        (rendererIt == renderers_.end() ||
         !rendererIt->second->isTextNode(ref.tag))) {
      // Animation fast lane (design §5.1): the write joins the frame being
      // collected and its paint keys are on the view before this call returns.
      state.unlock();
      writeAnimatedProps(
          ref.surfaceId,
          ref.tag,
          ref.draft->identity,
          std::move(classified),
          /*applyPaintToView=*/onUIThread);
      return;
    }
  }
  state.unlock();
  auto payload = stageNativeProps(
      ref.tag, ref.draft->identity, ref.surfaceToken, std::move(props));
  if (!payload || !isMounted || !onUIThread)
    return; // First mount replays the overlay before any layout events.
  const auto previousTag = replayingNativePropsTag_;
  const auto* previousProps = replayingNativeProps_;
  replayingNativePropsTag_ = ref.tag;
  replayingNativeProps_ = &*payload;
  try {
    host_->updateViewProps(
        ref.tag, *payload);
  } catch (...) {
    replayingNativePropsTag_ = previousTag;
    replayingNativeProps_ = previousProps;
    throw;
  }
  replayingNativePropsTag_ = previousTag;
  replayingNativeProps_ = previousProps;
}

} // namespace facebook::react
#endif // LOOM_RENDERER
