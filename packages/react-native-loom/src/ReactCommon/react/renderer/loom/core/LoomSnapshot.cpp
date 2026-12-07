/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomSnapshot.h"

#if LOOM_RENDERER

#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <cctype>
#include <sstream>
#include <unordered_set>

#include <folly/json.h>
#include <glog/logging.h>

#include "LoomMarks.h"

namespace facebook::react {

namespace {

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

uint32_t hashAppend(uint32_t hash, const std::string& text) {
  for (const char c : text) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 16777619u; // FNV-1a, 32 bit
  }
  return hash;
}

/** What a first render must reproduce to hydrate: component and host types, texts, boundaries and child counts. A
 * differing prop is not a mismatch (the replayed view is adopted and the prop written), so props are not hashed. */
uint64_t structureDigest(const Snapshot& snapshot) {
  uint64_t hash = 14695981039346656037ull; // FNV-1a, 64 bit
  const auto byte = [&hash](uint8_t value) {
    hash ^= value;
    hash *= 1099511628211ull;
  };
  const auto text = [&](const std::string& value) {
    for (const char c : value) {
      byte(static_cast<uint8_t>(c));
    }
    byte(0xff);
  };
  const auto number = [&](uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
      byte(static_cast<uint8_t>(value >> shift));
    }
  };
  for (const auto& node : snapshot.nodes) {
    text(node.componentName);
    text(node.jsType);
    text(node.nativeType);
    text(node.text);
    text(node.shellId);
    number(node.isText ? 1 : 0);
    number(node.placeholder ? 1 : 0);
    number(node.boundaryOpen);
    number(node.boundaryClose);
    number(node.children.size());
  }
  return hash == 0 ? 1 : hash;
}

std::string digestHex(uint64_t digest) {
  char out[24];
  std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(digest));
  return out;
}

std::string hexHash(uint32_t hash) {
  char out[16];
  std::snprintf(out, sizeof(out), "%08x", hash);
  return out;
}

/** The member `name` of an object, or nullptr (a JSON shape check that cannot throw). */
const folly::dynamic* fieldOf(const folly::dynamic& object, const char* name) {
  if (!object.isObject()) {
    return nullptr;
  }
  for (const auto& item : object.items()) {
    if (item.first.isString() && item.first.getString() == name) {
      return &item.second;
    }
  }
  return nullptr;
}

bool stringField(const folly::dynamic& object, const char* name, std::string& out) {
  const auto* value = fieldOf(object, name);
  if (value == nullptr || !value->isString()) {
    return false;
  }
  out = value->getString();
  return true;
}

bool intField(const folly::dynamic& object, const char* name, int64_t& out) {
  const auto* value = fieldOf(object, name);
  if (value == nullptr || !(value->isInt() || value->isBool())) {
    return false;
  }
  // Booleans are written as `true`/`false` (isText, disabled); both shapes read the same.
  out = value->isBool() ? (value->getBool() ? 1 : 0) : value->getInt();
  return true;
}

bool floatField(const folly::dynamic& object, const char* name, float& out) {
  const auto* value = fieldOf(object, name);
  if (value == nullptr || !value->isNumber()) {
    return false;
  }
  out = static_cast<float>(value->asDouble());
  return true;
}

bool tagArray(const folly::dynamic& object, const char* name, std::vector<Tag>& out) {
  const auto* value = fieldOf(object, name);
  if (value == nullptr || !value->isArray()) {
    return false;
  }
  out.clear();
  out.reserve(value->size());
  for (const auto& entry : *value) {
    if (!entry.isInt()) {
      return false;
    }
    out.push_back(static_cast<Tag>(entry.getInt()));
  }
  return true;
}

/** dp/pt rounded to a whole number: the environment's size is compared at that resolution. */
int roundedSize(float value) {
  return static_cast<int>(std::lround(value));
}

} // namespace

bool snapshotIsSound(const Snapshot& snapshot) {
  std::unordered_map<Tag, const SnapshotNode*> byTag;
  byTag.reserve(snapshot.nodes.size());
  for (const auto& node : snapshot.nodes) {
    if (node.tag == 0 || !byTag.emplace(node.tag, &node).second) {
      return false;
    }
  }
  // A tree has one parent per node: more references than nodes (a hostile 1,000,000-entry array)
  // is rejected before anything walks them.
  size_t references = snapshot.rootChildren.size();
  for (const auto& node : snapshot.nodes) {
    if (node.isText && !node.children.empty()) {
      return false;
    }
    references += node.children.size();
  }
  if (references > snapshot.nodes.size()) {
    return false;
  }
  std::unordered_set<Tag> visited;
  visited.reserve(snapshot.nodes.size());
  std::vector<Tag> pending(snapshot.rootChildren.rbegin(), snapshot.rootChildren.rend());
  while (!pending.empty()) {
    const auto tag = pending.back();
    pending.pop_back();
    const auto found = byTag.find(tag);
    if (found == byTag.end() || !visited.insert(tag).second) {
      return false; // a missing node, a second parent, or a cycle
    }
    for (const auto child : found->second->children) {
      pending.push_back(child);
    }
  }
  return visited.size() == snapshot.nodes.size();
}

int64_t snapshotNowMs() {
  return nowMs();
}

folly::dynamic toDynamic(const Snapshot& snapshot) {
  folly::dynamic nodes = folly::dynamic::array();
  nodes.reserve(snapshot.nodes.size());
  for (const auto& node : snapshot.nodes) {
    folly::dynamic children = folly::dynamic::array();
    children.reserve(node.children.size());
    for (const auto child : node.children) {
      children.push_back(static_cast<int64_t>(child));
    }
    nodes.push_back(folly::dynamic::object(
        "tag", static_cast<int64_t>(node.tag))("component", node.componentName)(
        "jsType", node.jsType)("nativeType", node.nativeType)(
        "propsHash", static_cast<int64_t>(node.propsHash))(
        "props", node.props)("text", node.text)("isText", node.isText)(
        "shellId", node.shellId)("shellColor", node.shellColor)(
        "placeholder", node.placeholder)("boundaryOpen", static_cast<int64_t>(node.boundaryOpen))(
        "boundaryClose", static_cast<int64_t>(node.boundaryClose))("children", std::move(children)));
  }
  folly::dynamic rootChildren = folly::dynamic::array();
  rootChildren.reserve(snapshot.rootChildren.size());
  for (const auto child : snapshot.rootChildren) {
    rootChildren.push_back(static_cast<int64_t>(child));
  }
  return folly::dynamic::object(
      "version", static_cast<int64_t>(snapshot.version))("routeKey", snapshot.routeKey)(
      "appKey", snapshot.appKey)("appVersion", snapshot.appVersion)("buildNumber", snapshot.buildNumber)("scheme", snapshot.scheme)("variant", snapshot.variant)("locale", snapshot.locale)(
      "width", snapshot.width)("height", snapshot.height)("fontScale", snapshot.fontScale)(
      "osVersion", snapshot.osVersion)("capturedAtMs", snapshot.capturedAtMs)("maxAgeMs", snapshot.maxAgeMs)(
      "rootChildren", std::move(rootChildren))("nodes", std::move(nodes));
}

bool fromDynamic(const folly::dynamic& value, Snapshot& snapshot) {
  if (!value.isObject()) {
    return false;
  }
  int64_t version = 0;
  if (!intField(value, "version", version)) {
    return false;
  }
  Snapshot parsed;
  parsed.version = static_cast<uint32_t>(version);
  if (!stringField(value, "routeKey", parsed.routeKey) ||
      !stringField(value, "appKey", parsed.appKey) ||
      !stringField(value, "buildNumber", parsed.buildNumber) ||
      !stringField(value, "appVersion", parsed.appVersion) ||
      !stringField(value, "scheme", parsed.scheme) ||
      !stringField(value, "locale", parsed.locale) ||
      !floatField(value, "width", parsed.width) ||
      !floatField(value, "height", parsed.height) ||
      !floatField(value, "fontScale", parsed.fontScale) ||
      !stringField(value, "osVersion", parsed.osVersion) ||
      !intField(value, "capturedAtMs", parsed.capturedAtMs) ||
      !intField(value, "maxAgeMs", parsed.maxAgeMs) ||
      !tagArray(value, "rootChildren", parsed.rootChildren)) {
    return false;
  }
  stringField(value, "variant", parsed.variant); // v5; older files are misses by version anyway
  const auto* nodes = fieldOf(value, "nodes");
  if (nodes == nullptr || !nodes->isArray()) {
    return false;
  }
  parsed.nodes.reserve(nodes->size());
  for (const auto& entry : *nodes) {
    SnapshotNode node;
    int64_t tag = 0;
    int64_t propsHash = 0;
    int64_t isText = 0;
    if (!intField(entry, "tag", tag) || !stringField(entry, "component", node.componentName) ||
        !stringField(entry, "jsType", node.jsType) || !intField(entry, "propsHash", propsHash) ||
        !stringField(entry, "text", node.text) || !intField(entry, "isText", isText) ||
        !tagArray(entry, "children", node.children)) {
      return false;
    }
    const auto* props = fieldOf(entry, "props");
    if (props == nullptr) {
      return false;
    }
    node.tag = static_cast<Tag>(tag);
    if (!stringField(entry, "nativeType", node.nativeType)) {
      node.nativeType = node.jsType;
    }
    node.propsHash = static_cast<uint32_t>(propsHash);
    node.isText = isText != 0;
    node.props = *props;
    // v3 additions; a file without them (a shell-less capture) reads as no shell and no placeholder.
    int64_t placeholder = 0;
    stringField(entry, "shellId", node.shellId);
    if (const auto* shellColor = fieldOf(entry, "shellColor")) {
      node.shellColor = *shellColor; // the processed colour the JS record sent
    }
    if (intField(entry, "placeholder", placeholder)) {
      node.placeholder = placeholder != 0;
    }
    int64_t boundary = 0;
    if (intField(entry, "boundaryOpen", boundary)) {
      node.boundaryOpen = static_cast<uint8_t>(boundary);
    }
    if (intField(entry, "boundaryClose", boundary)) {
      node.boundaryClose = static_cast<uint8_t>(boundary);
    }
    parsed.nodes.push_back(std::move(node));
  }
  if (!snapshotIsSound(parsed)) {
    return false;
  }
  snapshot = std::move(parsed);
  return true;
}


// ---- the store ------------------------------------------------------------------------------------

namespace {

constexpr int64_t kIndexVersion = 3; // 3: environment keys carry the OS version
constexpr float kBundledFontScaleTolerance = 0.15f;

/** "en" of "en-US" / "en_US": a bundled snapshot ignores the region. */
std::string languageOf(const std::string& locale) {
  const auto end = locale.find_first_of("-_");
  auto language = locale.substr(0, end);
  for (auto& c : language) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return language;
}

/** "18" of "18.6.2"; an Android API level is its own major. */
std::string osMajorOf(const std::string& version) {
  return version.substr(0, version.find('.'));
}

} // namespace

LoomSnapshotStore& LoomSnapshotStore::shared() {
  static LoomSnapshotStore store;
  return store;
}

void LoomSnapshotStore::setDirectory(std::string directory) {
  std::lock_guard lock(mutex_);
  if (directory == directory_) {
    // Configured again for the same launch (Android applies the config at prefetch and again when the
    // settings load): the index is the same, and what this launch loaded (a bundled hit) must stay.
    return;
  }
  directory_ = std::move(directory);
  indexLoaded_ = false;
  launchKeys_.clear();
  routes_.clear();
  bundledDisabled_.clear();
  bundledLoaded_.clear();
  variant_.clear(); // the index of this directory supplies it
  variantSet_ = false;
}

void LoomSnapshotStore::setLaunchKey(std::string launchKey) {
  std::lock_guard lock(mutex_);
  launchKey_ = launchKey.empty() ? "default" : std::move(launchKey);
}

std::string LoomSnapshotStore::launchKey() const {
  std::lock_guard lock(mutex_);
  return launchKey_;
}

void LoomSnapshotStore::setEnv(LoomSnapshotEnv env) {
  std::lock_guard lock(mutex_);
  env_ = std::move(env);
}

LoomSnapshotEnv LoomSnapshotStore::env() const {
  std::lock_guard lock(mutex_);
  return env_;
}

void LoomSnapshotStore::setVariant(std::string variant) {
  std::lock_guard lock(mutex_);
  readIndexLocked();
  variantSet_ = true;
  if (variant_ == variant) {
    return;
  }
  variant_ = std::move(variant);
  writeIndexLocked();
}

void LoomSnapshotStore::setNativeVariant(std::string variant) {
  std::lock_guard lock(mutex_);
  nativeVariant_ = std::move(variant);
}

std::string LoomSnapshotStore::effectiveVariantLocked() const {
  return nativeVariant_.empty() ? variant_ : nativeVariant_;
}

std::string LoomSnapshotStore::effectiveVariant() {
  std::lock_guard lock(mutex_);
  readIndexLocked();
  return effectiveVariantLocked();
}

LoomSnapshotEnv LoomSnapshotStore::withVariantLocked(LoomSnapshotEnv env) {
  if (env.variant.empty()) {
    readIndexLocked();
    env.variant = effectiveVariantLocked();
  }
  return env;
}

std::string LoomSnapshotStore::envKeyOf(const LoomSnapshotEnv& env) {
  return env.appVersion + "|" + env.buildNumber + "|" + env.scheme + "|" + env.variant + "|" +
      env.locale + "|" + std::to_string(static_cast<int>(std::lround(env.fontScale * 100))) + "|" +
      std::to_string(roundedSize(env.width)) + "x" + std::to_string(roundedSize(env.height)) + "|" +
      env.osVersion;
}

uint32_t LoomSnapshotStore::envHash(const std::string& routeKey, const LoomSnapshotEnv& env) {
  return hashAppend(hashAppend(2166136261u, routeKey + "|"), envKeyOf(env));
}

std::string LoomSnapshotStore::fileNameFor(
    const std::string& routeKey,
    const LoomSnapshotEnv& env) {
  return hexHash(envHash(routeKey, env)) + ".json";
}

bool LoomSnapshotStore::envMatches(const Snapshot& snapshot, const LoomSnapshotEnv& env) {
  return snapshot.appVersion == env.appVersion && snapshot.buildNumber == env.buildNumber &&
      snapshot.scheme == env.scheme && snapshot.variant == env.variant &&
      snapshot.locale == env.locale && std::abs(snapshot.fontScale - env.fontScale) < 0.01f &&
      std::abs(snapshot.width - env.width) <= 1.0f &&
      std::abs(snapshot.height - env.height) <= 1.0f && snapshot.osVersion == env.osVersion;
}

LoomSnapshotStore::VariantInfo* LoomSnapshotStore::findVariant(
    RouteInfo& route,
    const std::string& envKey) {
  for (auto& variant : route.variants) {
    if (variant.envKey == envKey) {
      return &variant;
    }
  }
  return nullptr;
}

std::filesystem::path LoomSnapshotStore::filePath(const std::string& name) const {
  return directory_ / name;
}

void LoomSnapshotStore::readIndexLocked() {
  if (indexLoaded_ || directory_.empty()) {
    return;
  }
  indexLoaded_ = true;
  std::ifstream in(filePath("index.json"), std::ios::binary);
  if (!in) {
    return;
  }
  std::stringstream buffer;
  buffer << in.rdbuf();
  const auto text = buffer.str();
  if (text.empty()) {
    return;
  }
  try {
    const auto parsed = folly::parseJson(text);
    int64_t version = 0;
    if (!intField(parsed, "version", version) || version != kIndexVersion) {
      // An index of another shape (an older build's): the snapshots are a cache, so start empty and
      // drop the files nothing points at any more.
      LOG(INFO) << "Loom snapshots: old index shape; starting empty";
      std::error_code error;
      for (const auto& entry : std::filesystem::directory_iterator(directory_, error)) {
        const auto extension = entry.path().extension();
        if (extension == ".json" || extension == ".tmp") {
          std::filesystem::remove(entry.path(), error);
        }
      }
      return;
    }
    std::string variant;
    if (stringField(parsed, "variant", variant) && !variantSet_) {
      variant_ = std::move(variant);
    }
    if (const auto* launchKeys = fieldOf(parsed, "launchKeys");
        launchKeys != nullptr && launchKeys->isObject()) {
      for (const auto& entry : launchKeys->items()) {
        if (entry.first.isString() && entry.second.isString()) {
          launchKeys_[entry.first.getString()] = entry.second.getString();
        }
      }
    }
    if (const auto* disabled = fieldOf(parsed, "bundledDisabled");
        disabled != nullptr && disabled->isObject()) {
      for (const auto& entry : disabled->items()) {
        if (entry.first.isString() && entry.second.isString()) {
          bundledDisabled_[entry.first.getString()] = entry.second.getString();
        }
      }
    }
    const auto readState = [](const folly::dynamic& object, DisableState& state) {
      int64_t disabled = 0;
      intField(object, "disabled", disabled);
      state.disabled = disabled != 0;
      stringField(object, "disabledAtVersion", state.disabledAtVersion);
      stringField(object, "disabledAtBuild", state.disabledAtBuild);
    };
    if (const auto* routes = fieldOf(parsed, "routes"); routes != nullptr && routes->isObject()) {
      for (const auto& entry : routes->items()) {
        if (!entry.first.isString() || !entry.second.isObject()) {
          continue;
        }
        RouteInfo info;
        readState(entry.second, info);
        if (const auto* variants = fieldOf(entry.second, "variants");
            variants != nullptr && variants->isArray()) {
          for (const auto& item : *variants) {
            VariantInfo variantInfo;
            int64_t mismatches = 0;
            readState(item, variantInfo);
            stringField(item, "file", variantInfo.file);
            stringField(item, "envKey", variantInfo.envKey);
            stringField(item, "appVersion", variantInfo.appVersion);
            stringField(item, "buildNumber", variantInfo.buildNumber);
            stringField(item, "bundle", variantInfo.bundle);
            intField(item, "mismatches", mismatches);
            intField(item, "lastUsedMs", variantInfo.lastUsedMs);
            variantInfo.mismatches = static_cast<int>(mismatches);
            std::string digestText;
            stringField(item, "digest", digestText);
            variantInfo.digest = digestText.empty() ? 0 : std::strtoull(digestText.c_str(), nullptr, 16);
            if (const auto* confirmed = fieldOf(item, "confirmed"); confirmed != nullptr && confirmed->isBool()) {
              variantInfo.confirmed = confirmed->asBool();
            }
            info.variants.push_back(std::move(variantInfo));
          }
        }
        routes_[entry.first.getString()] = std::move(info);
      }
    }
  } catch (const std::exception& error) {
    LOG(WARNING) << "Loom snapshots: unreadable index (" << error.what() << "); starting empty";
    launchKeys_.clear();
    routes_.clear();
    bundledDisabled_.clear();
  }
  applyBundleLocked();
}

void LoomSnapshotStore::applyBundleLocked() {
  if (bundle_.empty()) {
    return;
  }
  bool changed = false;
  const auto reEnable = [&](DisableState& state) {
    if (!state.disabled) {
      return;
    }
    LoomMarks::trace("route re-enabled", "bundle=" + bundle_);
    state.disabled = false;
    state.disabledAtVersion.clear();
    state.disabledAtBuild.clear();
  };
  for (auto& entry : routes_) {
    for (auto& variant : entry.second.variants) {
      if (variant.bundle == bundle_) {
        continue;
      }
      if (variant.disabled) {
        variant.mismatches = 0;
      }
      reEnable(variant);
      variant.bundle = bundle_;
      changed = true;
    }
    if (entry.second.disabled) {
      reEnable(entry.second);
      changed = true;
    }
  }
  if (changed) {
    writeIndexLocked();
  }
}

void LoomSnapshotStore::noteBundle(const std::string& identity) {
  std::lock_guard lock(mutex_);
  bundle_ = identity;
  if (directory_.empty()) {
    return; // applied when the index is read, once the directory is set
  }
  readIndexLocked(); // applies it on the first read
  if (indexLoaded_) {
    applyBundleLocked(); // already read: a later bundle (a reload) still counts
  }
}

std::string LoomSnapshotStore::launchModules() {
  std::lock_guard lock(mutex_);
  if (directory_.empty() || bundle_.empty()) {
    return {};
  }
  std::ifstream in(filePath("launch-modules.txt"), std::ios::binary);
  std::string bundle;
  std::string modules;
  if (!in || !std::getline(in, bundle) || bundle != bundle_ || !std::getline(in, modules)) {
    return {};
  }
  return modules;
}

void LoomSnapshotStore::setLaunchModules(const std::string& modules) {
  std::lock_guard lock(mutex_);
  if (directory_.empty() || bundle_.empty() || modules.find('\n') != std::string::npos) {
    return;
  }
  writeFileAtomically(filePath("launch-modules.txt"), bundle_ + "\n" + modules);
}

std::pair<size_t, uint64_t> LoomSnapshotStore::storedSize() {
  std::filesystem::path directory;
  {
    std::lock_guard lock(mutex_);
    directory = directory_;
  }
  size_t files = 0;
  uint64_t bytes = 0;
  std::error_code error;
  if (directory.empty() || !std::filesystem::is_directory(directory, error)) {
    return {0, 0};
  }
  for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
    if (entry.is_regular_file(error)) {
      ++files;
      bytes += entry.file_size(error);
    }
  }
  return {files, bytes};
}

void LoomSnapshotStore::clearAll() {
  std::lock_guard lock(mutex_);
  launchKeys_.clear();
  routes_.clear();
  bundledDisabled_.clear();
  bundledLoaded_.clear();
  preloaded_ = {};
  indexLoaded_ = true; // empty in memory: nothing to read back
  if (directory_.empty()) {
    return;
  }
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(directory_, error)) {
    const auto extension = entry.path().extension();
    if (extension == ".json" || extension == ".tmp") {
      std::filesystem::remove(entry.path(), error);
    }
  }
  if (!variant_.empty()) {
    writeIndexLocked(); // the app's variant is a setting, not content: it survives a logout
  }
}

void LoomSnapshotStore::setSplashCapturer(SplashCapturer capturer) {
  std::lock_guard lock(mutex_);
  splashCapturer_ = std::move(capturer);
}

void LoomSnapshotStore::captureSplash(Tag tag, const folly::dynamic& animation) {
  SplashCapturer capturer;
  {
    std::lock_guard lock(mutex_);
    capturer = splashCapturer_;
  }
  if (capturer) {
    capturer(tag, animation);
  }
}

void LoomSnapshotStore::invalidate(const std::string& reason) {
  LoomMarks::trace("invalidate", "reason=" + reason);
  clearAll();
}

void LoomSnapshotStore::writeIndexLocked() {
  if (directory_.empty()) {
    return;
  }
  folly::dynamic launchKeys = folly::dynamic::object();
  for (const auto& entry : launchKeys_) {
    launchKeys[entry.first] = entry.second;
  }
  folly::dynamic bundledDisabled = folly::dynamic::object();
  for (const auto& entry : bundledDisabled_) {
    bundledDisabled[entry.first] = entry.second;
  }
  folly::dynamic routes = folly::dynamic::object();
  for (const auto& entry : routes_) {
    folly::dynamic variants = folly::dynamic::array();
    for (const auto& variant : entry.second.variants) {
      variants.push_back(folly::dynamic::object("file", variant.file)("envKey", variant.envKey)(
          "appVersion", variant.appVersion)("buildNumber", variant.buildNumber)(
          "mismatches", variant.mismatches)("disabled", variant.disabled)(
          "disabledAtVersion", variant.disabledAtVersion)(
          "disabledAtBuild", variant.disabledAtBuild)("lastUsedMs", variant.lastUsedMs)(
          "bundle", variant.bundle)("digest", digestHex(variant.digest))(
          "confirmed", variant.confirmed));
    }
    routes[entry.first] = folly::dynamic::object("disabled", entry.second.disabled)(
        "disabledAtVersion", entry.second.disabledAtVersion)(
        "disabledAtBuild", entry.second.disabledAtBuild)("variants", std::move(variants));
  }
  const auto text = folly::toJson(folly::dynamic::object("version", kIndexVersion)(
      "variant", variant_)("launchKeys", std::move(launchKeys))(
      "bundledDisabled", std::move(bundledDisabled))("routes", std::move(routes)));
  writeFileAtomically(filePath("index.json"), text);
}

bool LoomSnapshotStore::writeFileAtomically(
    const std::filesystem::path& path,
    const std::string& contents) {
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  auto temporary = path;
  temporary += ".tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) {
      return false;
    }
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    out.flush();
    if (!out) {
      out.close();
      std::filesystem::remove(temporary, error); // never leave a partial file behind
      return false;
    }
  }
  std::filesystem::rename(temporary, path, error);
  if (error) {
    std::filesystem::remove(temporary, error);
    return false;
  }
  return true;
}

void LoomSnapshotStore::eraseFileLocked(const std::string& file) {
  if (file.empty() || directory_.empty()) {
    return;
  }
  std::error_code error;
  std::filesystem::remove(filePath(file), error);
}

void LoomSnapshotStore::trimLocked() {
  while (true) {
    size_t files = 0;
    RouteInfo* oldestRoute = nullptr;
    std::string oldestRouteKey;
    size_t oldestIndex = 0;
    for (auto& entry : routes_) {
      for (size_t i = 0; i < entry.second.variants.size(); i++) {
        const auto& variant = entry.second.variants[i];
        if (variant.file.empty()) {
          continue;
        }
        files++;
        if (oldestRoute == nullptr ||
            variant.lastUsedMs < oldestRoute->variants[oldestIndex].lastUsedMs) {
          oldestRoute = &entry.second;
          oldestRouteKey = entry.first;
          oldestIndex = i;
        }
      }
    }
    if (files <= kMaxSnapshots || oldestRoute == nullptr) {
      return;
    }
    eraseFileLocked(oldestRoute->variants[oldestIndex].file);
    oldestRoute->variants.erase(oldestRoute->variants.begin() + static_cast<long>(oldestIndex));
    if (oldestRoute->variants.empty() && !oldestRoute->disabled) {
      for (auto it = launchKeys_.begin(); it != launchKeys_.end();) {
        if (it->second == oldestRouteKey) {
          it = launchKeys_.erase(it);
        } else {
          ++it;
        }
      }
      routes_.erase(oldestRouteKey);
    }
  }
}

void LoomSnapshotStore::setBundledManifest(const std::string& manifestJson, BundledLoader loader) {
  std::vector<BundledSnapshot> files;
  try {
    const auto manifest = folly::parseJson(manifestJson);
    const auto* list = fieldOf(manifest, "files");
    if (list != nullptr && list->isArray()) {
      for (const auto& item : *list) {
        BundledSnapshot entry;
        if (!stringField(item, "file", entry.file) || !stringField(item, "route", entry.route) ||
            !stringField(item, "launchKey", entry.launchKey) ||
            !stringField(item, "scheme", entry.scheme) ||
            !stringField(item, "locale", entry.locale) ||
            !floatField(item, "fontScale", entry.fontScale) ||
            !floatField(item, "width", entry.width) || !floatField(item, "height", entry.height)) {
          continue; // one bad entry never disables the others
        }
        stringField(item, "variant", entry.variant);
        stringField(item, "osVersion", entry.osVersion);
        files.push_back(std::move(entry));
      }
    }
  } catch (const std::exception& error) {
    LOG(WARNING) << "Loom snapshots: unreadable bundled manifest (" << error.what() << ")";
    files.clear();
  }
  std::lock_guard lock(mutex_);
  bundledFiles_ = std::move(files);
  bundledLoader_ = std::move(loader);
}

void LoomSnapshotStore::preload(const std::string& launchKey) {
  // `env()` locks, so read it before taking the lock here.
  const auto environment = env();
  std::lock_guard lock(mutex_);
  if (preloaded_.valid() && preloadedKey_ == launchKey) {
    return; // already started for this launch
  }
  preloadedKey_ = launchKey;
  preloadedEnv_ = environment;
  auto promise = std::make_shared<std::promise<std::optional<Snapshot>>>();
  preloaded_ = promise->get_future().share();
  std::thread([this, launchKey, environment, promise] {
    std::optional<Snapshot> result;
    try {
      result = load(launchKey, environment);
    } catch (...) {
    }
    promise->set_value(std::move(result));
  }).detach();
}

std::optional<Snapshot> LoomSnapshotStore::takePreloaded(
    const std::string& launchKey,
    const LoomSnapshotEnv& env) {
  std::shared_future<std::optional<Snapshot>> pending;
  LoomSnapshotEnv readEnv;
  {
    std::lock_guard lock(mutex_);
    if (!preloaded_.valid() || preloadedKey_ != launchKey) {
      return std::nullopt;
    }
    pending = preloaded_;
    readEnv = preloadedEnv_;
  }
  if (pending.wait_for(std::chrono::milliseconds(1500)) != std::future_status::ready) {
    LoomMarks::trace("preload", "miss reason=not-ready");
    return std::nullopt;
  }
  const bool sameEnv = readEnv.appVersion == env.appVersion && readEnv.buildNumber == env.buildNumber && readEnv.scheme == env.scheme &&
      readEnv.locale == env.locale && readEnv.fontScale == env.fontScale &&
      readEnv.width == env.width && readEnv.height == env.height && readEnv.osVersion == env.osVersion;
  if (!sameEnv) {
    LoomMarks::trace("preload", "miss reason=env-changed");
    return std::nullopt;
  }
  auto snapshot = pending.get();
  {
    // One launch consumes it: a later surface start (reload) loads the file again.
    std::lock_guard lock(mutex_);
    preloaded_ = {};
  }
  LoomMarks::trace("preload", snapshot.has_value() ? "hit" : "miss reason=no-file");
  return snapshot;
}

std::optional<Snapshot> LoomSnapshotStore::load(
    const std::string& launchKey,
    const LoomSnapshotEnv& requested) {
  std::lock_guard lock(mutex_);
  lastLaunch_ = LaunchOutcome{launchKey, "no-directory", 0, 0};
  const auto env = withVariantLocked(requested);
  // The runtime store first (this device's own capture); a bundled file only when it has nothing.
  if (auto hit = loadRuntimeLocked(launchKey, env)) {
    bundledLoaded_.erase(hit->routeKey + "|" + envKeyOf(env)); // a runtime hit is not a bundled one
    return hit;
  }
  if (lastLaunch_.outcome == "route-disabled") {
    return std::nullopt; // the app or a mismatch switched this off: not even a bundled file
  }
  return loadBundledLocked(launchKey, env);
}

std::optional<Snapshot> LoomSnapshotStore::loadRuntimeLocked(
    const std::string& launchKey,
    const LoomSnapshotEnv& env) {
  if (directory_.empty()) {
    return std::nullopt;
  }
  readIndexLocked();
  lastLaunch_.outcome = "unknown-launch";
  const auto mapping = launchKeys_.find(launchKey);
  if (mapping == launchKeys_.end()) {
    return std::nullopt;
  }
  const auto routeKey = mapping->second;
  lastLaunch_.outcome = "no-route";
  const auto route = routes_.find(routeKey);
  if (route == routes_.end()) {
    return std::nullopt;
  }
  reEnableOnNewVersion(route->second, env.appVersion, env.buildNumber);
  lastLaunch_.outcome = "route-disabled";
  if (route->second.disabled) {
    return std::nullopt;
  }
  lastLaunch_.outcome = "no-file-for-this-environment";
  auto* variant = findVariant(route->second, envKeyOf(env));
  if (variant == nullptr) {
    return std::nullopt;
  }
  reEnableOnNewVersion(*variant, env.appVersion, env.buildNumber);
  lastLaunch_.outcome = "route-disabled";
  if (variant->disabled) {
    return std::nullopt;
  }
  lastLaunch_.outcome = "unconfirmed";
  if (!variant->confirmed) {
    return std::nullopt; // captured once, not yet seen again: this launch is normal and captures again
  }
  lastLaunch_.outcome = "no-file-for-this-environment";
  const auto name = fileNameFor(routeKey, env);
  const auto path = filePath(name);
  std::error_code error;
  const auto readStart = std::chrono::steady_clock::now();
  if (!std::filesystem::exists(path, error)) {
    return std::nullopt;
  }
  lastLaunch_.outcome = "unreadable";
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::stringstream buffer;
  buffer << in.rdbuf();
  const auto text = buffer.str();
  const auto readMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - readStart).count();
  LoomMarks::mark(LoomMarks::kReadDone);
  Snapshot snapshot;
  bool ok = false;
  const auto parseStart = std::chrono::steady_clock::now();
  try {
    ok = fromDynamic(folly::parseJson(text), snapshot);
  } catch (const std::exception& error2) {
    LOG(WARNING) << "Loom snapshots: unreadable snapshot " << name << " (" << error2.what()
                 << ")";
  }
  const auto parseMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - parseStart).count();
  LoomMarks::mark(LoomMarks::kParseDone);
  LoomMarks::trace(
      "load timings", "read_ms=" + std::to_string(static_cast<int>(readMs)) + " parse_ms=" +
          std::to_string(static_cast<int>(parseMs)) + " bytes=" + std::to_string(text.size()));
  lastLaunch_.readMs = readMs;
  lastLaunch_.parseMs = parseMs;
  lastLaunch_.outcome = "environment-or-version-mismatch";
  if (!ok || snapshot.version != Snapshot::kVersion || snapshot.routeKey != routeKey ||
      !envMatches(snapshot, env)) {
    eraseFileLocked(name);
    variant->file.clear();
    writeIndexLocked();
    return std::nullopt;
  }
  if (snapshot.capturedAtMs + snapshot.maxAgeMs < nowMs()) {
    lastLaunch_.outcome = "stale";
    eraseFileLocked(name); // stale: a miss, and the file is not kept
    variant->file.clear();
    writeIndexLocked();
    return std::nullopt;
  }
  // The hit path does no write at all: an index write here (atomic rename) was most of the load
  // time. `recordHydrated` and the next capture keep `lastUsed` current for the LRU.
  variant->file = name;
  lastLaunch_.outcome = "hit";
  return snapshot;
}

std::optional<Snapshot> LoomSnapshotStore::loadBundledLocked(
    const std::string& launchKey,
    const LoomSnapshotEnv& env) {
  if (bundledFiles_.empty() || !bundledLoader_) {
    return std::nullopt;
  }
  readIndexLocked();
  // Tolerant match: the build ships these files, so the app version and build never matter. The
  // window may differ: any width, and a taller replay window is covered while the capture's kept
  // tail (the prune margin) reaches it.
  const auto language = languageOf(env.locale);
  const BundledSnapshot* best = nullptr;
  float bestDistance = 0;
  bool skippedDisabled = false;
  for (const auto& entry : bundledFiles_) {
    if (entry.launchKey != launchKey || entry.scheme != env.scheme || entry.variant != env.variant ||
        languageOf(entry.locale) != language ||
        std::abs(entry.fontScale - env.fontScale) > kBundledFontScaleTolerance ||
        (!entry.osVersion.empty() && osMajorOf(entry.osVersion) != osMajorOf(env.osVersion)) ||
        entry.height * (1.0f + kSnapshotPruneMarginScreens) < env.height) {
      continue;
    }
    const auto route = routes_.find(entry.route);
    const auto key = entry.route + "|" + envKeyOf(env);
    const auto off = bundledDisabled_.find(key);
    if ((route != routes_.end() && route->second.disabled) ||
        (off != bundledDisabled_.end() && off->second == env.buildNumber)) {
      skippedDisabled = true;
      continue;
    }
    const auto distance = std::abs(entry.width - env.width) + std::abs(entry.height - env.height);
    if (best == nullptr || distance < bestDistance) {
      best = &entry;
      bestDistance = distance;
    }
  }
  if (best == nullptr) {
    lastLaunch_.outcome = skippedDisabled ? "bundled-disabled" : lastLaunch_.outcome;
    return std::nullopt;
  }
  const auto readStart = std::chrono::steady_clock::now();
  lastLaunch_.outcome = "bundled-unreadable";
  std::optional<std::string> text;
  try {
    text = bundledLoader_(best->file);
  } catch (...) {
  }
  if (!text.has_value()) {
    return std::nullopt;
  }
  const auto readMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - readStart).count();
  LoomMarks::mark(LoomMarks::kReadDone);
  Snapshot snapshot;
  bool ok = false;
  const auto parseStart = std::chrono::steady_clock::now();
  try {
    ok = fromDynamic(folly::parseJson(*text), snapshot);
  } catch (const std::exception& error) {
    LOG(WARNING) << "Loom snapshots: unreadable bundled snapshot " << best->file << " ("
                 << error.what() << ")";
  }
  const auto parseMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - parseStart).count();
  LoomMarks::mark(LoomMarks::kParseDone);
  LoomMarks::trace(
      "load timings", "bundled read_ms=" + std::to_string(static_cast<int>(readMs)) + " parse_ms=" +
          std::to_string(static_cast<int>(parseMs)) + " bytes=" + std::to_string(text->size()));
  lastLaunch_.readMs = readMs;
  lastLaunch_.parseMs = parseMs;
  if (!ok || snapshot.version != Snapshot::kVersion || snapshot.routeKey != best->route) {
    return std::nullopt;
  }
  bundledLoaded_.insert(best->route + "|" + envKeyOf(env));
  lastLaunch_.outcome = "bundled-hit";
  return snapshot;
}

void LoomSnapshotStore::save(const Snapshot& snapshot, const std::string& launchKey) {
  if (snapshot.routeKey.empty()) {
    return;
  }
  std::lock_guard lock(mutex_);
  if (directory_.empty()) {
    return;
  }
  readIndexLocked();
  auto& route = routes_[snapshot.routeKey];
  reEnableOnNewVersion(route, snapshot.appVersion, snapshot.buildNumber);
  if (route.disabled) {
    return; // a disabled route is not revived by a capture at the same app version
  }
  Snapshot stored = snapshot;
  if (stored.capturedAtMs == 0) {
    stored.capturedAtMs = nowMs();
  }
  if (stored.maxAgeMs <= 0) {
    stored.maxAgeMs = Snapshot{}.maxAgeMs;
  }
  const LoomSnapshotEnv env{
      stored.appVersion, stored.buildNumber, stored.scheme, stored.variant, stored.locale,
      stored.fontScale, stored.width, stored.height, stored.osVersion};
  const auto envKey = envKeyOf(env);
  auto* existing = findVariant(route, envKey);
  if (existing != nullptr) {
    reEnableOnNewVersion(*existing, stored.appVersion, stored.buildNumber);
    if (existing->disabled) {
      return; // a mismatch switched this environment off: a capture does not revive it
    }
  }
  const auto name = fileNameFor(stored.routeKey, env);
  if (!writeFileAtomically(filePath(name), folly::toJson(toDynamic(stored)))) {
    LOG(WARNING) << "Loom snapshots: could not write " << name;
    return;
  }
  // Another app version or build never replays these: they are not kept next to the new capture.
  for (auto it = route.variants.begin(); it != route.variants.end();) {
    if (it->envKey != envKey &&
        (it->appVersion != stored.appVersion || it->buildNumber != stored.buildNumber)) {
      eraseFileLocked(it->file);
      it = route.variants.erase(it);
    } else {
      ++it;
    }
  }
  existing = findVariant(route, envKey);
  if (existing == nullptr) {
    // At most four environments per route: the least recently used one makes room.
    while (route.variants.size() >= kMaxVariantsPerRoute) {
      auto oldest = route.variants.begin();
      for (auto it = route.variants.begin(); it != route.variants.end(); ++it) {
        if (it->lastUsedMs < oldest->lastUsedMs) {
          oldest = it;
        }
      }
      eraseFileLocked(oldest->file);
      route.variants.erase(oldest);
    }
    route.variants.emplace_back();
    existing = &route.variants.back();
    existing->envKey = envKey;
    existing->appVersion = stored.appVersion;
    existing->buildNumber = stored.buildNumber;
  }
  bundledLoaded_.erase(stored.routeKey + "|" + envKey);
  const auto digest = structureDigest(stored);
  existing->confirmed = existing->digest != 0 && existing->digest == digest;
  existing->digest = digest;
  existing->file = name;
  existing->lastUsedMs = nowMs();
  existing->bundle = bundle_;
  launchKeys_[launchKey.empty() ? launchKey_ : launchKey] = stored.routeKey;
  trimLocked();
  writeIndexLocked();
}

void LoomSnapshotStore::reEnableOnNewVersion(
    DisableState& state,
    const std::string& appVersion,
    const std::string& buildNumber) {
  if (!state.disabled || state.disabledAtVersion.empty() ||
      (state.disabledAtVersion == appVersion && state.disabledAtBuild == buildNumber)) {
    return;
  }
  LoomMarks::trace("route re-enabled", "appVersion=" + appVersion + " build=" + buildNumber);
  state.disabledAtBuild.clear();
  state.disabled = false;
  state.disabledAtVersion.clear();
}

void LoomSnapshotStore::recordMismatch(const std::string& routeKey) {
  std::lock_guard lock(mutex_);
  readIndexLocked();
  const auto env = withVariantLocked(env_);
  const auto envKey = envKeyOf(env);
  const auto key = routeKey + "|" + envKey;
  if (bundledLoaded_.erase(key) > 0) {
    // The bundled file did not hydrate: no bundled lookup for this route and environment until the
    // next build. The first runtime capture for the environment replaces it from then on.
    LoomMarks::trace("bundled disabled", routeKey + " build=" + env.buildNumber);
    bundledDisabled_[key] = env.buildNumber;
    writeIndexLocked();
    return;
  }
  if (directory_.empty()) {
    return;
  }
  const auto route = routes_.find(routeKey);
  if (route == routes_.end()) {
    return;
  }
  auto* variant = findVariant(route->second, envKey);
  if (variant == nullptr) {
    return;
  }
  variant->mismatches++;
  // A snapshot that did not hydrate is never replayed again: its file goes now, and the next one must be
  // captured twice alike before a launch replays it.
  LoomMarks::trace("snapshot dropped", routeKey + " mismatches=" + std::to_string(variant->mismatches));
  eraseFileLocked(variant->file);
  variant->file.clear();
  variant->confirmed = false;
  variant->digest = 0;
  if (variant->mismatches >= 2) {
    // Two failed hydrations in a row: this environment's snapshot is wrong for the current JS, so
    // the environment goes back to a normal launch for good (a capture cannot revive it). The route's
    // other environments keep theirs.
    LoomMarks::trace(
        "route disabled", routeKey + " mismatches=" + std::to_string(variant->mismatches));
    variant->disabled = true;
    variant->disabledAtVersion = env.appVersion;
    variant->disabledAtBuild = env.buildNumber;
  }
  writeIndexLocked();
}

void LoomSnapshotStore::recordHydrated(const std::string& routeKey) {
  std::lock_guard lock(mutex_);
  if (directory_.empty()) {
    return;
  }
  readIndexLocked();
  const auto route = routes_.find(routeKey);
  if (route == routes_.end()) {
    return;
  }
  auto* variant = findVariant(route->second, envKeyOf(withVariantLocked(env_)));
  if (variant == nullptr) {
    return; // a bundled replay: nothing of its own to keep
  }
  variant->mismatches = 0; // a successful hydration ends the streak
  variant->lastUsedMs = nowMs();
  writeIndexLocked();
}

void LoomSnapshotStore::disable(const std::string& routeKey) {
  std::lock_guard lock(mutex_);
  if (directory_.empty()) {
    return;
  }
  readIndexLocked();
  auto& route = routes_[routeKey];
  route.disabled = true;
  route.disabledAtVersion = env_.appVersion;
  route.disabledAtBuild = env_.buildNumber;
  for (const auto& variant : route.variants) {
    eraseFileLocked(variant.file);
  }
  route.variants.clear();
  writeIndexLocked();
}

bool LoomSnapshotStore::disabled(const std::string& routeKey) {
  std::lock_guard lock(mutex_);
  if (directory_.empty()) {
    return false;
  }
  readIndexLocked();
  const auto route = routes_.find(routeKey);
  if (route == routes_.end()) {
    return false;
  }
  reEnableOnNewVersion(route->second, env_.appVersion, env_.buildNumber);
  if (route->second.disabled) {
    return true;
  }
  const auto* variant = findVariant(route->second, envKeyOf(withVariantLocked(env_)));
  return variant != nullptr && variant->disabled;
}

void LoomSnapshotStore::remove(const std::string& routeKey) {
  std::lock_guard lock(mutex_);
  if (directory_.empty()) {
    return;
  }
  readIndexLocked();
  const auto route = routes_.find(routeKey);
  if (route == routes_.end()) {
    return;
  }
  for (auto& variant : route->second.variants) {
    eraseFileLocked(variant.file);
    variant.file.clear();
  }
  // Disabled variants keep their state; the rest are forgotten with their files.
  auto& variants = route->second.variants;
  variants.erase(
      std::remove_if(variants.begin(), variants.end(), [](const VariantInfo& v) { return !v.disabled; }),
      variants.end());
  writeIndexLocked();
}

std::string LoomSnapshotStore::lastOutcome() const {
  std::lock_guard lock(mutex_);
  return lastLaunch_.outcome;
}

folly::dynamic LoomSnapshotStore::describe() {
  std::lock_guard lock(mutex_);
  folly::dynamic result = folly::dynamic::object();
  auto routes = folly::dynamic::array();
  result["variant"] = effectiveVariantLocked();
  result["bundled"] = static_cast<int64_t>(bundledFiles_.size());
  if (!directory_.empty()) {
    readIndexLocked();
    result["variant"] = effectiveVariantLocked();
    const auto launch = launchKeys_.find(launchKey_);
    result["launchRoute"] = launch != launchKeys_.end() ? folly::dynamic(launch->second) : folly::dynamic(nullptr);
    for (const auto& [routeKey, info] : routes_) {
      auto variants = folly::dynamic::array();
      for (const auto& variant : info.variants) {
        folly::dynamic entry = folly::dynamic::object("file", variant.file)("envKey", variant.envKey)(
            "mismatches", variant.mismatches)("disabled", variant.disabled)(
            "confirmed", variant.confirmed)(
            "ageMs", variant.lastUsedMs > 0 ? nowMs() - variant.lastUsedMs : 0);
        if (!variant.file.empty()) {
          std::error_code error;
          const auto bytes = std::filesystem::file_size(filePath(variant.file), error);
          entry["bytes"] = error ? 0 : static_cast<int64_t>(bytes);
          std::ifstream in(filePath(variant.file), std::ios::binary);
          if (in) {
            std::stringstream buffer;
            buffer << in.rdbuf();
            Snapshot snapshot;
            try {
              if (fromDynamic(folly::parseJson(buffer.str()), snapshot)) {
                entry["nodes"] = static_cast<int64_t>(snapshot.nodes.size());
                entry["appVersion"] = snapshot.appVersion;
                entry["buildNumber"] = snapshot.buildNumber;
                entry["scheme"] = snapshot.scheme;
                entry["variant"] = snapshot.variant;
                entry["locale"] = snapshot.locale;
                entry["width"] = snapshot.width;
                entry["height"] = snapshot.height;
                entry["fontScale"] = snapshot.fontScale;
                entry["osVersion"] = snapshot.osVersion;
                entry["capturedAgeMs"] = nowMs() - snapshot.capturedAtMs;
              }
            } catch (const std::exception&) {
            }
          }
        }
        variants.push_back(std::move(entry));
      }
      routes.push_back(folly::dynamic::object("route", routeKey)("disabled", info.disabled)(
          "variants", std::move(variants)));
    }
  }
  result["routes"] = std::move(routes);
  result["lastLaunch"] = folly::dynamic::object("launchKey", lastLaunch_.launchKey)(
      "outcome", lastLaunch_.outcome)("readMs", lastLaunch_.readMs)(
      "parseMs", lastLaunch_.parseMs);
  return result;
}

} // namespace facebook::react

#endif // LOOM_RENDERER
