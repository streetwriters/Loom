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

namespace reanimated::loom {

using namespace facebook;
using namespace worklets;
using facebook::react::LoomSourceLink;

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

} // namespace reanimated::loom
