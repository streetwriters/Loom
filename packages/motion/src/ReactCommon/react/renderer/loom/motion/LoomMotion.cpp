// The source `loom.motion` on the Loom API. The sensors are the device's, so every React instance shares them: they run
// while any instance has a reader.

#if LOOM_RENDERER

#include "LoomMotion.h"

#include <ReactCommon/CxxTurboModuleUtils.h>
#include <ReactCommon/TurboModule.h>
#include <react/loom/Loom.h>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace facebook::react {

namespace loom_motion {
namespace {

struct Shared {
  std::mutex mutex;
  std::function<void(bool)> sensors;
  /** The sources with a reader. */
  std::vector<loom::Source> wanted;
};

Shared& shared() {
  static auto* instance = new Shared();
  return *instance;
}

void want(const loom::Source& source, bool wanted) {
  auto& state = shared();
  std::function<void(bool)> sensors;
  {
    std::lock_guard lock(state.mutex);
    const bool ran = !state.wanted.empty();
    std::erase_if(state.wanted, [&source](const loom::Source& each) { return each.id() == source.id(); });
    if (wanted) {
      state.wanted.push_back(source);
    }
    if (ran != state.wanted.empty()) {
      return;
    }
    sensors = state.sensors;
  }
  if (sensors) {
    sensors(wanted);
  }
}

class LoomMotionModule : public TurboModule {
 public:
  explicit LoomMotionModule(std::shared_ptr<CallInvoker> jsInvoker) : TurboModule("LoomMotion", std::move(jsInvoker)) {
    methodMap_["install"] = MethodMetadata{0, [](jsi::Runtime& runtime, TurboModule& module, const jsi::Value*, size_t) {
      static_cast<LoomMotionModule&>(module).install(runtime);
      return jsi::Value::undefined();
    }};
  }

  ~LoomMotionModule() override {
    demand_.reset();
    if (source_) {
      want(*source_, false);
    }
  }

 private:
  void install(jsi::Runtime& runtime) {
    if (source_) {
      return;
    }
    const auto renderer = loom::Renderer::from(runtime);
    if (!renderer) {
      return;
    }
    source_ = loom::Source::create(*renderer, "loom.motion", kChannels);
    if (source_) {
      demand_ = source_->onDemand([source = *source_](bool wanted) { want(source, wanted); }, loom::Thread::UI);
    }
  }

  std::optional<loom::Source> source_;
  std::optional<loom::Subscription> demand_;
};

} // namespace

void setSensors(std::function<void(bool)> sensors) {
  auto& state = shared();
  std::lock_guard lock(state.mutex);
  state.sensors = std::move(sensors);
}

void publish(Channel first, std::initializer_list<double> values) {
  auto& state = shared();
  std::vector<loom::Source> sources;
  {
    std::lock_guard lock(state.mutex);
    sources = state.wanted;
  }
  for (const auto& source : sources) {
    uint8_t channel = first;
    for (const double value : values) {
      source.set(channel++, value);
    }
  }
}

void registerModule() {
  registerCxxModuleToGlobalModuleMap("LoomMotion", [](std::shared_ptr<CallInvoker> jsInvoker) {
    return std::make_shared<LoomMotionModule>(std::move(jsInvoker));
  });
}

} // namespace loom_motion
} // namespace facebook::react

#endif // LOOM_RENDERER
