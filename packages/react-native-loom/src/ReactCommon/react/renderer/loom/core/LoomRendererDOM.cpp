/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "../binding/LoomBinding.h"
#include "LoomRendererInternals.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <thread>

#include <jsi/JSIDynamic.h>
#include <react/renderer/core/EventTarget.h>
#include <react/renderer/loom/binding/LoomEventManager.h>

#if LOOM_RENDERER
namespace facebook::react {
namespace {

using loom::propsFromValue;
using loom::requireArguments;

using loom::findProp;
using loom::numberProp;
using loom::propsFromValue;
using loom::requireArguments;
using loom::stringProp;

/** NativeDOM's direct-path argument check, kept local to this façade. */


} // namespace

jsi::Value LoomBinding::getDirectDOM(
    jsi::Runtime& rt,
    const std::string& method,
    const jsi::Value* arguments,
    size_t count) {
  // The readers below (getBoundingClientRect, measureLayout, getChildNodes and
  // the rest) hand their result straight back to JavaScript, so they must
  // observe a renderer that includes every submitted commit. `synchronize()`
  // computes *and applies* that work, which is why it stays for them.
  //
  // These three only need ordering against mounts, and the pointer-capture
  // writes do not read the tree at all, so they run as ordered UI effects
  // rather than draining the worker queue on the calling thread. `linkRootNode`
  // only stores the document's instance handle and returns the root reference, so
  // it must not wait either: with a snapshot it would block JavaScript for the
  // whole replay mount.
  const bool measureMethod =
      method == "measure" || method == "measureInWindow" || method == "measureLayout";
  // With `asyncMeasure` the measurement runs after the pending commits apply and its callback is
  // delivered later, so JavaScript never waits for the worker or the UI thread.
  const bool asyncMeasure = measureMethod && runtimeExecutor_ &&
      LoomSettings::enabled(LoomSettingId::AsyncMeasure);
  // With `computeAhead` and JavaScript on its own thread, `measure` stays synchronous but waits
  // only for the layout of every commit submitted so far, not for them to be mounted: the layout is
  // the renderer's own state, and nothing it reports needs a native view.
  const bool fastMeasure = measureMethod && !asyncMeasure && worker_->computesAhead() &&
      !worker_->onUIThread();
  // The layout readers answer from the renderer's computed layout alone, like `measure`: with
  // `computeAhead` and JavaScript on its own thread they wait for the layout of every submitted commit
  // but not for it to be mounted. Waiting for the mount (`synchronize`) made a screen whose first
  // commit creates a heavy native view (a map) stall JavaScript for as long as the UI thread took to
  // create it, because a library read a bounding rect in a layout effect.
  const bool layoutReader = method == "getBoundingClientRect" || method == "getInnerSize" ||
      method == "getBorderWidth" || method == "getOffset";
  // The tree readers (parent, children, connectivity, document order and ids) read
  // only the renderer's own tree, which every computed commit has already updated: the same wait as
  // the layout readers. Event dispatch reads them on every touch (the responder's `isConnected`, a
  // library's `contains`), and waiting for the mount there held a touch for as long as the UI thread
  // took to apply the previous commit.
  const bool treeReader = method == "getParentNode" || method == "getChildNodes" ||
      method == "isConnected" || method == "compareDocumentPosition" ||
      method == "getElementById";
  const bool fastRead =
      (layoutReader || treeReader) && worker_->computesAhead() && !worker_->onUIThread();
  const bool timeMeasure = LoomWorkerProfile::enabled() && measureMethod;
  const auto measureStart = timeMeasure ? LoomWorkerProfile::Clock::now() : LoomWorkerProfile::Clock::time_point{};
  LoomComputeGateLock computedReadGate;
  bool computedOnly = false;
  if ((fastMeasure || fastRead) && worker_->awaitComputed()) {
    computedReadGate = worker_->readLock();
    computedOnly = true;
  }
  if (!asyncMeasure && !computedOnly && method != "setNativeProps" && method != "linkRootNode" &&
      method != "setPointerCapture" && method != "releasePointerCapture") {
    worker_->synchronize();
  }
  const auto measureSynced = timeMeasure ? LoomWorkerProfile::Clock::now() : LoomWorkerProfile::Clock::time_point{};
  auto documentSurface = [&]() -> SurfaceId {
    if (!arguments[0].isNumber()) {
      return 0;
    }
    return static_cast<SurfaceId>(arguments[0].asNumber());
  };
  auto refAt = [&](size_t index) {
    if (index >= count) {
      return std::shared_ptr<NodeRef>{};
    }
    auto ref = nodeRef(rt, arguments[index]);
    return ref != nullptr && isLiveNodeRef(*ref)
        ? ref
        : std::shared_ptr<NodeRef>{};
  };
  auto tagFor = [&](const std::shared_ptr<NodeRef>& ref) -> Tag {
    if (ref == nullptr) {
      return 0;
    }
    if (ref->tag != 0) {
      return ref->tag;
    }
    const auto renderer = findRenderer(ref->surfaceId);
    return renderer == nullptr ? 0 : renderer->rootTag();
  };
  auto requireNativeMetrics = [&](LoomRenderer* renderer, Tag tag) {
    if (renderer != nullptr &&
        renderer->componentRoles(tag).isRawText()) {
      throw jsi::JSError(
          rt,
          "NativeDOM measurement is unsupported for viewless raw text nodes");
    }
  };

  if (asyncMeasure) {
    requireArguments(rt, method, method == "measureLayout" ? 4 : 2, count);
    struct Callbacks {
      std::optional<jsi::Function> primary;
      std::optional<jsi::Function> fail;
    };
    struct Result {
      bool ok{false};
      double values[6]{0, 0, 0, 0, 0, 0};
    };
    auto callbacks = std::make_shared<Callbacks>();
    if (method == "measureLayout") {
      callbacks->fail = arguments[2].asObject(rt).asFunction(rt);
      callbacks->primary = arguments[3].asObject(rt).asFunction(rt);
    } else {
      callbacks->primary = arguments[1].asObject(rt).asFunction(rt);
    }
    // Runs on the JavaScript thread, with the runtime, once the values are known.
    auto deliver = [method](jsi::Runtime& runtime, Callbacks& cb, const Result& r) {
      if (method == "measureLayout") {
        if (!r.ok) {
          cb.fail->call(runtime);
        } else {
          cb.primary->call(runtime, {r.values[0], r.values[1], r.values[2], r.values[3]});
        }
      } else if (method == "measureInWindow") {
        cb.primary->call(runtime, {r.values[0], r.values[1], r.values[2], r.values[3]});
      } else {
        cb.primary->call(
            runtime,
            {r.values[0], r.values[1], r.values[2], r.values[3], r.values[4], r.values[5]});
      }
    };
    auto ref = refAt(0);
    auto relativeRef = method == "measureLayout" ? refAt(1) : nullptr;
    if (ref == nullptr || rendererOwning(ref->tag) == nullptr) {
      Result nothing;
      deliver(rt, *callbacks, nothing);
      return jsi::Value::undefined();
    }
    const bool relativeTargetIsSameSurfaceDocument =
        method == "measureLayout" && arguments[1].isNumber() &&
        static_cast<SurfaceId>(arguments[1].asNumber()) == ref->surfaceId;
    const bool hasValidRelativeTarget = method != "measureLayout" ||
        relativeTargetIsSameSurfaceDocument ||
        (relativeRef != nullptr && relativeRef->surfaceId == ref->surfaceId);
    const Tag relativeTag = relativeRef == nullptr ? 0 : tagFor(relativeRef);
    const Tag tag = ref->tag;
    auto executor = runtimeExecutor_;
    // The callbacks are always answered, as Fabric answers them: a job dropped without running (its surface stopped
    // while it waited) answers with nothing, from the destructor. The callbacks are released on the JavaScript thread,
    // with the runtime, whichever way they end.
    struct Answer {
      std::shared_ptr<Callbacks> callbacks;
      RuntimeExecutor executor;
      std::function<void(jsi::Runtime&, Callbacks&, const Result&)> deliver;
      void send(const Result& result) {
        if (callbacks == nullptr) {
          return;
        }
        executor([callbacks = std::move(callbacks), result, deliver = deliver](jsi::Runtime& runtime) {
          deliver(runtime, *callbacks, result);
        });
        callbacks = nullptr;
      }
      ~Answer() {
        send(Result{});
      }
    };
    auto answer = std::make_shared<Answer>(Answer{std::move(callbacks), executor, deliver});
#if LOOM_PROFILE_WORKER
    // Profiling builds: a measure still unanswered after two seconds logs where the worker's queue stands.
    std::thread([weakLifetime = std::weak_ptr<Lifetime>(lifetime_), weakAnswer = std::weak_ptr<Answer>(answer),
                 surface = ref->surfaceId, tag, method] {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      const auto pending = weakAnswer.lock();
      const auto lifetime = weakLifetime.lock();
      if (pending == nullptr || lifetime == nullptr) {
        return;
      }
      std::shared_lock lock(lifetime->gate);
      if (auto* binding = lifetime->binding; binding != nullptr && pending->callbacks != nullptr) {
        loomLog(
            LoomLogLevel::Warn,
            "LoomMeasure",
            "%s on tag %d (surface %d) pending for 2 s: tokenActive=%d %s",
            method.c_str(),
            tag,
            surface,
            binding->tokenFor(surface)->active.load() ? 1 : 0,
            binding->worker_->diagnose().c_str());
      }
    }).detach();
#endif
    // After every commit submitted so far has applied: the renderer then holds their layout and
    // the views exist, which is what `measure` reports. The UI thread reads live view state
    // directly, so no thread waits on another.
    submitOrderedUIEffect(
        ref->surfaceId,
        [this, tag, relativeTag, hasValidRelativeTarget, method, answer]() mutable {
          Result result;
          if (auto owner = rendererOwning(tag);
              owner != nullptr && !owner->componentRoles(tag).isRawText()) {
            LoomRenderer::LiveReadScope liveReads(*owner, tag, method != "measureLayout");
            LoomRenderer::Metrics metrics;
            // `measureLayout` is Fabric's DOM measureLayout: layout offsets only, without
            // transforms or the scroll offsets of the ScrollViews in between (Fabric applies a
            // ScrollView's content offset only together with transforms).
            const bool layoutOnly = method == "measureLayout";
            const bool measured = hasValidRelativeTarget &&
                owner->metricsRelativeTo(tag, relativeTag, metrics, !layoutOnly, !layoutOnly);
            if (method == "measureLayout") {
              result.ok = measured;
              result.values[0] = metrics.x;
              result.values[1] = metrics.y;
              result.values[2] = metrics.width;
              result.values[3] = metrics.height;
            } else {
              LoomRenderer::Metrics pageMetrics;
              const bool hasPage = windowMetrics(tag, pageMetrics, true, method == "measureInWindow");
              if (method == "measureInWindow") {
                result.values[0] = hasPage ? pageMetrics.x : 0;
                result.values[1] = hasPage ? pageMetrics.y : 0;
                result.values[2] = hasPage ? pageMetrics.width : 0;
                result.values[3] = hasPage ? pageMetrics.height : 0;
              } else {
                LoomRenderer::Metrics localMetrics;
                const bool hasLocal = parentMetrics(tag, localMetrics);
                result.values[0] = hasLocal ? localMetrics.x : 0;
                result.values[1] = hasLocal ? localMetrics.y : 0;
                result.values[2] = measured ? metrics.width : 0;
                result.values[3] = measured ? metrics.height : 0;
                result.values[4] = hasPage ? pageMetrics.x : 0;
                result.values[5] = hasPage ? pageMetrics.y : 0;
              }
            }
          }
          answer->send(result);
        });
    return jsi::Value::undefined();
  }

  if (method == "getChildNodes") {
    requireArguments(rt, method, 1, count);
    SurfaceId surface = 0;
    Tag tag = 0;
    const auto documentRef =
        !arguments[0].isNumber() ? refAt(0) : nullptr;
    if (documentRef != nullptr && documentRef->tag == 0) {
      surface = documentRef->surfaceId;
      auto documentHandle = documentInstanceHandles_.find(surface);
      if (documentHandle == documentInstanceHandles_.end()) {
        return jsi::Array(rt, 0);
      }
      jsi::Array result(rt, 1);
      result.setValueAtIndex(
          rt,
          0,
          documentHandle->second->getInstanceHandle(rt));
      return result;
    }
    if (arguments[0].isNumber()) {
      surface = documentSurface();
      auto documentHandle = documentInstanceHandles_.find(surface);
      if (documentHandle != documentInstanceHandles_.end()) {
        jsi::Array result(rt, 1);
        result.setValueAtIndex(
            rt, 0, documentHandle->second->getInstanceHandle(rt));
        return result;
      }
      return jsi::Array(rt, 0);
    } else if (auto ref = refAt(0)) {
      surface = ref->surfaceId;
      tag = tagFor(ref);
    }
    auto owner = findRenderer(surface);
    if (owner == nullptr || tag == 0) {
      return jsi::Array(rt, 0);
    }
    auto children = owner->childrenOf(tag);
    jsi::Array result(rt, children.size());
    for (size_t i = 0; i < children.size(); ++i) {
      auto handle = owner->instanceHandle(children[i]);
      if (handle == nullptr) {
        result.setValueAtIndex(rt, i, jsi::Value::undefined());
        continue;
      }
      EventTarget target(handle, surface);
      target.setEnabled(true);
      target.retain(rt);
      result.setValueAtIndex(rt, i, target.getInstanceHandle(rt));
      target.release(rt);
    }
    return result;
  }

  if (method == "getElementById") {
    requireArguments(rt, method, 2, count);
    const auto surface = documentSurface();
    auto owner = findRenderer(surface);
    if (owner == nullptr || !arguments[1].isString()) {
      return jsi::Value::undefined();
    }
    const auto tag = owner->findByNativeId(arguments[1].asString(rt).utf8(rt));
    auto handle = owner->instanceHandle(tag);
    if (handle == nullptr) {
      return jsi::Value::undefined();
    }
    EventTarget target(handle, surface);
    target.setEnabled(true);
    target.retain(rt);
    auto result = target.getInstanceHandle(rt);
    target.release(rt);
    return result;
  }

  if (method == "getParentNode") {
    requireArguments(rt, method, 1, count);
    if (arguments[0].isNumber()) {
      return jsi::Value::undefined();
    }
    auto ref = refAt(0);
    auto tag = tagFor(ref);
    auto owner = ref == nullptr ? nullptr : rendererOwning(tag);
    if (ref == nullptr || owner == nullptr) {
      return jsi::Value::undefined();
    }
    const auto parent = owner->parentOf(tag);
    if (parent == 0 || parent == owner->rootTag()) {
      return jsi::Value{rt, static_cast<double>(ref->surfaceId)};
    }
    auto handle = owner->instanceHandle(parent);
    if (handle == nullptr) {
      return jsi::Value::undefined();
    }
    EventTarget target(handle, ref->surfaceId);
    target.setEnabled(true);
    target.retain(rt);
    auto result = target.getInstanceHandle(rt);
    target.release(rt);
    return result;
  }

  if (method == "isConnected") {
    requireArguments(rt, method, 1, count);
    if (arguments[0].isNumber()) {
      const auto surface = static_cast<SurfaceId>(arguments[0].asNumber());
      return jsi::Value{documentInstanceHandles_.count(surface) != 0};
    }
    auto ref = refAt(0);
    auto tag = tagFor(ref);
    auto owner = ref == nullptr ? nullptr : rendererOwning(tag);
    return jsi::Value{owner != nullptr && owner->isConnected(tag)};
  }

  if (method == "compareDocumentPosition") {
    requireArguments(rt, method, 2, count);
    auto first = refAt(0);
    auto second = refAt(1);
    if (arguments[0].isNumber() || arguments[1].isNumber()) {
      if (arguments[0].isNumber() && arguments[1].isNumber()) {
        return jsi::Value{rt, 1.0};
      }
      const auto surface = arguments[0].isNumber()
          ? static_cast<SurfaceId>(arguments[0].asNumber())
          : static_cast<SurfaceId>(arguments[1].asNumber());
      const auto node = arguments[0].isNumber() ? second : first;
      if (node == nullptr || node->surfaceId != surface) {
        return jsi::Value{rt, 1.0};
      }
      return jsi::Value{rt, arguments[0].isNumber() ? 20.0 : 10.0};
    }
    auto firstTag = tagFor(first);
    auto secondTag = tagFor(second);
    auto owner = first == nullptr ? nullptr : rendererOwning(firstTag);
    if (owner == nullptr || second == nullptr || first->surfaceId != second->surfaceId) {
      return jsi::Value{rt, 1.0};
    }
    return jsi::Value{rt, static_cast<double>(owner->compareDocumentPosition(firstTag, secondTag))};
  }

  if (method == "getBoundingClientRect" || method == "getInnerSize" ||
      method == "getScrollSize" || method == "getScrollPosition" ||
      method == "getBorderWidth" || method == "getOffset" ||
      method == "getTagName" || method == "getTextContent" ||
      method == "measureInstance") {
    requireArguments(rt, method, 1, count);
    auto ref = refAt(0);
    auto tag = tagFor(ref);
    auto owner = ref == nullptr ? nullptr : rendererOwning(tag);
    if (owner == nullptr) {
      return jsi::Value::undefined();
    }
    if (method != "getTagName" && method != "getTextContent") {
      requireNativeMetrics(owner.get(), tag);
    }
    // Read while holding only the computed-layout gate: a live read (a scroll offset, a position) is
    // one UI thread round trip made through a scope, which releases the gate while it waits (the UI
    // thread may be waiting for that gate to apply a job), exactly as `measure` does. Without the
    // scope each scroll ancestor would be its own round trip made with the gate held.
    const std::function<bool(Tag)> layoutIsMounted = [this](Tag candidate) {
      std::lock_guard state(stateMutex_);
      const auto found = mounted_.find(candidate);
      return found != mounted_.end() && found->second.token->active;
    };
    std::optional<LoomRenderer::LiveReadScope> layoutLiveReads;
    if (computedOnly) {
      layoutLiveReads.emplace(
          *owner,
          tag,
          true,
          &layoutIsMounted,
          &computedReadGate,
          !LoomPlatformTraits::current().measureReadsLivePosition || !owner->hasNativelyPositionedAncestor(tag));
    }
    LoomRenderer::Metrics metrics;
    const bool includeTransform =
        method == "getBoundingClientRect" && count > 1 && arguments[1].isBool()
        ? arguments[1].getBool()
        : method == "getBoundingClientRect";
    const bool hasMetrics = method == "getBoundingClientRect"
        ? windowMetrics(tag, metrics, includeTransform)
        : owner->metricsRelativeTo(tag, 0, metrics, false);
    if (method == "getBoundingClientRect") {
      jsi::Array result(rt, 4);
      result.setValueAtIndex(rt, 0, hasMetrics ? metrics.x : 0);
      result.setValueAtIndex(rt, 1, hasMetrics ? metrics.y : 0);
      result.setValueAtIndex(rt, 2, hasMetrics ? metrics.width : 0);
      result.setValueAtIndex(rt, 3, hasMetrics ? metrics.height : 0);
      return result;
    }
    if (method == "getInnerSize") {
      const auto border = owner->borderWidths(tag);
      const auto width = hasMetrics
          ? std::max(0.0f, metrics.width - static_cast<float>(border[0] + border[2]))
          : 0.0f;
      const auto height = hasMetrics
          ? std::max(0.0f, metrics.height - static_cast<float>(border[1] + border[3]))
          : 0.0f;
      return jsi::Array::createWithElements(rt, width, height);
    }
    if (method == "getScrollSize") {
      const auto content = owner->scrollContentSize(tag);
      return jsi::Array::createWithElements(
          rt, std::round(content.first), std::round(content.second));
    }
    if (method == "getScrollPosition") {
      const auto offset = owner->scrollOffset(tag);
      return jsi::Array::createWithElements(rt, offset.first, offset.second);
    }
    if (method == "getBorderWidth") {
      const auto border = owner->borderWidths(tag);
      return jsi::Array::createWithElements(
          rt, border[1], border[2], border[3], border[0]);
    }
    if (method == "getTagName") {
      const auto name = LoomPlatformTraits::current().components.tagName(
          owner->componentName(tag));
      return jsi::String::createFromUtf8(rt, "RN:" + name);
    }
    if (method == "getTextContent") {
      return jsi::String::createFromUtf8(rt, owner->textContent(tag));
    }
    if (method == "getOffset") {
      auto parent = owner->parentOf(tag);
      while (parent != 0 && parent != owner->rootTag() &&
             !owner->isPositioned(parent)) {
        parent = owner->parentOf(parent);
      }
      LoomRenderer::Metrics offsetMetrics;
      const bool hasOffsetMetrics = owner->metricsRelativeTo(
          tag,
          parent == owner->rootTag() ? 0 : parent,
          offsetMetrics);
      auto result = jsi::Array(rt, 3);
      if (parent == 0) {
        result.setValueAtIndex(rt, 0, jsi::Value::null());
      } else {
        auto handle = owner->instanceHandle(parent);
        if (handle == nullptr) {
          result.setValueAtIndex(rt, 0, jsi::Value::null());
        } else {
          EventTarget target(handle, ref->surfaceId);
          target.setEnabled(true);
          target.retain(rt);
          result.setValueAtIndex(rt, 0, target.getInstanceHandle(rt));
          target.release(rt);
        }
      }
      result.setValueAtIndex(rt, 1, hasOffsetMetrics ? offsetMetrics.y : 0);
      result.setValueAtIndex(rt, 2, hasOffsetMetrics ? offsetMetrics.x : 0);
      return result;
    }
    auto result = jsi::Object(rt);
    result.setProperty(rt, "x", hasMetrics ? metrics.x : 0);
    result.setProperty(rt, "y", hasMetrics ? metrics.y : 0);
    result.setProperty(rt, "width", hasMetrics ? metrics.width : 0);
    result.setProperty(rt, "height", hasMetrics ? metrics.height : 0);
    return result;
  }

  if (method == "linkRootNode") {
    requireArguments(rt, method, 2, count);
    const auto surface = static_cast<SurfaceId>(arguments[0].asNumber());
    if (!arguments[1].isObject()) {
      return jsi::Value::undefined();
    }
    pendingDocumentInstanceHandles_[surface] =
        std::make_shared<InstanceHandle>(rt, arguments[1], surface);
    documentInstanceHandles_[surface] = pendingDocumentInstanceHandles_[surface];
    return jsi::Object::createFromHostObject(
        rt, makeNodeRef(surface, 0));
  }

  if (method == "measure" || method == "measureInWindow" || method == "measureLayout") {
    requireArguments(rt, method, method == "measureLayout" ? 4 : 2, count);
    auto ref = refAt(0);
    auto owner = ref == nullptr ? nullptr : rendererOwning(ref->tag);
    auto relativeRef = method == "measureLayout" ? refAt(1) : nullptr;
    const bool relativeTargetIsSameSurfaceDocument =
        method == "measureLayout" && arguments[1].isNumber() && ref != nullptr &&
        static_cast<SurfaceId>(arguments[1].asNumber()) == ref->surfaceId;
    const bool hasValidRelativeTarget = method != "measureLayout" ||
        relativeTargetIsSameSurfaceDocument ||
        (relativeRef != nullptr && ref != nullptr &&
         relativeRef->surfaceId == ref->surfaceId);
    if (ref != nullptr && owner != nullptr) {
      requireNativeMetrics(owner.get(), ref->tag);
    }
    // Pressability measures on every press-in. The metrics below all read the
    // same live view state; read it from the UI thread once, not once each.
    // A view that is not mounted yet has no scroll offset and no position to read.
    const std::function<bool(Tag)> isMounted = [this](Tag candidate) {
      std::lock_guard state(stateMutex_);
      const auto found = mounted_.find(candidate);
      return found != mounted_.end() && found->second.token->active;
    };
    std::optional<LoomRenderer::LiveReadScope> liveReads;
    if (ref != nullptr && owner != nullptr) {
      liveReads.emplace(
          *owner,
          ref->tag,
          method != "measureLayout",
          computedOnly ? &isMounted : nullptr,
          computedOnly ? &computedReadGate : nullptr,
          // The layout alone places a view that no scroll container or natively positioned host view
          // (a native-stack header item, a Modal, a pager) sits above, on every platform; only a view
          // inside those needs the host's live position (Android hosts list cells in separate scroll
          // content views that are not layout ancestors).
          computedOnly &&
              (!LoomPlatformTraits::current().measureReadsLivePosition || !owner->hasNativelyPositionedAncestor(ref->tag)));
    }
    const auto measureLive = timeMeasure ? LoomWorkerProfile::Clock::now() : LoomWorkerProfile::Clock::time_point{};
    LoomRenderer::Metrics metrics;
    LoomRenderer::Metrics pageMetrics;
    const Tag relativeTag = relativeRef == nullptr ? 0 : tagFor(relativeRef);
    // `measureLayout` reads layout offsets only: Fabric's DOM measureLayout excludes transforms,
    // and with them the content offset of every ScrollView between the two nodes. A virtualized
    // list measures its items against a view outside its ScrollView and must not see the scroll.
    const bool layoutOnlyMetrics = method == "measureLayout";
    const bool measured = owner != nullptr && hasValidRelativeTarget &&
        owner->metricsRelativeTo(
            ref->tag, relativeTag, metrics, !layoutOnlyMetrics, !layoutOnlyMetrics);
    if (method == "measureLayout") {
      auto fail = arguments[2].asObject(rt).asFunction(rt);
      auto success = arguments[3].asObject(rt).asFunction(rt);
      if (!measured) fail.call(rt); else success.call(rt, {metrics.x, metrics.y, metrics.width, metrics.height});
    } else if (method == "measureInWindow") {
      auto callback = arguments[1].asObject(rt).asFunction(rt);
      const bool hasPageMetrics = owner != nullptr && windowMetrics(ref->tag, pageMetrics);
      callback.call(rt, {hasPageMetrics ? pageMetrics.x : 0,
                         hasPageMetrics ? pageMetrics.y : 0,
                         hasPageMetrics ? pageMetrics.width : 0,
                         hasPageMetrics ? pageMetrics.height : 0});
    } else {
      auto callback = arguments[1].asObject(rt).asFunction(rt);
      const bool hasPageMetrics = owner != nullptr && windowMetrics(ref->tag, pageMetrics, true, false);
      // `measure()` reports its origin relative to the parent, exactly like the
      // shadow-tree path; `measureLayout` keeps the caller's relative target and
      // `measureInWindow` reports window coordinates.
      LoomRenderer::Metrics localMetrics;
      const bool hasLocalMetrics =
          owner != nullptr && parentMetrics(ref->tag, localMetrics);
      callback.call(rt, {hasLocalMetrics ? localMetrics.x : 0,
                         hasLocalMetrics ? localMetrics.y : 0,
                         measured ? metrics.width : 0,
                         measured ? metrics.height : 0,
                         hasPageMetrics ? pageMetrics.x : 0,
                         hasPageMetrics ? pageMetrics.y : 0});
    }
    if (timeMeasure) {
      loomLog(
          LoomLogLevel::Profile,
          "LoomMeasure",
          "%s tag=%d size=%.1fx%.1f computedOnly=%d synchronize=%.2fms liveRead=%.2fms rest=%.2fms",
          method.c_str(),
          ref == nullptr ? 0 : static_cast<int>(ref->tag),
          static_cast<double>(metrics.width),
          static_cast<double>(metrics.height),
          computedOnly ? 1 : 0,
          LoomWorkerProfile::ms(measureStart, measureSynced),
          LoomWorkerProfile::ms(measureSynced, measureLive),
          LoomWorkerProfile::ms(measureLive, LoomWorkerProfile::Clock::now()));
    }
    return jsi::Value::undefined();
  }

  if (method == "setNativeProps") {
    requireArguments(rt, method, 2, count);
    if (auto ref = refAt(0)) {
      setWorkerNativeProps(*ref, LoomProps::hoisted(rt, arguments[1]));
    }
    return jsi::Value::undefined();
  }

  if (method == "hasPointerCapture") {
    // Answers JavaScript, so it reads the tree on this thread.
    requireArguments(rt, method, 2, count);
    auto ref = refAt(0);
    if (ref == nullptr) return jsi::Value{false};
    auto owner = findRenderer(ref->surfaceId);
    if (owner == nullptr || !isLiveNodeRef(*ref)) {
      return jsi::Value{false};
    }
    const auto pointerId = static_cast<int32_t>(arguments[1].asNumber());
    return jsi::Value{
        LoomEventManager::hasPointerCapture(
            ref->surfaceId, ref->tag, pointerId)};
  }

  if (method == "setPointerCapture" || method == "releasePointerCapture") {
    requireArguments(rt, method, 2, count);
    auto ref = nodeRef(rt, arguments[0]);
    if (ref != nullptr) {
      const auto pointerId = static_cast<int32_t>(arguments[1].asNumber());
      const auto capture = method == "setPointerCapture";
      // Capture must be recorded before any later pointer event is dispatched,
      // which the ordered effect preserves: events queue through the same
      // publication path.
      submitOrderedUIEffect(ref->surfaceId, [this, ref, pointerId, capture] {
        if (!isLiveNodeRef(*ref)) {
          return;
        }
        if (capture) {
          LoomEventManager::setPointerCapture(
              ref->surfaceId, ref->tag, pointerId);
        } else {
          LoomEventManager::releasePointerCapture(
              ref->surfaceId, ref->tag, pointerId);
        }
      });
    }
    return jsi::Value::undefined();
  }

  throw jsi::JSError(rt, "NativeDOM method is not supported by the Loom renderer: " + method);
}

} // namespace facebook::react
#endif // LOOM_RENDERER
