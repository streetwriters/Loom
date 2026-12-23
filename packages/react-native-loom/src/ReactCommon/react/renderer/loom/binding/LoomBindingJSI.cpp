/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */


// LoomBinding: the JavaScript host object (`nativeFabricUIManager`).

#include <react/renderer/runtimescheduler/LoomMainThreadCalls.h>
#include <react/renderer/loom/core/LoomFunction.h>
#include "LoomBindingInternals.h"
#include "LoomCommitFormat.h"

#include "../core/LoomMarks.h"
#include "../core/LoomSnapshot.h"
#include "../core/LoomInput.h"
#include "../core/LoomSources.h"
#include "../core/LoomStyleMath.h"
#include "../core/LoomMountHooks.h"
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

} // namespace

void LoomMountHooks::syncNextCommit() {
  for (const auto& lifetime : bindingSnapshot()) {
    std::shared_lock lock(lifetime->gate);
    if (auto* binding = lifetime->binding) {
      binding->forceNextCommitSync_ = true;
    }
  }
}

void LoomBinding::awaitLayoutRead(LoomComputeGateLock& lock) {
  if (worker_->computesAhead() && !worker_->onUIThread() && worker_->awaitComputed()) {
    lock = worker_->readLock();
    return;
  }
  worker_->synchronize();
}

void LoomBinding::submitSignalJob(
    SurfaceId surfaceId,
    LoomFunction<void(LoomRenderer&)> work) {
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
  if (auto startup = startupHostMethod(runtime, name, method)) {
    return std::move(*startup);
  }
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
  // The worker's queues, for the example probe: tells commits that never apply from a slow first render.
  if (method == "loomWorkerState") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 0, [this](jsi::Runtime& rt, const jsi::Value&, const jsi::Value*, size_t) -> jsi::Value {
          auto result = jsi::Object(rt);
          if (worker_) {
            const auto state = worker_->state();
            result.setProperty(rt, "running", state.running);
            result.setProperty(rt, "queued", static_cast<double>(state.queued));
            result.setProperty(rt, "ready", static_cast<double>(state.ready));
            result.setProperty(rt, "hasResult", state.hasResult);
            result.setProperty(rt, "stalled", state.stalled);
            result.setProperty(rt, "submitted", static_cast<double>(state.submitted));
            result.setProperty(rt, "computed", static_cast<double>(state.computed));
          }
          return result;
        });
  }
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
  if (method == "loomSourceSignalSet") {
    return jsi::Function::createFromHostFunction(
        runtime, name, 2, [](jsi::Runtime& rt, const jsi::Value&, const jsi::Value* args, size_t count) -> jsi::Value {
          if (count < 2 || !args[0].isNumber() || !args[1].isNumber()) {
            throw jsi::JSError(rt, "loomSourceSignalSet: expected (signalId, number)");
          }
          LoomSources::shared().signalSet(static_cast<uint32_t>(args[0].asNumber()), args[1].asNumber());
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
          const auto [snapshotFiles, snapshotBytes] = snapshotStoredSize();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
          LoomMainThreadCalls::servePending();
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
              // The renderer's own children are what is read: waiting for the mount would end the task's hold.
              if (!(worker_->computesAhead() && !worker_->onUIThread() && worker_->awaitComputed())) {
                worker_->synchronize();
              }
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
          LoomMainThreadCalls::servePending();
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
          if (observerSignals_.commit.after) {
            observerSignals_.commit.after(rt, surface);
          }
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
          LoomMainThreadCalls::servePending();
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
          // loomNode(tag, componentName, fiber, surfaceId)
          requireArguments(rt, "loomNode", 3, count);
          auto ref = makeLoomNodeRef(
              rt,
              tagFromValue(arguments[0]),
              stringFromValue(rt, arguments[1]),
              arguments[2],
              count > 3 && arguments[3].isNumber() ? surfaceIdFromValue(rt, arguments[3]) : 0);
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
          LoomComputeGateLock computedReadGate;
          awaitLayoutRead(computedReadGate);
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
          LoomComputeGateLock computedReadGate;
          awaitLayoutRead(computedReadGate);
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
          LoomComputeGateLock computedReadGate;
          awaitLayoutRead(computedReadGate);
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
          LoomComputeGateLock computedReadGate;
          awaitLayoutRead(computedReadGate);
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
          LoomComputeGateLock computedReadGate;
          awaitLayoutRead(computedReadGate);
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
