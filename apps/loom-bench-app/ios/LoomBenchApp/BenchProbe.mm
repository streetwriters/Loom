// Native measurement for the real-world benchmark on iOS: the counterpart of BenchProbe.kt, same
// log vocabulary, parsed by bench/run.js. Lines go to stderr prefixed `LoomBench ` (devicectl
// --console and `simctl launch --console` both carry them); every time is milliseconds since the
// process was created (kinfo_proc start time, as react-native-performance's nativeLaunchStart).
//
//   mark <name> id=<id> t=<ms>        a JS-requested point (taken on the calling thread)
//   arm id=<id> t=<ms>                the probe now watches for the view nativeID bench-ready:<id>
//   content_in_window id=<id> t=<ms>  the Core Animation commit is about to include that view
//                                     (run-loop observer ordered just before CA's commit)
//   content_drawn id=<id> t=<ms>      same instant: UIKit lays out and draws inside that commit
//   frame_committed id=<id> t=<ms>    after CA's commit returned and the frame was handed to the
//                                     render server (observer ordered after the commit). Display-link
//                                     "displayed" marks were misleading in the Notesnook work.
//   down t=<ms>                       every UITouchPhaseBegan
//   frames label=.. n=.. p50=.. ..    CADisplayLink interval statistics of a window
//   cpu label=.. mainMs=.. jsMs=..    per-thread-group CPU time of a window
//   mem label=.. footprintKb=..       memory sample
//   listscroll start|end|none ..      `-BenchListScroll 1`: the list benchmark's scripted scroll, from 1.5 s after
//                                     the list's first window (frames and cpu lines follow with label=listscroll)
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>
#import <React/RCTBridgeModule.h>
#import <objc/runtime.h>
#import <objc/message.h>

#include <algorithm>
#include <mach/mach.h>
#include <os/log.h>
#include <malloc/malloc.h>
#include <pthread.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <vector>

#ifndef LOOM_BENCH_RENDERER
#define LOOM_BENCH_RENDERER 0
#endif
#ifndef LOOM_BENCH_JS_ON_MAIN
#define LOOM_BENCH_JS_ON_MAIN 0
#endif
#ifndef LOOM_BENCH_STOCK
#define LOOM_BENCH_STOCK 0
#endif
#ifndef LOOM_BENCH_VARIANT
#define LOOM_BENCH_VARIANT dev
#endif
#define LOOM_STR2(x) #x
#define LOOM_STR(x) LOOM_STR2(x)

static double NowEpochMs()
{
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

static double ProcessStartEpochMs()
{
  static double start = 0;
  if (start == 0) {
    struct kinfo_proc info;
    size_t size = sizeof(info);
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    if (sysctl(mib, 4, &info, &size, nullptr, 0) == 0) {
      struct timeval t = info.kp_proc.p_un.__p_starttime;
      start = t.tv_sec * 1000.0 + t.tv_usec / 1000.0;
    } else {
      start = NowEpochMs();
    }
  }
  return start;
}

static double Since() { return NowEpochMs() - ProcessStartEpochMs(); }

static NSMutableArray<NSString *> *gLines;
static void BenchLine(NSString *line);

/** Prototype adapter: react to Loom's first replayed frame (a real adapter hides its splash here). */
static void LoomRegisterFirstFrame(void)
{
  [[NSNotificationCenter defaultCenter]
      addObserverForName:@"LoomSnapshotFirstFrame"
                  object:nil
                   queue:NSOperationQueue.mainQueue
              usingBlock:^(NSNotification *note) {
                BenchLine(@"first_replayed_frame");
                Class bootSplash = NSClassFromString(@"RNBootSplash");
                SEL hideSelector = NSSelectorFromString(@"hideAndClearPromiseQueue");
                if (bootSplash != Nil && [bootSplash respondsToSelector:hideSelector]) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
                  [bootSplash performSelector:hideSelector];
#pragma clang diagnostic pop
                }
              }];
}

static void BenchLine(NSString *line)
{
  @synchronized([NSProcessInfo processInfo]) {
    if (gLines == nil) gLines = [NSMutableArray new];
    [gLines addObject:line];
  }
  fprintf(stderr, "LoomBench %s\n", line.UTF8String);
  fflush(stderr);
  // Also through the platform logger: glog redirects stderr once it starts, which cut these lines
  // out of `simctl launch --console` a second into the launch.
  os_log_with_type(OS_LOG_DEFAULT, OS_LOG_TYPE_DEFAULT, "LoomBench %{public}s", line.UTF8String);
}

// The `bench-ready:<id>` views, by nativeID. The probe used to walk every window's whole view tree
// before each Core Animation commit while armed (two selector lookups per view); the view is now
// registered once, when RCTViewComponentView receives its nativeId, and looked up by id. Weak, so a
// recycled or removed view drops out; main thread only (the setter and the run-loop observer).
static NSMapTable<NSString *, UIView *> *gReadyViews;
static IMP gOriginalSetNativeId;
static SEL gNativeIdGetter;

static void BenchSetNativeId(UIView *self, SEL _cmd, NSString *nativeId)
{
  ((void (*)(id, SEL, NSString *))gOriginalSetNativeId)(self, _cmd, nativeId);
  if ([nativeId hasPrefix:@"bench-ready:"]) {
    [gReadyViews setObject:self forKey:nativeId];
  }
}

static void BenchWatchReadyViews(void)
{
  gReadyViews = [NSMapTable strongToWeakObjectsMapTable];
  gNativeIdGetter = NSSelectorFromString(@"nativeId");
  if (Method m = class_getInstanceMethod(NSClassFromString(@"RCTViewComponentView"), NSSelectorFromString(@"setNativeId:"))) {
    gOriginalSetNativeId = method_setImplementation(m, (IMP)BenchSetNativeId);
  }
}

/** The mounted view with this nativeID, or nil (it never mounted, was recycled, or changed id). */
static UIView *FindReadyView(NSString *nativeID)
{
  UIView *view = [gReadyViews objectForKey:nativeID];
  if (view == nil || ![view respondsToSelector:gNativeIdGetter]) {
    return nil;
  }
  id current = ((id (*)(id, SEL))objc_msgSend)(view, gNativeIdGetter);
  return [current isEqual:nativeID] ? view : nil;
}

// ---- CPU ------------------------------------------------------------------------------------

static mach_port_t gMainThreadPort;
struct CpuSnapshot {
  double main = 0, js = 0, total = 0; // ms
};
static CpuSnapshot ReadCpu()
{
  CpuSnapshot out;
  thread_act_array_t threads;
  mach_msg_type_number_t count;
  if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS) {
    return out;
  }
  for (mach_msg_type_number_t i = 0; i < count; i++) {
    thread_basic_info_data_t info;
    mach_msg_type_number_t n = THREAD_BASIC_INFO_COUNT;
    if (thread_info(threads[i], THREAD_BASIC_INFO, (thread_info_t)&info, &n) != KERN_SUCCESS) {
      continue;
    }
    double ms = (info.user_time.seconds + info.system_time.seconds) * 1000.0 +
        (info.user_time.microseconds + info.system_time.microseconds) / 1000.0;
    out.total += ms;
    if (threads[i] == gMainThreadPort) {
      out.main += ms;
    } else {
      char name[64] = {0};
      pthread_t p = pthread_from_mach_thread_np(threads[i]);
      if (p != nullptr) {
        pthread_getname_np(p, name, sizeof(name));
      }
      if (strstr(name, "JavaScript") != nullptr || strstr(name, "mqt_v_js") != nullptr || strstr(name, "loom-js") != nullptr) {
        out.js += ms;
      }
    }
    mach_port_deallocate(mach_task_self(), threads[i]);
  }
  vm_deallocate(mach_task_self(), (vm_address_t)threads, count * sizeof(thread_t));
  return out;
}

// ---- the probe --------------------------------------------------------------------------------

@interface LoomBenchProbe : NSObject
+ (instancetype)shared;
- (void)arm:(NSString *)ident;
- (void)windowStart:(NSString *)label onTouch:(BOOL)onTouch;
- (void)windowStop:(NSString *)label;
- (NSDictionary *)config;
- (void)touchBegan;
- (void)listShownFirstWindow;
@end

@interface LoomWindow : NSObject
@property NSString *label;
@property BOOL pendingTouch, active;
@property double startedAt;
@property CpuSnapshot cpu;
@property std::vector<double> *intervals;
// The scripted list scroll: the viewport no visible row covers, sampled each frame (pixels, and percent of the viewport).
@property int blankSamples, blankFrames, blankMax;
@property double blankPx, blankPct;
// The text stress screen: display frames whose cells differ from the frame before.
@property int shown;
@property uint64_t signature;
@end
@implementation LoomWindow
@end

// Input frame sync probe (`-LoomInputProbe 1`), the iOS side of the Android MainActivity probe, same
// lines (os_log, prefix LoomInput, times in ns of CACurrentMediaTime): `edit` when the focused text
// field's text changes, `draw` after a Core Animation commit that carries a new text, `touch` for
// touches on the view labelled tap-target, `tapdraw` after a commit that changes its pressed look.
static BOOL gInputProbe;
static BOOL gInputAuto; // `-LoomInputAuto 1`: keys are logged where they are fed
static __weak UIView *gInputField; // a UITextField or a UITextView, both have `text`
static NSString *gInputDrawn;
static __weak UIView *gTapTarget;
static int gTapDrawn = -1;
static long long InputNowNs() { return (long long)(CACurrentMediaTime() * 1e9); }
static NSMutableString *gInputLines;
static void InputLine(NSString *line)
{
  // Kept in memory and written to Documents/loom-input.log off the main thread once a second.
  @synchronized(gInputLines) {
    [gInputLines appendString:line];
    [gInputLines appendString:@"\n"];
  }
}
static void InputFlushLoop()
{
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    NSString *all;
    @synchronized(gInputLines) { all = [gInputLines copy]; }
    NSString *dir = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
    [all writeToFile:[dir stringByAppendingPathComponent:@"loom-input.log"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
    InputFlushLoop();
  });
}
static UIView *InputTapTargetFor(UIView *view)
{
  for (UIView *v = view; v != nil; v = v.superview) {
    if ([v.accessibilityLabel isEqualToString:@"tap-target"]) return v;
  }
  return nil;
}
static void InputAfterCommit()
{
  UIView *field = gInputField;
  NSString *text = [(id)field text] ?: @"";
  if (field != nil && ![text isEqualToString:gInputDrawn ?: @""]) {
    gInputDrawn = [text copy];
    InputLine([NSString stringWithFormat:@"draw t=%lld text=[%@]", InputNowNs(), gInputDrawn]);
  }
  if (UIView *tap = gTapTarget) {
    int pressed = tap.layer.opacity < 0.99f ? 1 : 0;
    if (pressed != gTapDrawn) {
      gTapDrawn = pressed;
      InputLine([NSString stringWithFormat:@"tapdraw t=%lld state=%@", InputNowNs(), pressed ? @"on" : @"off"]);
    }
  }
}

static IMP gOrigShouldChange;
static NSString *TShouldChange(id self, SEL c, NSString *text, NSRange range)
{
  const BOOL js = [[self valueForKey:@"_comingFromJS"] boolValue];
  if (!gInputAuto && !js) {
    InputLine([NSString stringWithFormat:@"key t=%lld", InputNowNs()]);
  }
  return ((NSString * (*)(id, SEL, NSString *, NSRange)) gOrigShouldChange)(self, c, text, range);
}
// `write` for each text JS writes into the input: its main-thread cost and whether it was written in place.
static IMP gOrigSetAttributed, gOrigReplaceInPlace;
static int gLastInPlace = -1;
static double gLastReplaceMs;
static BOOL TReplaceInPlace(id self, SEL c, NSAttributedString *s)
{
  // `-LoomInPlace 0`: measure the `attributedText` path instead.
  static const BOOL off = [[NSUserDefaults.standardUserDefaults objectForKey:@"LoomInPlace"] isEqual:@"0"];
  long long t = InputNowNs();
  BOOL r = off ? NO : ((BOOL(*)(id, SEL, NSAttributedString *))gOrigReplaceInPlace)(self, c, s);
  gLastReplaceMs = (InputNowNs() - t) / 1e6;
  gLastInPlace = r;
  return r;
}
static void TSetAttributed(id self, SEL c, NSAttributedString *s)
{
  gLastInPlace = -1;
  long long t = InputNowNs();
  ((void (*)(id, SEL, NSAttributedString *))gOrigSetAttributed)(self, c, s);
  InputLine([NSString stringWithFormat:@"write t=%lld ms=%.2f inPlace=%d replace=%.2f", t, (InputNowNs() - t) / 1e6, gLastInPlace, gLastReplaceMs]);
}
static void InputSwizzle(const char *cls, SEL sel, IMP imp, IMP *orig)
{
  Method m = class_getInstanceMethod(objc_getClass(cls), sel);
  if (m) *orig = method_setImplementation(m, imp);
}

static IMP gOriginalSendEvent;
static void BenchSendEvent(id self, SEL _cmd, UIEvent *event)
{
  if (gInputProbe && event.type == UIEventTypeTouches) {
    for (UITouch *touch in event.allTouches) {
      if (touch.phase != UITouchPhaseBegan && touch.phase != UITouchPhaseEnded) continue;
      UIView *tap = InputTapTargetFor(touch.view);
      if (tap == nil) continue;
      if (gTapTarget != tap) {
        gTapTarget = tap;
        gTapDrawn = tap.layer.opacity < 0.99f ? 1 : 0;
      }
      InputLine([NSString stringWithFormat:@"touch t=%lld action=%d", (long long)(touch.timestamp * 1e9),
                                           touch.phase == UITouchPhaseBegan ? 0 : 1]);
    }
  }
  if (event.type == UIEventTypeTouches) {
    for (UITouch *touch in event.allTouches) {
      if (touch.phase == UITouchPhaseBegan) {
        // UITouch.timestamp is system uptime; convert to the epoch clock used for everything else.
        double eventEpoch = NowEpochMs() - (NSProcessInfo.processInfo.systemUptime - touch.timestamp) * 1000.0;
        BenchLine([NSString stringWithFormat:@"down t=%.1f", eventEpoch - ProcessStartEpochMs()]);
        [[LoomBenchProbe shared] touchBegan];
        break;
      }
    }
  }
  ((void (*)(id, SEL, UIEvent *))gOriginalSendEvent)(self, _cmd, event);
}

// The native baseline (`-LoomInputNative 1`): a plain UIKit field formatted inside its own edit, the same format as
// the JS screen.
@interface LoomNativeFormatter : NSObject
@end
@implementation LoomNativeFormatter
+ (void)changed:(UITextField *)field
{
  NSString *digits = [[field.text componentsSeparatedByCharactersInSet:NSCharacterSet.decimalDigitCharacterSet.invertedSet] componentsJoinedByString:@""];
  NSMutableString *out = [NSMutableString new];
  for (NSUInteger i = 0; i < digits.length; i++) {
    if (i > 0 && (digits.length - i) % 3 == 0) [out appendString:@"."];
    [out appendFormat:@"%C", [digits characterAtIndex:i]];
  }
  if (out.length) [out appendString:@" €"];
  if (![field.text isEqualToString:out]) field.text = out;
}
@end

// The list benchmark's scroll (`-BenchListScroll 1`), the iOS counterpart of the Android runner's swipes: the screen's
// main vertical scroll view is moved by the same script for every list (a display link sets its offset each frame,
// which a list handles as any scroll: scroll events, windowing, recycling), inside a frames/cpu window.
@interface LoomListScroller : NSObject
@property(weak) UIScrollView *view;
@property CADisplayLink *link;
@property double startTime, lastTime;
@property int segment;
@property double direction;
@property(copy) void (^done)(void);
@end

@implementation LoomListScroller
// Points per second and seconds: a scroll, a faster one back, a slower one on.
static const double kScrollScript[][2] = {{2400, 2.5}, {-3600, 1.5}, {1600, 2.0}};

- (void)start
{
  UIScrollView *view = self.view;
  const double max = view.contentSize.height + view.adjustedContentInset.bottom - view.bounds.size.height;
  const double y = view.contentOffset.y;
  // Toward the side with more room (a chat starts at its end).
  self.direction = (max - y) >= (y + view.adjustedContentInset.top) ? 1 : -1;
  self.segment = 0;
  self.startTime = CACurrentMediaTime();
  self.lastTime = self.startTime;
  self.link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
  [self.link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

- (void)tick:(CADisplayLink *)link
{
  UIScrollView *view = self.view;
  const double now = link.targetTimestamp;
  const double dt = MAX(0, now - self.lastTime);
  self.lastTime = now;
  double elapsed = now - self.startTime;
  int segment = 0;
  for (; segment < 3; segment++) {
    if (elapsed < kScrollScript[segment][1]) break;
    elapsed -= kScrollScript[segment][1];
  }
  if (view == nil || segment >= 3) {
    [self.link invalidate];
    self.link = nil;
    if (self.done) self.done();
    return;
  }
  const double minY = -view.adjustedContentInset.top;
  const double maxY = MAX(minY, view.contentSize.height + view.adjustedContentInset.bottom - view.bounds.size.height);
  const double y = MIN(maxY, MAX(minY, view.contentOffset.y + self.direction * kScrollScript[segment][0] * dt));
  view.contentOffset = CGPointMake(view.contentOffset.x, y);
}
@end

static void FindVerticalScrollViews(UIView *view, NSMutableArray<UIScrollView *> *out)
{
  if ([view isKindOfClass:UIScrollView.class]) {
    UIScrollView *scroll = (UIScrollView *)view;
    if (scroll.contentSize.height > scroll.bounds.size.height + 1 && scroll.window != nil) [out addObject:scroll];
  }
  for (UIView *child in view.subviews) FindVerticalScrollViews(child, out);
}

static __weak UIScrollView *gScrolledList;

static bool IsScrollIndicator(UIView *view)
{
  return [NSStringFromClass(view.class) containsString:@"ScrollIndicator"];
}

// Rows are the visible children; a child that spans most of the container is a wrapper (BenchProbe.kt, the same rules).
static void CollectRows(UIView *group, double height, std::vector<std::pair<double, double>> &out, int depth, double origin)
{
  for (UIView *child in group.subviews) {
    const CGRect frame = child.frame;
    if (child.hidden || child.alpha < 0.05 || frame.size.width <= 0 || frame.size.height <= 0 || IsScrollIndicator(child)) continue;
    const double top = origin + frame.origin.y;
    if (depth < 2 && height > 0 && child.subviews.count > 0 && frame.size.height >= height * 0.8) {
      if (child.backgroundColor != nil) out.push_back({top, top + frame.size.height});
      CollectRows(child, frame.size.height, out, depth + 1, top);
      continue;
    }
    out.push_back({top, top + frame.size.height});
  }
}

/** The points of the list's viewport that no visible row covers. */
static double BlankPoints(UIScrollView *list)
{
  UIView *content = list;
  double height = list.contentSize.height, origin = 0;
  UIView *only = nil;
  int children = 0;
  for (UIView *child in list.subviews) {
    if (!IsScrollIndicator(child)) {
      only = child;
      children++;
    }
  }
  if (children == 1) {
    content = only;
    height = only.frame.size.height;
    origin = only.frame.origin.y;
  }
  std::vector<std::pair<double, double>> spans;
  CollectRows(content, height, spans, 0, origin);
  std::sort(spans.begin(), spans.end());
  double cursor = list.bounds.origin.y, covered = 0;
  const double bottom = cursor + list.bounds.size.height;
  for (const auto &span : spans) {
    const double from = MAX(span.first, cursor), to = MIN(span.second, bottom);
    if (to > from) covered += to - from;
    cursor = MAX(cursor, to);
  }
  return MAX(0, list.bounds.size.height - covered);
}

static UIView *LargestGroup(UIView *view)
{
  UIView *best = view;
  for (UIView *child in view.subviews) {
    UIView *found = LargestGroup(child);
    if (found.subviews.count > best.subviews.count) best = found;
  }
  return best;
}

/** What the text stress screen shows: the opacity of every cell. Each rewrite of a cell changes it. */
static uint64_t CellSignature()
{
  static __weak UIView *cells;
  if (cells.window == nil) {
    UIView *best = nil;
    for (UIWindow *window in UIApplication.sharedApplication.windows) {
      UIView *found = LargestGroup(window);
      if (best == nil || found.subviews.count > best.subviews.count) best = found;
    }
    cells = best;
  }
  uint64_t hash = 1469598103934665603ULL;
  for (UIView *cell in cells.subviews) hash = (hash ^ (uint64_t)(cell.layer.opacity * 1e6)) * 1099511628211ULL;
  return hash;
}

@implementation LoomBenchProbe {
  NSMutableSet<NSString *> *_armed;
  NSMutableSet<NSString *> *_awaitingCommit;
  NSMutableDictionary<NSString *, LoomWindow *> *_windows;
  CADisplayLink *_link;
  double _lastTick;
  double _budgetMs;
  CFRunLoopObserverRef _pre, _post;
  NSDictionary *_config;
}

+ (instancetype)shared
{
  static LoomBenchProbe *probe;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ probe = [LoomBenchProbe new]; });
  return probe;
}

static double gPreMainMs = 0;
static double gDidFinishMs = 0;

+ (void)load
{
  gPreMainMs = Since();
  gMainThreadPort = pthread_mach_thread_np(pthread_self());
  [[NSNotificationCenter defaultCenter] addObserverForName:UIApplicationDidFinishLaunchingNotification
                                                    object:nil
                                                     queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification *note) {
                                                  gDidFinishMs = Since();
                                                  [[LoomBenchProbe shared] start];
                                                }];
  // React Native posts this when the first React content is on screen.
  [[NSNotificationCenter defaultCenter] addObserverForName:@"RCTContentDidAppearNotification"
                                                    object:nil
                                                     queue:nil
                                                usingBlock:^(NSNotification *note) {
                                                  BenchLine([NSString stringWithFormat:@"mark content_appeared id= t=%.1f", Since()]);
                                                }];
}

- (instancetype)init
{
  if ((self = [super init])) {
    _armed = [NSMutableSet new];
    _awaitingCommit = [NSMutableSet new];
    _windows = [NSMutableDictionary new];
    _budgetMs = 1000.0 / 60;
  }
  return self;
}

// Launch arguments: -BenchScreen <id> -BenchSuite <id> -BenchServer <url> -BenchNetwork <profile>.
- (NSDictionary *)config
{
  if (_config == nil) {
    NSArray<NSString *> *args = NSProcessInfo.processInfo.arguments;
    NSMutableDictionary *out = [NSMutableDictionary new];
    auto arg = ^NSString *(NSString *name) {
      NSUInteger i = [args indexOfObject:name];
      return (i != NSNotFound && i + 1 < args.count) ? args[i + 1] : nil;
    };
    if (NSString *s = arg(@"-BenchScreen")) out[@"screen"] = s;
    if (NSString *s = arg(@"-BenchSuite")) out[@"suite"] = s;
    out[@"server"] = arg(@"-BenchServer") ?: @"http://localhost:8099";
    out[@"network"] = arg(@"-BenchNetwork") ?: @"fast";
    if (NSString *s = arg(@"-BenchListArm")) out[@"listArm"] = s;
    out[@"listScroll"] = @([arg(@"-BenchListScroll") isEqualToString:@"1"]);
    out[@"nocache"] = @([args containsObject:@"-BenchNoCache"]);
    out[@"plainImages"] = @([args containsObject:@"-BenchPlainImages"]);
    if (NSString *hold = arg(@"-BenchHoldMs")) out[@"holdMs"] = @(hold.intValue);
    if (NSString *variant = arg(@"-BenchSnapshotVariant")) out[@"snapshotVariant"] = @(variant.intValue);
    // Bench-only: how long a LoomShell keeps its placeholders after JS has hydrated (JS reads it).
    out[@"noShell"] = @([args containsObject:@"-BenchNoShell"]);
    if (NSString *shellHold = arg(@"-BenchShellHoldMs")) out[@"shellHoldMs"] = @(shellHold.intValue);
    out[@"variant"] = @LOOM_STR(LOOM_BENCH_VARIANT);
    out[@"jsOnMain"] = @(LOOM_BENCH_JS_ON_MAIN);
    out[@"loom"] = @(LOOM_BENCH_RENDERER);
    out[@"platform"] = @"ios";
    _config = out;
  }
  return _config;
}

/** Bench-only: `-BenchShots 800,2500` writes the app window to Library/Caches/shot-<ms>.png at those times. */
static void BenchScheduleShots(void)
{
  NSArray<NSString *> *args = NSProcessInfo.processInfo.arguments;
  NSUInteger i = [args indexOfObject:@"-BenchShots"];
  if (i == NSNotFound || i + 1 >= args.count) return;
  for (NSString *part in [args[i + 1] componentsSeparatedByString:@","]) {
    int ms = part.intValue;
    if (ms <= 0) continue;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)ms * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
      UIWindow *window = nil;
      for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class]) continue;
        for (UIWindow *candidate in ((UIWindowScene *)scene).windows) {
          if (candidate.isKeyWindow || window == nil) window = candidate;
        }
      }
      if (window == nil) return;
      UIGraphicsImageRenderer *renderer = [[UIGraphicsImageRenderer alloc] initWithBounds:window.bounds];
      UIImage *image = [renderer imageWithActions:^(UIGraphicsImageRendererContext *context) {
        [window drawViewHierarchyInRect:window.bounds afterScreenUpdates:NO];
      }];
      NSString *dir = NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject;
      NSString *path = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"shot-%d.png", ms]];
      [UIImagePNGRepresentation(image) writeToFile:path atomically:YES];
      // The view tree next to the picture (private `recursiveDescription`), to see what is mounted.
      if ([window respondsToSelector:NSSelectorFromString(@"recursiveDescription")]) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
        NSString *tree = [window performSelector:NSSelectorFromString(@"recursiveDescription")];
#pragma clang diagnostic pop
        [tree writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"shot-%d.txt", ms]]
               atomically:YES encoding:NSUTF8StringEncoding error:nil];
      }
      BenchLine([NSString stringWithFormat:@"shot %d", ms]);
    });
  }
}

- (void)start
{
  BenchScheduleShots();
  BenchWatchReadyViews();
  if (Method m = class_getInstanceMethod(UIApplication.class, @selector(sendEvent:))) {
    gOriginalSendEvent = method_setImplementation(m, (IMP)BenchSendEvent);
  }
  _budgetMs = 1000.0 / MAX(1, UIScreen.mainScreen.maximumFramesPerSecond);
  gInputProbe = [NSUserDefaults.standardUserDefaults boolForKey:@"LoomInputProbe"];
  if (gInputProbe) {
    gInputLines = [NSMutableString new];
    InputFlushLoop();
    if ([NSUserDefaults.standardUserDefaults boolForKey:@"LoomInputAuto"]) {
      // Types 12 digits into the first text input through the keyboard's own input path (UIKeyboardImpl, as a
      // key tap does; `insertText:` on the view is an outside change to UIKit), no XCUITest (which turns
      // accessibility on and drives keys through the automation server). `key` is logged as the key is fed.
      gInputAuto = YES;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        __block UIView<UITextInput> *field = nil;
        if ([NSUserDefaults.standardUserDefaults boolForKey:@"LoomInputNative"]) { // the native baseline: a plain UIKit field
          UITextField *native = [[UITextField alloc] initWithFrame:CGRectMake(24, 120, 320, 56)];
          native.keyboardType = UIKeyboardTypeNumberPad;
          native.font = [UIFont systemFontOfSize:32 weight:UIFontWeightSemibold];
          native.backgroundColor = UIColor.whiteColor;
          [native addTarget:[LoomNativeFormatter class] action:@selector(changed:) forControlEvents:UIControlEventEditingChanged];
          [UIApplication.sharedApplication.windows.firstObject addSubview:native];
          field = native;
        }
        __block void (^find)(UIView *) = ^(UIView *v) {
          if (field == nil && ([v isKindOfClass:UITextField.class] || [v isKindOfClass:UITextView.class])) {
            field = (UIView<UITextInput> *)v;
          }
          for (UIView *c in v.subviews) find(c);
        };
        if (field == nil) for (UIWindow *w in UIApplication.sharedApplication.windows) find(w);
        find = nil;
        if (field == nil) { InputLine(@"auto no field"); return; }
        [field becomeFirstResponder];
        // `-LoomInputAutoText a|b|\n`: the keys to feed, `|`-separated (`\n` is a newline); 12 x "5" by default.
        // An IME's steps: `~かな` sets the marked (composing) text to かな, `!` commits it (unmarkText).
        NSString *spec = [NSUserDefaults.standardUserDefaults stringForKey:@"LoomInputAutoText"];
        NSArray<NSString *> *keys = spec.length ? [[spec stringByReplacingOccurrencesOfString:@"\\n" withString:@"\n"] componentsSeparatedByString:@"|"] : nil;
        const int count = keys ? (int)keys.count : 12;
        for (int i = 0; i < count; i++) {
          NSString *key = keys ? keys[i] : @"5";
          const BOOL last = i == count - 1;
          dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((1.5 + 0.5 * i) * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            if ([key hasPrefix:@"~"] && key.length > 1) {
              NSString *marked = [key substringFromIndex:1];
              InputLine([NSString stringWithFormat:@"key t=%lld via=marked [%@]", InputNowNs(), marked]);
              [field setMarkedText:marked selectedRange:NSMakeRange(marked.length, 0)];
            } else if ([key isEqualToString:@"!"]) {
              InputLine([NSString stringWithFormat:@"key t=%lld via=unmark", InputNowNs()]);
              [field unmarkText];
            } else {
              id keyboard = [NSClassFromString(@"UIKeyboardImpl") performSelector:NSSelectorFromString(@"activeInstance")];
              const BOOL viaKeyboard = [keyboard respondsToSelector:NSSelectorFromString(@"addInputString:")];
              InputLine([NSString stringWithFormat:@"key t=%lld via=%@", InputNowNs(), viaKeyboard ? @"keyboard" : @"insertText"]);
              if (viaKeyboard) {
                [keyboard performSelector:NSSelectorFromString(@"addInputString:") withObject:key];
              } else {
                [field insertText:key];
              }
            }
            if (last) {
              dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                InputLine([NSString stringWithFormat:@"final text=[%@]", [(id)field text]]);
              });
            }
          });
        }
      });
    }
    InputSwizzle("RCTTextInputComponentView", NSSelectorFromString(@"textInputShouldChangeText:inRange:"), (IMP)TShouldChange, &gOrigShouldChange);
    InputSwizzle("RCTTextInputComponentView", NSSelectorFromString(@"_setAttributedString:"), (IMP)TSetAttributed, &gOrigSetAttributed);
    InputSwizzle("RCTTextInputComponentView", NSSelectorFromString(@"_replaceTextInPlace:"), (IMP)TReplaceInPlace, &gOrigReplaceInPlace);
    for (NSNotificationName name in @[ UITextFieldTextDidChangeNotification, UITextViewTextDidChangeNotification ]) {
      [[NSNotificationCenter defaultCenter] addObserverForName:name
                                                        object:nil
                                                         queue:nil
                                                    usingBlock:^(NSNotification *note) {
                                                      UIView *field = note.object;
                                                      gInputField = field;
                                                      InputLine([NSString stringWithFormat:@"edit t=%lld text=[%@]", InputNowNs(), [(id)field text] ?: @""]);
                                                    }];
    }
  }
  __weak LoomBenchProbe *weakSelf = self;
  // Core Animation commits in its BeforeWaiting/Exit observer at order 2000000.
  _pre = CFRunLoopObserverCreateWithHandler(kCFAllocatorDefault, kCFRunLoopBeforeWaiting | kCFRunLoopExit, true, 1999999,
                                            ^(CFRunLoopObserverRef o, CFRunLoopActivity a) { [weakSelf beforeCommit]; });
  _post = CFRunLoopObserverCreateWithHandler(kCFAllocatorDefault, kCFRunLoopBeforeWaiting | kCFRunLoopExit, true, 2000001,
                                             ^(CFRunLoopObserverRef o, CFRunLoopActivity a) { [weakSelf afterCommit]; });
  CFRunLoopAddObserver(CFRunLoopGetMain(), _pre, kCFRunLoopCommonModes);
  CFRunLoopAddObserver(CFRunLoopGetMain(), _post, kCFRunLoopCommonModes);
  _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
  [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
  NSDictionary *cfg = [self config];
  LoomRegisterFirstFrame();
  LoomRegisterFirstFrame();
  // Cold launches into a screen are armed from the very start.
  if (NSString *screen = cfg[@"screen"]) [self arm:screen];
  // ActivePrewarm: iOS started the process ahead of the user's launch; its timings are not a cold start.
  BenchLine([NSString stringWithFormat:@"launched t=%.1f prewarm=%d premain=%.1f didfinish=%.1f", Since(), getenv("ActivePrewarm") != NULL ? 1 : 0, gPreMainMs, gDidFinishMs]);
}

- (void)arm:(NSString *)ident
{
  @synchronized(self) {
    if (![_armed containsObject:ident]) {
      [_armed addObject:ident];
      BenchLine([NSString stringWithFormat:@"arm id=%@ t=%.1f", ident, Since()]);
    }
  }
}

- (void)beforeCommit
{
  NSArray<NSString *> *ids;
  @synchronized(self) { ids = _armed.allObjects; }
  if (ids.count == 0) {
    return;
  }
  for (NSString *ident in ids) {
    NSString *wanted = [@"bench-ready:" stringByAppendingString:ident];
    UIView *view = FindReadyView(wanted);
    if (view != nil && view.window != nil && view.bounds.size.width > 0) {
      @synchronized(self) {
        [_armed removeObject:ident];
        [_awaitingCommit addObject:ident];
      }
      double t = Since();
      BenchLine([NSString stringWithFormat:@"content_in_window id=%@ t=%.1f", ident, t]);
      BenchLine([NSString stringWithFormat:@"content_drawn id=%@ t=%.1f", ident, t]);
    }
  }
}

- (void)afterCommit
{
  if (gInputProbe) InputAfterCommit();
  NSArray<NSString *> *ids;
  @synchronized(self) {
    ids = _awaitingCommit.allObjects;
    [_awaitingCommit removeAllObjects];
  }
  for (NSString *ident in ids) {
    BenchLine([NSString stringWithFormat:@"frame_committed id=%@ t=%.1f", ident, Since()]);
  }
}

/** `-BenchListScroll 1`: the scripted scroll starts 1.5 s after the screen's list showed its first window. */
- (void)listShownFirstWindow
{
  static BOOL started = NO;
  if (started || ![[self config][@"listScroll"] boolValue]) {
    return;
  }
  started = YES;
  // The list screens are measured from here: stop looking for their ready view at every commit (a tree walk that
  // would otherwise run for the whole scroll and land on the main thread being measured).
  @synchronized(self) {
    [_armed removeAllObjects];
  }
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    [self startListScroll];
  });
}

- (void)startListScroll
{
  NSMutableArray<UIScrollView *> *found = [NSMutableArray new];
  for (UIWindow *window in UIApplication.sharedApplication.windows) FindVerticalScrollViews(window, found);
  UIScrollView *best = nil;
  for (UIScrollView *scroll in found) {
    if (best == nil || scroll.bounds.size.width * scroll.bounds.size.height > best.bounds.size.width * best.bounds.size.height) best = scroll;
  }
  if (best == nil) {
    BenchLine(@"listscroll none");
    return;
  }
  static LoomListScroller *scroller;
  scroller = [LoomListScroller new];
  scroller.view = best;
  gScrolledList = best;
  BenchLine([NSString stringWithFormat:@"listscroll start class=%@ t=%.1f", NSStringFromClass(best.class), Since()]);
  [self windowStart:@"listscroll" onTouch:NO];
  __weak LoomBenchProbe *weakSelf = self;
  scroller.done = ^{
    [weakSelf windowStop:@"listscroll"];
    BenchLine([NSString stringWithFormat:@"listscroll end t=%.1f", Since()]);
    scroller = nil;
  };
  [scroller start];
}

- (void)tick:(CADisplayLink *)link
{
  // The native splash going away, whichever path hides it (the replay hook or JS): marked once, at the
  // first frame that sees it hidden after it was visible. A cold-start measurement ends at the later of
  // this and `content_appeared`: the splash covers whatever is mounted under it.
  static bool splashSeen = false, splashMarked = false;
  if (!splashMarked) {
    Class bootSplash = NSClassFromString(@"RNBootSplash");
    SEL visibleSelector = NSSelectorFromString(@"isLoadingViewVisible");
    if (bootSplash != Nil && [bootSplash respondsToSelector:visibleSelector]) {
      bool visible = ((bool (*)(Class, SEL))objc_msgSend)(bootSplash, visibleSelector);
      if (visible) {
        splashSeen = true;
      } else if (splashSeen) {
        splashMarked = true;
        BenchLine([NSString stringWithFormat:@"mark splash_hidden id= t=%.1f", Since()]);
      }
    }
  }
  if (_lastTick > 0) {
    double ms = (link.timestamp - _lastTick) * 1000.0;
    @synchronized(self) {
      for (LoomWindow *w in _windows.allValues) {
        if (w.active) {
          w.intervals->push_back(ms);
          if ([w.label isEqualToString:@"listscroll"] && gScrolledList != nil) {
            UIScrollView *list = gScrolledList;
            const double points = BlankPoints(list);
            const int px = (int)lround(points * list.window.screen.scale);
            w.blankSamples++;
            if (px > 4) w.blankFrames++;
            w.blankMax = MAX(w.blankMax, px);
            w.blankPx += px;
            w.blankPct += 100.0 * points / MAX(1, list.bounds.size.height);
          } else if ([w.label isEqualToString:@"glyphs"]) {
            const uint64_t signature = CellSignature();
            if (signature != w.signature) w.shown++;
            w.signature = signature;
          }
        }
      }
    }
  }
  _lastTick = link.timestamp;
}

- (void)touchBegan
{
  @synchronized(self) {
    for (LoomWindow *w in _windows.allValues) {
      if (w.pendingTouch) {
        w.pendingTouch = NO;
        [self begin:w];
      }
    }
  }
}

- (void)begin:(LoomWindow *)w
{
  w.active = YES;
  w.startedAt = NowEpochMs();
  w.cpu = ReadCpu();
  BenchLine([NSString stringWithFormat:@"window_start label=%@ t=%.1f", w.label, Since()]);
}

- (void)windowStart:(NSString *)label onTouch:(BOOL)onTouch
{
  LoomWindow *w = [LoomWindow new];
  w.label = label;
  w.pendingTouch = onTouch;
  w.intervals = new std::vector<double>();
  @synchronized(self) { _windows[label] = w; }
  if (!onTouch) {
    @synchronized(self) { [self begin:w]; }
  }
}

- (void)windowStop:(NSString *)label
{
  LoomWindow *w;
  @synchronized(self) {
    w = _windows[label];
    [_windows removeObjectForKey:label];
  }
  if (w == nil) {
    return;
  }
  w.active = NO;
  std::vector<double> d = *w.intervals;
  delete w.intervals;
  std::sort(d.begin(), d.end());
  auto q = [&](double p) { return d.empty() ? 0.0 : d[(size_t)((d.size() - 1) * p)]; };
  int over32 = 0, missed = 0;
  for (double v : d) {
    if (v >= 32.0) over32++;
    if (v > _budgetMs * 1.5) missed++;
  }
  BenchLine([NSString stringWithFormat:@"frames label=%@ n=%zu p50=%.1f p90=%.1f p99=%.1f max=%.1f over32=%d missed=%d budget=%.2f windowMs=%.0f%@",
             label, d.size(), q(0.5), q(0.9), q(0.99), d.empty() ? 0.0 : d.back(), over32, missed, _budgetMs, NowEpochMs() - w.startedAt,
             w.shown > 0 ? [NSString stringWithFormat:@" shown=%d", w.shown] : @""]);
  if (w.blankSamples > 0) {
    BenchLine([NSString stringWithFormat:@"blank label=%@ samples=%d blankFrames=%d maxPx=%d px_frames=%.0f meanPct=%.3f noList=0",
               label, w.blankSamples, w.blankFrames, w.blankMax, w.blankPx, w.blankPct / w.blankSamples]);
  }
  CpuSnapshot now = ReadCpu();
  CpuSnapshot base = w.cpu;
  BenchLine([NSString stringWithFormat:@"cpu label=%@ mainMs=%.0f jsMs=%.0f totalMs=%.0f", label, now.main - base.main, now.js - base.js, now.total - base.total]);
}

@end

// ---- the JS face --------------------------------------------------------------------------------

@interface LoomBenchProbeModule : NSObject <RCTBridgeModule>
@end

@implementation LoomBenchProbeModule

RCT_EXPORT_MODULE(LoomBenchProbe)

+ (BOOL)requiresMainQueueSetup { return NO; }

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(getConfig)
{
  NSData *data = [NSJSONSerialization dataWithJSONObject:[[LoomBenchProbe shared] config] options:0 error:nil];
  return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
}

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(now) { return @(Since()); }

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(getLog)
{
  @synchronized([NSProcessInfo processInfo]) {
    return [(gLines ?: @[]) componentsJoinedByString:@"\n"];
  }
}

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(mark : (NSString *)name id : (NSString *)ident)
{
  BenchLine([NSString stringWithFormat:@"mark %@ id=%@ t=%.1f", name, ident, Since()]);
  if ([name isEqualToString:@"list_first_window"]) {
    [[LoomBenchProbe shared] listShownFirstWindow];
  }
  return @YES;
}

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(arm : (NSString *)ident)
{
  [[LoomBenchProbe shared] arm:ident];
  return @YES;
}

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(windowStart : (NSString *)label onTouch : (BOOL)onTouch)
{
  [[LoomBenchProbe shared] windowStart:label onTouch:onTouch];
  return @YES;
}

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(windowStop : (NSString *)label)
{
  [[LoomBenchProbe shared] windowStop:label];
  return @YES;
}

RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(mem : (NSString *)label)
{
  task_vm_info_data_t vm;
  mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
  double footprint = -1;
  if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count) == KERN_SUCCESS) {
    footprint = vm.phys_footprint / 1024.0;
  }
  malloc_statistics_t stats;
  malloc_zone_statistics(NULL, &stats);
  BenchLine([NSString stringWithFormat:@"mem label=%@ footprintKb=%.0f heapKb=%.0f t=%.1f", label, footprint, stats.size_in_use / 1024.0, Since()]);
  return @YES;
}

RCT_EXPORT_METHOD(log : (NSString *)line) { BenchLine([@"js " stringByAppendingString:line]); }

@end
