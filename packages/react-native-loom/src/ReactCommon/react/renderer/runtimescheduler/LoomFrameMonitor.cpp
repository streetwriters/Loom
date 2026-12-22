/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "LoomFrameMonitor.h"
#include "LoomJavaScriptThread.h"
#include "LoomSettings.h"

#include <algorithm>
#include <cstring>
#include <thread>
#include <utility>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>
#elif defined(__ANDROID__) || defined(__linux__)
#include <fstream>
#include <iterator>
#include <string>
#include <time.h>
#include <unistd.h>
#endif

namespace facebook::react {

namespace {
// A read-only setting is build info: it reads 0 until the host states it.
constexpr int initialSetting(size_t index) {
  const auto& entry = LoomSettings::kTable[index];
  return entry.readOnly || !LoomSettings::compiledIn(static_cast<LoomSettingId>(index)) ? 0 : entry.defaultValue;
}

template <size_t... Index>
constexpr std::array<std::atomic<int>, sizeof...(Index)> initialSettings(std::index_sequence<Index...>) {
  return {{initialSetting(Index)...}};
}
} // namespace

constinit std::array<std::atomic<int>, LoomSettings::kCount> LoomSettings::values_ =
    initialSettings(std::make_index_sequence<LoomSettings::kCount>{});
std::atomic<uint8_t> LoomSettings::platformSlot_{kLoomPlatformAny};
std::atomic<int8_t> LoomJavaScriptThread::state_{LoomJavaScriptThread::kUnset};
std::atomic<bool> LoomJavaScriptThread::read_{false};
std::atomic<std::thread::id> LoomJavaScriptThread::runtimeThread_{};


std::atomic<bool> LoomFrameMonitor::active_{false};

namespace {

std::atomic<LoomDisplayLink::Driver> displayDriver{nullptr};

struct Subscribers {
  std::mutex mutex;
  uint64_t next{1};
  std::vector<std::pair<uint64_t, std::function<void(double)>>> list;
};

Subscribers& subscribers() {
  static Subscribers instance;
  return instance;
}

void runDriver(bool run) {
  if (auto driver = displayDriver.load(std::memory_order_relaxed)) {
    driver(run);
  }
}

} // namespace

void LoomDisplayLink::setDriver(Driver value) {
  displayDriver.store(value, std::memory_order_relaxed);
  // A subscriber added before the platform registered its driver starts it now.
  bool any = false;
  {
    auto& all = subscribers();
    std::lock_guard<std::mutex> lock(all.mutex);
    any = !all.list.empty();
  }
  if (any) {
    runDriver(true);
  }
}

bool LoomDisplayLink::hasDriver() {
  return displayDriver.load(std::memory_order_relaxed) != nullptr;
}

uint64_t LoomDisplayLink::add(std::function<void(double)> callback) {
  auto& all = subscribers();
  bool first = false;
  uint64_t id = 0;
  {
    std::lock_guard<std::mutex> lock(all.mutex);
    id = all.next++;
    first = all.list.empty();
    all.list.emplace_back(id, std::move(callback));
  }
  if (first) {
    runDriver(true);
  }
  return id;
}

void LoomDisplayLink::remove(uint64_t id) {
  auto& all = subscribers();
  bool empty = false;
  {
    std::lock_guard<std::mutex> lock(all.mutex);
    const auto before = all.list.size();
    all.list.erase(
        std::remove_if(all.list.begin(), all.list.end(), [id](const auto& entry) { return entry.first == id; }),
        all.list.end());
    empty = before != all.list.size() && all.list.empty();
  }
  if (empty) {
    runDriver(false);
  }
}

void LoomDisplayLink::tick(double timestampSeconds) {
  auto& all = subscribers();
  std::vector<std::function<void(double)>> callbacks;
  {
    std::lock_guard<std::mutex> lock(all.mutex);
    callbacks.reserve(all.list.size());
    for (const auto& entry : all.list) {
      callbacks.push_back(entry.second);
    }
  }
  for (const auto& callback : callbacks) {
    callback(timestampSeconds);
  }
}

namespace {

std::atomic<std::thread::id> uiThread{};
thread_local LoomFramePhase* currentPhase = nullptr;

double msBetween(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) {
  return std::chrono::duration<double, std::milli>(to - from).count();
}

} // namespace

LoomFrameMonitor& LoomFrameMonitor::shared() {
  static LoomFrameMonitor monitor;
  return monitor;
}

void LoomFrameMonitor::configure(double budgetMs) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    budgetMs_ = budgetMs;
    startedAt_ = 0;
    if (budgetMs <= 0) {
      frames_.clear();
      dropped_ = 0;
    }
  }
  updateSubscription();
}

void LoomFrameMonitor::setLongFrameListener(std::function<double()> budget, LongFrameListener listener) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    listenerBudget_ = std::move(budget);
    listener_ = std::move(listener);
  }
  updateSubscription();
}

void LoomFrameMonitor::updateSubscription() {
  bool on = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    on = budgetMs_ > 0 || listener_ != nullptr;
    lastFrame_ = 0;
    std::fill(std::begin(current_), std::end(current_), 0.0);
  }
  const bool wasActive = active_.exchange(on, std::memory_order_relaxed);
  if (on && !wasActive) {
    subscription_ = LoomDisplayLink::add([](double timestamp) { LoomFrameMonitor::shared().onFrame(timestamp); });
  } else if (!on && wasActive) {
    LoomDisplayLink::remove(subscription_);
    subscription_ = 0;
  }
}

void LoomFrameMonitor::onFrame(double timestampSeconds) {
  if (!active()) {
    return;
  }
  const double now = timestampSeconds * 1000.0;
  LoomLongFrame frame;
  LongFrameListener listener;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (startedAt_ == 0) {
      startedAt_ = now;
    }
    if (lastFrame_ != 0) {
      frame.atMs = now - startedAt_;
      frame.durationMs = now - lastFrame_;
      std::copy(std::begin(current_), std::end(current_), std::begin(frame.phaseMs));
      if (budgetMs_ > 0 && frame.durationMs > budgetMs_) {
        if (frames_.size() >= kCapacity) {
          frames_.erase(frames_.begin());
          ++dropped_;
        }
        frames_.push_back(frame);
      }
      if (listener_ != nullptr) {
        const double budget = listenerBudget_ != nullptr ? listenerBudget_() : 0;
        if (budget > 0 && frame.durationMs > budget) {
          listener = listener_;
        }
      }
    }
    lastFrame_ = now;
    std::fill(std::begin(current_), std::end(current_), 0.0);
  }
  if (listener != nullptr) {
    listener(frame);
  }
}

void LoomFrameMonitor::resetFrameClock() {
  std::lock_guard<std::mutex> lock(mutex_);
  lastFrame_ = 0;
  std::fill(std::begin(current_), std::end(current_), 0.0);
}

std::vector<LoomLongFrame> LoomFrameMonitor::take(uint32_t& dropped) {
  std::lock_guard<std::mutex> lock(mutex_);
  dropped = dropped_;
  dropped_ = 0;
  std::vector<LoomLongFrame> out;
  out.swap(frames_);
  return out;
}

void LoomFrameMonitor::add(LoomPhase phase, double ms) noexcept {
  // UI thread only (`LoomFramePhase` checks), like `onFrame`; the lock keeps `take` from another thread safe.
  std::lock_guard<std::mutex> lock(mutex_);
  current_[static_cast<int>(phase)] += ms;
}

void LoomFramePhase::markUIThread() noexcept {
  uiThread.store(std::this_thread::get_id(), std::memory_order_relaxed);
}

LoomFramePhase::LoomFramePhase(LoomPhase phase) noexcept : phase_(phase) {
  if (!LoomFrameMonitor::active() || std::this_thread::get_id() != uiThread.load(std::memory_order_relaxed)) {
    return;
  }
  recording_ = true;
  start_ = std::chrono::steady_clock::now();
  outer_ = currentPhase;
  if (outer_ != nullptr) {
    LoomFrameMonitor::shared().add(outer_->phase_, msBetween(outer_->start_, start_));
  }
  currentPhase = this;
}

LoomFramePhase::~LoomFramePhase() {
  if (!recording_) {
    return;
  }
  const auto end = std::chrono::steady_clock::now();
  LoomFrameMonitor::shared().add(phase_, msBetween(start_, end));
  currentPhase = outer_;
  if (outer_ != nullptr) {
    outer_->start_ = end;
  }
}

namespace {

std::mutex launchMutex;
std::vector<std::pair<std::string, double>>& launchMarks() {
  static std::vector<std::pair<std::string, double>> marks;
  return marks;
}

} // namespace

double LoomLaunchTimings::sinceProcessStartMs() {
#if defined(__APPLE__)
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
  struct kinfo_proc info;
  size_t size = sizeof(info);
  std::memset(&info, 0, sizeof(info));
  if (sysctl(mib, 4, &info, &size, nullptr, 0) != 0) {
    return -1;
  }
  struct timeval now;
  gettimeofday(&now, nullptr);
  const auto& start = info.kp_proc.p_starttime;
  return (now.tv_sec - start.tv_sec) * 1000.0 + (now.tv_usec - start.tv_usec) / 1000.0;
#elif defined(__ANDROID__)
  // Field 22 of /proc/self/stat: the process start in clock ticks since boot (CLOCK_BOOTTIME), read once.
  static const double startMs = [] {
    std::ifstream stat("/proc/self/stat");
    std::string content((std::istreambuf_iterator<char>(stat)), std::istreambuf_iterator<char>());
    const auto close = content.rfind(')');
    if (close == std::string::npos) {
      return -1.0;
    }
    size_t field = 2; // `at` is the space before field `field + 1`
    size_t at = close + 1;
    while (field < 21 && at < content.size()) {
      at = content.find(' ', at + 1);
      if (at == std::string::npos) {
        return -1.0;
      }
      field++;
    }
    const double ticks = std::strtod(content.c_str() + at + 1, nullptr);
    const long hz = sysconf(_SC_CLK_TCK);
    return hz > 0 ? ticks * 1000.0 / static_cast<double>(hz) : -1.0;
  }();
  if (startMs < 0) {
    return -1;
  }
  struct timespec now;
  clock_gettime(CLOCK_BOOTTIME, &now);
  return now.tv_sec * 1000.0 + now.tv_nsec / 1e6 - startMs;
#else
  return -1;
#endif
}

void LoomLaunchTimings::record(const char* name) {
  const double ms = sinceProcessStartMs();
  std::lock_guard<std::mutex> lock(launchMutex);
  auto& marks = launchMarks();
  if (marks.size() >= 64) {
    return;
  }
  for (const auto& mark : marks) {
    if (mark.first == name) {
      return;
    }
  }
  marks.emplace_back(name, ms);
}

std::vector<std::pair<std::string, double>> LoomLaunchTimings::all() {
  std::lock_guard<std::mutex> lock(launchMutex);
  return launchMarks();
}

} // namespace facebook::react
