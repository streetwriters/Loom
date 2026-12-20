/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "HermesInstance.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <variant>
#include <vector>
#include <hermes/inspector-modern/chrome/HermesRuntimeTargetDelegate.h>
#include <jsi/jsilib.h>
#include <react/renderer/runtimescheduler/JankReporter.h>
#include <react/renderer/runtimescheduler/LoomFrameMonitor.h>
#include <jsinspector-modern/InspectorFlags.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>

using namespace facebook::hermes;
using namespace facebook::jsi;

namespace facebook::react {

class HermesJSRuntime : public JSRuntime {
 public:
  HermesJSRuntime(
      std::shared_ptr<jsi::Runtime> runtime,
      HermesRuntime& hermesRuntime)
      : runtime_(std::move(runtime)), hermesRuntime_(hermesRuntime) {}

  jsi::Runtime& getRuntime() noexcept override {
    return *runtime_;
  }

  jsinspector_modern::RuntimeTargetDelegate& getRuntimeTargetDelegate()
      override {
    if (!targetDelegate_) {
      targetDelegate_.emplace(runtime_, hermesRuntime_);
    }
    return *targetDelegate_;
  }

  void unstable_initializeOnJsThread() override {
    hermesRuntime_.registerForProfiling();
    installLoomProfiler();
#if RN_JANK_REPORTER
    installJankSampling();
#endif
  }

  /**
   * Loom: `__loomProfiler.start(hz)` / `.stop()` in any build, release included, for `LoomPerformance`. `stop`
   * returns the samples as a Chrome DevTools `.cpuprofile` JSON string. Nothing runs until `start`.
   */
  void installLoomProfiler() {
    auto* hermes = &hermesRuntime_;
    auto& rt = *runtime_;
    auto profiler = Object(rt);
    profiler.setProperty(
        rt,
        "start",
        Function::createFromHostFunction(
            rt, PropNameID::forAscii(rt, "start"), 1, [hermes](Runtime&, const Value&, const Value* args, size_t count) {
              const double hz = count > 0 && args[0].isNumber() ? args[0].asNumber() : 1000;
              auto* root = castInterface<IHermesRootAPI>(hermes->getHermesRootAPI());
              if (root == nullptr) {
                return Value(false);
              }
              root->enableSamplingProfiler(hz);
              return Value(true);
            }));
    profiler.setProperty(
        rt,
        "stop",
        Function::createFromHostFunction(
            rt, PropNameID::forAscii(rt, "stop"), 0, [hermes](Runtime& runtime, const Value&, const Value*, size_t) {
              auto* root = castInterface<IHermesRootAPI>(hermes->getHermesRootAPI());
              if (root == nullptr) {
                return Value::null();
              }
              root->disableSamplingProfiler();
              return Value(String::createFromUtf8(runtime, loomCpuProfile(hermes->dumpSampledTraceToProfile())));
            }));
    rt.global().setProperty(rt, "__loomProfiler", std::move(profiler));
    LoomLaunchTimings::record("js_runtime_ready");
  }

  static std::string loomJsonString(std::string_view value) {
    std::string out = "\"";
    for (const char c : value) {
      switch (c) {
        case '"':
          out += "\\\"";
          break;
        case '\\':
          out += "\\\\";
          break;
        case '\n':
          out += "\\n";
          break;
        default:
          if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
          } else {
            out += c;
          }
      }
    }
    return out + "\"";
  }

  /** The sampled trace as a `.cpuprofile`: a call tree of frames (root first) and one leaf node id per sample. */
  static std::string loomCpuProfile(const sampling_profiler::Profile& profile) {
    struct Node {
      std::string functionName;
      std::string url;
      int line{-1};
      int column{-1};
      int scriptId{0};
      std::vector<size_t> children;
    };
    std::vector<Node> nodes(1);
    nodes[0].functionName = "(root)";
    std::map<std::pair<size_t, std::string>, size_t> index;
    std::vector<size_t> samples;
    std::vector<uint64_t> times;
    for (const auto& sample : profile.getSamplesRange()) {
      std::vector<const sampling_profiler::ProfileSampleCallStackFrame*> frames;
      for (const auto& frame : sample.getCallStackFramesRange()) {
        frames.push_back(&frame);
      }
      size_t parent = 0;
      for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
        Node node;
        if (auto* js = std::get_if<sampling_profiler::ProfileSampleCallStackJSFunctionFrame>(*it)) {
          node.functionName = std::string(js->getFunctionName());
          node.scriptId = static_cast<int>(js->getScriptId());
          if (js->hasScriptUrl()) {
            node.url = std::string(js->getScriptUrl());
          }
          // .cpuprofile positions are 0-based.
          if (js->hasFunctionLineNumber()) {
            node.line = static_cast<int>(js->getFunctionLineNumber()) - 1;
          }
          if (js->hasFunctionColumnNumber()) {
            node.column = static_cast<int>(js->getFunctionColumnNumber()) - 1;
          }
        } else if (auto* native = std::get_if<sampling_profiler::ProfileSampleCallStackNativeFunctionFrame>(*it)) {
          node.functionName = std::string(native->getFunctionName()) + " (native)";
        } else if (auto* host = std::get_if<sampling_profiler::ProfileSampleCallStackHostFunctionFrame>(*it)) {
          node.functionName = std::string(host->getFunctionName()) + " (host)";
        } else {
          node.functionName = "(garbage collector)";
        }
        const auto key = std::make_pair(
            parent,
            node.functionName + "|" + node.url + "|" + std::to_string(node.line) + ":" + std::to_string(node.column));
        auto found = index.find(key);
        if (found == index.end()) {
          nodes.push_back(std::move(node));
          found = index.emplace(key, nodes.size() - 1).first;
          nodes[parent].children.push_back(found->second);
        }
        parent = found->second;
      }
      samples.push_back(parent);
      times.push_back(sample.getTimestamp());
    }
    std::string out = "{\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); i++) {
      const auto& node = nodes[i];
      out += i == 0 ? "" : ",";
      out += "{\"id\":" + std::to_string(i + 1) + ",\"callFrame\":{\"functionName\":" +
          loomJsonString(node.functionName) + ",\"scriptId\":\"" + std::to_string(node.scriptId) + "\",\"url\":" +
          loomJsonString(node.url) + ",\"lineNumber\":" + std::to_string(node.line) +
          ",\"columnNumber\":" + std::to_string(node.column) + "},\"children\":[";
      for (size_t c = 0; c < node.children.size(); c++) {
        out += (c == 0 ? "" : ",") + std::to_string(node.children[c] + 1);
      }
      out += "]}";
    }
    const uint64_t start = times.empty() ? 0 : times.front();
    const uint64_t end = times.empty() ? 0 : times.back();
    out += "],\"startTime\":" + std::to_string(start) + ",\"endTime\":" + std::to_string(end) + ",\"samples\":[";
    for (size_t i = 0; i < samples.size(); i++) {
      out += (i == 0 ? "" : ",") + std::to_string(samples[i] + 1);
    }
    out += "],\"timeDeltas\":[";
    uint64_t previous = start;
    for (size_t i = 0; i < times.size(); i++) {
      out += (i == 0 ? "" : ",") + std::to_string(times[i] - previous);
      previous = times[i];
    }
    return out + "]}";
  }

#if RN_JANK_REPORTER
  /**
   * Loom (debug): lets the jank watchdog sample the JS stack, but only
   * while a task is over budget. The profiler is off otherwise, so a task that
   * finishes in time pays nothing for it.
   */
  void installJankSampling() {
    auto& reporter = jank::Reporter::instance();
    reporter.installJsBindings(*runtime_);
    auto* hermes = &hermesRuntime_;
    jank::JsSamplingHooks hooks;
    hooks.enable = [hermes](double hz) {
      auto* root = castInterface<IHermesRootAPI>(hermes->getHermesRootAPI());
      if (root != nullptr) {
        root->enableSamplingProfiler(hz);
      }
    };
    hooks.disable = [hermes]() {
      auto* root = castInterface<IHermesRootAPI>(hermes->getHermesRootAPI());
      if (root != nullptr) {
        root->disableSamplingProfiler();
      }
    };
    hooks.summarize = [hermes]() -> std::string {
      auto profile = hermes->dumpSampledTraceToProfile();
      // Count which JS function each sample was inside (the leaf-most JS
      // frame), which is what was running when the sample hit.
      std::map<std::string, int> self;
      int total = 0;
      for (const auto& sample : profile.getSamplesRange()) {
        const auto frames = sample.getCallStackFramesRange();
        std::string key;
        for (auto it = frames.begin(); it != frames.end(); ++it) {
          if (auto* js = std::get_if<
                  sampling_profiler::ProfileSampleCallStackJSFunctionFrame>(
                  &*it)) {
            key = std::string(js->getFunctionName());
            if (key.empty()) {
              key = "(anonymous)";
            }
            if (js->hasScriptUrl()) {
              // Metro's URL carries a long query string; keep the bundle name.
              auto url = std::string(js->getScriptUrl());
              url = url.substr(0, url.find_first_of("?&"));
              while (!url.empty() && url.back() == '/') {
                url.pop_back();
              }
              const auto slash = url.rfind('/');
              if (slash != std::string::npos) {
                url = url.substr(slash + 1);
              }
              key += " (" + url;
              if (js->hasFunctionLineNumber()) {
                key += ":" + std::to_string(js->getFunctionLineNumber());
                if (js->hasFunctionColumnNumber()) {
                  key += ":" + std::to_string(js->getFunctionColumnNumber());
                }
              }
              key += ")";
            }
            break;
          }
        }
        if (!key.empty()) {
          ++self[key];
          ++total;
        }
      }
      std::vector<std::pair<int, std::string>> ranked;
      for (auto& [name, count] : self) {
        ranked.emplace_back(count, name);
      }
      std::sort(ranked.rbegin(), ranked.rend());
      std::string out;
      for (size_t i = 0; i < ranked.size() && i < 4; ++i) {
        out += "    " + std::to_string(ranked[i].first * 100 / std::max(total, 1)) +
            "% " + ranked[i].second + "\n";
      }
      if (!out.empty()) {
        out.pop_back();
      }
      return out;
    };
    reporter.setJsSamplingHooks(std::move(hooks));
  }
#endif

 private:
  std::shared_ptr<jsi::Runtime> runtime_;
  HermesRuntime& hermesRuntime_;
  std::optional<jsinspector_modern::HermesRuntimeTargetDelegate>
      targetDelegate_;
};

namespace {

// The app's `initialHermesHeapSize`, in MB; 0 keeps Hermes' default.
std::atomic<uint32_t> initialHeapSizeMB{0};

std::unique_ptr<HermesRuntime> makeRuntime(
    const std::shared_ptr<::hermes::vm::CrashManager>& crashManager,
    bool allocInOldGenBeforeTTI,
    bool microtaskQueue) {
  auto gcConfig = ::hermes::vm::GCConfig::Builder()
                      // Default to 3GB
                      .withMaxHeapSize(3072 << 20)
                      .withName("RNBridgeless");
  if (const uint32_t initialMB = initialHeapSizeMB.load(std::memory_order_relaxed)) {
    gcConfig.withInitHeapSize(static_cast<::hermes::vm::gcheapsize_t>(initialMB) << 20);
  }

  if (allocInOldGenBeforeTTI) {
    // For the next two arguments: avoid GC before TTI
    // by initializing the runtime to allocate directly
    // in the old generation, but revert to normal
    // operation when we reach the (first) TTI point.
    gcConfig.withAllocInYoung(false).withRevertToYGAtTTI(true);
  }

  ::hermes::vm::RuntimeConfig::Builder runtimeConfigBuilder =
      ::hermes::vm::RuntimeConfig::Builder()
          .withGCConfig(gcConfig.build())
          .withEnableSampleProfiling(true)
          .withMicrotaskQueue(microtaskQueue);

  if (crashManager) {
    runtimeConfigBuilder.withCrashMgr(crashManager);
  }

  std::unique_ptr<HermesRuntime> hermesRuntime =
      hermes::makeHermesRuntime(runtimeConfigBuilder.build());

  auto errorPrototype = hermesRuntime->global()
                            .getPropertyAsObject(*hermesRuntime, "Error")
                            .getPropertyAsObject(*hermesRuntime, "prototype");
  errorPrototype.setProperty(*hermesRuntime, "jsEngine", "hermes");
  return hermesRuntime;
}

// A runtime built at process start for the default configuration (no crash manager, old-generation
// allocation until TTI, microtasks), so the host does not build one on the main thread.
struct Prewarmed {
  std::mutex mutex;
  std::condition_variable ready;
  bool started{false};
  bool done{false};
  std::unique_ptr<HermesRuntime> runtime;
};

Prewarmed& prewarmed() {
  static auto* state = new Prewarmed();
  return *state;
}

} // namespace

void LoomSetHermesInitialHeapSizeMB(uint32_t megabytes) {
  // At most the 3 GB maximum heap set in makeRuntime.
  initialHeapSizeMB.store(std::min<uint32_t>(megabytes, 3072), std::memory_order_relaxed);
}

void LoomPrewarmHermesRuntime() {
  auto& state = prewarmed();
  {
    std::lock_guard lock(state.mutex);
    if (state.started) {
      return;
    }
    state.started = true;
  }
  std::thread([&state] {
    auto runtime = makeRuntime(nullptr, true, true);
    std::lock_guard lock(state.mutex);
    state.runtime = std::move(runtime);
    state.done = true;
    state.ready.notify_all();
  }).detach();
}

std::unique_ptr<JSRuntime> HermesInstance::createJSRuntime(
    std::shared_ptr<::hermes::vm::CrashManager> crashManager,
    std::shared_ptr<MessageQueueThread> msgQueueThread,
    bool allocInOldGenBeforeTTI) noexcept {
  assert(msgQueueThread != nullptr);
  (void)msgQueueThread;

  const bool microtaskQueue =
      ReactNativeFeatureFlags::enableBridgelessArchitecture();
  std::unique_ptr<HermesRuntime> hermesRuntime;
  auto& state = prewarmed();
  {
    std::unique_lock lock(state.mutex);
    if (state.started) {
      state.ready.wait(lock, [&state] { return state.done; });
      if (crashManager == nullptr && allocInOldGenBeforeTTI && microtaskQueue) {
        hermesRuntime = std::move(state.runtime);
      }
      state.runtime.reset();
    }
  }
  if (hermesRuntime == nullptr) {
    hermesRuntime =
        makeRuntime(crashManager, allocInOldGenBeforeTTI, microtaskQueue);
  }

  HermesRuntime& hermesRuntimeRef = *hermesRuntime;
  return std::make_unique<HermesJSRuntime>(
      std::move(hermesRuntime), hermesRuntimeRef);
}

} // namespace facebook::react
