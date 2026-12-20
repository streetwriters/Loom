/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomEventManager.h"

#include <optional>

#include <algorithm>

#include "../core/LoomMarks.h"
#include "../core/LoomRenderer.h"

#include <jsi/JSIDynamic.h>
#include <react/renderer/core/DynamicEventPayload.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>
#include <react/renderer/core/ShadowNodeFamily.h>
#include <react/renderer/core/EventQueueProcessor.h>
#include <react/renderer/core/EventBeat.h>
#include <react/renderer/loom/host/LoomPlatformTraits.h>
#include "../worker/LoomWorkerProfile.h"

#include <mutex>
#include <unordered_set>
#include <utility>
namespace facebook::react {

namespace {
/**
 * Fabric builds the payload of its own layout events as a `jsi::Object` in a fixed key order (`ViewEventEmitter::onLayout`,
 * `ParagraphEventEmitter::onTextLayout`); a `folly::dynamic` object iterates in hash order, which `Object.keys` and
 * `JSON.stringify` can see. This writes those events' keys in Fabric's order.
 */
constexpr const char* kLayoutKeyOrder[] = {
    "layout", "lines", "text", "x", "y", "width", "height", "descender", "capHeight", "ascender", "xHeight"};

jsi::Value orderedValueFromDynamic(jsi::Runtime& runtime, const folly::dynamic& value) {
  if (value.isArray()) {
    auto array = jsi::Array(runtime, value.size());
    for (size_t index = 0; index < value.size(); ++index) {
      array.setValueAtIndex(runtime, index, orderedValueFromDynamic(runtime, value[index]));
    }
    return jsi::Value(runtime, std::move(array));
  }
  if (!value.isObject()) {
    return jsi::valueFromDynamic(runtime, value);
  }
  auto object = jsi::Object(runtime);
  size_t written = 0;
  for (const char* key : kLayoutKeyOrder) {
    if (const auto* entry = value.get_ptr(key); entry != nullptr) {
      object.setProperty(runtime, key, orderedValueFromDynamic(runtime, *entry));
      ++written;
    }
  }
  if (written < value.size()) {
    for (const auto& entry : value.items()) {
      const auto& name = entry.first.getString();
      if (std::find_if(std::begin(kLayoutKeyOrder), std::end(kLayoutKeyOrder), [&](const char* known) {
            return name == known;
          }) == std::end(kLayoutKeyOrder)) {
        object.setProperty(runtime, name.c_str(), orderedValueFromDynamic(runtime, entry.second));
      }
    }
  }
  return jsi::Value(runtime, std::move(object));
}

struct LayoutEventPayload : DynamicEventPayload {
  using DynamicEventPayload::DynamicEventPayload;
  jsi::Value asJSIValue(jsi::Runtime& runtime) const override {
    return orderedValueFromDynamic(runtime, payload_);
  }
};

SharedEventPayload payloadFor(const std::string& type, folly::dynamic&& payload) {
  if (type == "topLayout" || type == "topTextLayout") {
    return std::make_shared<LayoutEventPayload>(std::move(payload));
  }
  return DynamicEventPayload::create(std::move(payload));
}
} // namespace

LoomEventManager::LoomEventManager(
    EventDispatcher::Shared eventDispatcher)
    : eventDispatcher_(std::move(eventDispatcher)) {
  std::lock_guard lock(instanceMutex_);
  instance_ = this;
}

std::mutex LoomEventManager::instanceMutex_;
LoomEventManager* LoomEventManager::instance_ = nullptr;

SharedTouchEventEmitter LoomEventManager::touchEmitter(SurfaceId surfaceId, Tag tag) {
  std::lock_guard lock(instanceMutex_);
  if (instance_ == nullptr) {
    return nullptr;
  }
  SharedEventTarget target;
  {
    std::lock_guard targets(instance_->targetsMutex_);
    const auto entry = instance_->targets_.find(key(surfaceId, tag));
    if (entry == instance_->targets_.end()) {
      return nullptr;
    }
    target = entry->second;
  }
  return std::make_shared<const TouchEventEmitter>(std::move(target), instance_->eventDispatcher_);
}

LoomEventManager::~LoomEventManager() {
  {
    std::lock_guard lock(instanceMutex_);
    if (instance_ == this) {
      instance_ = nullptr;
    }
  }
  std::unordered_set<uint64_t> ownedTargets;
  {
    std::lock_guard lock(targetsMutex_);
    ownedTargets.reserve(targets_.size());
    for (const auto& entry : targets_) {
      ownedTargets.insert(entry.first);
    }
    targets_.clear();
  }
  std::lock_guard lock(pointerCaptureMutex_);
  for (auto iterator = pointerCaptureTargets_.begin();
       iterator != pointerCaptureTargets_.end();) {
    if (ownedTargets.count(iterator->second) != 0) {
      iterator = pointerCaptureTargets_.erase(iterator);
    } else {
      ++iterator;
    }
  }
}

std::unordered_map<uint64_t, uint64_t>
    LoomEventManager::pointerCaptureTargets_;
std::unordered_map<uint64_t, uint64_t> LoomEventManager::activeCaptureTargets_;
std::unordered_map<uint64_t, int32_t> LoomEventManager::activePointers_;
std::mutex LoomEventManager::pointerCaptureMutex_;
#ifdef __ANDROID__
std::atomic<bool> LoomEventManager::appliesPointerCapture_{false};
#else
std::atomic<bool> LoomEventManager::appliesPointerCapture_{true};
#endif
void LoomEventManager::setAppliesPointerCapture(bool applies) {
  appliesPointerCapture_ = applies;
}
std::unordered_map<uint64_t, std::vector<LoomEventManager::DeferredEvent>>
    LoomEventManager::deferred_;
std::mutex LoomEventManager::deferredMutex_;
std::unordered_map<uint64_t, LoomEventManager::PendingTap> LoomEventManager::taps_;

uint64_t LoomEventManager::key(SurfaceId surfaceId, Tag tag) {
  return (static_cast<uint64_t>(static_cast<uint32_t>(surfaceId)) << 32) |
      static_cast<uint32_t>(tag);
}

void LoomEventManager::registerTarget(
    SurfaceId surfaceId,
    Tag tag,
    InstanceHandle::Shared instanceHandle) {
  if (instanceHandle == nullptr) {
    return;
  }
  auto target = std::make_shared<EventTarget>(instanceHandle, surfaceId);
  target->setEnabled(true);
  const auto targetKey = key(surfaceId, tag);
  {
    std::lock_guard lock(targetsMutex_);
    targets_[targetKey] = target;
  }
  // A replayed node may have emitted an event before JS adopted it: replay what was kept once the
  // target exists (outside the targets lock; `dispatch` takes it).
  std::vector<DeferredEvent> pending;
  {
    std::lock_guard lock(deferredMutex_);
    const auto entry = deferred_.find(targetKey);
    if (entry != deferred_.end()) {
      pending = std::move(entry->second);
      deferred_.erase(entry);
    }
    const auto tap = taps_.find(targetKey);
    if (tap != taps_.end()) {
      // A tap made on the snapshot: replayed after the node's other events, if it is recent enough to still mean it.
      if (tap->second.complete && HighResTimeStamp::now() - tap->second.end <= HighResDuration::fromMilliseconds(3000)) {
        for (auto& event : tap->second.events) {
          pending.push_back(std::move(event));
        }
      }
      taps_.erase(tap);
    }
  }
  for (auto& event : pending) {
    if (LoomMarks::traceEnabled()) {
      LoomMarks::trace("deferred event replayed", "tag=" + std::to_string(tag) + " type=" + event.type);
    }
    if (event.sharedPayload != nullptr) {
      enqueue(target, event.type, std::move(event.sharedPayload), event.category, event.unique, event.timestamp);
      continue;
    }
    dispatch(
        surfaceId,
        tag,
        event.type,
        std::move(event.payload),
        event.category,
        event.unique,
        event.timestamp,
        event.synchronous);
  }
}

bool LoomEventManager::hasPendingTap(SurfaceId surfaceId, Tag tag) {
  std::lock_guard lock(deferredMutex_);
  const auto tap = taps_.find(key(surfaceId, tag));
  return tap != taps_.end() && tap->second.complete;
}

void LoomEventManager::parkTouch(uint64_t targetKey, DeferredEvent event) {
  std::lock_guard lock(deferredMutex_);
  if (event.type == "topTouchStart") {
    PendingTap tap;
    tap.start = event.timestamp;
    tap.events.push_back(std::move(event));
    taps_[targetKey] = std::move(tap);
    return;
  }
  const auto found = taps_.find(targetKey);
  if (found == taps_.end() || found->second.complete) {
    return;
  }
  auto& tap = found->second;
  if (event.type == "topTouchMove" && ++tap.moves <= 3) {
    tap.events.push_back(std::move(event));
  } else if (event.type == "topTouchEnd" && event.timestamp - tap.start <= HighResDuration::fromMilliseconds(500)) {
    tap.end = event.timestamp;
    tap.complete = true;
    tap.events.push_back(std::move(event));
  } else {
    taps_.erase(found); // a drag, a long hold or a cancel: not a tap
  }
}

size_t LoomEventManager::deferredEventCount(SurfaceId surfaceId, Tag tag) {
  std::lock_guard lock(deferredMutex_);
  const auto entry = deferred_.find(key(surfaceId, tag));
  return entry == deferred_.end() ? 0 : entry->second.size();
}

namespace {
/** A pointer/touch event is meaningless for a node the user cannot touch yet. */
bool isPointerEvent(const std::string& type) {
  return type.rfind("topTouch", 0) == 0 || type.rfind("topPointer", 0) == 0 ||
      type.rfind("topMouse", 0) == 0;
}

bool isTouchEvent(const std::string& type) {
  return type.rfind("topTouch", 0) == 0;
}

bool isReplayTag(Tag tag) {
  return tag >= LoomRenderer::kReplayTagOffset;
}
} // namespace

namespace {
/** An event beat that never beats: the replay dispatcher's queue is never used (its listener swallows every event). */
class ReplayEventBeat final : public EventBeat {
 public:
  using EventBeat::EventBeat;
};
} // namespace

EventDispatcher::Shared LoomEventManager::replayDispatcher(RuntimeScheduler& runtimeScheduler) {
  if (replayDispatcher_ == nullptr) {
    EventQueueProcessor processor(
        [](jsi::Runtime&, EventTarget*, const std::string&, ReactEventPriority, const EventPayload&, HighResTimeStamp) {},
        [](jsi::Runtime&) {},
        [](const StateUpdate&) {},
        std::weak_ptr<EventLogger>{});
    auto dispatcher = std::make_shared<EventDispatcher>(
        processor,
        std::make_unique<ReplayEventBeat>(std::make_shared<EventBeat::OwnerBox>(), runtimeScheduler),
        [](const StateUpdate&) {},
        std::weak_ptr<EventLogger>{});
    // The listener lives and dies with the dispatcher, which this manager owns.
    dispatcher->addListener(std::make_shared<const EventListener>(
        [this](const RawEvent& event) { return parkReplayEmitted(event); }));
    replayDispatcher_ = std::move(dispatcher);
  }
  return replayDispatcher_;
}

void LoomEventManager::park(uint64_t targetKey, DeferredEvent deferred) {
  std::lock_guard lock(deferredMutex_);
  auto& list = deferred_[targetKey];
  const auto existing = std::find_if(list.begin(), list.end(), [&deferred](const DeferredEvent& event) {
    return event.type == deferred.type;
  });
  if (existing != list.end()) {
    *existing = std::move(deferred); // latest per type wins
  } else if (list.size() < 8) {
    list.push_back(std::move(deferred));
  }
}

bool LoomEventManager::parkReplayEmitted(const RawEvent& event) {
  const auto family = event.shadowNodeFamily.lock();
  if (family == nullptr) {
    return true;
  }
  const auto surfaceId = family->getSurfaceId();
  const auto tag = family->getTag();
  const auto targetKey = key(surfaceId, tag);
  {
    // Adopted already: its events take the real target now (the view's emitter was replaced).
    std::lock_guard lock(targetsMutex_);
    if (targets_.find(targetKey) != targets_.end()) {
      return true;
    }
  }
  if (isTouchEvent(event.type)) {
    parkTouch(targetKey, DeferredEvent{event.type, folly::dynamic(), event.eventPayload, event.category, event.isUnique, event.eventStartTimeStamp, false});
  } else if (!isPointerEvent(event.type)) {
    park(targetKey, DeferredEvent{event.type, folly::dynamic(), event.eventPayload, event.category, event.isUnique, event.eventStartTimeStamp, false});
    if (LoomMarks::traceEnabled()) {
      LoomMarks::trace("deferred event", "tag=" + std::to_string(tag) + " type=" + event.type);
    }
  }
  return true;
}

void LoomEventManager::enqueue(
    const SharedEventTarget& target,
    const std::string& type,
    SharedEventPayload payload,
    RawEvent::Category category,
    bool unique,
    HighResTimeStamp timestamp) {
  if (eventDispatcher_ == nullptr) {
    return;
  }
  RawEvent event(type, std::move(payload), target, std::weak_ptr<const ShadowNodeFamily>{}, category, unique, timestamp);
  if (unique) {
    eventDispatcher_->dispatchUniqueEvent(std::move(event));
  } else {
    eventDispatcher_->dispatchEvent(std::move(event));
  }
}

std::vector<SharedEventTarget> LoomEventManager::takeSurfaceTargets(SurfaceId surfaceId) {
  const auto prefix = static_cast<uint64_t>(static_cast<uint32_t>(surfaceId)) << 32;
  std::vector<SharedEventTarget> taken;
  std::unordered_set<uint64_t> keys;
  {
    std::lock_guard lock(targetsMutex_);
    for (auto it = targets_.begin(); it != targets_.end();) {
      if ((it->first & 0xffffffff00000000ULL) == prefix) {
        keys.insert(it->first);
        taken.push_back(std::move(it->second));
        it = targets_.erase(it);
      } else {
        ++it;
      }
    }
  }
  std::lock_guard captureLock(pointerCaptureMutex_);
  for (auto it = pointerCaptureTargets_.begin(); it != pointerCaptureTargets_.end();) {
    if (keys.count(it->second) != 0) {
      it = pointerCaptureTargets_.erase(it);
    } else {
      ++it;
    }
  }
  return taken;
}

void LoomEventManager::unregisterTarget(SurfaceId surfaceId, Tag tag) {
  const auto targetKey = key(surfaceId, tag);
  {
    std::lock_guard lock(targetsMutex_);
    targets_.erase(targetKey);
  }
  {
    std::lock_guard lock(deferredMutex_);
    deferred_.erase(targetKey);
    taps_.erase(targetKey);
  }
  std::lock_guard captureLock(pointerCaptureMutex_);
  for (auto iterator = pointerCaptureTargets_.begin();
       iterator != pointerCaptureTargets_.end();) {
    if (iterator->second == targetKey) {
      iterator = pointerCaptureTargets_.erase(iterator);
    } else {
      ++iterator;
    }
  }
  for (auto iterator = activeCaptureTargets_.begin(); iterator != activeCaptureTargets_.end();) {
    if (iterator->second == targetKey) {
      iterator = activeCaptureTargets_.erase(iterator);
    } else {
      ++iterator;
    }
  }
}

void LoomEventManager::clearSurface(SurfaceId surfaceId) {
  {
    std::lock_guard lock(deferredMutex_);
    const auto prefix = static_cast<uint64_t>(static_cast<uint32_t>(surfaceId)) << 32;
    for (auto it = deferred_.begin(); it != deferred_.end();) {
      if ((it->first & 0xffffffff00000000ULL) == prefix) {
        it = deferred_.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = taps_.begin(); it != taps_.end();) {
      if ((it->first & 0xffffffff00000000ULL) == prefix) {
        it = taps_.erase(it);
      } else {
        ++it;
      }
    }
  }
  std::lock_guard lock(pointerCaptureMutex_);
  const auto surfacePrefix =
      static_cast<uint64_t>(static_cast<uint32_t>(surfaceId)) << 32;
  for (auto iterator = pointerCaptureTargets_.begin();
       iterator != pointerCaptureTargets_.end();) {
    const auto captureKey = iterator->first;
    const auto targetKey = iterator->second;
    if ((captureKey & 0xffffffff00000000ULL) == surfacePrefix ||
        (targetKey & 0xffffffff00000000ULL) == surfacePrefix) {
      iterator = pointerCaptureTargets_.erase(iterator);
    } else {
      ++iterator;
    }
  }
  for (auto* map : {&activeCaptureTargets_}) {
    for (auto iterator = map->begin(); iterator != map->end();) {
      if ((iterator->first & 0xffffffff00000000ULL) == surfacePrefix ||
          (iterator->second & 0xffffffff00000000ULL) == surfacePrefix) {
        iterator = map->erase(iterator);
      } else {
        ++iterator;
      }
    }
  }
  for (auto iterator = activePointers_.begin(); iterator != activePointers_.end();) {
    if ((iterator->first & 0xffffffff00000000ULL) == surfacePrefix) {
      iterator = activePointers_.erase(iterator);
    } else {
      ++iterator;
    }
  }
}

void LoomEventManager::setPointerCapture(
    SurfaceId surfaceId,
    Tag tag,
    int32_t pointerId) {
  std::lock_guard lock(pointerCaptureMutex_);
  // As the processor: silently ignored unless the pointer is down with a button pressed.
  const auto pointer = activePointers_.find(key(surfaceId, pointerId));
  if (pointer == activePointers_.end() || pointer->second == 0) {
    return;
  }
  pointerCaptureTargets_[key(surfaceId, pointerId)] = key(surfaceId, tag);
}

void LoomEventManager::releasePointerCapture(
    SurfaceId surfaceId,
    Tag tag,
    int32_t pointerId) {
  const auto captureKey = key(surfaceId, pointerId);
  std::lock_guard lock(pointerCaptureMutex_);
  if (activePointers_.find(captureKey) == activePointers_.end()) {
    return;
  }
  const auto iterator = pointerCaptureTargets_.find(captureKey);
  if (iterator != pointerCaptureTargets_.end() &&
      iterator->second == key(surfaceId, tag)) {
    pointerCaptureTargets_.erase(iterator);
  }
}

bool LoomEventManager::hasPointerCapture(
    SurfaceId surfaceId,
    Tag tag,
    int32_t pointerId) {
  std::lock_guard lock(pointerCaptureMutex_);
  const auto capture = pointerCaptureTargets_.find(key(surfaceId, pointerId));
  return capture != pointerCaptureTargets_.end() &&
      capture->second == key(surfaceId, tag);
}

Tag LoomEventManager::pendingCaptureOf(SurfaceId surfaceId, int32_t pointerId) {
  std::lock_guard lock(pointerCaptureMutex_);
  const auto it = pointerCaptureTargets_.find(key(surfaceId, pointerId));
  return it == pointerCaptureTargets_.end() ? 0 : static_cast<Tag>(static_cast<uint32_t>(it->second));
}

Tag LoomEventManager::activeCaptureOf(SurfaceId surfaceId, int32_t pointerId) {
  std::lock_guard lock(pointerCaptureMutex_);
  const auto it = activeCaptureTargets_.find(key(surfaceId, pointerId));
  return it == activeCaptureTargets_.end() ? 0 : static_cast<Tag>(static_cast<uint32_t>(it->second));
}

void LoomEventManager::setActiveCapture(SurfaceId surfaceId, int32_t pointerId, Tag tag) {
  std::lock_guard lock(pointerCaptureMutex_);
  if (tag == 0) {
    activeCaptureTargets_.erase(key(surfaceId, pointerId));
  } else {
    activeCaptureTargets_[key(surfaceId, pointerId)] = key(surfaceId, tag);
  }
}

void LoomEventManager::releasePendingCapture(SurfaceId surfaceId, int32_t pointerId, Tag tag) {
  std::lock_guard lock(pointerCaptureMutex_);
  const auto it = pointerCaptureTargets_.find(key(surfaceId, pointerId));
  if (it != pointerCaptureTargets_.end() && it->second == key(surfaceId, tag)) {
    pointerCaptureTargets_.erase(it);
  }
}

void LoomEventManager::notePointerButtons(SurfaceId surfaceId, int32_t pointerId, int32_t buttons) {
  std::lock_guard lock(pointerCaptureMutex_);
  activePointers_[key(surfaceId, pointerId)] = buttons;
}

void LoomEventManager::endPointer(SurfaceId surfaceId, int32_t pointerId) {
  std::lock_guard lock(pointerCaptureMutex_);
  activePointers_.erase(key(surfaceId, pointerId));
}

SharedEventTarget LoomEventManager::targetOf(SurfaceId surfaceId, Tag tag) {
  std::lock_guard instance(instanceMutex_);
  if (instance_ == nullptr) {
    return nullptr;
  }
  std::lock_guard lock(instance_->targetsMutex_);
  const auto it = instance_->targets_.find(key(surfaceId, tag));
  return it == instance_->targets_.end() ? nullptr : it->second;
}

void LoomEventManager::dispatchTo(
    uint64_t targetKey,
    const char* type,
    const folly::dynamic& payload,
    const HighResTimeStamp& timestamp) {
  deliver(
      static_cast<SurfaceId>(targetKey >> 32),
      static_cast<Tag>(static_cast<uint32_t>(targetKey)),
      type,
      payload,
      RawEvent::Category::Discrete,
      false,
      timestamp,
      false);
}

void LoomEventManager::processPendingCapture(
    SurfaceId surfaceId,
    uint64_t pointerKey,
    const folly::dynamic& payload,
    const HighResTimeStamp& timestamp) {
  (void)surfaceId;
  std::optional<uint64_t> pending;
  std::optional<uint64_t> active;
  {
    std::lock_guard lock(pointerCaptureMutex_);
    if (const auto it = pointerCaptureTargets_.find(pointerKey); it != pointerCaptureTargets_.end()) pending = it->second;
    if (const auto it = activeCaptureTargets_.find(pointerKey); it != activeCaptureTargets_.end()) active = it->second;
    if (pending) {
      activeCaptureTargets_[pointerKey] = *pending;
    } else {
      activeCaptureTargets_.erase(pointerKey);
    }
  }
  if (active && active != pending) {
    dispatchTo(*active, "topLostPointerCapture", payload, timestamp);
  }
  if (pending && active != pending) {
    dispatchTo(*pending, "topGotPointerCapture", payload, timestamp);
  }
}

void LoomEventManager::dispatch(
    SurfaceId surfaceId,
    Tag tag,
    const std::string& type,
    folly::dynamic payload,
    RawEvent::Category category,
    bool unique,
    HighResTimeStamp eventTimestamp,
    bool synchronous) {
  const auto* pointerId = payload.isObject() && type.rfind("topPointer", 0) == 0 ? payload.get_ptr("pointerId") : nullptr;
  if (pointerId == nullptr || !pointerId->isNumber() || !appliesPointerCapture_) {
    deliver(surfaceId, tag, type, std::move(payload), category, unique, eventTimestamp, synchronous);
    return;
  }
  // As Fabric's PointerEventsProcessor: capture requests made since the last event take effect first (lost to the node that
  // had the pointer, got to the one that has it now), then the event goes to the capturing node; a pointer's up or cancel
  // releases its capture and ends it.
  const auto pointerKey = key(surfaceId, static_cast<int32_t>(pointerId->asInt()));
  const bool down = type == "topPointerDown";
  const bool end = type == "topPointerUp" || type == "topPointerCancel";
  processPendingCapture(surfaceId, pointerKey, payload, eventTimestamp);
  std::optional<uint64_t> captured;
  {
    std::lock_guard lock(pointerCaptureMutex_);
    if (const auto it = activeCaptureTargets_.find(pointerKey); it != activeCaptureTargets_.end()) captured = it->second;
    if (down || (!end && activePointers_.count(pointerKey) != 0)) {
      const auto* buttons = payload.get_ptr("buttons");
      activePointers_[pointerKey] = buttons != nullptr && buttons->isNumber() ? static_cast<int32_t>(buttons->asInt()) : 1;
    }
  }
  const auto eventPayload = end ? payload : folly::dynamic();
  deliver(
      surfaceId,
      captured ? static_cast<Tag>(static_cast<uint32_t>(*captured)) : tag,
      type,
      std::move(payload),
      category,
      unique,
      eventTimestamp,
      synchronous);
  if (end) {
    {
      std::lock_guard lock(pointerCaptureMutex_);
      if (captured) pointerCaptureTargets_.erase(pointerKey);
    }
    if (captured) processPendingCapture(surfaceId, pointerKey, eventPayload, eventTimestamp);
    std::lock_guard lock(pointerCaptureMutex_);
    activePointers_.erase(pointerKey);
  }
}

void LoomEventManager::deliver(
    SurfaceId surfaceId,
    Tag tag,
    const std::string& type,
    folly::dynamic payload,
    RawEvent::Category category,
    bool unique,
    HighResTimeStamp eventTimestamp,
    bool synchronous) {
  SharedEventTarget target;
  {
    std::lock_guard lock(targetsMutex_);
    auto iterator = targets_.find(key(surfaceId, tag));
    if (iterator == targets_.end()) {
#if LOOM_PROFILE
      if (LoomWorkerProfile::enabled() &&
          (type == "topTouchStart" || type == "topTouchEnd" ||
           type == "topTouchCancel")) {
        loomLog(
            LoomLogLevel::Profile,
            "LoomDirectEvent",
            "missing-target surface=%d tag=%d type=%s targets=%zu",
            static_cast<int>(surfaceId),
            static_cast<int>(tag),
            type.c_str(),
            targets_.size());
      }
#endif
      if (isReplayTag(tag) && isTouchEvent(type)) {
        parkTouch(key(surfaceId, tag), DeferredEvent{type, std::move(payload), nullptr, category, unique, eventTimestamp, synchronous});
      } else if (isReplayTag(tag) && !isPointerEvent(type)) {
        park(
            key(surfaceId, tag),
            DeferredEvent{
                type, std::move(payload), nullptr, category, unique, eventTimestamp, synchronous});
        if (LoomMarks::traceEnabled()) {
          LoomMarks::trace("deferred event", "tag=" + std::to_string(tag) + " type=" + type);
        }
      }
      return;
    }
    target = iterator->second;
  }
  if (eventDispatcher_ == nullptr) {
    return;
  }
#if LOOM_PROFILE
  if (LoomWorkerProfile::enabled() &&
      (type == "topTouchStart" || type == "topTouchEnd" ||
       type == "topTouchCancel")) {
    loomLog(
        LoomLogLevel::Profile,
        "LoomDirectEvent",
        "enqueue surface=%d tag=%d type=%s sync=%d",
        static_cast<int>(surfaceId),
        static_cast<int>(tag),
        type.c_str(),
        synchronous);
  }
#endif
  RawEvent event(
      type,
      payloadFor(type, std::move(payload)),
      target,
      std::weak_ptr<const ShadowNodeFamily>{},
      category,
      unique,
      eventTimestamp);
  if (unique) {
    eventDispatcher_->dispatchUniqueEvent(std::move(event));
  } else {
    eventDispatcher_->dispatchEvent(std::move(event));
  }
  if (!synchronous) {
    return;
  }
  if (loomJavaScriptOnUIThread()) {
    eventDispatcher_->experimental_flushSync();
    return;
  }
  // A synchronous event blocks the calling (UI) thread until JavaScript has
  // handled it. With JavaScript on its own thread that wait can deadlock against
  // a JS thread that is itself waiting for the UI thread to apply worker
  // results, so the event is delivered asynchronously instead. Waits go from JS
  // to UI only.
  static std::once_flag logged;
  std::call_once(logged, [] {
    loomLog(
        LoomLogLevel::Info,
        "LoomDirectEvent",
        "synchronous events are delivered asynchronously when JavaScript is not on the UI thread");
  });
}

} // namespace facebook::react
