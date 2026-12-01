#include "LoomExample.h"

#include <jsi/JSIDynamic.h>
#include <jsi/jsi.h>
#if __has_include(<react/renderer/animationbackend/AnimatedPropsBuilder.h>)
#include <react/renderer/animationbackend/AnimatedPropsBuilder.h>
#endif
// AnimationMutation(s): their own header from React Native 0.89, AnimationBackend.h before it.
#if __has_include(<react/renderer/animationbackend/AnimationMutation.h>)
#include <react/renderer/animationbackend/AnimationMutation.h>
#else
#include <react/renderer/animationbackend/AnimationBackend.h>
#endif
#include <react/renderer/uimanager/UIManager.h>
#include <react/renderer/uimanager/UIManagerAnimationBackend.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Detect Loom: stock React Native has no LoomConfig.h, so the include is guarded; a Loom build defines
// LOOM_RENDERER (and LOOM_API_VERSION). Everything Loom-specific is behind `LOOM_RENDERER`.
#if __has_include(<react/renderer/LoomConfig.h>)
#include <react/renderer/LoomConfig.h>
#endif

#if defined(LOOM_RENDERER) && LOOM_RENDERER
#include <react/loom/Loom.h>
static_assert(LOOM_API_VERSION >= 3, "LoomExample needs Loom API 3");
// Native values (loom::Source, loom::Expression) are API 4.
#if LOOM_API_VERSION >= 4
#define LOOM_EXAMPLE_NATIVE_VALUES 1
#endif
#else
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawProps.h>
#include <react/renderer/uimanager/UIManager.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/renderer/uimanager/UIManagerMountHook.h>
#endif

namespace loomexample {

using namespace facebook;
using namespace facebook::react;

namespace {

// animate(): each view moves 24 points right and back and fades between 0.3 and 1, ease-in-out, with
// a period that depends on its index (the same motion as the bench app's anim-paint screen).
struct Wave {
  double opacity;
  double translateX;
};
Wave waveAt(size_t index, double elapsedMs) {
  const double duration = 600 + static_cast<double>(index % 7) * 90;
  double phase = std::fmod(elapsedMs, 2 * duration) / duration;
  const double t = phase < 1 ? phase : 2 - phase;
  const double eased = t < 0.5 ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2) / 2;
  return {0.3 + 0.7 * eased, 24 * eased};
}

// The frame clock: React Native's animation backend calls `onFrame` once per frame on the UI thread.
std::shared_ptr<UIManagerAnimationBackend> animationBackendOf(jsi::Runtime& rt) {
  auto binding = UIManagerBinding::getBinding(rt);
  return binding ? binding->getUIManager().unstable_getAnimationBackend().lock() : nullptr;
}

// animateText(): a counter written into a Text from C++ through React Native's animation backend
// (`AnimatedPropsBuilder::setText`), one step every `stepMs`. The text grows from 1 digit to 4, so the
// renderer must measure it again, not only redraw it. Returns the backend callback, or 0 without a backend.
CallbackId startTextCounter(
    const std::shared_ptr<UIManagerAnimationBackend>& backend,
    Tag tag,
    std::shared_ptr<const ShadowNodeFamily> family,
    double stepMs) {
  auto startMs = std::make_shared<std::optional<double>>();
  auto shown = std::make_shared<long>(-1);
  return backend->start([tag, family = std::move(family), stepMs, startMs, shown](AnimationTimestamp timestamp) {
    if (!*startMs) {
      *startMs = timestamp.count();
    }
    const long value = static_cast<long>((timestamp.count() - **startMs) / stepMs) % 2000;
    AnimationMutations mutations;
    if (value == *shown) {
      return mutations;
    }
    *shown = value;
    AnimatedPropsBuilder builder;
    builder.setText("count " + std::to_string(value * value % 10000));
    mutations.batch.push_back(AnimationMutation{tag, family, builder.get(), false});
    return mutations;
  });
}

// ===================================================================================================
// Loom: talk to the renderer through <react/loom/Loom.h>.
// ===================================================================================================
#if defined(LOOM_RENDERER) && LOOM_RENDERER

class Backend {
 public:
  explicit Backend(loom::Runtime runtime) : runtime_(std::move(runtime)) {
    // onFrameApplied runs on the UI thread right after a frame's batch was applied.
    subscription_ = runtime_.onFrameApplied([this](const loom::FrameInfo&) { frames_.fetch_add(1); });
  }
  ~Backend() {
    stopAnimating();
  }

  static std::unique_ptr<Backend> create(jsi::Runtime& rt) {
    auto runtime = loom::Runtime::from(rt);
    return runtime ? std::make_unique<Backend>(*runtime) : nullptr;
  }

  const char* name() const {
    return "loom";
  }

  // Tags are unique within a React instance. Called from JS, right after JS created the node: a synced
  // read finds it even before it is mounted.
  std::optional<SurfaceId> surfaceOf(Tag tag) const {
    return runtime_.synced().surfaceOf(tag);
  }

  // The frame in the surface: relative to the root (no ancestor given). Called from JS, so a synced
  // read: it includes the commits this JS thread already made.
  std::optional<facebook::react::Rect> measure(Tag tag) const {
    if (auto surfaceId = surfaceOf(tag)) {
      if (auto metrics = runtime_.synced().layoutRelativeTo(*surfaceId, tag, std::nullopt)) {
        return metrics->frame;
      }
    }
    return std::nullopt;
  }

  // The animation lane: Loom's typed props, nothing converted, written to the view without a commit.
  bool setOpacity(Tag tag, double opacity) const {
    auto surfaceId = surfaceOf(tag);
    if (!surfaceId) {
      return false;
    }
    loom::Props props;
    props.set(loom::Key::Opacity, opacity);
    runtime_.updateAnimatedProps(*surfaceId, tag, std::move(props));
    return true;
  }

  int frames() const {
    return frames_.load();
  }

  // An animation driven from C++: one typed `Props` per view, written in place every frame and sent as
  // one frame per surface. Nothing is allocated per frame once it runs.
  bool animate(jsi::Runtime& rt, const std::vector<Tag>& tags) {
    stopAnimating();
    auto backend = animationBackendOf(rt);
    if (!backend) {
      return false;
    }
    auto driver = std::make_shared<Driver>();
    size_t index = 0;
    for (const auto tag : tags) {
      auto surfaceId = surfaceOf(tag);
      if (!surfaceId) {
        continue;
      }
      loom::Props props;
      props.set(loom::Key::Opacity, 1.0);
      auto* transform = new loom::PropTransform();
      transform->operations.push_back(
          {loom::PropTransform::Op::TranslateX, loom::PropTransform::Unit::Number, 0, 0});
      props.set(loom::Key::Transform, loom::PropValue::adopt(transform));
      driver->surfaces[*surfaceId].emplace_back(tag, std::move(props));
      driver->indexes[*surfaceId].push_back(index++);
    }
    callback_ = backend->start([driver, runtime = runtime_](AnimationTimestamp timestamp) {
      driver->onFrame(runtime, timestamp.count());
      return AnimationMutations{};
    });
    backend_ = backend;
    return true;
  }

  void stopAnimating() {
    if (auto backend = backend_.lock()) {
      backend->stop(callback_);
    }
    backend_.reset();
    if (auto backend = textBackend_.lock()) {
      backend->stop(textCallback_);
    }
    textBackend_.reset();
  }

  // Animated text through React Native's animation backend. Loom has no shadow node family to give: it
  // finds the view by tag.
  bool animateText(jsi::Runtime& rt, Tag tag, double stepMs) {
    auto backend = animationBackendOf(rt);
    if (!backend) {
      return false;
    }
    if (auto previous = textBackend_.lock()) {
      previous->stop(textCallback_);
    }
    textCallback_ = startTextCounter(backend, tag, nullptr, stepMs);
    textBackend_ = backend;
    return true;
  }

 private:
  struct Driver {
    std::map<SurfaceId, std::vector<std::pair<Tag, loom::Props>>> surfaces;
    std::map<SurfaceId, std::vector<size_t>> indexes;
    std::optional<double> startMs;

    void onFrame(const loom::Runtime& runtime, double nowMs) {
      if (!startMs) {
        startMs = nowMs;
      }
      for (auto& [surfaceId, frame] : surfaces) {
        const auto& order = indexes[surfaceId];
        for (size_t i = 0; i < frame.size(); ++i) {
          const auto wave = waveAt(order[i], nowMs - *startMs);
          // The list is this driver's alone once the previous frame was applied: no copy.
          for (auto& entry : frame[i].second.mutableEntries()) {
            if (entry.key == loom::Key::Opacity) {
              entry.value = wave.opacity;
            } else if (auto* transform = entry.value.uniqueTransform()) {
              transform->operations[0].value = wave.translateX;
            } else {
              auto* fresh = new loom::PropTransform();
              fresh->operations.push_back(
                  {loom::PropTransform::Op::TranslateX, loom::PropTransform::Unit::Number, 0, wave.translateX});
              entry.value = loom::PropValue::adopt(fresh);
            }
          }
        }
        runtime.updateAnimatedFrame(surfaceId, frame);
      }
    }
  };

  loom::Runtime runtime_;
  loom::Subscription subscription_;
  std::atomic<int> frames_{0};
  std::weak_ptr<UIManagerAnimationBackend> backend_;
  CallbackId callback_{0};
  std::weak_ptr<UIManagerAnimationBackend> textBackend_;
  CallbackId textCallback_{0};
};

// ===================================================================================================
// Fabric: the same four things through the shadow tree, a commit and a mount hook.
// ===================================================================================================
#else

class Backend : public UIManagerMountHook {
 public:
  explicit Backend(UIManager& uiManager) : uiManager_(&uiManager) {
    uiManager_->registerMountHook(*this);
  }
  ~Backend() override {
    stopAnimating();
    uiManager_->unregisterMountHook(*this);
  }

  static std::unique_ptr<Backend> create(jsi::Runtime& rt) {
    auto binding = UIManagerBinding::getBinding(rt);
    return binding ? std::make_unique<Backend>(binding->getUIManager()) : nullptr;
  }

  const char* name() const {
    return "fabric";
  }

  void shadowTreeDidMount(const RootShadowNode::Shared&, HighResTimeStamp) noexcept override {
    frames_.fetch_add(1);
  }

  std::optional<facebook::react::Rect> measure(Tag tag) const {
    std::optional<facebook::react::Rect> frame;
    uiManager_->getShadowTreeRegistry().enumerate([&](const ShadowTree& tree, bool& stop) {
      auto root = tree.getCurrentRevision().rootShadowNode;
      if (auto node = find(*root, tag)) {
        frame = LayoutableShadowNode::computeRelativeLayoutMetrics(node->getFamily(), *root, {}).frame;
        stop = true;
      }
    });
    return frame;
  }

  // A commit that clones the node with a new opacity.
  bool setOpacity(Tag tag, double opacity) const {
    bool done = false;
    uiManager_->getShadowTreeRegistry().enumerate([&](const ShadowTree& tree, bool& stop) {
      auto root = tree.getCurrentRevision().rootShadowNode;
      auto node = find(*root, tag);
      if (!node) {
        return;
      }
      stop = true;
      tree.commit(
          [&](const RootShadowNode& oldRoot) {
            return std::static_pointer_cast<RootShadowNode>(oldRoot.cloneTree(
                node->getFamily(), [&](const ShadowNode& old) {
                  PropsParserContext context{old.getSurfaceId(), *uiManager_->getContextContainer()};
                  auto props = old.getComponentDescriptor().cloneProps(
                      context, old.getProps(), RawProps(folly::dynamic::object("opacity", opacity)));
                  return old.clone({.props = props});
                }));
          },
          {});
      done = true;
    });
    return done;
  }

  int frames() const {
    return frames_.load();
  }

  // The same animation through React Native's animation backend: typed animated props per view per
  // frame, applied by the backend (needs React Native's shared animation backend).
  bool animate(jsi::Runtime& rt, const std::vector<Tag>& tags) {
    stopAnimating();
    auto backend = animationBackendOf(rt);
    if (!backend) {
      return false;
    }
    auto views = std::make_shared<std::vector<std::pair<Tag, ShadowNodeFamily::Shared>>>();
    for (const auto tag : tags) {
      uiManager_->getShadowTreeRegistry().enumerate([&](const ShadowTree& tree, bool& stop) {
        if (auto node = find(*tree.getCurrentRevision().rootShadowNode, tag)) {
          views->emplace_back(tag, node->getFamilyShared());
          stop = true;
        }
      });
    }
    auto startMs = std::make_shared<std::optional<double>>();
    callback_ = backend->start([views, startMs](AnimationTimestamp timestamp) {
      if (!*startMs) {
        *startMs = timestamp.count();
      }
      AnimationMutations mutations;
      for (size_t i = 0; i < views->size(); ++i) {
        const auto wave = waveAt(i, timestamp.count() - **startMs);
        AnimatedProps props;
        props.props.push_back(std::make_unique<AnimatedProp<Float>>(OPACITY, static_cast<Float>(wave.opacity)));
        props.props.push_back(
            std::make_unique<AnimatedProp<Transform>>(TRANSFORM, Transform::Translate(wave.translateX, 0, 0)));
        mutations.batch.push_back(AnimationMutation{(*views)[i].first, (*views)[i].second, std::move(props), false});
      }
      return mutations;
    });
    backend_ = backend;
    return true;
  }

  void stopAnimating() {
    if (auto backend = backend_.lock()) {
      backend->stop(callback_);
    }
    backend_.reset();
    if (auto backend = textBackend_.lock()) {
      backend->stop(textCallback_);
    }
    textBackend_.reset();
  }

  // Animated text through React Native's animation backend: the backend writes it into the Text's first
  // raw text child and commits.
  bool animateText(jsi::Runtime& rt, Tag tag, double stepMs) {
    auto backend = animationBackendOf(rt);
    if (!backend) {
      return false;
    }
    std::shared_ptr<const ShadowNodeFamily> family;
    uiManager_->getShadowTreeRegistry().enumerate([&](const ShadowTree& tree, bool& stop) {
      if (auto node = find(*tree.getCurrentRevision().rootShadowNode, tag)) {
        family = node->getFamilyShared();
        stop = true;
      }
    });
    if (!family) {
      return false;
    }
    if (auto previous = textBackend_.lock()) {
      previous->stop(textCallback_);
    }
    textCallback_ = startTextCounter(backend, tag, std::move(family), stepMs);
    textBackend_ = backend;
    return true;
  }

 private:
  static const ShadowNode* find(const ShadowNode& from, Tag tag) {
    if (from.getTag() == tag) {
      return &from;
    }
    for (const auto& child : from.getChildren()) {
      if (auto found = find(*child, tag)) {
        return found;
      }
    }
    return nullptr;
  }

  UIManager* uiManager_;
  std::atomic<int> frames_{0};
  std::weak_ptr<UIManagerAnimationBackend> backend_;
  CallbackId callback_{0};
  std::weak_ptr<UIManagerAnimationBackend> textBackend_;
  CallbackId textCallback_{0};
};

#endif // LOOM_RENDERER

// ===================================================================================================
// The module: the same for both renderers.
// ===================================================================================================
class LoomExampleModule : public TurboModule {
 public:
  explicit LoomExampleModule(std::shared_ptr<CallInvoker> jsInvoker) : TurboModule("LoomExample", std::move(jsInvoker)) {
    methodMap_["renderer"] = MethodMetadata{0, &LoomExampleModule::renderer};
    methodMap_["measure"] = MethodMetadata{1, &LoomExampleModule::measure};
    methodMap_["setOpacity"] = MethodMetadata{2, &LoomExampleModule::setOpacity};
    methodMap_["frames"] = MethodMetadata{0, &LoomExampleModule::frames};
    methodMap_["animate"] = MethodMetadata{1, &LoomExampleModule::animate};
    methodMap_["stopAnimating"] = MethodMetadata{0, &LoomExampleModule::stopAnimating};
    methodMap_["publishSine"] = MethodMetadata{2, &LoomExampleModule::publishSine};
    methodMap_["stopPublishing"] = MethodMetadata{0, &LoomExampleModule::stopPublishing};
    methodMap_["readExpression"] = MethodMetadata{1, &LoomExampleModule::readExpression};
    methodMap_["kindReport"] = MethodMetadata{0, &LoomExampleModule::kindReport};
    methodMap_["typedProbe"] = MethodMetadata{1, &LoomExampleModule::typedProbe};
    methodMap_["animateText"] = MethodMetadata{2, &LoomExampleModule::animateText};
  }

  ~LoomExampleModule() override {
    stopPublisher();
  }

 private:
#ifdef LOOM_EXAMPLE_NATIVE_VALUES
  // The library's native values belong to the React instance it runs in, which is known at the first call from JS.
  // They end with it: a new instance (a reload) makes this module again and defines the kind afresh.
  bool nativeValues(jsi::Runtime& rt) {
    if (!values_) {
      values_ = loom::Runtime::from(rt);
      if (!values_) {
        return false;
      }
      // A kind of per-view source: a view that produces `loomexample.pulse` in JavaScript starts at 1 and settles at 0.25
      // by itself. The source tells this library when something reads it and hears each change.
      auto state = kindState_;
      loom::KindHooks hooks;
      hooks.attach = [state](Tag, loom::Source source) {
        state->attached++;
        state->demand = source.onDemand([state](bool wanted) { state->wanted += wanted ? 1 : -1; });
        state->observing = source.observe(0, [state](double value) {
          state->heard++;
          state->last = value;
        });
        source.set(0, 1.0);
        loom::Settle motion;
        motion.to = 0.25;
        motion.stiffness = 120;
        motion.damping = 18;
        source.settle(0, motion);
      };
      hooks.detach = [state](Tag) {
        state->detached++;
        state->observing.cancel();
        state->demand.cancel();
      };
      kind_ = loom::SourceKind::define(*values_, "loomexample.pulse", 1, std::move(hooks));
    }
    return true;
  }
#endif

  // The backend is created on first use, with the JS runtime of the call.
  Backend* backend(jsi::Runtime& rt) {
    if (!backend_) {
      backend_ = Backend::create(rt);
    }
    return backend_.get();
  }

  static jsi::Value renderer(jsi::Runtime& rt, TurboModule& self, const jsi::Value*, size_t) {
#ifdef LOOM_EXAMPLE_NATIVE_VALUES
    static_cast<LoomExampleModule&>(self).nativeValues(rt);
#endif
    auto* backend = static_cast<LoomExampleModule&>(self).backend(rt);
    return backend ? jsi::Value(jsi::String::createFromAscii(rt, backend->name())) : jsi::Value::null();
  }

  static jsi::Value measure(jsi::Runtime& rt, TurboModule& self, const jsi::Value* args, size_t) {
    auto* backend = static_cast<LoomExampleModule&>(self).backend(rt);
    auto frame = backend ? backend->measure(static_cast<Tag>(args[0].asNumber())) : std::nullopt;
    if (!frame) {
      return jsi::Value::null();
    }
    jsi::Object result(rt);
    result.setProperty(rt, "x", frame->origin.x);
    result.setProperty(rt, "y", frame->origin.y);
    result.setProperty(rt, "width", frame->size.width);
    result.setProperty(rt, "height", frame->size.height);
    return result;
  }

  static jsi::Value setOpacity(jsi::Runtime& rt, TurboModule& self, const jsi::Value* args, size_t) {
    auto* backend = static_cast<LoomExampleModule&>(self).backend(rt);
    return jsi::Value(backend != nullptr && backend->setOpacity(static_cast<Tag>(args[0].asNumber()), args[1].asNumber()));
  }

  static jsi::Value frames(jsi::Runtime& rt, TurboModule& self, const jsi::Value*, size_t) {
    auto* backend = static_cast<LoomExampleModule&>(self).backend(rt);
    return jsi::Value(backend ? backend->frames() : 0);
  }

  static jsi::Value animate(jsi::Runtime& rt, TurboModule& self, const jsi::Value* args, size_t) {
    auto* backend = static_cast<LoomExampleModule&>(self).backend(rt);
    if (backend == nullptr) {
      return jsi::Value(false);
    }
    auto array = args[0].asObject(rt).asArray(rt);
    std::vector<Tag> tags;
    tags.reserve(array.size(rt));
    for (size_t i = 0; i < array.size(rt); ++i) {
      tags.push_back(static_cast<Tag>(array.getValueAtIndex(rt, i).asNumber()));
    }
    return jsi::Value(backend->animate(rt, tags));
  }

  static jsi::Value animateText(jsi::Runtime& rt, TurboModule& self, const jsi::Value* args, size_t) {
    auto* backend = static_cast<LoomExampleModule&>(self).backend(rt);
    return jsi::Value(
        backend != nullptr && backend->animateText(rt, static_cast<Tag>(args[0].asNumber()), args[1].asNumber()));
  }

  static jsi::Value stopAnimating(jsi::Runtime& rt, TurboModule& self, const jsi::Value*, size_t) {
    if (auto* backend = static_cast<LoomExampleModule&>(self).backend(rt)) {
      backend->stopAnimating();
    }
    return jsi::Value::undefined();
  }

  // publishSine(): a thread of this module publishes a Loom source (`loom::Source`) from C++, with no JavaScript:
  // 0.5 + 0.5 * sin over `periodMs`, about every 8 ms. Any prop bound to the source in JavaScript follows it natively.
  static jsi::Value publishSine(jsi::Runtime& rt, TurboModule& self, const jsi::Value* args, size_t) {
#ifdef LOOM_EXAMPLE_NATIVE_VALUES
    auto& module = static_cast<LoomExampleModule&>(self);
    module.stopPublisher();
    if (!module.nativeValues(rt)) {
      return jsi::Value(false);
    }
    const auto created = loom::Source::create(*module.values_, args[0].asString(rt).utf8(rt), 1);
    if (!created) {
      return jsi::Value(false);
    }
    const auto source = *created;
    const double periodMs = args[1].asNumber();
    module.publishing_ = true;
    module.publisher_ = std::thread([source, periodMs, &running = module.publishing_] {
      const auto start = std::chrono::steady_clock::now();
      while (running) {
        const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        source.set(0, 0.5 + 0.5 * std::sin(elapsed / periodMs * 2 * M_PI));
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
      }
    });
    return jsi::Value(true);
#else
    return jsi::Value(false);
#endif
  }

  static jsi::Value stopPublishing(jsi::Runtime&, TurboModule& self, const jsi::Value*, size_t) {
    static_cast<LoomExampleModule&>(self).stopPublisher();
    return jsi::Value::undefined();
  }

  // readExpression(spec): C++ compiles a native value's expression (`toSpec(value)`) and reads it now, the way a
  // library reads a value on its own frame loop. Null when the expression is malformed or Loom is not the renderer.
  static jsi::Value readExpression(jsi::Runtime& rt, TurboModule& self, const jsi::Value* args, size_t) {
#ifdef LOOM_EXAMPLE_NATIVE_VALUES
    auto& module = static_cast<LoomExampleModule&>(self);
    if (!module.nativeValues(rt)) {
      return jsi::Value::null();
    }
    if (const auto expression = loom::Expression::compile(*module.values_, jsi::dynamicFromValue(rt, args[0]))) {
      return jsi::Value(expression->value());
    }
#endif
    return jsi::Value::null();
  }

  // typedProbe(index): a typed source holds a string and a number chooses between it and a literal, evaluated natively.
  // Returns the chosen value as a string, or null when Loom is not the renderer.
  static jsi::Value typedProbe(jsi::Runtime& rt, TurboModule& self, const jsi::Value* args, size_t) {
#ifdef LOOM_EXAMPLE_NATIVE_VALUES
    auto& module = static_cast<LoomExampleModule&>(self);
    if (!module.nativeValues(rt)) {
      return jsi::Value::null();
    }
    const auto label = loom::ValueSource::create(*module.values_, "loomexample.label", 1);
    const auto index = loom::Source::create(*module.values_, "loomexample.labelIndex", 1);
    if (!label || !index) {
      return jsi::Value::null();
    }
    label->set(0, "from-c++");
    index->set(0, args[0].asNumber());
    const auto chosen = loom::ValueExpression::compile(
        *module.values_,
        folly::dynamic::array(
            "pick",
            folly::dynamic::array("source", index->id(), 0),
            folly::dynamic::array(folly::dynamic::array("const", "literal"), folly::dynamic::array("value", label->id(), 0))));
    if (chosen) {
      const auto value = chosen->value();
      return jsi::String::createFromUtf8(rt, value.isString() ? value.getString() : "");
    }
#endif
    return jsi::Value::null();
  }

  // kindReport(): what the `loomexample.pulse` kind saw: views attached and detached, readers now, changes heard.
  static jsi::Value kindReport(jsi::Runtime& rt, TurboModule& self, const jsi::Value*, size_t) {
    auto report = jsi::Object(rt);
#ifdef LOOM_EXAMPLE_NATIVE_VALUES
    static_cast<LoomExampleModule&>(self).nativeValues(rt);
    const auto& state = *static_cast<LoomExampleModule&>(self).kindState_;
    report.setProperty(rt, "attached", static_cast<double>(state.attached));
    report.setProperty(rt, "detached", static_cast<double>(state.detached));
    report.setProperty(rt, "wanted", static_cast<double>(state.wanted));
    report.setProperty(rt, "heard", static_cast<double>(state.heard));
    report.setProperty(rt, "last", state.last.load());
#endif
    return report;
  }

  void stopPublisher() {
    publishing_ = false;
    if (publisher_.joinable()) {
      publisher_.join();
    }
  }

  std::unique_ptr<Backend> backend_;
  std::atomic<bool> publishing_{false};
  std::thread publisher_;
#ifdef LOOM_EXAMPLE_NATIVE_VALUES
  struct KindState {
    std::atomic<int> attached{0};
    std::atomic<int> detached{0};
    std::atomic<int> wanted{0};
    std::atomic<int> heard{0};
    std::atomic<double> last{-1};
    loom::Subscription observing;
    loom::Subscription demand;
  };
  std::shared_ptr<KindState> kindState_ = std::make_shared<KindState>();
  loom::Subscription kind_;
  std::optional<loom::Runtime> values_;
#endif
};

} // namespace

std::shared_ptr<TurboModule> createLoomExampleModule(std::shared_ptr<CallInvoker> jsInvoker) {
  return std::make_shared<LoomExampleModule>(std::move(jsInvoker));
}

} // namespace loomexample
