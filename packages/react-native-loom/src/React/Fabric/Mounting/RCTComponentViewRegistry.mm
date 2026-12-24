/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>
#import "RCTComponentViewRegistry.h"

#import <Foundation/NSMapTable.h>
#import <React/RCTAssert.h>
#import <React/RCTConstants.h>

#import <React/RCTImageComponentView.h>
#import <React/RCTParagraphComponentView.h>
#import <React/RCTViewComponentView.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#import <sys/stat.h>
#import <optional>
#import <string>
#import <unordered_map>
#import <vector>

using namespace facebook;
using namespace facebook::react;

const NSInteger RCTComponentViewRegistryRecyclePoolMaxSize = 1024;
// Views a pool keeps once nothing has been recycled or reused for a while. A list that
// unmounts leaves up to MaxSize views per component type behind (UIView + CALayer each); without this
// they stay until a memory warning, so an app that scrolled a long list and went home keeps the peak.
static const NSInteger RCTComponentViewRegistryRecyclePoolIdleSize = 16;
static const int64_t RCTComponentViewRegistryRecyclePoolIdleNs = 4 * NSEC_PER_SEC;

// Loom: the views the first screens of the previous two launches both created, built on the main thread in its idle time
// while JavaScript loads, so the first mount takes them instead of constructing its own. A component
// handle is the address of its component name, so the views are kept by name. The first registry of the
// process records how many views of each component the launch creates in its first seconds, for the next
// launches of the same app build. Views only one of the two launches created are left out: a launch that opens
// another screen would build views it does not use, on the main thread, while JavaScript renders.
static constexpr int64_t RCTLoomLaunchRecordNs = 2 * NSEC_PER_SEC;
static constexpr CFTimeInterval RCTLoomPrewarmSliceSeconds = 0.002;

struct RCTLoomLaunchViews {
  std::string name;
  Class viewClass;
  int wanted;
  bool observesWill;
  bool observesDid;
  bool shouldBeRecycled;
  std::vector<RCTComponentViewDescriptor> ready;
};

static NSString *RCTLoomLaunchViewsPath()
{
  // The search path lookup walks the file system; the path never changes while the app runs.
  static NSString *path;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    NSString *caches = NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject;
    path = [caches stringByAppendingPathComponent:@"Loom/launch-views.plist"];
  });
  return path;
}

static NSString *RCTLoomLaunchConfiguration()
{
  NSBundle *bundle = [NSBundle mainBundle];
  struct stat st {};
  const double mtime =
      bundle.executablePath != nil && stat(bundle.executablePath.fileSystemRepresentation, &st) == 0
      ? static_cast<double>(st.st_mtimespec.tv_sec) + static_cast<double>(st.st_mtimespec.tv_nsec) * 1e-9
      : 0.0;
  return [NSString stringWithFormat:@"%@|%@|%@|%f",
                                    [NSProcessInfo processInfo].operatingSystemVersionString,
                                    bundle.infoDictionary[@"CFBundleShortVersionString"],
                                    bundle.infoDictionary[@"CFBundleVersion"],
                                    mtime];
}

// Whether `+componentDescriptorProvider` can be asked of the class: UIView's and RCTViewComponentView's own versions
// assert when a subclass inherits them (a plain UIView an Expo module registers, say).
static BOOL RCTLoomDeclaresComponentDescriptorProvider(Class viewClass)
{
  if (![viewClass isSubclassOfClass:[UIView class]]) {
    return NO;
  }
  const SEL selector = @selector(componentDescriptorProvider);
  const IMP imp = method_getImplementation(class_getClassMethod(viewClass, selector));
  if (imp == method_getImplementation(class_getClassMethod([UIView class], selector))) {
    return NO;
  }
  return viewClass == [RCTViewComponentView class] ||
      imp != method_getImplementation(class_getClassMethod([RCTViewComponentView class], selector));
}

// `LoomPerformance` memory counters: views waiting in every registry's recycle pool (main thread writes).
static std::atomic<size_t> RCTLoomPooledViews{0};
size_t RCTLoomPooledViewCount(void)
{
  return RCTLoomPooledViews.load(std::memory_order_relaxed);
}

static size_t RCTLoomPoolSize(const std::unordered_map<ComponentHandle, std::vector<RCTComponentViewDescriptor>> &pool)
{
  size_t count = 0;
  for (const auto &entry : pool) {
    count += entry.second.size();
  }
  return count;
}

// The record read at launch, compared with this launch's before it is written again.
static std::mutex RCTLoomLaunchSavedMutex;
static NSDictionary<NSString *, NSDictionary<NSString *, NSArray *> *> *RCTLoomLaunchSaved;

// Whether this launch's record is close enough to the saved one to keep it: the same kinds, counts within 10%.
static BOOL RCTLoomLaunchRecordMatches(NSDictionary<NSString *, NSArray *> *saved, NSDictionary<NSString *, NSArray *> *views)
{
  if (saved.count != views.count) {
    return NO;
  }
  for (NSString *name in views) {
    NSArray *old = saved[name];
    NSArray *now = views[name];
    if (![old.firstObject isEqual:now.firstObject]) {
      return NO;
    }
    const int oldCount = [old.lastObject intValue];
    const int newCount = [now.lastObject intValue];
    if (std::abs(oldCount - newCount) > std::max(1, newCount / 10)) {
      return NO;
    }
  }
  return YES;
}

@implementation RCTComponentViewRegistry {
  std::unordered_map<Tag, RCTComponentViewDescriptor> _registry;
  std::unordered_map<ComponentHandle, std::vector<RCTComponentViewDescriptor>> _recyclePool;
  BOOL _poolTouched;
  BOOL _trimScheduled;
  std::vector<RCTLoomLaunchViews> _launchViews;
  std::unordered_map<std::string_view, size_t> _launchViewIndex;
  CFRunLoopObserverRef _prewarmObserver;
  BOOL _recordingLaunch;
  BOOL _launchRecordStarted;
  std::unordered_map<std::string, std::pair<Class, int>> _launchRecord;
}

- (instancetype)init
{
  if (self = [super init]) {
    _componentViewFactory = [RCTComponentViewFactory currentComponentViewFactory];

    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(handleApplicationDidReceiveMemoryWarningNotification)
                                                 name:UIApplicationDidReceiveMemoryWarningNotification
                                               object:nil];
    static BOOL launchRegistryTaken = NO;
    if (!launchRegistryTaken) {
      launchRegistryTaken = YES;
      _recordingLaunch = YES;
      [self _startLaunchPrewarm];
    }
  }

  return self;
}

- (void)_startLaunchPrewarm
{
  __weak RCTComponentViewRegistry *weakSelf = self;
  // Read the cached plist and stat the executable off the main thread so init never blocks on disk I/O or getpwuid_r.
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    NSDictionary *saved = [NSDictionary dictionaryWithContentsOfFile:RCTLoomLaunchViewsPath()];
    if (![saved[@"config"] isEqual:RCTLoomLaunchConfiguration()]) {
      return;
    }
    NSDictionary<NSString *, NSArray *> *views = saved[@"views"];
    if (![views isKindOfClass:[NSDictionary class]]) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(RCTLoomLaunchSavedMutex);
      RCTLoomLaunchSaved = saved;
    }
    auto loaded = std::make_shared<std::vector<RCTLoomLaunchViews>>();
    loaded->reserve(views.count);
    for (NSString *name in views) {
      NSArray *entry = views[name];
      Class viewClass = NSClassFromString(entry.firstObject);
      const int count = [entry.lastObject intValue];
      if (viewClass != nil && [viewClass isSubclassOfClass:[UIView class]] &&
          [viewClass conformsToProtocol:@protocol(RCTComponentViewProtocol)] && count > 0) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wundeclared-selector"
        const bool observesWill =
            (bool)class_respondsToSelector(viewClass, @selector(mountingTransactionWillMount:withSurfaceTelemetry:));
        const bool observesDid =
            (bool)class_respondsToSelector(viewClass, @selector(mountingTransactionDidMount:withSurfaceTelemetry:));
        const bool shouldBeRecycled = [viewClass respondsToSelector:@selector(shouldBeRecycled)]
            ? (bool)[viewClass performSelector:@selector(shouldBeRecycled)]
            : true;
#pragma clang diagnostic pop
        loaded->push_back({name.UTF8String, viewClass, count, observesWill, observesDid, shouldBeRecycled, {}});
      }
    }
    if (loaded->empty()) {
      return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      RCTComponentViewRegistry *strongSelf = weakSelf;
      if (strongSelf == nil || !strongSelf->_recordingLaunch) {
        return;
      }
      strongSelf->_launchViews = std::move(*loaded);
      strongSelf->_launchViewIndex.clear();
      strongSelf->_launchViewIndex.reserve(strongSelf->_launchViews.size());
      for (size_t i = 0; i < strongSelf->_launchViews.size(); ++i) {
        strongSelf->_launchViewIndex.emplace(strongSelf->_launchViews[i].name, i);
      }
      strongSelf->_prewarmObserver = CFRunLoopObserverCreateWithHandler(
          kCFAllocatorDefault, kCFRunLoopBeforeWaiting, true, 0, ^(CFRunLoopObserverRef, CFRunLoopActivity) {
            [weakSelf _prewarmSlice];
          });
      CFRunLoopAddObserver(CFRunLoopGetMain(), strongSelf->_prewarmObserver, kCFRunLoopCommonModes);
      CFRunLoopWakeUp(CFRunLoopGetMain());
    });
  });
}

// Main run loop, before it sleeps: builds views for a short slice, interleaving the kinds in the order a
// mount asks for them (a row and its labels), and wakes the loop again while some are still wanted.
- (void)_prewarmSlice
{
  const CFTimeInterval deadline = CACurrentMediaTime() + RCTLoomPrewarmSliceSeconds;
  bool wanted = true;
  while (wanted && CACurrentMediaTime() < deadline) {
    wanted = false;
    for (auto &kind : _launchViews) {
      if (kind.wanted > 0) {
        kind.wanted--;
        kind.ready.push_back(RCTComponentViewDescriptor{
            .view = [kind.viewClass new],
            .observesMountingTransactionWillMount = kind.observesWill,
            .observesMountingTransactionDidMount = kind.observesDid,
            .shouldBeRecycled = kind.shouldBeRecycled,
        });
        wanted = wanted || kind.wanted > 0;
      }
    }
  }
  if (wanted) {
    CFRunLoopWakeUp(CFRunLoopGetMain());
  } else {
    [self _stopLaunchPrewarm];
  }
}

- (void)dealloc
{
  RCTLoomPooledViews.fetch_sub(RCTLoomPoolSize(_recyclePool), std::memory_order_relaxed);
  [self _stopLaunchPrewarm];
}

- (void)_stopLaunchPrewarm
{
  if (_prewarmObserver != nullptr) {
    CFRunLoopObserverInvalidate(_prewarmObserver);
    CFRelease(_prewarmObserver);
    _prewarmObserver = nullptr;
  }
}

- (std::optional<RCTComponentViewDescriptor>)_takeLaunchViewWithComponentHandle:(ComponentHandle)componentHandle
{
  if (_launchViewIndex.empty()) {
    return std::nullopt;
  }
  auto it = _launchViewIndex.find(reinterpret_cast<const char *>(componentHandle));
  if (it == _launchViewIndex.end()) {
    return std::nullopt;
  }
  auto &kind = _launchViews[it->second];
  if (kind.wanted > 0) {
    kind.wanted--;
  }
  if (kind.ready.empty()) {
    return std::nullopt;
  }
  auto descriptor = kind.ready.back();
  kind.ready.pop_back();
  return descriptor;
}

- (void)_recordLaunchView:(const RCTComponentViewDescriptor &)descriptor componentHandle:(ComponentHandle)componentHandle
{
  if (!_launchRecordStarted) {
    _launchRecordStarted = YES;
    __weak RCTComponentViewRegistry *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, RCTLoomLaunchRecordNs), dispatch_get_main_queue(), ^{
      [weakSelf _endLaunchRecord];
    });
  }
  auto [entry, added] = _launchRecord.try_emplace(reinterpret_cast<const char *>(componentHandle), Nil, 0);
  if (added) {
    // Prewarming builds the recorded class with `+new`. A component may register a class other than the one its views
    // are (Expo's ViewManagerAdapter_* classes return the module's view from `+new`, and that view's own `-init` is
    // unavailable), so a class is recorded only when it is the one registered for this component.
    Class viewClass = [descriptor.view class];
    if (RCTLoomDeclaresComponentDescriptorProvider(viewClass) &&
        [viewClass componentDescriptorProvider].handle == componentHandle) {
      entry->second.first = viewClass;
    }
  }
  entry->second.second++;
}

- (void)_endLaunchRecord
{
  _recordingLaunch = NO;
  [self _stopLaunchPrewarm];
  // Views the launch did not take are released with the record.
  _launchViewIndex.clear();
  _launchViews.clear();
  NSMutableDictionary<NSString *, NSArray *> *views = [NSMutableDictionary new];
  for (const auto &[name, entry] : _launchRecord) {
    if (entry.first != Nil) {
      views[[NSString stringWithUTF8String:name.c_str()]] = @[ NSStringFromClass(entry.first), @(entry.second) ];
    }
  }
  _launchRecord.clear();
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    NSDictionary<NSString *, NSDictionary<NSString *, NSArray *> *> *saved;
    {
      std::lock_guard<std::mutex> lock(RCTLoomLaunchSavedMutex);
      saved = RCTLoomLaunchSaved;
      RCTLoomLaunchSaved = nil;
    }
    NSDictionary<NSString *, NSArray *> *last = saved[@"last"];
    NSMutableDictionary<NSString *, NSArray *> *common = [NSMutableDictionary new];
    for (NSString *name in views) {
      NSArray *before = last[name];
      if ([before.firstObject isEqual:views[name].firstObject]) {
        common[name] = @[ before.firstObject, @(MIN([before.lastObject intValue], [views[name].lastObject intValue])) ];
      }
    }
    if (last != nil && RCTLoomLaunchRecordMatches(last, views) && RCTLoomLaunchRecordMatches(saved[@"views"], common)) {
      return;
    }
    NSString *path = RCTLoomLaunchViewsPath();
    [[NSFileManager defaultManager] createDirectoryAtPath:[path stringByDeletingLastPathComponent]
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:nil];
    [@{@"config" : RCTLoomLaunchConfiguration(), @"views" : common, @"last" : views} writeToFile:path atomically:YES];
  });
}

- (const RCTComponentViewDescriptor &)dequeueComponentViewWithComponentHandle:(ComponentHandle)componentHandle
                                                                          tag:(Tag)tag
{
  RCTAssertMainQueue();

  RCTAssert(
      _registry.find(tag) == _registry.end(),
      @"RCTComponentViewRegistry: Attempt to dequeue already registered component.");

  auto componentViewDescriptor = [self _dequeueComponentViewWithComponentHandle:componentHandle];
  componentViewDescriptor.view.tag = tag;
  auto it = _registry.insert({tag, componentViewDescriptor});
  return it.first->second;
}

- (void)enqueueComponentViewWithComponentHandle:(ComponentHandle)componentHandle
                                            tag:(Tag)tag
                        componentViewDescriptor:(RCTComponentViewDescriptor)componentViewDescriptor
{
  RCTAssertMainQueue();

  RCTAssert(
      _registry.find(tag) != _registry.end(), @"RCTComponentViewRegistry: Attempt to enqueue unregistered component.");

  _registry.erase(tag);
  componentViewDescriptor.view.tag = 0;
  [self _enqueueComponentViewWithComponentHandle:componentHandle componentViewDescriptor:componentViewDescriptor];
}

- (const RCTComponentViewDescriptor &)componentViewDescriptorWithTag:(Tag)tag
{
  RCTAssertMainQueue();
  auto iterator = _registry.find(tag);
  RCTAssert(iterator != _registry.end(), @"RCTComponentViewRegistry: Attempt to query unregistered component.");
  return iterator->second;
}

- (nullable UIView<RCTComponentViewProtocol> *)findComponentViewWithTag:(Tag)tag
{
  RCTAssertMainQueue();
  auto iterator = _registry.find(tag);
  if (iterator == _registry.end()) {
    return nil;
  }
  return iterator->second.view;
}

- (RCTComponentViewDescriptor)_dequeueComponentViewWithComponentHandle:(ComponentHandle)componentHandle
{
  extern void RCTLoomNoteClippingOf(UIView *view);
  RCTAssertMainQueue();
  auto &recycledViews = _recyclePool[componentHandle];

  if (recycledViews.empty()) {
    auto launchView = [self _takeLaunchViewWithComponentHandle:componentHandle];
    auto descriptor = launchView ? *launchView : [self.componentViewFactory createComponentViewWithComponentHandle:componentHandle];
    if (_recordingLaunch) {
      [self _recordLaunchView:descriptor componentHandle:componentHandle];
    }
    RCTLoomNoteClippingOf(descriptor.view);
    return descriptor;
  }

  auto componentViewDescriptor = recycledViews.back();
  recycledViews.pop_back();
  RCTLoomPooledViews.fetch_sub(1, std::memory_order_relaxed);
  _poolTouched = YES;
  return componentViewDescriptor;
}

- (void)_enqueueComponentViewWithComponentHandle:(ComponentHandle)componentHandle
                         componentViewDescriptor:(RCTComponentViewDescriptor)componentViewDescriptor
{
  RCTAssertMainQueue();
  auto &recycledViews = _recyclePool[componentHandle];

  if (recycledViews.size() > RCTComponentViewRegistryRecyclePoolMaxSize || !componentViewDescriptor.shouldBeRecycled) {
    [componentViewDescriptor.view invalidate];
    return;
  }

  RCTAssert(
      componentViewDescriptor.view.superview == nil, @"RCTComponentViewRegistry: Attempt to recycle a mounted view.");
  [componentViewDescriptor.view prepareForRecycle];

  recycledViews.push_back(componentViewDescriptor);
  RCTLoomPooledViews.fetch_add(1, std::memory_order_relaxed);
  _poolTouched = YES;
  if (!_trimScheduled && recycledViews.size() > RCTComponentViewRegistryRecyclePoolIdleSize) {
    [self _scheduleRecyclePoolTrim];
  }
}

// One timer at a time, only while some pool is over the idle size. It fires every idle interval: if the
// pool was used in between it just re-arms, otherwise every pool is cut to the idle size and the timer stops.
- (void)_scheduleRecyclePoolTrim
{
  _trimScheduled = YES;
  __weak RCTComponentViewRegistry *weakSelf = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, RCTComponentViewRegistryRecyclePoolIdleNs), dispatch_get_main_queue(), ^{
    RCTComponentViewRegistry *strongSelf = weakSelf;
    if (strongSelf == nil) {
      return;
    }
    strongSelf->_trimScheduled = NO;
    if (strongSelf->_poolTouched) {
      strongSelf->_poolTouched = NO;
      [strongSelf _scheduleRecyclePoolTrim];
      return;
    }
    for (auto &entry : strongSelf->_recyclePool) {
      auto &views = entry.second;
      if (views.size() > RCTComponentViewRegistryRecyclePoolIdleSize) {
        while (views.size() > RCTComponentViewRegistryRecyclePoolIdleSize) {
          views.pop_back();
          RCTLoomPooledViews.fetch_sub(1, std::memory_order_relaxed);
        }
      }
    }
  });
}

- (void)handleApplicationDidReceiveMemoryWarningNotification
{
  RCTLoomPooledViews.fetch_sub(RCTLoomPoolSize(_recyclePool), std::memory_order_relaxed);
  _recyclePool.clear();
  [self _stopLaunchPrewarm];
  _launchViewIndex.clear();
  _launchViews.clear();
}

@end
