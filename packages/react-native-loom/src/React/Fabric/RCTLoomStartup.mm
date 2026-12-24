/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// First-screen snapshots on iOS (@react-native-loom/startup).

#import "RCTLoomStartup.h"

#import "RCTLoomSplash.h"
#import "RCTLoomViewLookup.h"
#import "RCTSurfacePresenter+Loom.h"

#import <React/RCTConvert.h>
#import <react/renderer/loom/core/LoomMarks.h>
#import <react/renderer/loom/core/LoomSnapshot.h>
#import <react/renderer/runtimescheduler/LoomSettings.h>
#import <react/utils/FollyConvert.h>

// RCTTextLayoutManager.mm: deletes the text saved for the next launch and stops saving in this process. Any thread.
void RCTLoomClearLaunchText();

static NSString *gLoomSnapshotLaunchKey = nil;
static NSString *gLoomSnapshotLaunchURL = nil;
static NSString *gLoomSnapshotVariant = nil;

/**
 * First-screen snapshots: the store's directory, the launch environment and the launch key. The
 * key comes from `loomSetSnapshotLaunchKey:`, the `LoomSnapshotLaunchKey` user default, the launching
 * deep link (`loomSetSnapshotLaunchURL:`), else "default"; with no key every launch shares one route, which is the intended single-launch-screen
 * behaviour.
 */

static void LoomIOSConfigureSnapshots()
{
  using namespace facebook::react;
  NSArray<NSString *> *caches = NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES);
  NSString *root = caches.firstObject;
  if (root == nil) {
    return;
  }
  auto &store = LoomSnapshotStore::shared();
  store.setDirectory(std::string(root.UTF8String) + "/loom-snapshots");
  if (LoomSettings::get(LoomSettingId::Snapshot) == 0) {
    return; // replay, capture and the splash all check the setting first
  }

  LoomSnapshotEnv env;
  NSString *version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
  env.appVersion = version != nil ? std::string(version.UTF8String) : std::string();
  NSString *build = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleVersion"];
  env.buildNumber = build != nil ? std::string(build.UTF8String) : std::string();
  if (@available(iOS 12.0, *)) {
    env.scheme =
        UITraitCollection.currentTraitCollection.userInterfaceStyle == UIUserInterfaceStyleDark ? "dark" : "light";
  } else {
    env.scheme = "light";
  }
  if (LoomSettings::get(LoomSettingId::SnapshotIgnoreSystemScheme) != 0) {
    env.scheme.clear(); // an app that draws its own theme: one snapshot for light and dark
  }
  env.locale = std::string(NSLocale.currentLocale.localeIdentifier.UTF8String);
  // What JS reads as Platform.Version: libraries render differently per iOS version.
  env.osVersion = std::string(UIDevice.currentDevice.systemVersion.UTF8String);
  const UIFont *body = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
  env.fontScale = body != nil ? static_cast<float>(body.pointSize / 17.0) : 1.0f;
  // The window's scene, not the screen: an iPad window can be smaller than the display.
  CGSize screen = UIScreen.mainScreen.bounds.size;
  UIWindowScene *windowScene = nil;
  for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
    if (![scene isKindOfClass:UIWindowScene.class]) {
      continue;
    }
    if (windowScene == nil || scene.activationState == UISceneActivationStateForegroundActive) {
      windowScene = (UIWindowScene *)scene;
    }
  }
  if (windowScene != nil) {
    screen = windowScene.coordinateSpace.bounds.size;
  }
  env.width = static_cast<float>(screen.width);
  env.height = static_cast<float>(screen.height);
  store.setEnv(std::move(env));
  if (gLoomSnapshotVariant != nil) {
    store.setVariant(std::string(gLoomSnapshotVariant.UTF8String)); // saved for the next launch too
    store.setNativeVariant(std::string(gLoomSnapshotVariant.UTF8String));
  }
  // Snapshots the build ships (the `loom-snapshots` folder reference): the store selects one, this
  // reads it. Looked up only when snapshots are on.
  NSString *bundled = LoomSettings::get(LoomSettingId::Snapshot) != 0
      ? [NSBundle.mainBundle pathForResource:@"loom-snapshots" ofType:nil]
      : nil;
  if (bundled != nil) {
    std::string directory(bundled.UTF8String);
    auto read = [directory](const std::string &file) -> std::optional<std::string> {
      NSData *data = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:(directory + "/" + file).c_str()]];
      if (data == nil) {
        return std::nullopt;
      }
      return std::string(static_cast<const char *>(data.bytes), data.length);
    };
    if (auto manifest = read("manifest.json")) {
      store.setBundledManifest(*manifest, read);
    }
  }

  // An app that knows its launch route names it with `+[RCTSurfacePresenter loomSetSnapshotLaunchKey:]`
  // (before the first surface starts); otherwise the `LoomSnapshotLaunchKey` user default (a launch
  // argument `-LoomSnapshotLaunchKey <key>` sets it too); otherwise one shared route.
  NSString *launchKey = gLoomSnapshotLaunchKey;
  if (launchKey == nil) {
    launchKey = [NSUserDefaults.standardUserDefaults stringForKey:@"LoomSnapshotLaunchKey"];
  }
  if (launchKey == nil) {
    launchKey = gLoomSnapshotLaunchURL; // explicit key, then the deep link, then "default"
  }
  store.setLaunchKey(launchKey != nil ? std::string(launchKey.UTF8String) : std::string("default"));

  // `<LoomSnapshotSplash>`: one drawn splash per environment (a new build, scheme or window size draws it again).
  if (LoomSettings::get(LoomSettingId::Snapshot) != 0) {
    const auto current = store.env();
    NSString *environment = [NSString stringWithFormat:@"%s-%s-%s-%.0fx%.0f-%.2f",
                                                       current.appVersion.c_str(),
                                                       current.buildNumber.c_str(),
                                                       current.scheme.empty() ? "any" : current.scheme.c_str(),
                                                       current.width,
                                                       current.height,
                                                       current.fontScale];
    environment = [[environment componentsSeparatedByCharactersInSet:NSCharacterSet.alphanumericCharacterSet.invertedSet]
        componentsJoinedByString:@"_"];
    [RCTLoomSplash configureWithDirectory:[root stringByAppendingPathComponent:@"loom-snapshots"] environment:environment];
  }
}


void RCTLoomStartupConfigure(void)
{
  using namespace facebook::react;
  LoomIOSConfigureSnapshots();
  LoomSnapshotStore::shared().setSplashCapturer([](Tag tag, const folly::dynamic &animation) {
      NSDictionary *spec = convertFollyDynamicToId(animation);
      dispatch_async(dispatch_get_main_queue(), ^{
        UIView *view = RCTLoomViewWithTag(tag);
        if (view != nil && [spec isKindOfClass:NSDictionary.class]) {
          [RCTLoomSplash captureView:view animation:spec];
        }
      });
    });
}

void RCTLoomStartupFirstFrame(UIWindow *window)
{
  using namespace facebook::react;
  static bool firstFramePosted = false;
  if (firstFramePosted) {
    return;
  }
  firstFramePosted = true;
    // `<LoomSnapshotSplash>`: the stored splash goes up in the same Core Animation commit as the replayed tree.
    [RCTLoomSplash presentInWindow:window];
    // Posted on the main thread from the completion block of a transaction committed in the turn that applied the
    // last mount slice: after the commit that puts the replayed tree on screen.
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      LoomMarks::mark(LoomMarks::kFirstFrame);
      [[NSNotificationCenter defaultCenter] postNotificationName:@"LoomSnapshotFirstFrame" object:nil];
    }];
    [CATransaction commit];
}

extern "C" void LoomSnapshotNoteBundle(const char *identity)
{
  facebook::react::LoomSnapshotStore::shared().noteBundle(identity);
}

@implementation RCTSurfacePresenter (Loom)

+ (void)loomSetSnapshotLaunchKey:(NSString *)launchKey
{
  gLoomSnapshotLaunchKey = [launchKey copy];
}

+ (void)loomSetSnapshotLaunchURL:(NSURL *)url
{
  gLoomSnapshotLaunchURL = [url.absoluteString copy];
  // The store may be configured already (a scene's URL arrives after the presenter started).
  if (gLoomSnapshotLaunchKey == nil && gLoomSnapshotLaunchURL != nil &&
      [NSUserDefaults.standardUserDefaults stringForKey:@"LoomSnapshotLaunchKey"] == nil) {
    facebook::react::LoomSnapshotStore::shared().setLaunchKey(std::string(gLoomSnapshotLaunchURL.UTF8String));
  }
}

+ (void)loomSetSnapshotVariant:(NSString *)variant
{
  gLoomSnapshotVariant = [variant copy] ?: @"";
  // Before the first surface it applies to this launch; later it is saved for the next launch and a
  // capture records it.
  auto &store = facebook::react::LoomSnapshotStore::shared();
  std::string key(gLoomSnapshotVariant.UTF8String);
  store.setVariant(key);
  store.setNativeVariant(key);
}

+ (void)loomClearSnapshots
{
  RCTLoomClearLaunchText(); // before the first surface the renderer's own clear is not installed yet
  LoomIOSConfigureSnapshots(); // the directory must be set
  facebook::react::LoomSnapshotStore::shared().clearAll();
}

@end
