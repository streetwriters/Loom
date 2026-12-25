/* Loom adapter for react-native-reanimated. See ../README.md. */

#include <LoomSharedValues.h>

#include <jsi/jsi.h>
#include <react/renderer/loom/binding/LoomSourceLink.h>

#include <glog/logging.h>

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace reanimated::loom {

using namespace facebook;
using namespace worklets;
using facebook::react::LoomSourceLink;
using facebook::react::LoomSourceReader;

namespace {

std::optional<double> numberOf(const jsi::Value &value) {
  if (value.isNumber()) {
    return value.getNumber();
  }
  if (value.isBool()) {
    return value.getBool() ? 1 : 0;
  }
  return std::nullopt;
}

void publish(const std::weak_ptr<LoomSourceLink> &link, const jsi::Value &value) {
  const auto number = numberOf(value);
  if (!number) {
    return;
  }
  if (const auto strongLink = link.lock()) {
    strongLink->publish(*number);
  }
}

/**
 * Follows one shared value. It keeps the value's `Serializable`, never an object of the UI runtime, which can be torn
 * down first.
 */
class SharedValueFollower final : public LoomSourceLink::Follower,
                                  public std::enable_shared_from_this<SharedValueFollower> {
 public:
  SharedValueFollower(
      std::shared_ptr<Serializable> value,
      std::weak_ptr<LoomSourceLink> link,
      std::weak_ptr<WorkletRuntime> uiRuntime,
      std::weak_ptr<UIScheduler> uiScheduler)
      : value_(std::move(value)),
        link_(std::move(link)),
        uiRuntime_(std::move(uiRuntime)),
        uiScheduler_(std::move(uiScheduler)) {}

  void update() override {
    if (const auto scheduler = uiScheduler_.lock()) {
      scheduleOnUI(scheduler, [self = shared_from_this()] { self->sync(); });
    }
  }

 private:
  /** UI thread. */
  void sync() {
    const auto link = link_.lock();
    const bool wanted = link != nullptr && link->wanted();
    const auto workletRuntime = uiRuntime_.lock();
    if (wanted == listening_ || workletRuntime == nullptr) {
      return;
    }
    jsi::Runtime &rt = getJSIRuntimeFromWorkletRuntime(workletRuntime);
    try {
      const auto value = value_->toJSValue(rt).asObject(rt);
      if (wanted) {
        publish(link_, value.getProperty(rt, "value"));
        auto listener = jsi::Function::createFromHostFunction(
            rt,
            jsi::PropNameID::forAscii(rt, "loomFollow"),
            1,
            [weakLink = link_](jsi::Runtime &, const jsi::Value &, const jsi::Value *args, size_t count) {
              if (count > 0) {
                publish(weakLink, args[0]);
              }
              return jsi::Value::undefined();
            });
        value.getPropertyAsFunction(rt, "addListener").callWithThis(rt, value, listenerId_, listener);
      } else {
        value.getPropertyAsFunction(rt, "removeListener").callWithThis(rt, value, listenerId_);
        if (link != nullptr) {
          link->stopped();
        }
      }
      listening_ = wanted;
    } catch (const jsi::JSIException &error) {
      LOG(ERROR) << "Loom: a shared value could not be followed: " << error.what();
    }
  }

  const std::shared_ptr<Serializable> value_;
  const std::weak_ptr<LoomSourceLink> link_;
  const std::weak_ptr<WorkletRuntime> uiRuntime_;
  const std::weak_ptr<UIScheduler> uiScheduler_;
  /** Reanimated's own listeners (its mappers) have positive ids. */
  const double listenerId_{static_cast<double>(--lastListenerId_)};
  static inline std::atomic<int64_t> lastListenerId_{0};
  /** UI thread. */
  bool listening_{false};
};

/** The changes of one update of Loom's sources, given to the UI runtime together. UI thread. */
class NativeValueChanges final : public std::enable_shared_from_this<NativeValueChanges> {
 public:
  NativeValueChanges(
      std::weak_ptr<WorkletRuntime> uiRuntime,
      std::function<void(const std::function<void()> &change)> flush)
      : uiRuntime_(std::move(uiRuntime)), flush_(std::move(flush)) {}

  void add(int32_t reader, double value) {
    changes_.emplace_back(reader, value);
    if (changes_.size() == 1) {
      LoomSourceReader::afterChanges([self = shared_from_this()] { self->flush_([&self] { self->deliver(); }); });
    }
  }

 private:
  void deliver() {
    const auto changes = std::exchange(changes_, {});
    const auto workletRuntime = uiRuntime_.lock();
    if (workletRuntime == nullptr || changes.empty()) {
      return;
    }
    jsi::Runtime &rt = getJSIRuntimeFromWorkletRuntime(workletRuntime);
    jsi::Array values(rt, changes.size() * 2);
    for (size_t i = 0; i < changes.size(); i++) {
      values.setValueAtIndex(rt, i * 2, changes[i].first);
      values.setValueAtIndex(rt, i * 2 + 1, changes[i].second);
    }
    const auto changed = rt.global().getPropertyAsFunction(rt, "__loomSourcesChanged");
    runSyncOnRuntime(workletRuntime, changed, jsi::Value(rt, values));
  }

  const std::weak_ptr<WorkletRuntime> uiRuntime_;
  const std::function<void(const std::function<void()> &change)> flush_;
  std::vector<std::pair<int32_t, double>> changes_;
};

/** One native value on the UI runtime: `id`, `value`, `follow()` and `stop()`. */
class NativeValueReader final : public jsi::HostObject {
 public:
  NativeValueReader(int32_t id, std::shared_ptr<LoomSourceReader> reader, std::shared_ptr<NativeValueChanges> changes)
      : id_(id), reader_(std::move(reader)), changes_(std::move(changes)) {}

  jsi::Value get(jsi::Runtime &rt, const jsi::PropNameID &nameId) override {
    const auto name = nameId.utf8(rt);
    if (name == "value") {
      return reader_->value();
    }
    if (name == "id") {
      return id_;
    }
    if (name == "follow") {
      return function(rt, "follow", [reader = reader_, changes = changes_, id = id_] {
        reader->follow([changes, id](double value) { changes->add(id, value); });
      });
    }
    if (name == "stop") {
      return function(rt, "stop", [reader = reader_] { reader->stop(); });
    }
    return jsi::Value::undefined();
  }

 private:
  static jsi::Value function(jsi::Runtime &rt, const char *name, std::function<void()> body) {
    return jsi::Function::createFromHostFunction(
        rt,
        jsi::PropNameID::forAscii(rt, name),
        0,
        [body = std::move(body)](jsi::Runtime &, const jsi::Value &, const jsi::Value *, size_t) {
          body();
          return jsi::Value::undefined();
        });
  }

  const int32_t id_;
  const std::shared_ptr<LoomSourceReader> reader_;
  const std::shared_ptr<NativeValueChanges> changes_;
};

} // namespace

void connectSharedValues(jsi::Runtime &uiRuntime, const std::shared_ptr<UIScheduler> &uiScheduler) {
  facebook::react::loomSetSourceConnector(
      [uiRuntime = getWeakRuntimeFromJSIRuntime(uiRuntime), uiScheduler = std::weak_ptr<UIScheduler>(uiScheduler)](
          jsi::Runtime &rt,
          const jsi::Value &value,
          std::weak_ptr<LoomSourceLink> link) -> std::shared_ptr<LoomSourceLink::Follower> {
        auto serializable = extractSerializable(rt, value, "[Loom] fromShared() takes a shared value.");
        return std::make_shared<SharedValueFollower>(std::move(serializable), std::move(link), uiRuntime, uiScheduler);
      });
}

void connectNativeValues(
    jsi::Runtime &uiRuntime,
    const std::shared_ptr<UIScheduler> &uiScheduler,
    std::function<void(const std::function<void()> &change)> flush) {
  const auto weakRuntime = getWeakRuntimeFromJSIRuntime(uiRuntime);
  scheduleOnUI(uiScheduler, [weakRuntime, changes = std::make_shared<NativeValueChanges>(weakRuntime, std::move(flush))] {
    const auto workletRuntime = weakRuntime.lock();
    if (workletRuntime == nullptr) {
      return;
    }
    jsi::Runtime &rt = getJSIRuntimeFromWorkletRuntime(workletRuntime);
    auto read = jsi::Function::createFromHostFunction(
        rt,
        jsi::PropNameID::forAscii(rt, "__loomSourceReader"),
        1,
        [changes, nextId = 0](jsi::Runtime &rt, const jsi::Value &, const jsi::Value *args, size_t count) mutable {
          auto reader =
              count > 0 && args[0].isString() ? facebook::react::loomReadSource(args[0].getString(rt).utf8(rt)) : nullptr;
          if (reader == nullptr) {
            throw jsi::JSError(rt, "Loom: toShared() was given an expression this version of Loom cannot read.");
          }
          return jsi::Value(
              rt,
              jsi::Object::createFromHostObject(
                  rt, std::make_shared<NativeValueReader>(++nextId, std::move(reader), changes)));
        });
    rt.global().setProperty(rt, "__loomSourceReader", read);
  });
}

} // namespace reanimated::loom
