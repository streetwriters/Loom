/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 * This source code is licensed under the MIT license found in the LICENSE file in the root directory of this source tree.
 */

// First-screen snapshots: the JSON round trip, the store's freshness/environment/LRU/mismatch
// policy, replaying a captured tree, and dropping an event on a replayed (handle-less) node.

#include <chrono>
#include <fstream>
#include <unistd.h>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <folly/json.h>
#include <gtest/gtest.h>

#include <react/renderer/core/DynamicEventPayload.h>
#include <react/renderer/loom/binding/LoomEventManager.h>
#include <react/renderer/loom/core/LoomRenderer.h>
#include <react/renderer/loom/core/LoomReplayGate.h>
#include <react/renderer/loom/core/LoomSnapshot.h>

#include "LoomTestTraits.h"

namespace facebook::react {

namespace {

LoomRenderer::NativeOperations testOperations() {
  LoomRenderer::NativeOperations operations;
  operations.applyBatch = [](SurfaceId, LoomMountBatch) {};
  operations.registerEventTarget = [](SurfaceId, Tag, InstanceHandle::Shared) {};
  operations.unregisterEventTarget = [](SurfaceId, Tag) {};
  return operations;
}

void makeRoot(LoomRenderer& renderer, Tag tag = 1) {
  renderer.setConstraints(200, 200, 200, 200);
  renderer.createNode(tag, "Root", folly::dynamic::object());
}

folly::dynamic sizedProps(float width) {
  return folly::dynamic::object("width", width)("height", 20.0)("collapsable", false);
}

Snapshot sampleSnapshot(const std::string& routeKey = "home") {
  Snapshot snapshot;
  snapshot.routeKey = routeKey;
  snapshot.appVersion = "1.0";
  snapshot.buildNumber = "1";
  snapshot.appKey = "App";
  snapshot.scheme = "light";
  snapshot.locale = "en-US";
  snapshot.width = 390;
  snapshot.height = 844;
  snapshot.fontScale = 1;
  snapshot.osVersion = "18.6";
  snapshot.capturedAtMs = snapshotNowMs();
  snapshot.maxAgeMs = 60 * 60 * 1000;
  snapshot.rootChildren = {2};
  SnapshotNode view;
  view.tag = 2;
  view.componentName = "RCTView";
  view.jsType = "RCTView";
  view.nativeType = "RCTView";
  view.propsHash = 12345;
  view.props = folly::dynamic::object("width", 100.0)("height", 50.0);
  view.children = {4};
  view.boundaryOpen = 2;
  view.boundaryClose = 1;
  SnapshotNode text;
  text.tag = 4;
  text.componentName = "RCTRawText";
  text.isText = true;
  text.text = "hello";
  snapshot.nodes = {view, text};
  return snapshot;
}

/** Two identical captures in a row: the store replays a snapshot only once it has seen the same tree twice. */
void saveStable(LoomSnapshotStore& store, const Snapshot& snapshot, const std::string& launchKey) {
  store.save(snapshot, launchKey);
  store.save(snapshot, launchKey);
}

/** A minimal but valid snapshot: one view with one raw-text child, root-level. */
Snapshot source_snapshot() {
  return sampleSnapshot();
}

LoomSnapshotEnv sampleEnv() {
  LoomSnapshotEnv env;
  env.appVersion = "1.0";
  env.buildNumber = "1";
  env.scheme = "light";
  env.locale = "en-US";
  env.fontScale = 1;
  env.width = 390;
  env.height = 844;
  env.osVersion = "18.6";
  return env;
}

std::filesystem::path freshDirectory(const char* name) {
  auto directory = std::filesystem::temp_directory_path() /
      ("loom-snapshot-test-" + std::string(name) + "-" +
       std::to_string(static_cast<long long>(snapshotNowMs())));
  std::filesystem::remove_all(directory);
  LoomSnapshotStore::shared().setDirectory(directory.string());
  LoomSnapshotStore::shared().setNativeVariant("");
  LoomSnapshotStore::shared().setBundledManifest("{}", nullptr);
  LoomSnapshotStore::shared().setEnv(LoomSnapshotEnv{});
  return directory;
}

/** The next launch: a store configured afresh over `directory` (setting the same directory again keeps this launch's state). */
void restartOver(const std::filesystem::path& directory) {
  LoomSnapshotStore::shared().setDirectory("");
  LoomSnapshotStore::shared().setDirectory(directory.string());
}

} // namespace

TEST(LoomSnapshotTest, DynamicRoundTripKeepsEveryField) {
  const auto original = sampleSnapshot();
  Snapshot parsed;
  ASSERT_TRUE(fromDynamic(folly::parseJson(folly::toJson(toDynamic(original))), parsed));
  EXPECT_EQ(parsed.version, original.version);
  EXPECT_EQ(parsed.routeKey, original.routeKey);
  EXPECT_EQ(parsed.appVersion, original.appVersion);
  EXPECT_EQ(parsed.buildNumber, original.buildNumber);
  EXPECT_EQ(parsed.appKey, original.appKey);
  EXPECT_EQ(parsed.scheme, original.scheme);
  EXPECT_EQ(parsed.locale, original.locale);
  EXPECT_EQ(parsed.width, original.width);
  EXPECT_EQ(parsed.height, original.height);
  EXPECT_EQ(parsed.fontScale, original.fontScale);
  EXPECT_EQ(parsed.capturedAtMs, original.capturedAtMs);
  EXPECT_EQ(parsed.maxAgeMs, original.maxAgeMs);
  ASSERT_EQ(parsed.rootChildren.size(), 1u);
  EXPECT_EQ(parsed.rootChildren[0], 2);
  ASSERT_EQ(parsed.nodes.size(), 2u);
  EXPECT_EQ(parsed.nodes[0].componentName, "RCTView");
  EXPECT_EQ(parsed.nodes[0].jsType, "RCTView");
  EXPECT_EQ(parsed.nodes[0].nativeType, "RCTView");
  EXPECT_EQ(parsed.nodes[0].propsHash, 12345u);
  EXPECT_EQ(parsed.nodes[0].props["width"].asDouble(), 100.0);
  EXPECT_EQ(parsed.nodes[0].children, (std::vector<Tag>{4}));
  EXPECT_EQ(parsed.nodes[0].boundaryOpen, 2);
  EXPECT_EQ(parsed.nodes[0].boundaryClose, 1);
  EXPECT_EQ(parsed.nodes[1].boundaryOpen, 0);
  EXPECT_TRUE(parsed.nodes[1].isText);
  EXPECT_EQ(parsed.nodes[1].text, "hello");
}

TEST(LoomSnapshotTest, FromDynamicRejectsABrokenShape) {
  Snapshot parsed;
  EXPECT_FALSE(fromDynamic(folly::dynamic::array(), parsed));
  EXPECT_FALSE(fromDynamic(folly::dynamic::object("version", 1), parsed));
  auto value = toDynamic(sampleSnapshot());
  value["nodes"] = folly::dynamic::array(folly::dynamic::object("tag", "not an int"));
  EXPECT_FALSE(fromDynamic(value, parsed));
}

TEST(LoomSnapshotTest, StoreLoadsOnlyInTheSameEnvironment) {
  freshDirectory("env");
  auto& store = LoomSnapshotStore::shared();
  store.setLaunchKey("home");
  saveStable(store, sampleSnapshot(), "home");

  const auto hit = store.load("home", sampleEnv());
  ASSERT_TRUE(hit.has_value());
  EXPECT_EQ(hit->routeKey, "home");

  auto wider = sampleEnv();
  wider.width = 420;
  EXPECT_FALSE(store.load("home", wider).has_value());
  // The mismatched file is gone: the same route with the right environment still loads.
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());

  auto otherVersion = sampleEnv();
  otherVersion.appVersion = "2.0";
  EXPECT_FALSE(store.load("home", otherVersion).has_value());
  EXPECT_FALSE(store.load("unknown-launch", sampleEnv()).has_value());

  saveStable(store, sampleSnapshot(), "home");
  auto otherBuild = sampleEnv();
  otherBuild.buildNumber = "2";
  EXPECT_FALSE(store.load("home", otherBuild).has_value()); // a new native build recaptures
}

TEST(LoomSnapshotTest, DescribeListsTheFilesAndTheLastLaunchOutcome) {
  freshDirectory("describe");
  auto& store = LoomSnapshotStore::shared();
  store.setLaunchKey("home");
  store.setEnv(sampleEnv());
  saveStable(store, sampleSnapshot("home"), "home");

  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
  auto described = store.describe();
  EXPECT_EQ(described["lastLaunch"]["outcome"].asString(), "hit");
  EXPECT_EQ(described["launchRoute"].asString(), "home");
  ASSERT_EQ(described["routes"].size(), 1u);
  const auto& route = described["routes"][0];
  EXPECT_EQ(route["route"].asString(), "home");
  ASSERT_EQ(route["variants"].size(), 1u);
  EXPECT_EQ(route["variants"][0]["nodes"].asInt(), 2);
  EXPECT_GT(route["variants"][0]["bytes"].asInt(), 0);
  EXPECT_FALSE(route["disabled"].asBool());

  auto wider = sampleEnv();
  wider.width = 420;
  EXPECT_FALSE(store.load("home", wider).has_value());
  EXPECT_EQ(store.describe()["lastLaunch"]["outcome"].asString(), "no-file-for-this-environment");
  EXPECT_FALSE(store.load("other", sampleEnv()).has_value());
  EXPECT_EQ(store.describe()["lastLaunch"]["outcome"].asString(), "unknown-launch");
}

TEST(LoomSnapshotTest, RemoveDeletesTheFileButKeepsTheRouteEnabled) {
  freshDirectory("remove");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, sampleSnapshot("home"), "home");
  store.remove("home");
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  EXPECT_FALSE(store.disabled("home"));
  saveStable(store, sampleSnapshot("home"), "home"); // a later capture writes it again
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
  EXPECT_EQ(store.describe()["routes"][0]["variants"][0]["file"].isString(), true);
}

TEST(LoomSnapshotTest, AnOlderSnapshotVersionIsAMiss) {
  freshDirectory("version-miss");
  auto& store = LoomSnapshotStore::shared();
  auto snapshot = sampleSnapshot("home");
  snapshot.version = 1; // written by the capture before the JS-number merge fix
  saveStable(store, snapshot, "home");
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, StoreMissesAStaleSnapshot) {
  freshDirectory("stale");
  auto& store = LoomSnapshotStore::shared();
  auto snapshot = sampleSnapshot("notes");
  snapshot.capturedAtMs = snapshotNowMs() - 10'000;
  snapshot.maxAgeMs = 1;
  saveStable(store, snapshot, "notes");
  EXPECT_FALSE(store.load("notes", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, StoreKeepsAtMostSixteenSnapshots) {
  const auto directory = freshDirectory("lru");
  auto& store = LoomSnapshotStore::shared();
  for (int i = 0; i < 17; i++) {
    auto snapshot = sampleSnapshot("route-" + std::to_string(i));
    saveStable(store, snapshot, "route-" + std::to_string(i));
  }
  int files = 0;
  for (const auto& entry : std::filesystem::directory_iterator(directory)) {
    if (entry.path().extension() == ".json" && entry.path().filename() != "index.json") {
      files++;
    }
  }
  EXPECT_EQ(files, 16);
}

TEST(LoomSnapshotTest, TwoMismatchesDisableTheRouteAndHydrationResetsTheStreak) {
  freshDirectory("mismatch");
  auto& store = LoomSnapshotStore::shared();
  store.setEnv(sampleEnv());
  saveStable(store, sampleSnapshot("shop"), "shop");
  store.recordMismatch("shop");
  // The mismatched snapshot is gone at once, and the route is not disabled by one.
  EXPECT_FALSE(store.load("shop", sampleEnv()).has_value());
  EXPECT_FALSE(store.disabled("shop"));
  saveStable(store, sampleSnapshot("shop"), "shop");
  store.recordHydrated("shop"); // a success resets the streak
  store.recordMismatch("shop");
  EXPECT_FALSE(store.load("shop", sampleEnv()).has_value());
  EXPECT_FALSE(store.disabled("shop"));
  saveStable(store, sampleSnapshot("shop"), "shop");
  store.recordMismatch("shop");
  EXPECT_FALSE(store.load("shop", sampleEnv()).has_value());
  EXPECT_TRUE(store.disabled("shop"));
  // A capture does not revive a disabled route.
  saveStable(store, sampleSnapshot("shop"), "shop");
  EXPECT_FALSE(store.load("shop", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, ANewAppVersionReEnablesADisabledRoute) {
  freshDirectory("version");
  auto& store = LoomSnapshotStore::shared();
  auto env = sampleEnv(); // app version 1.0
  store.setEnv(env);
  saveStable(store, sampleSnapshot("home"), "home");
  store.recordMismatch("home");
  store.recordMismatch("home");
  EXPECT_TRUE(store.disabled("home"));

  auto next = env;
  next.appVersion = "2.0";
  // The disabled environment is the old version's: the new version has none, a normal launch.
  EXPECT_FALSE(store.load("home", next).has_value());
  store.setEnv(next);
  EXPECT_FALSE(store.disabled("home"));

  // A capture under the new version stores a snapshot that loads.
  auto snapshot = sampleSnapshot("home");
  snapshot.appVersion = "2.0";
  saveStable(store, snapshot, "home");
  const auto loaded = store.load("home", next);
  ASSERT_TRUE(loaded.has_value());
  EXPECT_EQ(loaded->appVersion, "2.0");
  // And a manual disable follows the same rule: disabled at 2.0, enabled again at 3.0.
  store.setEnv(next);
  store.disable("home");
  EXPECT_TRUE(store.disabled("home"));
  auto third = next;
  third.appVersion = "3.0";
  store.setEnv(third);
  EXPECT_FALSE(store.disabled("home"));
}

TEST(LoomSnapshotTest, ReplayRebuildsTheCapturedTree) {
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", sizedProps(100));
  source.createNode(4, "RCTView", sizedProps(40));
  source.setChildren(2, {4});
  source.setChildren(1, {2});
  source.completeRoot(1, {2});

  const auto snapshot = source.exportSnapshot(1);
  ASSERT_EQ(snapshot.nodes.size(), 2u);
  ASSERT_EQ(snapshot.rootChildren, (std::vector<Tag>{2}));
  EXPECT_EQ(snapshot.nodes[0].componentName, "RCTView");
  EXPECT_EQ(snapshot.nodes[0].props["width"].asDouble(), 100.0);

  LoomRenderer replayed(2, testOperations());
  makeRoot(replayed);
  replayed.replaySnapshot(snapshot, LoomRenderer::kReplayTagOffset, 1);
  const auto offset = LoomRenderer::kReplayTagOffset;
  EXPECT_EQ(replayed.childrenOf(1), (std::vector<Tag>{2 + offset}));
  EXPECT_EQ(replayed.childrenOf(2 + offset), (std::vector<Tag>{4 + offset}));
  EXPECT_EQ(replayed.componentName(2 + offset), "RCTView");
  EXPECT_TRUE(replayed.takeHydrationMirror().has_value());
  EXPECT_FALSE(replayed.takeHydrationMirror().has_value()); // one take only
}

TEST(LoomSnapshotTest, AShellRegionIsExportedAsPlaceholdersAndStoresNothingInsideIt) {
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", sizedProps(100)); // the LoomShell root
  source.createNode(
      4,
      "RCTView",
      folly::dynamic::object("width", 100.0)("backgroundColor", static_cast<int64_t>(0xFF112233))("accessibilityLabel", "SECRET-label"));
  source.createNode(6, "RCTText", folly::dynamic::object("width", 100.0)("height", 20.0)("fontSize", 14.0));
  source.createRawTextNode(8, "SECRET-123");
  source.createNode(
      10, "RCTImageView", folly::dynamic::object("width", 40.0)("height", 40.0)("source", folly::dynamic::array(folly::dynamic::object("uri", "https://example.com/SECRET.png"))));
  source.createNode(12, "RCTSomethingNative", folly::dynamic::object("width", 30.0)("height", 30.0)("testID", "SECRET-id"));
  source.setChildren(6, {8});
  source.setChildren(4, {6, 10, 12});
  source.setChildren(2, {4});
  source.setChildren(1, {2});
  source.completeRoot(1, {2});

  SnapshotShell shell;
  shell.tag = 2;
  shell.id = "messages";
  shell.color = static_cast<int64_t>(0x14000000);
  const auto snapshot = source.exportSnapshot(1, {shell});

  // The root, one layer, and a flat rect for what paints: the container, the text bar, the image, the box.
  ASSERT_EQ(snapshot.nodes.size(), 6u);
  EXPECT_EQ(snapshot.nodes[0].tag, 2);
  EXPECT_EQ(snapshot.nodes[0].shellId, "messages");
  EXPECT_FALSE(snapshot.nodes[0].placeholder);
  ASSERT_EQ(snapshot.nodes[0].children.size(), 1u); // the layer: removed with one edit
  std::unordered_set<Tag> seen;
  for (const auto& node : snapshot.nodes) {
    EXPECT_TRUE(seen.insert(node.tag).second) << "duplicate tag " << node.tag;
    if (node.tag != 2) {
      EXPECT_TRUE(node.placeholder) << "tag " << node.tag;
      EXPECT_GT(node.tag, 12); // above every real tag
      EXPECT_TRUE(node.jsType.empty());
      EXPECT_FALSE(node.isText);
      EXPECT_EQ(node.props["pointerEvents"].asString(), "none");
    }
  }
  // Nothing from inside the region reaches the serialized form.
  const auto json = folly::toJson(toDynamic(snapshot));
  EXPECT_EQ(json.find("SECRET"), std::string::npos);
  EXPECT_EQ(json.find("example.com"), std::string::npos);
  const auto find = [&snapshot](Tag tag) -> const SnapshotNode* {
    for (const auto& node : snapshot.nodes) {
      if (node.tag == tag) {
        return &node;
      }
    }
    return nullptr;
  };
  const auto* layer = find(snapshot.nodes[0].children[0]);
  ASSERT_NE(layer, nullptr);
  ASSERT_EQ(layer->children.size(), 4u);
  // The container kept its color at its frame; the text became one bar; the image and the unknown
  // component became boxes of their captured frames, stacked as laid out.
  const auto* container = find(layer->children[0]);
  ASSERT_NE(container, nullptr);
  EXPECT_EQ(container->props["position"].asString(), "absolute");
  EXPECT_EQ(container->props["width"].asDouble(), 100.0);
  EXPECT_EQ(container->props["backgroundColor"].asInt(), 0xFF112233);
  const auto* bar = find(layer->children[1]);
  ASSERT_NE(bar, nullptr);
  EXPECT_TRUE(bar->children.empty());
  EXPECT_EQ(bar->props["backgroundColor"].asInt(), 0x14000000);
  EXPECT_GE(bar->props["height"].asDouble(), 4.0);
  const auto* image = find(layer->children[2]);
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->props["width"].asDouble(), 40.0);
  EXPECT_EQ(image->props["top"].asDouble(), 20.0);
  const auto* unknown = find(layer->children[3]);
  ASSERT_NE(unknown, nullptr);
  EXPECT_EQ(unknown->props["height"].asDouble(), 30.0);
  EXPECT_EQ(unknown->props["top"].asDouble(), 60.0);

  // The file form round-trips (v3) and a replay mirrors only the root, with its placeholders.
  Snapshot parsed;
  ASSERT_TRUE(fromDynamic(toDynamic(snapshot), parsed));
  EXPECT_EQ(parsed.nodes[0].shellId, "messages");
  EXPECT_TRUE(parsed.nodes[1].placeholder);
  LoomRenderer replayed(2, testOperations());
  makeRoot(replayed);
  replayed.replaySnapshot(parsed, LoomRenderer::kReplayTagOffset, 1);
  const auto mirror = replayed.takeHydrationMirror();
  ASSERT_TRUE(mirror.has_value());
  ASSERT_EQ(mirror->nodes.size(), 1u);
  EXPECT_TRUE(mirror->nodes[0].children.empty());
  EXPECT_EQ(mirror->nodes[0].shellPlaceholders.size(), 1u);
}

TEST(LoomSnapshotTest, AShellRegionDropsWhatIsBelowTheWindowInvisibleOrCoveredByAnOpaqueRect) {
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", folly::dynamic::object("width", 100.0)("height", 5000.0)); // the shell root
  const auto opaque = static_cast<int64_t>(0xFFFFFFFF);
  const auto tint = static_cast<int64_t>(0xFF0000FF);
  // A row: an absolutely placed swipe layer under an opaque cover, then a visible bar.
  source.createNode(4, "RCTView", folly::dynamic::object("width", 100.0)("height", 50.0));
  source.createNode(6, "RCTView", folly::dynamic::object("position", "absolute")("left", 0.0)("top", 0.0)("width", 40.0)("height", 50.0)("backgroundColor", tint));
  source.createNode(8, "RCTView", folly::dynamic::object("position", "absolute")("left", 0.0)("top", 0.0)("width", 100.0)("height", 50.0)("backgroundColor", opaque));
  source.createNode(10, "RCTImageView", folly::dynamic::object("position", "absolute")("left", 10.0)("top", 10.0)("width", 20.0)("height", 20.0));
  // An invisible one, and a row far below the window.
  source.createNode(12, "RCTImageView", folly::dynamic::object("width", 20.0)("height", 20.0)("opacity", 0.0));
  source.createNode(14, "RCTView", folly::dynamic::object("width", 100.0)("height", 50.0)("marginTop", 4000.0)("backgroundColor", tint));
  source.setChildren(4, {6, 8, 10});
  source.setChildren(2, {4, 12, 14});
  source.setChildren(1, {2});
  source.completeRoot(1, {2});
  SnapshotShell shell;
  shell.tag = 2;
  shell.id = "rows";
  shell.color = static_cast<int64_t>(0x14000000);
  const auto snapshot = source.exportSnapshot(1, {shell});
  // The root, the layer, the cover (the swipe layer under it is dropped) and the image above it.
  ASSERT_EQ(snapshot.nodes.size(), 4u);
  EXPECT_EQ(snapshot.nodes[2].props["backgroundColor"].asInt(), 0xFFFFFFFF);
  EXPECT_EQ(snapshot.nodes[3].props["width"].asDouble(), 20.0);
}

TEST(LoomSnapshotTest, AShellRectThatFillsARoundedClippingParentIsRoundedLikeIt) {
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", sizedProps(100)); // the LoomShell root
  // An avatar: a rounded, clipping wrapper with an image filling it.
  source.createNode(4, "RCTView", folly::dynamic::object("width", 52.0)("height", 52.0)("borderRadius", 26.0)("overflow", "hidden")("backgroundColor", static_cast<int64_t>(0xFFEEEEEE)));
  source.createNode(6, "RCTImageView", folly::dynamic::object("width", 52.0)("height", 52.0));
  source.setChildren(4, {6});
  source.setChildren(2, {4});
  source.setChildren(1, {2});
  source.completeRoot(1, {2});
  SnapshotShell shell;
  shell.tag = 2;
  shell.id = "avatar";
  shell.color = static_cast<int64_t>(0x14000000);
  const auto snapshot = source.exportSnapshot(1, {shell});
  ASSERT_EQ(snapshot.nodes.size(), 4u); // the root, the layer, the wrapper and the image
  EXPECT_EQ(snapshot.nodes[3].props["borderRadius"].asDouble(), 26.0);
}

TEST(LoomSnapshotTest, ADisplayContentsWrapperInAShellStandsInAsItsChildren) {
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", sizedProps(100)); // the LoomShell root
  source.createNode(4, "RCTGestureDetector", folly::dynamic::object("display", "contents"));
  source.createNode(6, "RCTView", folly::dynamic::object("width", 60.0)("height", 60.0)("backgroundColor", static_cast<int64_t>(0xFF445566)));
  source.setChildren(4, {6});
  source.setChildren(2, {4});
  source.setChildren(1, {2});
  source.completeRoot(1, {2});
  SnapshotShell shell;
  shell.tag = 2;
  shell.id = "rows";
  shell.color = static_cast<int64_t>(0x14000000);
  const auto snapshot = source.exportSnapshot(1, {shell});
  ASSERT_EQ(snapshot.nodes.size(), 3u); // the root, the layer and one rect: the wrapper itself is gone
  EXPECT_EQ(snapshot.nodes[0].children.size(), 1u);
  EXPECT_EQ(snapshot.nodes[2].props["width"].asDouble(), 60.0);
}

TEST(LoomSnapshotTest, ReplayOnAFreshRendererCreatesTheRootAndCommits) {
  std::vector<LoomMountBatch> batches;
  auto operations = testOperations();
  operations.applyBatch = [&batches](SurfaceId, LoomMountBatch next) {
    batches.push_back(std::move(next));
  };
  const auto snapshot = sampleSnapshot();
  LoomRenderer renderer(7, std::move(operations)); // no makeRoot: a fresh renderer, rootTag_ == 0
  renderer.replaySnapshot(snapshot, LoomRenderer::kReplayTagOffset, 7);
  const auto offset = LoomRenderer::kReplayTagOffset;
  EXPECT_EQ(renderer.rootTag(), 7);
  EXPECT_EQ(renderer.childrenOf(7), (std::vector<Tag>{2 + offset}));
  EXPECT_EQ(renderer.componentName(2 + offset), "RCTView");
  ASSERT_FALSE(batches.empty()); // the mount batch reached the host
  bool sawCreate = false;
  for (const auto& batch : batches) {
    for (const auto& operation : batch.operations) {
      if (const auto* create = std::get_if<DirectCreateOperation>(&operation);
          create != nullptr && create->tag == 2 + offset) {
        sawCreate = true;
      }
    }
  }
  EXPECT_TRUE(sawCreate);
  EXPECT_THROW(
      renderer.replaySnapshot(snapshot, offset, 0), std::runtime_error); // never silently again
}

TEST(LoomSnapshotTest, ABrokenSnapshotIsRejectedBeforeAnythingIsBuilt) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.setChildren(1, {2});
  renderer.completeRoot(1, {2});

  // A child reference that is not part of the snapshot: rejected, and the root stays as it was.
  auto broken = source_snapshot();
  broken.nodes[0].children = {404};
  EXPECT_THROW(renderer.replaySnapshot(broken, LoomRenderer::kReplayTagOffset, 1), std::runtime_error);
  EXPECT_EQ(renderer.childrenOf(1), (std::vector<Tag>{2}));

  // A duplicate tag is equally rejected.
  auto duplicate = source_snapshot();
  duplicate.nodes[1].tag = duplicate.nodes[0].tag;
  EXPECT_THROW(renderer.replaySnapshot(duplicate, LoomRenderer::kReplayTagOffset, 1), std::runtime_error);
  EXPECT_EQ(renderer.childrenOf(1), (std::vector<Tag>{2}));
}

TEST(LoomSnapshotTest, EventOnAReplayedNodeIsDropped) {
  // A replayed node has no instance handle, so it never gets an event target: dispatching to it is
  // a no-op, not a crash and not a JS dispatch (the dispatcher is null in this test).
  LoomEventManager manager(nullptr);
  manager.registerTarget(1, 2 + LoomRenderer::kReplayTagOffset, nullptr);
  manager.dispatch(1, 2 + LoomRenderer::kReplayTagOffset, "topTouchStart", folly::dynamic::object());
  SUCCEED();
}

TEST(LoomSnapshotTest, ATapOnAReplayedNodeWaitsForAdoptionAndADragDoesNot) {
  const Tag tapped = 7 + LoomRenderer::kReplayTagOffset;
  const Tag dragged = 8 + LoomRenderer::kReplayTagOffset;
  const Tag cancelled = 9 + LoomRenderer::kReplayTagOffset;
  LoomEventManager manager(nullptr);
  const auto now = HighResTimeStamp::now();
  auto touch = [&](Tag tag, const char* type, int ms) {
    manager.dispatch(43, tag, type, folly::dynamic::object(), RawEvent::Category::Unspecified, false, now + HighResDuration::fromMilliseconds(ms));
  };
  // A tap: start, one small move, end 120 ms later. Kept until the node is adopted.
  touch(tapped, "topTouchStart", 0);
  touch(tapped, "topTouchMove", 40);
  touch(tapped, "topTouchEnd", 120);
  EXPECT_TRUE(LoomEventManager::hasPendingTap(43, tapped));
  // A drag (many moves) and a cancelled touch are not taps.
  touch(dragged, "topTouchStart", 0);
  for (int i = 1; i <= 6; ++i) {
    touch(dragged, "topTouchMove", i * 16);
  }
  touch(dragged, "topTouchEnd", 120);
  EXPECT_FALSE(LoomEventManager::hasPendingTap(43, dragged));
  touch(cancelled, "topTouchStart", 0);
  touch(cancelled, "topTouchCancel", 30);
  EXPECT_FALSE(LoomEventManager::hasPendingTap(43, cancelled));
  // A held touch (a long press) is not a tap either.
  touch(cancelled, "topTouchStart", 0);
  touch(cancelled, "topTouchEnd", 900);
  EXPECT_FALSE(LoomEventManager::hasPendingTap(43, cancelled));
  // Touches never sit in the non-pointer queue.
  EXPECT_EQ(LoomEventManager::deferredEventCount(43, tapped), 0u);
  // The surface stops: the tap goes with it.
  LoomEventManager::clearSurface(43);
  EXPECT_FALSE(LoomEventManager::hasPendingTap(43, tapped));
}

TEST(LoomSnapshotTest, DeferredEventsAreDroppedWithTheirNodeAndSurface) {
  const Tag replayA = 5 + LoomRenderer::kReplayTagOffset;
  const Tag replayB = 6 + LoomRenderer::kReplayTagOffset;
  LoomEventManager manager(nullptr);
  // Surface 41: two replayed nodes that were never adopted. Surface 42: one more.
  manager.dispatch(41, replayA, "topInsetsChange", folly::dynamic::object());
  manager.dispatch(41, replayB, "topInsetsChange", folly::dynamic::object());
  manager.dispatch(42, replayA, "topInsetsChange", folly::dynamic::object());
  ASSERT_EQ(LoomEventManager::deferredEventCount(41, replayA), 1u);
  ASSERT_EQ(LoomEventManager::deferredEventCount(41, replayB), 1u);
  ASSERT_EQ(LoomEventManager::deferredEventCount(42, replayA), 1u);

  // The node is removed: its parked events go with it, the others stay.
  manager.unregisterTarget(41, replayA);
  EXPECT_EQ(LoomEventManager::deferredEventCount(41, replayA), 0u);
  EXPECT_EQ(LoomEventManager::deferredEventCount(41, replayB), 1u);

  // The surface stops: everything parked for it goes, other surfaces are untouched.
  LoomEventManager::clearSurface(41);
  EXPECT_EQ(LoomEventManager::deferredEventCount(41, replayB), 0u);
  EXPECT_EQ(LoomEventManager::deferredEventCount(42, replayA), 1u);
  LoomEventManager::clearSurface(42);
  EXPECT_EQ(LoomEventManager::deferredEventCount(42, replayA), 0u);
}


namespace {
std::string readAll(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
void writeAll(const std::filesystem::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
}
std::filesystem::path snapshotFileOf(const std::filesystem::path& directory) {
  for (const auto& entry : std::filesystem::directory_iterator(directory)) {
    if (entry.path().extension() == ".json" && entry.path().filename() != "index.json") {
      return entry.path();
    }
  }
  return {};
}
} // namespace

TEST(LoomSnapshotTest, AMismatchThenAHydratedLaunchResetsTheStreak) {
  freshDirectory("streak");
  auto& store = LoomSnapshotStore::shared();
  store.setEnv(sampleEnv());
  saveStable(store, sampleSnapshot("a"), "a");
  store.recordMismatch("a");
  store.recordHydrated("a");
  store.recordMismatch("a");
  EXPECT_FALSE(store.disabled("a"));
  store.recordMismatch("a");
  EXPECT_TRUE(store.disabled("a"));
  EXPECT_FALSE(store.load("a", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, ANewBuildNumberReEnablesADisabledRoute) {
  freshDirectory("build");
  auto& store = LoomSnapshotStore::shared();
  store.setEnv(sampleEnv());
  saveStable(store, sampleSnapshot("home"), "home");
  store.disable("home");
  EXPECT_TRUE(store.disabled("home"));
  auto next = sampleEnv();
  next.buildNumber = "2";
  store.setEnv(next);
  EXPECT_FALSE(store.disabled("home"));
  store.setEnv(sampleEnv());
}

TEST(LoomSnapshotTest, ANewBundleIdentityReEnablesADisabledRouteAndASameOneDoesNot) {
  freshDirectory("bundle");
  auto& store = LoomSnapshotStore::shared();
  store.setEnv(sampleEnv());
  store.noteBundle("file:a:1:1");
  saveStable(store, sampleSnapshot("home"), "home");
  store.recordMismatch("home");
  store.recordMismatch("home");
  ASSERT_TRUE(store.disabled("home"));
  store.noteBundle("file:a:1:1");
  EXPECT_TRUE(store.disabled("home")); // the same bundle: still disabled
  store.noteBundle("file:a:2:2");
  EXPECT_FALSE(store.disabled("home"));
  // The streak restarted: one mismatch does not disable again.
  saveStable(store, sampleSnapshot("home"), "home");
  store.recordMismatch("home");
  EXPECT_FALSE(store.disabled("home"));
  // A bundle change never invalidates a healthy snapshot.
  saveStable(store, sampleSnapshot("home"), "home");
  store.noteBundle("file:a:3:3");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, ClearAllForgetsEverythingAndInvalidateDoesToo) {
  const auto directory = freshDirectory("clear");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, sampleSnapshot("a"), "a");
  saveStable(store, sampleSnapshot("b"), "b");
  store.clearAll();
  EXPECT_FALSE(store.load("a", sampleEnv()).has_value());
  EXPECT_EQ(store.describe()["routes"].size(), 0u);
  EXPECT_EQ(snapshotFileOf(directory), std::filesystem::path{});
  saveStable(store, sampleSnapshot("a"), "a");
  EXPECT_TRUE(store.load("a", sampleEnv()).has_value());
  store.invalidate("logout");
  EXPECT_FALSE(store.load("a", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, AppKeyPersistsAndAV3FileIsAMiss) {
  const auto directory = freshDirectory("appkey");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, sampleSnapshot("home"), "home");
  const auto loaded = store.load("home", sampleEnv());
  ASSERT_TRUE(loaded.has_value());
  EXPECT_EQ(loaded->appKey, "App");
  auto value = folly::parseJson(readAll(snapshotFileOf(directory)));
  value["version"] = 3;
  value.erase("appKey");
  writeAll(snapshotFileOf(directory), folly::toJson(value));
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, CorruptAndHostileFilesAreAMiss) {
  const auto directory = freshDirectory("hostile");
  auto& store = LoomSnapshotStore::shared();
  const auto reload = [&](const folly::dynamic& edit) {
    saveStable(store, sampleSnapshot("home"), "home");
    auto file = snapshotFileOf(directory);
    auto value = folly::parseJson(readAll(file));
    for (const auto& item : edit.items()) {
      value[item.first] = item.second;
    }
    writeAll(file, folly::toJson(value));
    return store.load("home", sampleEnv());
  };
  // Truncated file.
  saveStable(store, sampleSnapshot("home"), "home");
  auto file = snapshotFileOf(directory);
  auto text = readAll(file);
  writeAll(file, text.substr(0, text.size() / 2));
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  // Wrong version.
  EXPECT_FALSE(reload(folly::dynamic::object("version", 99)).has_value());
  // Duplicate tag, a cycle, a missing child.
  auto nodes = toDynamic(sampleSnapshot())["nodes"];
  auto duplicate = nodes;
  duplicate[1]["tag"] = 2;
  EXPECT_FALSE(reload(folly::dynamic::object("nodes", duplicate)).has_value());
  auto cycle = nodes;
  cycle[1]["isText"] = false;
  cycle[1]["children"] = folly::dynamic::array(2);
  EXPECT_FALSE(reload(folly::dynamic::object("nodes", cycle)).has_value());
  auto missing = nodes;
  missing[0]["children"] = folly::dynamic::array(404);
  EXPECT_FALSE(reload(folly::dynamic::object("nodes", missing)).has_value());
  // More references than nodes.
  auto huge = nodes;
  folly::dynamic many = folly::dynamic::array();
  for (int i = 0; i < 1'000'000; i++) {
    many.push_back(4);
  }
  huge[0]["children"] = many;
  EXPECT_FALSE(reload(folly::dynamic::object("nodes", huge)).has_value());
  // An untouched save still loads afterwards.
  saveStable(store, sampleSnapshot("home"), "home");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, ACorruptIndexStartsEmptyAndWorks) {
  const auto directory = freshDirectory("badindex");
  std::filesystem::create_directories(directory);
  writeAll(directory / "index.json", std::string("\x01\xff garbage {{{", 16));
  auto& store = LoomSnapshotStore::shared();
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  saveStable(store, sampleSnapshot("home"), "home");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, AnUnwritableDirectoryAndAFailedTempWriteLeaveNothingBroken) {
  if (geteuid() == 0) {
    GTEST_SKIP() << "root ignores directory permissions";
  }
  const auto directory = freshDirectory("unwritable");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, sampleSnapshot("home"), "home");
  const auto file = snapshotFileOf(directory);
  ASSERT_FALSE(file.empty());
  // The temp path is taken by a directory: the write fails quietly and the old file survives.
  std::filesystem::create_directories(file.string() + ".tmp");
  auto changed = sampleSnapshot("home");
  changed.rootChildren = {2};
  saveStable(store, changed, "home");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
  std::filesystem::remove_all(file.string() + ".tmp");
  // Read-only directory: save fails quietly, load still hits what exists, and a new route misses.
  std::filesystem::permissions(directory, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
  saveStable(store, sampleSnapshot("other"), "other");
  EXPECT_FALSE(store.load("other", sampleEnv()).has_value());
  std::filesystem::permissions(directory, std::filesystem::perms::owner_all);
}

TEST(LoomReplayGateTest, AnIncompleteMirrorClearsTheTree) {
  LoomReplayGate gate;
  ASSERT_TRUE(gate.begin());
  EXPECT_EQ(gate.finish(false), LoomReplayGate::Finish::ClearTree);
  EXPECT_FALSE(gate.replayed());
}

TEST(LoomReplayGateTest, ATimeoutThenFinishClearsTheTreeAndNeverIsDone) {
  LoomReplayGate gate;
  ASSERT_TRUE(gate.begin());
  gate.timeout();
  EXPECT_EQ(gate.phase(), LoomReplayGate::Phase::Cancelled);
  EXPECT_EQ(gate.finish(true), LoomReplayGate::Finish::ClearTree);
  EXPECT_FALSE(gate.replayed());
}

TEST(LoomReplayGateTest, FinishThenTimeoutKeepsDone) {
  LoomReplayGate gate;
  ASSERT_TRUE(gate.begin());
  EXPECT_EQ(gate.finish(true), LoomReplayGate::Finish::Done);
  gate.timeout();
  EXPECT_TRUE(gate.replayed());
  EXPECT_FALSE(gate.begin()); // one replay per surface start
}

TEST(LoomReplayGateTest, OnlyTheFirstSurfaceClaimsTheReplayAndTheAppKeyMustMatch) {
  std::atomic<SurfaceId> claim{0};
  EXPECT_TRUE(LoomReplayGate::claimFirstSurface(claim, 11));
  EXPECT_TRUE(LoomReplayGate::claimFirstSurface(claim, 11)); // iOS starts the same surface twice
  EXPECT_FALSE(LoomReplayGate::claimFirstSurface(claim, 12));
  EXPECT_TRUE(LoomReplayGate::appKeyMatches("App", "App"));
  EXPECT_FALSE(LoomReplayGate::appKeyMatches("App", "Other"));
}

TEST(LoomSnapshotTest, APrunedParagraphKeepsAllItsTextRuns) {
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", folly::dynamic::object("width", 100.0)("height", 5000.0)); // pushes the text past the cut
  source.createNode(4, "RCTText", folly::dynamic::object("fontSize", 14.0));
  for (Tag run : {6, 8, 10, 12}) {
    source.createRawTextNode(run, "run");
  }
  source.setChildren(4, {6, 8, 10, 12});
  source.setChildren(1, {2, 4});
  source.completeRoot(1, {2, 4});
  const auto snapshot = source.exportSnapshot(1);
  const SnapshotNode* paragraph = nullptr;
  for (const auto& node : snapshot.nodes) {
    if (node.tag == 4) {
      paragraph = &node;
    }
  }
  // Text runs have no layout of their own: a paragraph past the fold is kept whole, never cut between runs.
  ASSERT_NE(paragraph, nullptr);
  EXPECT_EQ(paragraph->children.size(), 4u);
}

TEST(LoomSnapshotTest, AnExcludedSplashIsLeftOutWithItsSubtree) {
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", folly::dynamic::object("flex", 1.0));
  source.createNode(4, "RCTView", folly::dynamic::object("position", "absolute")); // the splash root
  source.createNode(6, "RCTView", folly::dynamic::object("width", 10.0));
  source.createNode(8, "RCTView", folly::dynamic::object("flex", 1.0)); // a nested splash
  source.createNode(10, "RCTView", folly::dynamic::object("width", 10.0));
  source.setChildren(4, {6});
  source.setChildren(2, {8, 10});
  source.setChildren(1, {2, 4});
  source.completeRoot(1, {2, 4});
  const auto snapshot = source.exportSnapshot(1, {}, {4, 8});
  // A replayed launch never renders a splash: neither it nor anything under it is stored, at the root or nested.
  EXPECT_EQ(snapshot.rootChildren, std::vector<Tag>({2}));
  std::vector<Tag> tags;
  for (const auto& node : snapshot.nodes) {
    tags.push_back(node.tag);
    if (node.tag == 2) {
      EXPECT_EQ(node.children, std::vector<Tag>({10}));
    }
  }
  EXPECT_EQ(tags, std::vector<Tag>({2, 10}));
  EXPECT_TRUE(snapshotIsSound(snapshot));
}

TEST(LoomSnapshotTest, AnimationValuesAreNotCapturedButReactsAre) {
  LoomRenderer renderer(1, testOperations());
  makeRoot(renderer);
  renderer.createNode(2, "RCTView", sizedProps(100));
  renderer.setChildren(1, {2});
  renderer.completeRoot(1, {2});
  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("opacity", 1.0));
  renderer.reflow();
  renderer.applyAnimationFrame({{2, folly::dynamic::object("opacity", 0.3)("backgroundColor", 7)}}, {});
  auto exported = renderer.exportSnapshot(1);
  ASSERT_EQ(exported.nodes.size(), 1u);
  EXPECT_EQ(exported.nodes[0].props["opacity"].asDouble(), 1.0);
  EXPECT_EQ(exported.nodes[0].props.count("backgroundColor"), 0u); // only the animation wrote it
  renderer.cloneNodeWithNewProps(2, folly::dynamic::object("opacity", 0.5));
  renderer.reflow();
  renderer.applyAnimationFrame({{2, folly::dynamic::object("opacity", 0.2)}}, {});
  exported = renderer.exportSnapshot(1);
  EXPECT_EQ(exported.nodes[0].props["opacity"].asDouble(), 0.5);
}

// ---- variants, bundled files, dynamic colors ------------------------------------------------------

namespace {
LoomSnapshotEnv darkEnv() {
  auto env = sampleEnv();
  env.scheme = "dark";
  return env;
}
Snapshot snapshotIn(const LoomSnapshotEnv& env, const std::string& route = "home") {
  auto snapshot = sampleSnapshot(route);
  snapshot.scheme = env.scheme;
  snapshot.variant = env.variant;
  snapshot.locale = env.locale;
  snapshot.width = env.width;
  snapshot.height = env.height;
  snapshot.fontScale = env.fontScale;
  snapshot.appVersion = env.appVersion;
  snapshot.buildNumber = env.buildNumber;
  snapshot.osVersion = env.osVersion;
  return snapshot;
}
int snapshotFiles(const std::filesystem::path& directory) {
  int files = 0;
  for (const auto& entry : std::filesystem::directory_iterator(directory)) {
    if (entry.path().extension() == ".json" && entry.path().filename() != "index.json") {
      files++;
    }
  }
  return files;
}
} // namespace

TEST(LoomSnapshotTest, LightAndDarkCapturesCoexistAndEachLoadsInItsEnvironment) {
  const auto directory = freshDirectory("light-dark");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, snapshotIn(sampleEnv()), "home");
  saveStable(store, snapshotIn(darkEnv()), "home");
  EXPECT_EQ(snapshotFiles(directory), 2);
  EXPECT_EQ(store.load("home", sampleEnv())->scheme, "light");
  EXPECT_EQ(store.load("home", darkEnv())->scheme, "dark");
  EXPECT_EQ(store.describe()["routes"][0]["variants"].size(), 2u);
}

TEST(LoomSnapshotTest, ADarkMismatchStreakDoesNotDisableLight) {
  freshDirectory("dark-streak");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, snapshotIn(sampleEnv()), "home");
  saveStable(store, snapshotIn(darkEnv()), "home");
  store.setEnv(darkEnv());
  store.recordMismatch("home");
  store.recordMismatch("home");
  EXPECT_TRUE(store.disabled("home"));
  EXPECT_FALSE(store.load("home", darkEnv()).has_value());
  store.setEnv(sampleEnv());
  EXPECT_FALSE(store.disabled("home"));
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
  // A capture does not revive the disabled dark environment.
  saveStable(store, snapshotIn(darkEnv()), "home");
  EXPECT_FALSE(store.load("home", darkEnv()).has_value());
}

TEST(LoomSnapshotTest, AtMostFourVariantsPerRouteAndTheLeastRecentlyUsedGoes) {
  const auto directory = freshDirectory("four");
  auto& store = LoomSnapshotStore::shared();
  for (int i = 0; i < 5; i++) {
    auto env = sampleEnv();
    env.variant = "v" + std::to_string(i);
    saveStable(store, snapshotIn(env), "home");
    std::this_thread::sleep_for(std::chrono::milliseconds(2)); // distinct last-used times
  }
  EXPECT_EQ(snapshotFiles(directory), 4);
  auto first = sampleEnv();
  first.variant = "v0";
  EXPECT_FALSE(store.load("home", first).has_value());
  auto last = sampleEnv();
  last.variant = "v4";
  EXPECT_TRUE(store.load("home", last).has_value());
}

TEST(LoomSnapshotTest, TheVariantKeySeparatesFilesAndThePersistedOneAppliesAtTheNextLaunch) {
  const auto directory = freshDirectory("variant");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, snapshotIn(sampleEnv()), "home"); // no variant
  store.setVariant("pro");
  auto pro = sampleEnv();
  pro.variant = "pro";
  saveStable(store, snapshotIn(pro), "home");
  EXPECT_EQ(snapshotFiles(directory), 2);
  EXPECT_EQ(store.load("home", sampleEnv())->variant, "pro"); // the app's variant fills the env in
  // The next launch: a fresh store over the same directory reads the persisted variant.
  restartOver(directory);
  EXPECT_EQ(store.effectiveVariant(), "pro");
  EXPECT_EQ(store.load("home", sampleEnv())->variant, "pro");
  store.setVariant("");
  EXPECT_EQ(store.load("home", sampleEnv())->variant, "");
}

TEST(LoomSnapshotTest, TheNativeVariantWinsOverThePersistedOne) {
  freshDirectory("native-variant");
  auto& store = LoomSnapshotStore::shared();
  store.setVariant("pro");
  store.setNativeVariant("team");
  EXPECT_EQ(store.effectiveVariant(), "team");
  auto team = sampleEnv();
  team.variant = "team";
  saveStable(store, snapshotIn(team), "home");
  EXPECT_EQ(store.load("home", sampleEnv())->variant, "team");
  store.setNativeVariant("");
  EXPECT_EQ(store.effectiveVariant(), "pro");
}

TEST(LoomSnapshotTest, IgnoringTheSystemSchemeLetsLightAndDarkShareOneFile) {
  const auto directory = freshDirectory("ignore-scheme");
  auto& store = LoomSnapshotStore::shared();
  auto env = sampleEnv();
  env.scheme = ""; // what the platform configures when the app ignores the system scheme
  saveStable(store, snapshotIn(env), "home");
  saveStable(store, snapshotIn(env), "home");
  EXPECT_EQ(snapshotFiles(directory), 1);
  EXPECT_TRUE(store.load("home", env).has_value());
}

TEST(LoomSnapshotTest, AnIndexOfTheOldShapeIsDiscardedWithItsFiles) {
  const auto directory = freshDirectory("old-index");
  auto& store = LoomSnapshotStore::shared();
  saveStable(store, snapshotIn(sampleEnv()), "home");
  auto index = folly::parseJson(readAll(directory / "index.json"));
  index.erase("version");
  writeAll(directory / "index.json", folly::toJson(index));
  restartOver(directory);
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  EXPECT_EQ(snapshotFiles(directory), 0);
  saveStable(store, snapshotIn(sampleEnv()), "home");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
}

namespace {
struct BundledFixture {
  std::unordered_map<std::string, std::string> files;
  folly::dynamic entries = folly::dynamic::array();
  void add(
      const std::string& file,
      const LoomSnapshotEnv& env,
      const std::string& route = "home",
      const std::string& launchKey = "home") {
    files[file] = folly::toJson(toDynamic(snapshotIn(env, route)));
    entries.push_back(folly::dynamic::object("file", file)("route", route)("launchKey", launchKey)(
        "scheme", env.scheme)("locale", env.locale)("fontScale", env.fontScale)("width", env.width)(
        "height", env.height)("variant", env.variant)("osVersion", env.osVersion));
  }
  void install() {
    auto shared = std::make_shared<std::unordered_map<std::string, std::string>>(files);
    LoomSnapshotStore::shared().setBundledManifest(
        folly::toJson(folly::dynamic::object("version", 1)("files", entries)),
        [shared](const std::string& file) -> std::optional<std::string> {
          const auto found = shared->find(file);
          return found == shared->end() ? std::nullopt : std::optional<std::string>(found->second);
        });
  }
};
} // namespace

TEST(LoomSnapshotTest, ARuntimeSnapshotBeatsABundledOneAndABundledOneFillsTheGap) {
  freshDirectory("bundled-order");
  auto& store = LoomSnapshotStore::shared();
  BundledFixture bundled;
  bundled.add("a.json", sampleEnv());
  bundled.install();
  const auto first = store.load("home", sampleEnv());
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(store.lastOutcome(), "bundled-hit");
  saveStable(store, snapshotIn(sampleEnv()), "home"); // this device's own capture
  ASSERT_TRUE(store.load("home", sampleEnv()).has_value());
  EXPECT_EQ(store.lastOutcome(), "hit");
}

TEST(LoomSnapshotTest, BundledMatchingIsTolerantWhereItShouldBeAndStrictWhereItMust) {
  freshDirectory("bundled-tolerance");
  auto& store = LoomSnapshotStore::shared();
  BundledFixture bundled;
  auto captured = sampleEnv();
  captured.appVersion = "0.1"; // the file's own app version never matters
  captured.buildNumber = "99";
  captured.width = 360; // any width
  captured.height = 800;
  captured.locale = "en-GB"; // the region is ignored
  captured.fontScale = 1.1f; // within 0.15
  bundled.add("a.json", captured);
  bundled.install();
  auto replay = sampleEnv(); // 390x844, en-US, 1.0, app version 1.0
  EXPECT_TRUE(store.load("home", replay).has_value());
  EXPECT_EQ(store.lastOutcome(), "bundled-hit");

  auto dark = replay;
  dark.scheme = "dark";
  EXPECT_FALSE(store.load("home", dark).has_value()); // the scheme must be equal
  auto otherVariant = replay;
  otherVariant.variant = "pro";
  EXPECT_FALSE(store.load("home", otherVariant).has_value()); // so must the variant
  auto german = replay;
  german.locale = "de-DE";
  EXPECT_FALSE(store.load("home", german).has_value());
  auto big = replay;
  big.fontScale = 1.3f;
  EXPECT_FALSE(store.load("home", big).has_value());
  auto tall = replay;
  tall.height = 1700; // the captured tail (800 + one margin screen) does not reach it
  EXPECT_FALSE(store.load("home", tall).has_value());
  EXPECT_FALSE(store.load("other-launch", replay).has_value());
}

TEST(LoomSnapshotTest, SeveralBundledMatchesPickTheClosestSize) {
  freshDirectory("bundled-closest");
  auto& store = LoomSnapshotStore::shared();
  BundledFixture bundled;
  auto small = sampleEnv();
  small.width = 320;
  small.height = 700;
  auto near = sampleEnv();
  near.width = 400;
  near.height = 850;
  bundled.add("small.json", small, "small-route");
  bundled.add("near.json", near, "near-route");
  bundled.install();
  const auto hit = store.load("home", sampleEnv());
  ASSERT_TRUE(hit.has_value());
  EXPECT_EQ(hit->routeKey, "near-route");
}

TEST(LoomSnapshotTest, ABundledMismatchDisablesBundledLookupUntilANewBuild) {
  const auto directory = freshDirectory("bundled-disable");
  auto& store = LoomSnapshotStore::shared();
  store.setEnv(sampleEnv());
  BundledFixture bundled;
  bundled.add("a.json", sampleEnv());
  bundled.install();
  ASSERT_TRUE(store.load("home", sampleEnv()).has_value());
  // The host configures the store again for the same launch (Android: at prefetch and at settings load).
  store.setDirectory(directory.string());
  store.recordMismatch("home");
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  EXPECT_EQ(store.lastOutcome(), "bundled-disabled");
  // It survives a restart (the index holds it) ...
  restartOver(directory);
  store.setEnv(sampleEnv());
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  // ... until the build number changes.
  auto next = sampleEnv();
  next.buildNumber = "2";
  store.setEnv(next);
  EXPECT_TRUE(store.load("home", next).has_value());
  EXPECT_EQ(store.lastOutcome(), "bundled-hit");
  // A runtime capture for the environment then wins from now on.
  saveStable(store, snapshotIn(next), "home");
  EXPECT_TRUE(store.load("home", next).has_value());
  EXPECT_EQ(store.lastOutcome(), "hit");
}

TEST(LoomSnapshotTest, AnOsUpdateIsANewEnvironmentNotAMismatch) {
  const auto directory = freshDirectory("os-update");
  auto& store = LoomSnapshotStore::shared();
  store.setEnv(sampleEnv());
  saveStable(store, snapshotIn(sampleEnv()), "home");
  ASSERT_TRUE(store.load("home", sampleEnv()).has_value());
  // Libraries render per OS version: the old capture is a miss, and the next capture is kept.
  auto updated = sampleEnv();
  updated.osVersion = "26.0";
  store.setEnv(updated);
  EXPECT_FALSE(store.load("home", updated).has_value());
  EXPECT_EQ(store.lastOutcome(), "no-file-for-this-environment");
  saveStable(store, snapshotIn(updated), "home");
  EXPECT_TRUE(store.load("home", updated).has_value());
}

TEST(LoomSnapshotTest, ABundledFileMatchesTheSameOsMajorVersionOnly) {
  freshDirectory("bundled-os");
  auto& store = LoomSnapshotStore::shared();
  BundledFixture bundled;
  auto captured = sampleEnv();
  captured.osVersion = "26.5";
  bundled.add("a.json", captured);
  bundled.install();
  auto sameMajor = sampleEnv();
  sameMajor.osVersion = "26.1.2";
  store.setEnv(sameMajor);
  EXPECT_TRUE(store.load("home", sameMajor).has_value());
  auto older = sampleEnv();
  older.osVersion = "18.6";
  store.setEnv(older);
  EXPECT_FALSE(store.load("home", older).has_value());
}

TEST(LoomSnapshotTest, AMissingOrCorruptBundledManifestIsANormalLaunch) {
  freshDirectory("bundled-corrupt");
  auto& store = LoomSnapshotStore::shared();
  store.setBundledManifest("not json {{{", [](const std::string&) { return std::optional<std::string>("x"); });
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  store.setBundledManifest("{\"files\": 3}", [](const std::string&) { return std::optional<std::string>("x"); });
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  // A listed file that is missing or not a snapshot is a miss, never a crash.
  BundledFixture bundled;
  bundled.add("a.json", sampleEnv());
  bundled.files["a.json"] = "garbage";
  bundled.install();
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  EXPECT_EQ(store.lastOutcome(), "bundled-unreadable");
  bundled.files.erase("a.json");
  bundled.install();
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, DynamicColorsStayObjectsThroughExportAndReplay) {
  const folly::dynamic ios = folly::dynamic::object("dynamic", folly::dynamic::object("light", static_cast<int64_t>(0xFFFFFFFF))("dark", static_cast<int64_t>(0xFF000000)));
  const folly::dynamic android = folly::dynamic::object("resource_paths", folly::dynamic::array("@android:color/system_neutral1_900"));
  LoomRenderer source(1, testOperations());
  makeRoot(source);
  source.createNode(2, "RCTView", folly::dynamic::object("width", 100.0)("height", 20.0)("backgroundColor", ios));
  source.createNode(4, "RCTView", folly::dynamic::object("width", 100.0)("height", 20.0)("backgroundColor", android));
  source.createNode(6, "RCTView", sizedProps(100)); // a shell region whose placeholder color is dynamic
  source.createNode(8, "RCTView", folly::dynamic::object("width", 100.0)("height", 20.0)("backgroundColor", ios));
  source.setChildren(6, {8});
  source.setChildren(1, {2, 4, 6});
  source.completeRoot(1, {2, 4, 6});
  SnapshotShell shell;
  shell.tag = 6;
  shell.id = "list";
  shell.color = ios;
  const auto snapshot = source.exportSnapshot(1, {shell});

  EXPECT_EQ(snapshot.nodes[0].props["backgroundColor"], ios);
  EXPECT_EQ(snapshot.nodes[1].props["backgroundColor"], android);
  bool placeholder = false;
  for (const auto& node : snapshot.nodes) {
    if (node.placeholder && node.props.count("backgroundColor") != 0) {
      EXPECT_EQ(node.props["backgroundColor"], ios); // the object, not a flattened number
      placeholder = true;
    }
  }
  EXPECT_TRUE(placeholder);
  // Through the JSON file and a replay: the same objects.
  Snapshot parsed;
  ASSERT_TRUE(fromDynamic(folly::parseJson(folly::toJson(toDynamic(snapshot))), parsed));
  LoomRenderer replayed(2, testOperations());
  makeRoot(replayed);
  replayed.replaySnapshot(parsed, LoomRenderer::kReplayTagOffset, 1);
  EXPECT_EQ(parsed.nodes[0].props["backgroundColor"], ios);
  EXPECT_EQ(parsed.nodes[1].props["backgroundColor"], android);
}


TEST(LoomSnapshotTest, AFirstCaptureIsNotReplayedUntilASecondOneMatches) {
  freshDirectory("confirm");
  auto& store = LoomSnapshotStore::shared();
  store.setLaunchKey("home");
  store.setEnv(sampleEnv());
  store.save(sampleSnapshot("home"), "home");
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  EXPECT_EQ(store.describe()["lastLaunch"]["outcome"].asString(), "unconfirmed");
  store.save(sampleSnapshot("home"), "home");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, ACaptureThatChangedBetweenLaunchesStaysUnconfirmed) {
  freshDirectory("unstable");
  auto& store = LoomSnapshotStore::shared();
  store.setLaunchKey("home");
  store.setEnv(sampleEnv());
  auto first = sampleSnapshot("home");
  auto second = sampleSnapshot("home");
  ASSERT_FALSE(second.nodes.empty());
  second.nodes.front().text = "a different first render";
  store.save(first, "home");
  store.save(second, "home");
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  store.save(second, "home");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
}

TEST(LoomSnapshotTest, AMismatchDeletesTheSnapshotAtOnceAndItIsNotReplayedAgain) {
  freshDirectory("mismatch-once");
  auto& store = LoomSnapshotStore::shared();
  store.setLaunchKey("home");
  store.setEnv(sampleEnv());
  saveStable(store, sampleSnapshot("home"), "home");
  ASSERT_TRUE(store.load("home", sampleEnv()).has_value());
  store.recordMismatch("home");
  EXPECT_FALSE(store.disabled("home"));
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  // One capture is not enough after a mismatch: it must be seen twice alike.
  store.save(sampleSnapshot("home"), "home");
  EXPECT_FALSE(store.load("home", sampleEnv()).has_value());
  store.save(sampleSnapshot("home"), "home");
  EXPECT_TRUE(store.load("home", sampleEnv()).has_value());
}

} // namespace facebook::react
