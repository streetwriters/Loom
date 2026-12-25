/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomSourceLink.h"

#include <atomic>
#include <mutex>
#include <string>
#include <utility>

#include <folly/json.h>

#include "../core/LoomSources.h"
#include "../host/LoomPlatformTraits.h"

namespace facebook::react {

namespace {

struct ConnectorSlot {
  std::mutex mutex;
  std::shared_ptr<const LoomSourceLink::Connector> connector;
};

ConnectorSlot& connectorSlot() {
  static auto* slot = new ConnectorSlot();
  return *slot;
}

class SourceLink final : public LoomSourceLink, public std::enable_shared_from_this<SourceLink> {
 public:
  explicit SourceLink(uint32_t id) : id_(id) {}

  bool start(jsi::Runtime& runtime, const Connector& connector, const jsi::Value& value) {
    follower_ = connector(runtime, value, weak_from_this());
    if (follower_ == nullptr) {
      return false;
    }
    // The hook keeps the link while something can still read the source.
    token_ = LoomSources::shared().addDemandHook(id_, [self = shared_from_this()](bool) { self->demandChanged(); });
    return true;
  }

  bool wanted() const override {
    return LoomSources::shared().demanded(id_);
  }

  void publish(double value) override {
    LoomSources::shared().publishCollected(id_, value, LoomPlatformTraits::current().onUIThread());
    value_.store(value, std::memory_order_relaxed);
    live_.store(true, std::memory_order_release);
  }

  void stopped() override {
    live_.store(false, std::memory_order_release);
  }

  bool live() const {
    return live_.load(std::memory_order_acquire);
  }

  double value() const {
    return value_.load(std::memory_order_relaxed);
  }

  /** The JavaScript handle is gone. */
  void release() {
    released_.store(true);
    endIfUnused();
  }

 private:
  void demandChanged() {
    follower_->update();
    if (released_.load()) {
      endIfUnused();
    }
  }

  void endIfUnused() {
    if (!wanted() && !ended_.exchange(true)) {
      auto& sources = LoomSources::shared();
      sources.removeDemandHook(token_);
      sources.forget(id_);
    }
  }

  const uint32_t id_;
  uint64_t token_{0};
  std::shared_ptr<Follower> follower_;
  std::atomic<double> value_{0};
  std::atomic<bool> live_{false};
  std::atomic<bool> released_{false};
  std::atomic<bool> ended_{false};
};

class LinkHandle final : public jsi::HostObject {
 public:
  explicit LinkHandle(std::shared_ptr<SourceLink> link) : link_(std::move(link)) {}
  ~LinkHandle() override {
    link_->release();
  }

  jsi::Value get(jsi::Runtime& runtime, const jsi::PropNameID& name) override {
    if (name.utf8(runtime) == "value" && link_->live()) {
      return link_->value();
    }
    return jsi::Value::undefined();
  }

 private:
  std::shared_ptr<SourceLink> link_;
};

class SourceReader final : public LoomSourceReader {
 public:
  explicit SourceReader(std::shared_ptr<LoomSources::Compiled> compiled) : compiled_(std::move(compiled)) {}
  ~SourceReader() override {
    stop();
  }

  double value() const override {
    return LoomSources::shared().valueOf(compiled_);
  }

  void follow(std::function<void(double)> changed) override {
    stop();
    observer_ = LoomSources::shared().observe(
        compiled_, [changed = std::move(changed)](double value) { changed(value); }, /*onUIThread=*/true, /*follow=*/true);
  }

  void stop() override {
    if (observer_ != 0) {
      LoomSources::shared().unobserve(std::exchange(observer_, 0));
    }
  }

 private:
  const std::shared_ptr<LoomSources::Compiled> compiled_;
  uint32_t observer_{0};
};

} // namespace

void LoomSourceReader::afterChanges(std::function<void()> task) {
  LoomSources::afterObservers([task = std::move(task)] { task(); });
}

std::shared_ptr<LoomSourceReader> loomReadSource(const std::string& spec) {
  auto compiled = LoomSources::compile(folly::parseJson(spec));
  return compiled == nullptr ? nullptr : std::make_shared<SourceReader>(std::move(compiled));
}

void loomSetSourceConnector(LoomSourceLink::Connector connector) {
  auto& slot = connectorSlot();
  std::lock_guard lock(slot.mutex);
  slot.connector = connector ? std::make_shared<const LoomSourceLink::Connector>(std::move(connector)) : nullptr;
}

jsi::Value loomLinkSource(jsi::Runtime& runtime, uint32_t sourceId, const jsi::Value& value) {
  std::shared_ptr<const LoomSourceLink::Connector> connector;
  {
    auto& slot = connectorSlot();
    std::lock_guard lock(slot.mutex);
    connector = slot.connector;
  }
  if (connector == nullptr) {
    return jsi::Value::null();
  }
  auto link = std::make_shared<SourceLink>(sourceId);
  if (!link->start(runtime, *connector, value)) {
    return jsi::Value::null();
  }
  return jsi::Object::createFromHostObject(runtime, std::make_shared<LinkHandle>(std::move(link)));
}

} // namespace facebook::react
