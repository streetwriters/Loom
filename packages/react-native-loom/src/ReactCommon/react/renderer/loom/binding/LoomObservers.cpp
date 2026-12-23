/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomBindingInternals.h"
#include "LoomObservers.h"
#include <react/renderer/loom/core/LoomFunction.h>

#if LOOM_RENDERER
#include <react/renderer/loom/binding/LoomBinding.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>
#include <react/renderer/runtimescheduler/RuntimeSchedulerBinding.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/timing/primitives.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <unordered_set>

namespace facebook::react {

namespace {

using Metrics = LoomRenderer::Metrics;

/** What `observe` returns: the target, readable after it has unmounted. */
struct TargetToken : jsi::NativeState {
  explicit TargetToken(LoomBinding::ObservedNode node) : node(std::move(node)) {}
  LoomBinding::ObservedNode node;
};

jsi::Array numbers(jsi::Runtime& rt, std::initializer_list<double> values) {
  jsi::Array out(rt, values.size());
  size_t index = 0;
  for (const auto value : values) {
    out.setValueAtIndex(rt, index++, value);
  }
  return out;
}

jsi::Array rect(jsi::Runtime& rt, const Metrics& m) {
  return numbers(rt, {m.x, m.y, m.width, m.height});
}

/** A module whose methods are host functions, made once each (`TurboModule::get` caches them). */
class ObserverModule : public TurboModule, public std::enable_shared_from_this<ObserverModule> {
 public:
  using TurboModule::TurboModule;

  jsi::Value create(jsi::Runtime& rt, const jsi::PropNameID& name) override {
    const auto method = name.utf8(rt);
    if (!has(method)) {
      return jsi::Value::undefined();
    }
    return loomHostFunction(
        rt, name, 2, [this, method](jsi::Runtime& runtime, const jsi::Value&, const jsi::Value* args, size_t count) {
          return call(runtime, method, args, count);
        });
  }

 protected:
  virtual bool has(const std::string& method) const = 0;
  virtual jsi::Value call(jsi::Runtime& rt, const std::string& method, const jsi::Value* args, size_t count) = 0;

  std::shared_ptr<LoomBinding> binding(jsi::Runtime& rt) {
    auto found = binding_.lock();
    if (found == nullptr) {
      found = std::dynamic_pointer_cast<LoomBinding>(UIManagerBinding::getBinding(rt));
      binding_ = found;
    }
    return found;
  }

  static std::shared_ptr<RuntimeScheduler> scheduler(jsi::Runtime& rt) {
    const auto found = RuntimeSchedulerBinding::getBinding(rt);
    return found == nullptr ? nullptr : found->getRuntimeScheduler();
  }

  LoomBinding::ObservedNode node(jsi::Runtime& rt, const jsi::Value& reference) {
    const auto owner = binding(rt);
    auto found = owner == nullptr ? std::nullopt : owner->observedNode(rt, reference);
    if (!found) {
      throw jsi::JSError(rt, "The observed node is not mounted");
    }
    return *found;
  }

  static jsi::Object token(jsi::Runtime& rt, const LoomBinding::ObservedNode& node) {
    jsi::Object out(rt);
    out.setNativeState(rt, std::make_shared<TargetToken>(node));
    return out;
  }

  static Tag tagOf(jsi::Runtime& rt, const jsi::Value& value) {
    const auto state = value.isObject() ? value.asObject(rt).getNativeState<TargetToken>(rt) : nullptr;
    return state == nullptr ? 0 : state->node.tag;
  }

  std::weak_ptr<LoomBinding> binding_;
};

#pragma mark - ResizeObserver

class ResizeObserverModule final : public ObserverModule, public RuntimeSchedulerResizeObserverDelegate {
 public:
  explicit ResizeObserverModule(std::shared_ptr<CallInvoker> invoker)
      : ObserverModule("NativeResizeObserverCxx", std::move(invoker)) {}

  void runResizeObservations(jsi::Runtime& rt) override {
    // A callback may commit synchronously and get here again: its changes are the next round's.
    if (running_ || targets_.empty()) {
      return;
    }
    running_ = true;
    struct Reset {
      bool& flag;
      ~Reset() {
        flag = false;
      }
    } reset{running_};

    size_t depth = 0;
    bool skipped = false;
    while (true) {
      auto active = gather(rt, depth, skipped);
      if (active.empty()) {
        break;
      }
      size_t shallowest = active.front().depth;
      for (auto& entry : active) {
        shallowest = std::min(shallowest, entry.depth);
        records_.push_back(std::move(entry));
      }
      if (!notify(rt, false)) {
        break;
      }
      depth = shallowest;
    }
    if (skipped) {
      notify(rt, true);
    }
  }

 private:
  enum class Box { Content, Border, DevicePixel };
  struct Target {
    int observer;
    LoomBinding::ObservedNode node;
    Box box;
    std::optional<std::pair<float, float>> reported;
  };
  struct Record {
    int observer;
    LoomBinding::ObservedNode node;
    LoomRenderer::ObservedBox box;
    size_t depth;
  };

  bool has(const std::string& m) const override {
    return m == "observe" || m == "unobserve" || m == "connect" || m == "disconnect" || m == "takeRecords";
  }

  jsi::Value call(jsi::Runtime& rt, const std::string& method, const jsi::Value* args, size_t /*count*/) override {
    if (method == "observe") {
      const auto options = args[0].asObject(rt);
      const auto target = node(rt, options.getProperty(rt, "targetShadowNode"));
      const auto box = options.getProperty(rt, "box");
      const auto name = box.isString() ? box.asString(rt).utf8(rt) : std::string();
      targets_.push_back(
          {static_cast<int>(options.getProperty(rt, "resizeObserverId").asNumber()),
           target,
           name == "border-box"                     ? Box::Border
               : name == "device-pixel-content-box" ? Box::DevicePixel
                                                    : Box::Content,
           std::nullopt});
      dirty_->store(true);
      return token(rt, target);
    }
    if (method == "unobserve") {
      const auto observer = static_cast<int>(args[0].asNumber());
      const auto tag = tagOf(rt, args[1]);
      const auto matches = [&](const auto& item) { return item.observer == observer && item.node.tag == tag; };
      std::erase_if(targets_, matches);
      std::erase_if(records_, matches);
      return jsi::Value::undefined();
    }
    if (method == "connect") {
      notify_ = std::make_shared<jsi::Function>(args[0].asObject(rt).asFunction(rt));
      const auto runtimeScheduler = scheduler(rt);
      const auto owner = binding(rt);
      if (runtimeScheduler != nullptr && owner != nullptr) {
        runtimeScheduler->setResizeObserverDelegate(this);
        // A layout React did not ask for (a rotation, native props) has no JavaScript task to report it from.
        owner->observerSignals().setComputed(
            [dirty = dirty_, weak = std::weak_ptr<RuntimeScheduler>(runtimeScheduler)](SurfaceId) {
              if (dirty->exchange(true)) {
                return;
              }
              if (const auto target = weak.lock()) {
                target->scheduleTask(SchedulerPriority::NormalPriority, [](jsi::Runtime&) {});
              }
            });
      }
      return jsi::Value::undefined();
    }
    if (method == "disconnect") {
      if (const auto runtimeScheduler = scheduler(rt)) {
        runtimeScheduler->setResizeObserverDelegate(nullptr);
      }
      if (const auto owner = binding(rt)) {
        owner->observerSignals().setComputed(nullptr);
      }
      notify_ = nullptr;
      targets_.clear();
      records_.clear();
      return jsi::Value::undefined();
    }
    auto records = std::exchange(records_, {});
    jsi::Array out(rt, records.size());
    for (size_t i = 0; i < records.size(); ++i) {
      const auto& [observer, target, box, depth] = records[i];
      jsi::Object entry(rt);
      entry.setProperty(rt, "resizeObserverId", observer);
      entry.setProperty(rt, "targetInstanceHandle", target.instanceHandle(rt));
      entry.setProperty(
          rt, "contentRect", numbers(rt, {box.paddingLeft, box.paddingTop, box.contentWidth, box.contentHeight}));
      entry.setProperty(rt, "borderBoxSize", numbers(rt, {box.width, box.height}));
      entry.setProperty(rt, "contentBoxSize", numbers(rt, {box.contentWidth, box.contentHeight}));
      const auto device = observedSize(Box::DevicePixel, box);
      entry.setProperty(rt, "devicePixelContentBoxSize", numbers(rt, {device.first, device.second}));
      out.setValueAtIndex(rt, i, entry);
    }
    return out;
  }

  static std::pair<float, float> observedSize(Box kind, const LoomRenderer::ObservedBox& box) {
    switch (kind) {
      case Box::Border:
        return {box.width, box.height};
      case Box::DevicePixel:
        return {
            std::round(box.contentWidth * box.pointScaleFactor), std::round(box.contentHeight * box.pointScaleFactor)};
      case Box::Content:
        return {box.contentWidth, box.contentHeight};
    }
  }

  /** The targets whose observed box changed, deeper than `depth`, by observer and then in `observe` order. */
  std::vector<Record> gather(jsi::Runtime& rt, size_t depth, bool& skipped) {
    std::vector<Record> active;
    const auto owner = binding(rt);
    if (owner == nullptr) {
      return active;
    }
    owner->readComputedLayout([&] {
      // Cleared once the layout of every submitted commit is in: what comes later sets it again.
      if (!dirty_->exchange(false)) {
        return;
      }
      // A stopped surface has nothing left to report.
      std::erase_if(targets_, [&](const auto& target) {
        return owner->observedRenderer(target.node.surface) == nullptr;
      });
      for (auto& target : targets_) {
        const auto box = owner->observedRenderer(target.node.surface)->observedBox(target.node.tag);
        const auto size = observedSize(target.box, box);
        if (target.reported == size) {
          continue;
        }
        const auto targetDepth = box.connected ? box.depth : 1;
        if (targetDepth <= depth) {
          skipped = true;
          dirty_->store(true);
          continue;
        }
        target.reported = size;
        active.push_back({target.observer, target.node, box, targetDepth});
      }
    });
    std::stable_sort(
        active.begin(), active.end(), [](const auto& a, const auto& b) { return a.observer < b.observer; });
    return active;
  }

  bool notify(jsi::Runtime& rt, bool loopError) {
    // A callback may disconnect the last observer while this runs.
    const auto callback = notify_;
    if (callback == nullptr) {
      return false;
    }
    callback->call(rt, loopError);
    return true;
  }

  std::vector<Target> targets_;
  std::vector<Record> records_;
  std::shared_ptr<jsi::Function> notify_;
  /** A layout ran, or a target was added, since the last gather. Set from any thread. */
  std::shared_ptr<std::atomic<bool>> dirty_{std::make_shared<std::atomic<bool>>(false)};
  bool running_{false};
};

#pragma mark - IntersectionObserver

class IntersectionObserverModule final : public ObserverModule {
 public:
  explicit IntersectionObserverModule(std::shared_ptr<CallInvoker> invoker)
      : ObserverModule("NativeIntersectionObserverCxx", std::move(invoker)) {}

  ~IntersectionObserverModule() override {
    LoomObserverSignals::removeScrollListener(this);
  }

 private:
  struct Margin {
    float value{0};
    bool percent{false};
  };
  struct State {
    bool intersecting{false};
    float threshold{-1};
    float rootThreshold{-1};
    bool operator==(const State&) const = default;
  };
  struct Target {
    int observer;
    LoomBinding::ObservedNode node;
    std::optional<LoomBinding::ObservedNode> root;
    std::vector<float> thresholds;
    std::optional<std::vector<float>> rootThresholds;
    std::optional<std::array<Margin, 4>> margins;
    std::optional<State> state;
  };
  struct Record {
    int observer;
    LoomBinding::ObservedNode node;
    Metrics target;
    Metrics root;
    Metrics intersection;
    bool intersecting;
    double time;
  };
  /** What other threads may touch: whether a pass is queued and the scroll views that matter to one. */
  struct Shared {
    std::mutex mutex;
    bool queued{false};
    HighResTimeStamp time;
    std::unordered_set<Tag> scrollTags;
  };

  bool has(const std::string& m) const override {
    return m == "observeV2" || m == "unobserveV2" || m == "connect" || m == "disconnect" || m == "takeRecords";
  }

  jsi::Value call(jsi::Runtime& rt, const std::string& method, const jsi::Value* args, size_t /*count*/) override {
    if (method == "observeV2") {
      const auto options = args[0].asObject(rt);
      Target target;
      target.observer = static_cast<int>(options.getProperty(rt, "intersectionObserverId").asNumber());
      target.node = node(rt, options.getProperty(rt, "targetShadowNode"));
      if (const auto root = options.getProperty(rt, "rootShadowNode"); root.isObject()) {
        target.root = node(rt, root);
      }
      target.thresholds = floats(rt, options.getProperty(rt, "thresholds")).value_or(std::vector<float>{});
      target.rootThresholds = floats(rt, options.getProperty(rt, "rootThresholds"));
      if (const auto margin = options.getProperty(rt, "rootMargin"); margin.isString()) {
        target.margins = parseMargins(margin.asString(rt).utf8(rt));
      }
      auto out = token(rt, target.node);
      const auto surface = target.node.surface;
      targets_.push_back(std::move(target));
      // The first notification follows the mount of what is committed so far.
      if (const auto owner = binding(rt)) {
        owner->afterMounted(surface, [post = post_] { post(HighResTimeStamp::now()); });
      }
      return out;
    }
    if (method == "unobserveV2") {
      const auto observer = static_cast<int>(args[0].asNumber());
      const auto tag = tagOf(rt, args[1]);
      const auto matches = [&](const auto& item) { return item.observer == observer && item.node.tag == tag; };
      std::erase_if(targets_, matches);
      std::erase_if(records_, matches);
      return jsi::Value::undefined();
    }
    if (method == "connect") {
      notify_ = std::make_shared<jsi::Function>(args[0].asObject(rt).asFunction(rt));
      connect(rt);
      return jsi::Value::undefined();
    }
    if (method == "disconnect") {
      if (const auto owner = binding(rt)) {
        owner->observerSignals().setMounted(nullptr);
      }
      LoomObserverSignals::removeScrollListener(this);
      notify_ = nullptr;
      targets_.clear();
      records_.clear();
      return jsi::Value::undefined();
    }
    auto records = std::exchange(records_, {});
    jsi::Array out(rt, records.size());
    for (size_t i = 0; i < records.size(); ++i) {
      const auto& record = records[i];
      jsi::Object entry(rt);
      entry.setProperty(rt, "intersectionObserverId", record.observer);
      entry.setProperty(rt, "targetInstanceHandle", record.node.instanceHandle(rt));
      entry.setProperty(rt, "targetRect", rect(rt, record.target));
      entry.setProperty(rt, "rootRect", rect(rt, record.root));
      entry.setProperty(rt, "intersectionRect", rect(rt, record.intersection));
      entry.setProperty(rt, "isIntersectingAboveThresholds", record.intersecting);
      entry.setProperty(rt, "time", record.time);
      out.setValueAtIndex(rt, i, entry);
    }
    return out;
  }

  void connect(jsi::Runtime& rt) {
    const auto owner = binding(rt);
    if (owner == nullptr) {
      return;
    }
    const std::weak_ptr<ObserverModule> weak = weak_from_this();
    post_ = [shared = shared_, weak, invoker = jsInvoker_](HighResTimeStamp time) {
      {
        std::lock_guard lock(shared->mutex);
        if (shared->queued) {
          return;
        }
        shared->queued = true;
        shared->time = time;
      }
      invoker->invokeAsync([weak](jsi::Runtime& runtime) {
        if (const auto module = std::static_pointer_cast<IntersectionObserverModule>(weak.lock())) {
          module->update(runtime);
        }
      });
    };
    owner->observerSignals().setMounted([post = post_](SurfaceId) { post(HighResTimeStamp::now()); });
    LoomObserverSignals::addScrollListener(this, [shared = shared_, post = post_](Tag scrollTag) {
      {
        std::lock_guard lock(shared->mutex);
        if (shared->queued || !shared->scrollTags.contains(scrollTag)) {
          return;
        }
      }
      post(HighResTimeStamp::now());
    });
  }

  void update(jsi::Runtime& rt) {
    HighResTimeStamp time;
    {
      std::lock_guard lock(shared_->mutex);
      shared_->queued = false;
      time = shared_->time;
    }
    const auto owner = binding(rt);
    if (owner == nullptr || targets_.empty()) {
      return;
    }
    // The scroll offsets of every scroll view around a target, in one read made without the compute gate.
    std::unordered_map<SurfaceId, std::vector<Tag>> scrollTags;
    owner->readComputedLayout([&] {
      for (const auto& target : targets_) {
        if (const auto renderer = owner->observedRenderer(target.node.surface)) {
          renderer->collectScrollAncestors(target.node.tag, scrollTags[target.node.surface]);
        }
      }
    });
    TagMap<std::pair<float, float>> offsets;
    std::unordered_set<Tag> allScrollTags;
    for (auto& [surface, tags] : scrollTags) {
      std::sort(tags.begin(), tags.end());
      tags.erase(std::unique(tags.begin(), tags.end()), tags.end());
      const auto renderer = owner->observedRenderer(surface);
      if (tags.empty() || renderer == nullptr) {
        continue;
      }
      const auto values = renderer->readScrollOffsets(tags);
      for (size_t i = 0; i < tags.size() && i < values.size(); ++i) {
        offsets[tags[i]] = values[i];
      }
      allScrollTags.insert(tags.begin(), tags.end());
    }
    {
      std::lock_guard lock(shared_->mutex);
      shared_->scrollTags = std::move(allScrollTags);
    }
    owner->readComputedLayout([&] {
      for (auto& target : targets_) {
        observe(*owner, target, offsets, time.toDOMHighResTimeStamp());
      }
    });
    if (!records_.empty() && notify_ != nullptr) {
      const auto callback = notify_;
      callback->call(rt);
    }
  }

  void observe(
      LoomBinding& owner,
      Target& target,
      const TagMap<std::pair<float, float>>& offsets,
      double time) {
    const auto renderer = owner.observedRenderer(target.node.surface);
    Metrics root;
    Metrics box;
    Metrics intersection;
    State state;
    if (renderer != nullptr) {
      const auto viewport = owner.viewportOffset(target.node.surface);
      const auto place = [&](Metrics& metrics) {
        metrics.x += viewport.first;
        metrics.y += viewport.second;
      };
      const auto rootTag = target.root ? target.root->tag : renderer->rootTag();
      const bool hasRoot = renderer->observedRect(rootTag, 0, false, offsets, root);
      const bool hasBox = renderer->observedRect(target.node.tag, 0, false, offsets, box);
      if (hasRoot) {
        place(root);
      }
      if (hasBox) {
        place(box);
      }
      const auto unscaledRoot = root;
      if (target.margins) {
        const auto& m = *target.margins;
        const auto inset = [](const Margin& margin, float length) {
          return margin.percent ? margin.value / 100 * length : margin.value;
        };
        const auto top = inset(m[0], unscaledRoot.height);
        const auto right = inset(m[1], unscaledRoot.width);
        const auto bottom = inset(m[2], unscaledRoot.height);
        const auto left = inset(m[3], unscaledRoot.width);
        root = {root.x - left, root.y - top, root.width + left + right, root.height + top + bottom};
      }
      Metrics clipped;
      if (hasRoot && hasBox &&
          renderer->observedRect(target.node.tag, target.root ? rootTag : 0, true, offsets, clipped)) {
        if (target.root) {
          clipped.x += unscaledRoot.x;
          clipped.y += unscaledRoot.y;
        } else {
          place(clipped);
        }
        const auto left = std::max(root.x, clipped.x);
        const auto top = std::max(root.y, clipped.y);
        const auto right = std::min(root.x + root.width, clipped.x + clipped.width);
        const auto bottom = std::min(root.y + root.height, clipped.y + clipped.height);
        // Boxes that only touch do intersect, with no area.
        if (right >= left && bottom >= top) {
          intersection = {left, top, right - left, bottom - top};
          // Adding offsets rounds: a target shown whole has its own size, so its ratio is exactly 1.
          if (std::abs(intersection.width - box.width) < kSameEdge) {
            intersection.width = box.width;
          }
          if (std::abs(intersection.height - box.height) < kSameEdge) {
            intersection.height = box.height;
          }
          const auto area = intersection.width * intersection.height;
          const auto crossed = [area](const Metrics& of, const std::vector<float>& thresholds) {
            const auto whole = of.width * of.height;
            const auto ratio = whole == 0 ? 0 : area / whole;
            float highest = -1;
            for (const auto threshold : thresholds) {
              highest = ratio >= threshold ? threshold : highest;
            }
            return highest;
          };
          const auto threshold = crossed(box, target.thresholds);
          const auto rootThreshold = target.rootThresholds ? crossed(root, *target.rootThresholds) : -1;
          if (threshold != -1 || rootThreshold != -1) {
            state = {true, threshold, rootThreshold};
          }
        }
      }
    }
    if (target.state == state) {
      return;
    }
    target.state = state;
    records_.push_back({target.observer, target.node, box, root, intersection, state.intersecting, time});
  }

  static constexpr float kSameEdge = 0.01f;

  static std::optional<std::vector<float>> floats(jsi::Runtime& rt, const jsi::Value& value) {
    if (!value.isObject()) {
      return std::nullopt;
    }
    const auto array = value.asObject(rt).asArray(rt);
    std::vector<float> out(array.size(rt));
    for (size_t i = 0; i < out.size(); ++i) {
      out[i] = static_cast<float>(array.getValueAtIndex(rt, i).asNumber());
    }
    return out;
  }

  /** "top right bottom left", each "Npx" or "N%", as JavaScript normalizes it. */
  static std::optional<std::array<Margin, 4>> parseMargins(const std::string& text) {
    std::array<Margin, 4> out;
    const char* at = text.c_str();
    for (auto& margin : out) {
      char* end = nullptr;
      margin.value = std::strtof(at, &end);
      if (end == at) {
        return std::nullopt;
      }
      margin.percent = *end == '%';
      at = end;
      while (*at != '\0' && *at != ' ') {
        ++at;
      }
    }
    return out;
  }

  std::vector<Target> targets_;
  std::vector<Record> records_;
  std::shared_ptr<jsi::Function> notify_;
  std::shared_ptr<Shared> shared_{std::make_shared<Shared>()};
  LoomFunction<void(HighResTimeStamp)> post_{[](HighResTimeStamp) {}};
};

#pragma mark - MutationObserver

class MutationObserverModule final : public ObserverModule {
 public:
  explicit MutationObserverModule(std::shared_ptr<CallInvoker> invoker)
      : ObserverModule("NativeMutationObserverCxx", std::move(invoker)) {}

 private:
  struct Target {
    int observer;
    LoomBinding::ObservedNode node;
    bool subtree;
  };
  struct Child {
    Tag tag;
    InstanceHandle::Shared handle;
  };
  /** A parent the commit edits, as it was before. */
  struct Parent {
    Tag tag;
    InstanceHandle::Shared handle;
    std::vector<Child> children;
    std::vector<int> observers;
  };

  bool has(const std::string& m) const override {
    return m == "observe" || m == "unobserveAll" || m == "connect" || m == "disconnect" || m == "takeRecords";
  }

  jsi::Value call(jsi::Runtime& rt, const std::string& method, const jsi::Value* args, size_t /*count*/) override {
    if (method == "observe") {
      const auto options = args[0].asObject(rt);
      const auto observer = static_cast<int>(options.getProperty(rt, "mutationObserverId").asNumber());
      const auto target = node(rt, options.getProperty(rt, "targetShadowNode"));
      const auto subtree = options.getProperty(rt, "subtree").asBool();
      for (auto& existing : targets_) {
        if (existing.observer == observer && existing.node.tag == target.tag) {
          existing.subtree = subtree;
          return jsi::Value::undefined();
        }
      }
      targets_.push_back({observer, target, subtree});
      return jsi::Value::undefined();
    }
    if (method == "unobserveAll") {
      const auto observer = static_cast<int>(args[0].asNumber());
      std::erase_if(targets_, [&](const auto& target) { return target.observer == observer; });
      return jsi::Value::undefined();
    }
    if (method == "connect") {
      notify_ = std::make_shared<jsi::Function>(args[0].asObject(rt).asFunction(rt));
      publicInstance_ = std::make_shared<jsi::Function>(args[1].asObject(rt).asFunction(rt));
      if (const auto owner = binding(rt)) {
        owner->observerSignals().commit = {
            [this](SurfaceId surface, const std::vector<Tag>& parents) { beforeCommit(surface, parents); },
            [this](jsi::Runtime& runtime, SurfaceId surface) { afterCommit(runtime, surface); }};
      }
      return jsi::Value::undefined();
    }
    if (method == "disconnect") {
      if (const auto owner = binding(rt)) {
        owner->observerSignals().commit = {};
      }
      notify_ = nullptr;
      publicInstance_ = nullptr;
      targets_.clear();
      edited_.clear();
      return jsi::Value::undefined();
    }
    notified_ = false;
    auto records = std::exchange(records_, {});
    jsi::Array out(rt, records.size());
    for (size_t i = 0; i < records.size(); ++i) {
      out.setValueAtIndex(rt, i, std::move(records[i]));
    }
    return out;
  }

  static std::vector<Child> childrenOf(const LoomRenderer& renderer, Tag parent) {
    std::vector<Child> out;
    for (const auto tag : renderer.childrenOf(parent)) {
      out.push_back({tag, renderer.instanceHandle(tag)});
    }
    return out;
  }

  void beforeCommit(SurfaceId surface, const std::vector<Tag>& parents) {
    edited_.clear();
    const auto owner = binding_.lock();
    const bool observed = std::any_of(
        targets_.begin(), targets_.end(), [&](const auto& target) { return target.node.surface == surface; });
    if (owner == nullptr || !observed || parents.empty()) {
      return;
    }
    owner->readComputedLayout([&] {
      const auto renderer = owner->observedRenderer(surface);
      if (renderer == nullptr) {
        return;
      }
      std::unordered_set<Tag> seen;
      for (const auto tag : parents) {
        // A parent this commit creates is reported by its own parent.
        if (!seen.insert(tag).second || !renderer->isConnected(tag)) {
          continue;
        }
        Parent parent{tag, renderer->instanceHandle(tag), {}, {}};
        for (const auto& target : targets_) {
          bool within = target.node.tag == tag;
          for (auto at = tag; !within && target.subtree && at != 0;) {
            at = renderer->parentOf(at);
            within = at == target.node.tag;
          }
          if (within &&
              std::find(parent.observers.begin(), parent.observers.end(), target.observer) == parent.observers.end()) {
            parent.observers.push_back(target.observer);
          }
        }
        if (!parent.observers.empty()) {
          parent.children = childrenOf(*renderer, tag);
          edited_.push_back(std::move(parent));
        }
      }
      // Descendants before the nodes that contain them, otherwise in document order.
      std::stable_sort(edited_.begin(), edited_.end(), [&](const auto& a, const auto& b) {
        const auto position = renderer->compareDocumentPosition(a.tag, b.tag);
        constexpr unsigned kContains = 0x08;
        constexpr unsigned kContainedBy = 0x10;
        constexpr unsigned kFollowing = 0x04;
        return (position & kContains) != 0 ||
            ((position & kContainedBy) == 0 && (position & kFollowing) != 0);
      });
    });
  }

  void afterCommit(jsi::Runtime& rt, SurfaceId surface) {
    if (edited_.empty()) {
      return;
    }
    const auto edited = std::exchange(edited_, {});
    struct Change {
      const Parent* parent;
      std::vector<Child> added;
      std::vector<Child> removed;
    };
    std::vector<Change> changes;
    const auto owner = binding(rt);
    if (owner == nullptr) {
      return;
    }
    owner->readComputedLayout([&] {
      const auto renderer = owner->observedRenderer(surface);
      if (renderer == nullptr) {
        return;
      }
      for (const auto& parent : edited) {
        if (!renderer->isConnected(parent.tag)) {
          continue;
        }
        const auto now = childrenOf(*renderer, parent.tag);
        const auto missingFrom = [](const std::vector<Child>& from, const std::vector<Child>& in) {
          std::unordered_set<Tag> tags;
          for (const auto& child : in) {
            tags.insert(child.tag);
          }
          std::vector<Child> out;
          for (const auto& child : from) {
            if (!tags.contains(child.tag)) {
              out.push_back(child);
            }
          }
          return out;
        };
        Change change{&parent, missingFrom(now, parent.children), missingFrom(parent.children, now)};
        if (!change.added.empty() || !change.removed.empty()) {
          changes.push_back(std::move(change));
        }
      }
    });
    // The public instances are taken now: React drops its references to removed nodes after this commit.
    const auto instances = [&](const std::vector<Child>& children) {
      jsi::Array out(rt, children.size());
      for (size_t i = 0; i < children.size(); ++i) {
        out.setValueAtIndex(rt, i, publicInstance(rt, children[i].handle));
      }
      return out;
    };
    for (const auto& change : changes) {
      for (const auto observer : change.parent->observers) {
        jsi::Object record(rt);
        record.setProperty(rt, "mutationObserverId", observer);
        record.setProperty(rt, "target", publicInstance(rt, change.parent->handle));
        record.setProperty(rt, "addedNodes", instances(change.added));
        record.setProperty(rt, "removedNodes", instances(change.removed));
        records_.emplace_back(rt, record);
      }
    }
    if (!records_.empty() && !notified_ && notify_ != nullptr) {
      notified_ = true;
      rt.queueMicrotask(*notify_);
    }
  }

  jsi::Value publicInstance(jsi::Runtime& rt, const InstanceHandle::Shared& handle) {
    if (handle == nullptr || publicInstance_ == nullptr) {
      return jsi::Value::null();
    }
    const auto value = handle->getInstanceHandle(rt);
    return value.isObject() ? publicInstance_->call(rt, value) : jsi::Value::null();
  }

  std::vector<Target> targets_;
  std::vector<Parent> edited_;
  std::vector<jsi::Value> records_;
  std::shared_ptr<jsi::Function> notify_;
  std::shared_ptr<jsi::Function> publicInstance_;
  bool notified_{false};
};

} // namespace

std::shared_ptr<TurboModule> loomObserverModule(
    const std::string& name,
    const std::shared_ptr<CallInvoker>& jsInvoker) {
  if (name == "NativeResizeObserverCxx") {
    return std::make_shared<ResizeObserverModule>(jsInvoker);
  }
  if (name == "NativeIntersectionObserverCxx") {
    return std::make_shared<IntersectionObserverModule>(jsInvoker);
  }
  if (name == "NativeMutationObserverCxx") {
    return std::make_shared<MutationObserverModule>(jsInvoker);
  }
  return nullptr;
}

} // namespace facebook::react
#endif // LOOM_RENDERER
