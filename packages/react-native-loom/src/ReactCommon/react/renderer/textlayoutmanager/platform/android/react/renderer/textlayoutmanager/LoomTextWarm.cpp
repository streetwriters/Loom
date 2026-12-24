/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "LoomTextWarm.h"

#include <react/common/mapbuffer/JReadableMapBuffer.h>
#include <react/renderer/attributedstring/conversions.h>
#include <react/renderer/core/conversions.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace facebook::react::LoomTextWarm {

namespace {

// Bump on any change to the file layout or to what the identity holds.
constexpr uint32_t kMagic = 0x4C545734; // "LTW4"
constexpr size_t kMaxEntries = 400;

struct Entry {
  std::vector<uint8_t> identity;
  std::vector<uint8_t> attributedString;
  std::vector<uint8_t> paragraphAttributes;
  float minWidth{0}, maxWidth{0}, minHeight{0}, maxHeight{0};
};

struct Replayed {
  Entry entry;
  jni::global_ref<JPreparedLayout> layout;
  bool hasReactTags{false};
  std::optional<Size> size;
  uint64_t sizeEpoch{0};
  // The app's font registry when the layout was built (ReactFontManager), for text with a font family.
  uint64_t fontGeneration{0};
};

// The configuration whose set is active: its entries are the only ones in memory, waiting to be replayed (queued)
// or replayed, and while its window is open what is laid out is recorded into its set. Every display metrics change
// starts a new generation (counted in Kotlin), so a replay or activation for an older one adds nothing.
std::mutex gMutex;
uint64_t gGeneration{0};
// The queued set: a new one (each clear) ends a replay still walking the old one, even for the same generation.
uint64_t gSet{0};
std::string gPath;
std::string gConfig;
bool gWindowOpen{false};
// The process's first window saves exactly what it laid out; a later one (after a configuration change, when React
// Native's own cache answers much of the text) adds to the saved set instead.
bool gHadWindow{false};
bool gMergeWindow{false};
std::atomic<bool> gRecording{false};
std::atomic<bool> gActive{false};
std::atomic<uint64_t> gMetricsEpoch{0};
std::atomic<uint64_t> gFontGeneration{0};

std::vector<Entry> gRecorded;
std::vector<std::optional<Entry>> gQueue;
std::unordered_multimap<uint64_t, size_t> gQueued;
std::unordered_multimap<uint64_t, Replayed> gReplayed;

// Text whose layout depends only on its own attributes and the fonts. An inline view's size comes from its own
// layout, and a text effect's factory can be registered by the app at any time, so those are always measured.
bool replayable(const AttributedString& attributedString) {
  const auto& fragments = attributedString.getFragments();
  if (fragments.empty() || !attributedString.getBaseTextAttributes().textEffects.empty()) {
    return false;
  }
  for (const auto& fragment : fragments) {
    if (fragment.isAttachment() || !fragment.textAttributes.textEffects.empty()) {
      return false;
    }
  }
  return true;
}

bool usesFontFamily(const AttributedString& attributedString) {
  if (!attributedString.getBaseTextAttributes().fontFamily.empty()) {
    return true;
  }
  for (const auto& fragment : attributedString.getFragments()) {
    if (!fragment.textAttributes.fontFamily.empty()) {
      return true;
    }
  }
  return false;
}

void append(std::vector<uint8_t>& out, const void* data, size_t size) {
  const auto length = static_cast<uint32_t>(size);
  const auto* lengthBytes = reinterpret_cast<const uint8_t*>(&length);
  const auto* bytes = static_cast<const uint8_t*>(data);
  out.insert(out.end(), lengthBytes, lengthBytes + sizeof(length));
  out.insert(out.end(), bytes, bytes + size);
}

void append(std::vector<uint8_t>& out, const MapBuffer& buffer) {
  append(out, buffer.data(), buffer.size());
}

// Everything the platform reads for the layout, except the fragments' React tags and the string's hash: the hash is
// not read, and the tags only fill the layout's tag list, which is replaced with the asking node's on use.
std::vector<uint8_t> identityOf(const PreparedTextCacheKey& key, const MapBuffer& paragraphAttributes) {
  std::vector<uint8_t> identity;
  const auto& fragments = key.attributedString.getFragments();
  const auto count = static_cast<uint32_t>(fragments.size());
  append(identity, &count, sizeof(count));
  for (const auto& fragment : fragments) {
    append(identity, fragment.string.data(), fragment.string.size());
    append(identity, toMapBuffer(fragment.textAttributes));
  }
  append(identity, toMapBuffer(key.attributedString.getBaseTextAttributes()));
  append(identity, paragraphAttributes);
  const float numbers[] = {
      key.layoutConstraints.minimumSize.width,
      key.layoutConstraints.maximumSize.width,
      key.layoutConstraints.minimumSize.height,
      key.layoutConstraints.maximumSize.height,
      key.pointScaleFactor};
  append(identity, numbers, sizeof(numbers));
  return identity;
}

uint64_t hashOf(const std::vector<uint8_t>& bytes) {
  uint64_t hash = 14695981039346656037ull;
  for (auto byte : bytes) {
    hash = (hash ^ byte) * 1099511628211ull;
  }
  return hash;
}

bool layoutHasReactTags(JPreparedLayout::javaobject layout) {
  static auto reactTagsField = JPreparedLayout::javaClassStatic()->getField<jintArray>("reactTags");
  auto* env = jni::Environment::current();
  auto tags = static_cast<jintArray>(env->GetObjectField(layout, reactTagsField.getId()));
  const bool any = tags != nullptr && env->GetArrayLength(tags) > 0;
  env->DeleteLocalRef(tags);
  return any;
}

class Writer {
 public:
  explicit Writer(FILE* file) : file_(file) {}
  void u32(uint32_t value) { put(&value, sizeof(value)); }
  void f32(float value) { put(&value, sizeof(value)); }
  void bytes(const void* data, size_t size) {
    u32(static_cast<uint32_t>(size));
    put(data, size);
  }
  void bytes(const std::vector<uint8_t>& data) { bytes(data.data(), data.size()); }
  bool ok() const { return ok_; }

 private:
  void put(const void* data, size_t size) {
    ok_ = ok_ && (size == 0 || std::fwrite(data, 1, size, file_) == size);
  }
  FILE* file_;
  bool ok_{true};
};

class Reader {
 public:
  explicit Reader(std::vector<uint8_t> data) : data_(std::move(data)) {}
  bool u32(uint32_t& value) { return get(&value, sizeof(value)); }
  bool f32(float& value) { return get(&value, sizeof(value)); }
  bool bytes(std::vector<uint8_t>& out) {
    uint32_t size = 0;
    if (!u32(size) || size > data_.size() - offset_) {
      return false;
    }
    out.assign(data_.begin() + offset_, data_.begin() + offset_ + size);
    offset_ += size;
    return true;
  }

 private:
  bool get(void* out, size_t size) {
    if (size > data_.size() - offset_) {
      return false;
    }
    std::memcpy(out, data_.data() + offset_, size);
    offset_ += size;
    return true;
  }
  std::vector<uint8_t> data_;
  size_t offset_{0};
};

std::vector<uint8_t> readFile(const std::string& path) {
  std::vector<uint8_t> data;
  FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) {
    return data;
  }
  uint8_t chunk[16384];
  size_t read = 0;
  while ((read = std::fread(chunk, 1, sizeof(chunk), file)) > 0) {
    data.insert(data.end(), chunk, chunk + read);
  }
  std::fclose(file);
  return data;
}

// Held while a set is written or the sets are deleted; set once nothing may be saved in this process.
std::mutex gFileMutex;
bool gSavingStopped{false};

void write(const std::string& path, const std::string& config, const std::vector<Entry>& entries) {
  if (path.empty() || entries.empty()) {
    return;
  }
  std::lock_guard lock(gFileMutex);
  if (gSavingStopped) {
    return;
  }
  const std::string partial = path + ".tmp";
  FILE* file = std::fopen(partial.c_str(), "wb");
  if (file == nullptr) {
    return;
  }
  Writer writer(file);
  writer.u32(kMagic);
  writer.bytes(config.data(), config.size());
  writer.u32(static_cast<uint32_t>(entries.size()));
  for (const auto& entry : entries) {
    writer.bytes(entry.identity);
    writer.bytes(entry.attributedString);
    writer.bytes(entry.paragraphAttributes);
    writer.f32(entry.minWidth);
    writer.f32(entry.maxWidth);
    writer.f32(entry.minHeight);
    writer.f32(entry.maxHeight);
  }
  const bool ok = writer.ok();
  std::fclose(file);
  if (ok) {
    std::rename(partial.c_str(), path.c_str());
  } else {
    std::remove(partial.c_str());
  }
}

std::vector<Entry> readEntries(const std::string& path, const std::string& config) {
  std::vector<Entry> entries;
  Reader reader(readFile(path));
  uint32_t magic = 0;
  std::vector<uint8_t> savedConfig;
  uint32_t count = 0;
  if (!reader.u32(magic) || magic != kMagic || !reader.bytes(savedConfig) ||
      std::string(savedConfig.begin(), savedConfig.end()) != config || !reader.u32(count)) {
    return entries;
  }
  for (uint32_t i = 0; i < count && i < kMaxEntries; i++) {
    Entry entry;
    if (!reader.bytes(entry.identity) || !reader.bytes(entry.attributedString) ||
        !reader.bytes(entry.paragraphAttributes) || !reader.f32(entry.minWidth) || !reader.f32(entry.maxWidth) ||
        !reader.f32(entry.minHeight) || !reader.f32(entry.maxHeight)) {
      entries.clear();
      return entries;
    }
    entries.push_back(std::move(entry));
  }
  return entries;
}

// Lays the active set out from its end, while the layout thread asks for it from its start: text the layout thread
// reaches first is claimed by it and not laid out here.
void replay(std::vector<Entry> entries, uint64_t generation) {
  uint64_t set = 0;
  {
    std::lock_guard lock(gMutex);
    if (gGeneration != generation || entries.empty() || !gQueue.empty()) {
      return;
    }
    set = gSet;
    gQueue.reserve(entries.size());
    for (auto& entry : entries) {
      gQueued.emplace(hashOf(entry.identity), gQueue.size());
      gQueue.emplace_back(std::move(entry));
    }
    gActive.store(true, std::memory_order_release);
  }
  static auto warmClass = jni::findClassStatic("com/facebook/react/fabric/LoomTextWarm");
  static auto prepare = warmClass->getStaticMethod<JPreparedLayout::javaobject(
      JReadableMapBuffer::javaobject, JReadableMapBuffer::javaobject, jfloat, jfloat, jfloat, jfloat)>("prepare");
  static auto measure =
      warmClass->getStaticMethod<jlong(JPreparedLayout::javaobject, jfloat, jfloat, jfloat, jfloat)>("measure");
  for (size_t index = entries.size(); index-- > 0;) {
    Entry entry;
    uint64_t hash = 0;
    {
      std::lock_guard lock(gMutex);
      if (gGeneration != generation || gSet != set) {
        return;
      }
      if (!gQueue[index]) {
        continue;
      }
      entry = std::move(*gQueue[index]);
      gQueue[index].reset();
      hash = hashOf(entry.identity);
      auto [begin, end] = gQueued.equal_range(hash);
      for (auto it = begin; it != end; ++it) {
        if (it->second == index) {
          gQueued.erase(it);
          break;
        }
      }
    }
    const auto epoch = gMetricsEpoch.load(std::memory_order_acquire);
    const auto fontGeneration = gFontGeneration.load(std::memory_order_acquire);
    auto layout = prepare(
        warmClass,
        JReadableMapBuffer::createWithContents(MapBuffer(entry.attributedString)).get(),
        JReadableMapBuffer::createWithContents(MapBuffer(entry.paragraphAttributes)).get(),
        entry.minWidth,
        entry.maxWidth,
        entry.minHeight,
        entry.maxHeight);
    if (!layout) {
      continue;
    }
    const bool tags = layoutHasReactTags(layout.get());
    // The size text measurement asks for next, under the same constraints the layout was prepared for.
    std::optional<Size> size;
    try {
      size = yogaMeassureToSize(
          measure(warmClass, layout.get(), entry.minWidth, entry.maxWidth, entry.minHeight, entry.maxHeight));
    } catch (const jni::JniException&) {
    }
    std::lock_guard lock(gMutex);
    if (gGeneration != generation || gSet != set) {
      return;
    }
    gReplayed.emplace(
        hash, Replayed{std::move(entry), jni::make_global(layout), tags, size, epoch, fontGeneration});
  }
}

// What a closed window recorded, saved by the next activation or finish (off the thread that closed it).
struct PendingWrite {
  std::string path;
  std::string config;
  std::vector<Entry> entries;
};
PendingWrite gPending;

void addUnique(std::vector<Entry>& out, std::unordered_multimap<uint64_t, size_t>& seen, const Entry& entry) {
  if (out.size() >= kMaxEntries) {
    return;
  }
  const auto hash = hashOf(entry.identity);
  auto [begin, end] = seen.equal_range(hash);
  for (auto it = begin; it != end; ++it) {
    if (out[it->second].identity == entry.identity) {
      return;
    }
  }
  seen.emplace(hash, out.size());
  out.push_back(entry);
}

void closeWindowLocked() {
  if (gWindowOpen) {
    std::vector<Entry> entries;
    std::unordered_multimap<uint64_t, size_t> seen;
    for (const auto& entry : gRecorded) {
      addUnique(entries, seen, entry);
    }
    if (gMergeWindow) {
      for (const auto& entry : gQueue) {
        if (entry) {
          addUnique(entries, seen, *entry);
        }
      }
      for (const auto& [hash, replayed] : gReplayed) {
        addUnique(entries, seen, replayed.entry);
      }
    }
    if (!entries.empty()) {
      gPending = {gPath, gConfig, std::move(entries)};
    }
  }
  gRecorded.clear();
  gWindowOpen = false;
  gRecording.store(false, std::memory_order_release);
}

PendingWrite takePendingLocked() {
  PendingWrite pending = std::move(gPending);
  gPending = {};
  return pending;
}

void clearSetLocked() {
  gActive.store(false, std::memory_order_release);
  ++gSet;
  gQueue.clear();
  gQueued.clear();
  gReplayed.clear();
}

// The metrics text is laid out with are about to change: nothing replayed for the old ones may be used, and nothing
// laid out from now on belongs to the old window.
void invalidate(uint64_t generation) {
  gMetricsEpoch.fetch_add(1, std::memory_order_acq_rel);
  std::lock_guard lock(gMutex);
  gGeneration = std::max(gGeneration, generation);
  closeWindowLocked();
  clearSetLocked();
}

bool activate(const std::string& path, const std::string& config, uint64_t generation, bool replaySet) {
  {
    std::lock_guard lock(gFileMutex);
    if (gSavingStopped) {
      return false;
    }
  }
  PendingWrite pending;
  {
    std::lock_guard lock(gMutex);
    if (generation < gGeneration) {
      return false;
    }
    gGeneration = generation;
    closeWindowLocked();
    pending = takePendingLocked();
    clearSetLocked();
    gPath = path;
    gConfig = config;
    gWindowOpen = true;
    gMergeWindow = gHadWindow;
    gHadWindow = true;
    gRecording.store(true, std::memory_order_release);
  }
  write(pending.path, pending.config, pending.entries);
  if (replaySet) {
    replay(readEntries(path, config), generation);
  }
  return true;
}

void finishWindow(uint64_t generation) {
  PendingWrite pending;
  {
    std::lock_guard lock(gMutex);
    if (gGeneration == generation) {
      closeWindowLocked();
    }
    pending = takePendingLocked();
  }
  write(pending.path, pending.config, pending.entries);
}

} // namespace

void clear() {
  std::string path;
  {
    std::lock_guard lock(gMutex);
    gRecorded.clear();
    gWindowOpen = false;
    gRecording.store(false, std::memory_order_release);
    gPending = {};
    clearSetLocked();
    path = gPath;
  }
  std::lock_guard lock(gFileMutex);
  gSavingStopped = true;
  if (const auto slash = path.rfind('/'); slash != std::string::npos) {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(path.substr(0, slash), error)) {
      std::filesystem::remove(entry.path(), error);
    }
  }
}

void fontsChanged() {
  gFontGeneration.fetch_add(1, std::memory_order_acq_rel);
}

uint64_t metricsEpoch() {
  return gMetricsEpoch.load(std::memory_order_acquire);
}

bool hasReactTags(JPreparedLayout::javaobject layout) {
  return layoutHasReactTags(layout);
}

bool active() {
  return gActive.load(std::memory_order_acquire) || gRecording.load(std::memory_order_acquire);
}

Taken take(const PreparedTextCacheKey& key, const MapBuffer& paragraphAttributes) {
  if (!gActive.load(std::memory_order_acquire) || !replayable(key.attributedString)) {
    return {};
  }
  auto identity = identityOf(key, paragraphAttributes);
  const auto hash = hashOf(identity);
  std::lock_guard lock(gMutex);
  auto [begin, end] = gReplayed.equal_range(hash);
  for (auto it = begin; it != end; ++it) {
    if (it->second.entry.identity != identity) {
      continue;
    }
    if (it->second.fontGeneration != gFontGeneration.load(std::memory_order_acquire) &&
        usesFontFamily(key.attributedString)) {
      // A font family was registered or replaced after this layout was built.
      gReplayed.erase(it);
      return {};
    }
    Taken taken{std::move(it->second.layout), it->second.hasReactTags, it->second.size, it->second.sizeEpoch};
    // A taken layout belongs to this window's set too, so the next activation replays it again.
    if (gRecording.load(std::memory_order_relaxed) && gRecorded.size() < kMaxEntries) {
      gRecorded.push_back(std::move(it->second.entry));
    }
    gReplayed.erase(it);
    return taken;
  }
  // Not replayed yet: the layout thread lays it out itself (and records it), so the replay skips it.
  auto [queuedBegin, queuedEnd] = gQueued.equal_range(hash);
  for (auto it = queuedBegin; it != queuedEnd; ++it) {
    if (gQueue[it->second] && gQueue[it->second]->identity == identity) {
      gQueue[it->second].reset();
      gQueued.erase(it);
      break;
    }
  }
  return {};
}

Recording begin(
    const PreparedTextCacheKey& key,
    const MapBuffer& attributedString,
    const MapBuffer& paragraphAttributes) {
  if (!gRecording.load(std::memory_order_acquire) || !replayable(key.attributedString)) {
    return {};
  }
  return {
      .active = true,
      .identity = identityOf(key, paragraphAttributes),
      .attributedString = {attributedString.data(), attributedString.data() + attributedString.size()},
      .paragraphAttributes =
          {paragraphAttributes.data(), paragraphAttributes.data() + paragraphAttributes.size()},
      .minWidth = key.layoutConstraints.minimumSize.width,
      .maxWidth = key.layoutConstraints.maximumSize.width,
      .minHeight = key.layoutConstraints.minimumSize.height,
      .maxHeight = key.layoutConstraints.maximumSize.height,
  };
}

void commit(Recording&& recording) {
  if (!recording.active) {
    return;
  }
  Entry entry{
      .identity = std::move(recording.identity),
      .attributedString = std::move(recording.attributedString),
      .paragraphAttributes = std::move(recording.paragraphAttributes),
      .minWidth = recording.minWidth,
      .maxWidth = recording.maxWidth,
      .minHeight = recording.minHeight,
      .maxHeight = recording.maxHeight,
  };
  std::lock_guard lock(gMutex);
  if (gRecording.load(std::memory_order_relaxed) && gRecorded.size() < kMaxEntries) {
    gRecorded.push_back(std::move(entry));
  }
}

} // namespace facebook::react::LoomTextWarm

extern "C" JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomTextWarm_nativeClear(JNIEnv*, jclass) {
  facebook::react::LoomTextWarm::clear();
}

extern "C" JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomTextWarm_nativeFontsChanged(JNIEnv*, jclass) {
  facebook::react::LoomTextWarm::fontsChanged();
}

extern "C" JNIEXPORT void JNICALL
Java_com_facebook_react_fabric_LoomTextWarm_nativeInvalidate(JNIEnv*, jclass, jlong generation) {
  facebook::react::LoomTextWarm::invalidate(static_cast<uint64_t>(generation));
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomTextWarm_nativeActivate(
    JNIEnv*,
    jclass,
    jstring path,
    jstring config,
    jlong generation,
    jboolean replaySet) {
  try {
    return facebook::react::LoomTextWarm::activate(
               facebook::jni::wrap_alias(path)->toStdString(),
               facebook::jni::wrap_alias(config)->toStdString(),
               static_cast<uint64_t>(generation),
               replaySet == JNI_TRUE)
        ? JNI_TRUE
        : JNI_FALSE;
  } catch (...) {
    // A replay that fails leaves the layouts to be prepared as usual.
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT void JNICALL
Java_com_facebook_react_fabric_LoomTextWarm_nativeFinishWindow(JNIEnv*, jclass, jlong generation) {
  try {
    facebook::react::LoomTextWarm::finishWindow(static_cast<uint64_t>(generation));
  } catch (...) {
  }
}
