/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTLoomPaintHost.h"

#if LOOM_RENDERER

#import <CoreMotion/CoreMotion.h>
#import <ImageIO/ImageIO.h>
#import <objc/message.h>
#include <atomic>
#include <cstring>
#include <memory>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/QuartzCore.h>
#import <simd/simd.h>

#import <react/renderer/loom/paint/LoomPaint.h>
#import <react/renderer/loom/core/LoomSources.h>

#import "RCTLoomPaintRenderer.h"

using namespace facebook::react;

static const CGFloat kBelowZPosition = -1021; // above the background, border and outline layers, below the children
static const CGFloat kAboveZPosition = 1e7;
static const CGFloat kMaxDrawableSide = 8192;
static const CGFloat kWarpMaxTextureScale = 2;
// The warped view's own opacity while its warp layer is shown: not 0, because UIKit's hit test skips views below 0.01.
static const float kWarpHiddenOpacity = 0.011f;

@class RCTLoomPaintHost;

@interface RCTLoomPaintTouchObserver : UIGestureRecognizer <UIGestureRecognizerDelegate>
@property (nonatomic, assign) Tag tag;
@end

@implementation RCTLoomPaintTouchObserver {
  __weak UITouch *_touch;
}

- (instancetype)initWithTag:(Tag)tag
{
  if (self = [super initWithTarget:nil action:nil]) {
    _tag = tag;
    self.cancelsTouchesInView = NO;
    self.delaysTouchesBegan = NO;
    self.delaysTouchesEnded = NO;
    self.delegate = self;
  }
  return self;
}

- (void)report:(UITouch *)touch phase:(LoomPaint::TouchPhase)phase
{
  const CGPoint p = [touch locationInView:self.view];
  LoomPaint::shared().touched(_tag, phase, p.x, p.y, CACurrentMediaTime());
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
  if (_touch == nil) {
    _touch = touches.anyObject;
    [self report:_touch phase:LoomPaint::kDown];
  }
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
  if (_touch != nil && [touches containsObject:_touch]) {
    [self report:_touch phase:LoomPaint::kMove];
  }
}

- (void)finish:(NSSet<UITouch *> *)touches phase:(LoomPaint::TouchPhase)phase
{
  UITouch *touch = _touch;
  if (touch != nil && [touches containsObject:touch]) {
    [self report:touch phase:phase];
    _touch = nil;
  }
  if (_touch == nil) {
    self.state = UIGestureRecognizerStateFailed;
  }
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
  [self finish:touches phase:LoomPaint::kUp];
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
  [self finish:touches phase:LoomPaint::kCancel];
}

- (void)reset
{
  _touch = nil;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)a shouldRecognizeSimultaneouslyWithGestureRecognizer:(UIGestureRecognizer *)b
{
  return YES;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)a shouldRequireFailureOfGestureRecognizer:(UIGestureRecognizer *)b
{
  return NO;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)a shouldBeRequiredToFailByGestureRecognizer:(UIGestureRecognizer *)b
{
  return NO;
}

@end

// A painted view that does not animate draws the same pixels as any other view with the same frame, size and scale. Those
// pixels are drawn once into an IOSurface and every such view's layer shows it, so identical rows cost a lookup each.
@interface RCTLoomSurface : NSObject {
 @public
  std::vector<float> floats;
  size_t width, height;
  float scale;
  CVPixelBufferRef buffer;
  BOOL ready;
  NSMutableArray<CALayer *> *waiting;
  uint64_t lastUse;
  size_t bytes;
}
@end
@implementation RCTLoomSurface
- (void)dealloc
{
  if (buffer != NULL) {
    CVPixelBufferRelease(buffer);
  }
}
@end

static NSMutableDictionary<NSNumber *, NSMutableArray<RCTLoomSurface *> *> *RCTLoomSurfaces;
static size_t RCTLoomSurfaceBytes;
static uint64_t RCTLoomSurfaceUse;
static const size_t kSurfaceBudget = 48u << 20;
static const size_t kSurfaceMaxFloats = 8192;

static id<MTLCommandBuffer> RCTLoomSurfaceBatch;
static NSMutableArray<RCTLoomSurface *> *RCTLoomSurfaceBatchPending;
static BOOL RCTLoomSurfaceFlushScheduled;

// New surfaces drawn during one run-loop turn go to the GPU in one command buffer; the layers waiting for them get their
// contents when it completes, without the main thread waiting for it.
static void RCTLoomSurfacesFlush(void)
{
  RCTLoomSurfaceFlushScheduled = NO;
  id<MTLCommandBuffer> cb = RCTLoomSurfaceBatch;
  NSArray<RCTLoomSurface *> *pending = RCTLoomSurfaceBatchPending;
  RCTLoomSurfaceBatch = nil;
  RCTLoomSurfaceBatchPending = nil;
  if (cb == nil) {
    return;
  }
  [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
    dispatch_async(dispatch_get_main_queue(), ^{
      for (RCTLoomSurface *surface in pending) {
        surface->ready = YES;
        IOSurfaceRef io = CVPixelBufferGetIOSurface(surface->buffer);
        for (CALayer *layer in surface->waiting) {
          layer.contents = (__bridge id)io;
        }
        [surface->waiting removeAllObjects];
      }
    });
  }];
  [cb commit];
}

static void RCTLoomSurfacesClear(void)
{
  [RCTLoomSurfaces removeAllObjects];
  RCTLoomSurfaceBytes = 0;
}

static void RCTLoomSurfacesTrim(void)
{
  while (RCTLoomSurfaceBytes > kSurfaceBudget) {
    RCTLoomSurface *oldest = nil;
    NSNumber *oldestKey = nil;
    for (NSNumber *key in RCTLoomSurfaces) {
      for (RCTLoomSurface *s in RCTLoomSurfaces[key]) {
        if (oldest == nil || s->lastUse < oldest->lastUse) {
          oldest = s;
          oldestKey = key;
        }
      }
    }
    if (oldest == nil) {
      break;
    }
    [RCTLoomSurfaces[oldestKey] removeObject:oldest];
    RCTLoomSurfaceBytes -= oldest->bytes;
  }
}

@implementation RCTLoomPaintHost {
  BOOL _hasBleed;
  __weak UIView *_view;
  Tag _tag;
  CALayer *_below;
  CALayer *_above;
  RCTLoomPaintTouchObserver *_touchObserver;
  std::vector<float> _frame;
  std::vector<float> _drawn;
  CGSize _lastSize;
  BOOL _sync;
  BOOL _retryScheduled;
  std::shared_ptr<std::atomic<int>> _inflight;
  dispatch_block_t _bleedChanged;
  // The `warp` prop: the view's layer tree rendered to a texture, then drawn through a displacement shader.
  CAMetalLayer *_warpLayer;
  NSMutableData *_warpBytes;
  NSMutableData *_warpBackBytes;
  id<MTLTexture> _warpBack;
  BOOL _warpHidden;
  float _warpOpacity;
  uint64_t _warpEpoch;
  CFTimeInterval _warpCheckedAt;
  BOOL _warpWatch;
  id<MTLTexture> _warpSource;
  CGSize _warpPixels;
  simd_float4 _warpMargin;
  id<MTLTexture> _warpBelow;
  id<MTLTexture> _warpAbove;
  CGSize _warpPaintPixels;
  // What the last capture saw, so a frame that changed nothing draws nothing.
  uint64_t _warpFingerprint;
  float _warpDrawnUniforms[LoomPaint::kWarpFloats];
  std::vector<float> _warpPaintDrawn;
  BOOL _warpPaintWas;
  BOOL _warpForce;
  BOOL _warpDrawn;
  CFTimeInterval _warpLastForce;
  CADisplayLink *_warpLink;
  CFTimeInterval _offScreenSince;
  id<MTLTexture> _warpKids;
  std::vector<std::vector<float>> _warpKidFrames;
  std::vector<Tag> _warpKidTags;
  // The constant leading ops of each section, drawn once into a texture and copied in before the moving ones.
  id<MTLTexture> _staticTex[2];
  float _staticProgram[2];
  CGSize _staticPixels[2];
  CGFloat _staticScale[2];
}

static void RCTLoomSurfacesClear(void);
static NSMapTable<NSNumber *, RCTLoomPaintHost *> *RCTLoomPaintHosts;
static NSMutableSet<RCTLoomPaintHost *> *RCTLoomPaintPending;
static CADisplayLink *RCTLoomPaintLink;
static BOOL RCTLoomPaintFlushScheduled;
static NSInteger RCTLoomPaintWarpedCount;

static UIWindow *RCTLoomPaintKeyWindow(void)
{
  for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
    if (![scene isKindOfClass:[UIWindowScene class]]) {
      continue;
    }
    for (UIWindow *window in ((UIWindowScene *)scene).windows) {
      if (window.isKeyWindow) {
        return window;
      }
    }
  }
  return nil;
}

+ (void)load
{
  RCTLoomPaintHosts = [NSMapTable strongToWeakObjectsMapTable];
  RCTLoomPaintPending = [NSMutableSet new];
  LoomPaint::setInvalidator([](Tag tag) {
    dispatch_async(dispatch_get_main_queue(), ^{
      RCTLoomPaintHost *host = [RCTLoomPaintHosts objectForKey:@(tag)];
      if (host == nil) {
        // The program arrived after the view was mounted.
        UIView *view = [RCTLoomPaintKeyWindow() viewWithTag:tag];
        const SEL sync = NSSelectorFromString(@"loomDecorationSync");
        if (view != nil && [view respondsToSelector:sync]) {
          ((void (*)(id, SEL))objc_msgSend)(view, sync);
        }
        return;
      }
      [host markDirty];
    });
  });
  LoomPaint::setClockDriver([] {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (RCTLoomPaintLink == nil) {
        RCTLoomPaintLink = [CADisplayLink displayLinkWithTarget:[RCTLoomPaintHost class] selector:@selector(tick:)];
        [RCTLoomPaintLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
      }
    });
  });
  LoomPaint::setMotionHandler([](bool on) {
    dispatch_async(dispatch_get_main_queue(), ^{
      [RCTLoomPaintHost setMotion:on];
    });
  });
  LoomPaint::setExportHandler([](std::vector<float> frame,
                                 int width,
                                 int height,
                                 double scale,
                                 std::string format,
                                 double quality,
                                 std::function<void(bool, std::string)> done) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      std::string result;
      const bool ok = [RCTLoomPaintHost exportFrame:frame width:width height:height scale:scale format:format quality:quality result:&result];
      done(ok, result);
    });
  });
  [[NSNotificationCenter defaultCenter] addObserverForName:UIApplicationDidReceiveMemoryWarningNotification
                                                    object:nil
                                                     queue:nil
                                                usingBlock:^(NSNotification *) {
                                                  [[RCTLoomPaintRenderer shared] trimCaches];
                                                  RCTLoomSurfacesClear();
                                                }];
}

/**
 * Gravity direction (g, toward the ground in the device's axes), rotation rate (rad/s) and a shake impulse, as the
 * motion channels of `LoomPaint`. Updates run off the main thread and write native values directly.
 */
+ (void)setMotion:(BOOL)on
{
  static CMMotionManager *manager;
  static NSOperationQueue *queue;
  if (!on) {
    [manager stopDeviceMotionUpdates];
    return;
  }
  if (manager == nil) {
    manager = [CMMotionManager new];
    queue = [NSOperationQueue new];
    queue.name = @"LoomMotion";
    queue.maxConcurrentOperationCount = 1;
  }
  if (!manager.deviceMotionAvailable || manager.deviceMotionActive) {
    return;
  }
  manager.deviceMotionUpdateInterval = 1.0 / 60.0;
  __block double shake = 0;
  [manager startDeviceMotionUpdatesToQueue:queue
                               withHandler:^(CMDeviceMotion *motion, NSError *error) {
                                 if (motion == nil) {
                                   return;
                                 }
                                 auto &sources = LoomSources::shared();
                                 const auto write = [&](uint32_t channel, double value) {
                                   sources.signalSet(LoomPaint::kMotionSignal + channel, value);
                                 };
                                 write(0, motion.gravity.x);
                                 write(1, motion.gravity.y);
                                 write(2, motion.gravity.z);
                                 write(3, motion.rotationRate.x);
                                 write(4, motion.rotationRate.y);
                                 write(5, motion.rotationRate.z);
                                 const CMAcceleration a = motion.userAcceleration;
                                 const double magnitude = sqrt(a.x * a.x + a.y * a.y + a.z * a.z) * 9.80665;
                                 shake = MAX(shake * 0.94, magnitude / 12.0);
                                 write(6, shake);
                               }];
}

+ (void)tick:(CADisplayLink *)link
{
  std::vector<Tag> tags;
  LoomPaint::shared().animatingTags(tags);
  if (tags.empty()) {
    [RCTLoomPaintLink invalidate];
    RCTLoomPaintLink = nil;
    return;
  }
  const CFTimeInterval now = CACurrentMediaTime();
  for (Tag tag : tags) {
    RCTLoomPaintHost *host = [RCTLoomPaintHosts objectForKey:@(tag)];
    // A view that is off screen, or that asked for fewer frames per second, is left alone this frame.
    if (host == nil) {
      continue;
    }
    if (![host isOnScreen]) {
      [host trimIfOffScreenAt:now];
    } else if (LoomPaint::shared().frameDue(tag, now)) {
      host->_offScreenSince = 0;
      [host renderNow];
    }
  }
}

// An animating view that stays off screen gives back its layers (two drawables each) and cached textures; the tick
// draws it again when it comes back, since nothing it drew is left.
- (void)trimIfOffScreenAt:(CFTimeInterval)now
{
  if (_offScreenSince == 0) {
    _offScreenSince = now;
    return;
  }
  if (now - _offScreenSince < 1.0 || (_below == nil && _above == nil && _staticTex[0] == nil && _staticTex[1] == nil)) {
    return;
  }
  [_below removeFromSuperlayer];
  [_above removeFromSuperlayer];
  _below = nil;
  _above = nil;
  _staticTex[0] = nil;
  _staticTex[1] = nil;
  _drawn.clear();
  _sync = YES;
}

// Whether any part of the view is inside its window: not hidden, and not scrolled or moved out of it.
- (BOOL)isOnScreen
{
  UIView *view = _view;
  UIWindow *window = view.window;
  if (view == nil || window == nil || view.hidden) {
    return NO;
  }
  return CGRectIntersectsRect([view convertRect:view.bounds toView:nil], window.bounds);
}

+ (void)flush
{
  RCTLoomPaintFlushScheduled = NO;
  NSSet *pending = [RCTLoomPaintPending copy];
  [RCTLoomPaintPending removeAllObjects];
  for (RCTLoomPaintHost *host in pending) {
    [host renderNow];
  }
}

+ (RCTLoomPaintHost *)syncHost:(id<RCTLoomViewDecoration>)existing
                       forView:(UIView *)view
                           tag:(NSInteger)tag
                  bleedChanged:(dispatch_block_t)bleedChanged
{
  if (!LoomPaint::shared().has((Tag)tag) && !LoomPaint::shared().hasWarp((Tag)tag)) {
    [existing detach];
    return nil;
  }
  RCTLoomPaintHost *host = (RCTLoomPaintHost *)existing;
  if (host == nil || host->_tag != (Tag)tag) {
    [host detach];
    [[RCTLoomPaintRenderer shared] prewarm];
    host = [[RCTLoomPaintHost alloc] initWithView:view tag:(Tag)tag];
    host->_bleedChanged = [bleedChanged copy];
    [RCTLoomPaintHosts setObject:host forKey:@(tag)];
  }
  [host markDirty];
  return host;
}

- (instancetype)initWithView:(UIView *)view tag:(Tag)tag
{
  if (self = [super init]) {
    _view = view;
    _tag = tag;
    _sync = YES;
    _inflight = std::make_shared<std::atomic<int>>(0);
  }
  return self;
}

- (void)dealloc
{
  [_below removeFromSuperlayer];
  [_above removeFromSuperlayer];
}

- (void)detach
{
  [RCTLoomPaintHosts removeObjectForKey:@(_tag)];
  [RCTLoomPaintPending removeObject:self];
  [_below removeFromSuperlayer];
  [_above removeFromSuperlayer];
  _below = nil;
  _above = nil;
  [self warpRemove];
  if (_touchObserver != nil) {
    [_touchObserver.view removeGestureRecognizer:_touchObserver];
    _touchObserver = nil;
  }
  _tag = 0;
  _bleedChanged = nil;
}

- (void)markDirty
{
  if (_view == nil || _tag == 0) {
    return;
  }
  [RCTLoomPaintPending addObject:self];
  if (!RCTLoomPaintFlushScheduled) {
    RCTLoomPaintFlushScheduled = YES;
    dispatch_async(dispatch_get_main_queue(), ^{
      [RCTLoomPaintHost flush];
    });
  }
}

- (BOOL)overflowsBounds
{
  return _hasBleed;
}

- (void)viewDidLayout
{
  if (_view.window != nil && !CGSizeEqualToSize(_lastSize, _view.bounds.size)) {
    _sync = YES;
    [self renderNow];
  }
}

- (CAMetalLayer *)makeLayerZ:(CGFloat)z
{
  RCTLoomPaintRenderer *renderer = [RCTLoomPaintRenderer shared];
  CAMetalLayer *layer = [CAMetalLayer layer];
  layer.device = renderer.device;
  layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
  layer.opaque = NO;
  layer.framebufferOnly = YES;
  layer.maximumDrawableCount = 2;
  layer.zPosition = z;
  layer.delegate = nil;
  layer.actions = @{@"contents": [NSNull null], @"onOrderIn": [NSNull null]};
  return layer;
}

- (void)updateTouch
{
  UIView *view = _view;
  const bool wants = LoomPaint::shared().wantsTouch(_tag);
  if (wants && _touchObserver == nil) {
    _touchObserver = [[RCTLoomPaintTouchObserver alloc] initWithTag:_tag];
    [view addGestureRecognizer:_touchObserver];
  } else if (!wants && _touchObserver != nil) {
    [view removeGestureRecognizer:_touchObserver];
    _touchObserver = nil;
  }
}

- (void)renderNow
{
  UIView *view = _view;
  RCTLoomPaintRenderer *renderer = [RCTLoomPaintRenderer shared];
  if (view == nil || _tag == 0 || renderer == nil) {
    return;
  }
  [RCTLoomPaintPending removeObject:self];
  [self updateTouch];
  if (view.window == nil) {
    return;
  }
  if (LoomPaint::shared().hasWarp(_tag)) {
    // A warped view's paint is drawn into the warp, with the children, not in layers of its own.
    const bool painted = LoomPaint::shared().frameFor(_tag, CACurrentMediaTime(), _frame, view.bounds.size.width, view.bounds.size.height);
    [_below removeFromSuperlayer];
    [_above removeFromSuperlayer];
    _below = nil;
    _above = nil;
    _drawn.clear();
    [self warpNowPainted:painted];
    return;
  }
  if (_warpLayer != nil) {
    [self warpRemove];
  }
  if (!LoomPaint::shared().frameFor(_tag, CACurrentMediaTime(), _frame, view.bounds.size.width, view.bounds.size.height)) {
    [_below removeFromSuperlayer];
    [_above removeFromSuperlayer];
    return;
  }
  RCTLoomPaintHeader head;
  if (!RCTLoomPaintReadHeader(_frame.data(), _frame.size(), &head)) {
    return;
  }
  const CGFloat scale = view.traitCollection.displayScale;
  const BOOL hasBleed = head.bleedTop > 0 || head.bleedRight > 0 || head.bleedBottom > 0 || head.bleedLeft > 0;
  if (hasBleed != _hasBleed) {
    _hasBleed = hasBleed;
    if (_bleedChanged != nil) {
      _bleedChanged();
    }
  }
  const CGSize size = view.bounds.size;
  const CGRect rect = CGRectMake(-head.bleedLeft, -head.bleedTop, size.width + head.bleedLeft + head.bleedRight, size.height + head.bleedTop + head.bleedBottom);
  CGSize pixels = CGSizeMake(MIN(ceil(rect.size.width * scale), kMaxDrawableSide), MIN(ceil(rect.size.height * scale), kMaxDrawableSide));
  const bool resized = !CGSizeEqualToSize(_lastSize, size) || !CGSizeEqualToSize(_below.bounds.size, rect.size);
  _lastSize = size;
  const bool hasBelow = head.aboveStart > (size_t)LoomPaint::kHeader;
  const bool hasAbove = head.total > head.aboveStart;
  if (pixels.width < 1 || pixels.height < 1) {
    return;
  }
  if (!_sync && !resized && _frame == _drawn) {
    return;
  }
  const bool sync = _sync || resized;
  _sync = NO;
  _drawn = _frame;
  [self renderSection:0 wanted:hasBelow layer:&_below z:kBelowZPosition rect:rect pixels:pixels scale:scale sync:sync renderer:renderer];
  [self renderSection:1 wanted:hasAbove layer:&_above z:kAboveZPosition rect:rect pixels:pixels scale:scale sync:sync renderer:renderer];
  [self warpedAncestorRedraw];
}

// This view's paint is part of an ancestor's warp when that ancestor is warped: the warp draws it again.
- (void)warpedAncestorRedraw
{
  if (RCTLoomPaintWarpedCount == 0) {
    return;
  }
  for (UIView *v = _view.superview; v != nil; v = v.superview) {
    RCTLoomPaintHost *host = [RCTLoomPaintHosts objectForKey:@(v.tag)];
    if (host != nil && host->_warpLayer != nil) {
      [host markDirty];
      return;
    }
  }
}

- (void)renderSection:(int)section
               wanted:(BOOL)wanted
                layer:(CALayer *__strong *)slot
                    z:(CGFloat)z
                 rect:(CGRect)rect
               pixels:(CGSize)pixels
                scale:(CGFloat)scale
                 sync:(BOOL)sync
             renderer:(RCTLoomPaintRenderer *)renderer
{
  UIView *view = _view;
  CALayer *existing = *slot;
  if (!wanted) {
    [existing removeFromSuperlayer];
    *slot = nil;
    return;
  }
  if (!LoomPaint::shared().animating(_tag)) {
    [self renderStaticSection:section layer:slot z:z rect:rect pixels:pixels scale:scale sync:sync renderer:renderer];
    return;
  }
  if (existing != nil && ![existing isKindOfClass:[CAMetalLayer class]]) {
    [existing removeFromSuperlayer];
    *slot = nil;
  }
  CAMetalLayer *layer = (CAMetalLayer *)*slot;
  if (layer == nil) {
    layer = [self makeLayerZ:z];
    *slot = layer;
  }
  if (layer.superlayer != view.layer) {
    [view.layer addSublayer:layer];
  }
  // Inside a UIView animation of the view's size, the layer follows it with the same timing.
  CABasicAnimation *follow = (CABasicAnimation *)[view.layer animationForKey:@"bounds.size"];
  [CATransaction begin];
  if ([follow isKindOfClass:[CABasicAnimation class]]) {
    [CATransaction setDisableActions:NO];
    [CATransaction setAnimationDuration:follow.duration];
    [CATransaction setAnimationTimingFunction:follow.timingFunction];
  } else {
    [CATransaction setDisableActions:YES];
  }
  layer.frame = rect;
  [CATransaction commit];
  layer.contentsScale = scale;
  if (!CGSizeEqualToSize(layer.drawableSize, pixels)) {
    layer.drawableSize = pixels;
  }
  // The GPU may fall behind; queued frames cost memory and block nextDrawable, so a frame is skipped and retried instead.
  if (_inflight->load(std::memory_order_relaxed) >= 4) {
    _drawn.clear();
    _sync = _sync || sync;
    if (!_retryScheduled) {
      _retryScheduled = YES;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 16 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        self->_retryScheduled = NO;
        [self markDirty];
      });
    }
    return;
  }
  layer.presentsWithTransaction = sync;
  id<CAMetalDrawable> drawable = [layer nextDrawable];
  if (drawable == nil) {
    return;
  }
  id<MTLCommandBuffer> cb = [renderer.queue commandBuffer];
  BOOL ok = NO;
  RCTLoomPaintHeader head;
  RCTLoomPaintReadHeader(_frame.data(), _frame.size(), &head);
  const size_t from = section == 0 ? (size_t)LoomPaint::kHeader : head.aboveStart;
  const size_t to = section == 0 ? head.aboveStart : head.total;
  const size_t runStart = section == 0 ? head.belowRunStart : head.aboveRunStart;
  const size_t runEnd = section == 0 ? head.belowRunEnd : head.aboveRunEnd;
  if (runEnd > runStart && (runStart > from || runEnd < to)) {
    ok = [self renderSplitSection:section frame:head scale:scale drawable:drawable commandBuffer:cb renderer:renderer];
  } else {
    _staticTex[section] = nil;
    ok = [renderer encodeFrame:_frame.data() count:_frame.size() section:section scale:(float)scale clear:YES texture:drawable.texture commandBuffer:cb];
  }
  if (!ok) {
    return;
  }
  std::shared_ptr<std::atomic<int>> inflight = _inflight;
  inflight->fetch_add(1, std::memory_order_relaxed);
  [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
    inflight->fetch_sub(1, std::memory_order_relaxed);
  }];
  if (sync) {
    [cb commit];
    [cb waitUntilScheduled];
    [drawable present];
  } else {
    [cb presentDrawable:drawable];
    [cb commit];
  }
}

// A section with constant leading ops and moving ones after: the constant ones are drawn into a texture once per
// program and size, copied into each drawable, and only the moving ones are encoded per frame.
- (BOOL)renderSplitSection:(int)section
                     frame:(const RCTLoomPaintHeader &)head
                     scale:(CGFloat)scale
                  drawable:(id<CAMetalDrawable>)drawable
             commandBuffer:(id<MTLCommandBuffer>)cb
                  renderer:(RCTLoomPaintRenderer *)renderer
{
  id<MTLTexture> target = drawable.texture;
  const CGSize pixels = CGSizeMake(target.width, target.height);
  if (_staticTex[section] == nil || _staticProgram[section] != head.programId || !CGSizeEqualToSize(_staticPixels[section], pixels) ||
      _staticScale[section] != scale) {
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:target.pixelFormat
                                                                                  width:target.width
                                                                                 height:target.height
                                                                              mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    td.storageMode = MTLStorageModePrivate;
    id<MTLTexture> tex = [renderer.device newTextureWithDescriptor:td];
    if (tex == nil ||
        ![renderer encodeFrame:_frame.data() count:_frame.size() section:section part:1 scale:(float)scale clear:YES texture:tex commandBuffer:cb]) {
      _staticTex[section] = nil;
      return NO;
    }
    _staticTex[section] = tex;
    _staticProgram[section] = head.programId;
    _staticPixels[section] = pixels;
    _staticScale[section] = scale;
  }
  CAMetalLayer *layer = (CAMetalLayer *)(section == 0 ? _below : _above);
  layer.framebufferOnly = NO;
  const size_t runStart = section == 0 ? head.belowRunStart : head.aboveRunStart;
  const size_t from = section == 0 ? (size_t)LoomPaint::kHeader : head.aboveStart;
  if (runStart == from) {
    // The run opens the section: it is copied in as the starting contents.
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    [blit copyFromTexture:_staticTex[section] toTexture:target];
    [blit endEncoding];
  } else {
    if (![renderer encodeFrame:_frame.data() count:_frame.size() section:section part:2 scale:(float)scale clear:YES texture:target commandBuffer:cb] ||
        ![renderer compositeTexture:_staticTex[section] onto:target commandBuffer:cb]) {
      return NO;
    }
  }
  const size_t to = section == 0 ? head.aboveStart : head.total;
  const size_t runEnd = section == 0 ? head.belowRunEnd : head.aboveRunEnd;
  if (runEnd >= to) {
    return YES;
  }
  return [renderer encodeFrame:_frame.data() count:_frame.size() section:section part:3 scale:(float)scale clear:NO texture:target commandBuffer:cb];
}


#pragma mark - Static paint

- (void)renderStaticSection:(int)section
                      layer:(CALayer *__strong *)slot
                          z:(CGFloat)z
                       rect:(CGRect)rect
                     pixels:(CGSize)pixels
                      scale:(CGFloat)scale
                       sync:(BOOL)sync
                   renderer:(RCTLoomPaintRenderer *)renderer
{
  UIView *view = _view;
  RCTLoomPaintHeader head;
  if (!RCTLoomPaintReadHeader(_frame.data(), _frame.size(), &head)) {
    return;
  }
  const size_t from = section == 0 ? (size_t)LoomPaint::kHeader : head.aboveStart;
  const size_t to = section == 0 ? head.aboveStart : head.total;
  CALayer *layer = *slot;
  if (layer != nil && [layer isKindOfClass:[CAMetalLayer class]]) {
    [layer removeFromSuperlayer];
    layer = nil;
  }
  if (layer == nil) {
    layer = [CALayer layer];
    layer.opaque = NO;
    layer.zPosition = z;
    layer.actions = @{@"contents": [NSNull null], @"onOrderIn": [NSNull null], @"bounds": [NSNull null], @"position": [NSNull null]};
    *slot = layer;
  }
  if (layer.superlayer != view.layer) {
    [view.layer addSublayer:layer];
  }
  CABasicAnimation *follow = (CABasicAnimation *)[view.layer animationForKey:@"bounds.size"];
  [CATransaction begin];
  if ([follow isKindOfClass:[CABasicAnimation class]]) {
    [CATransaction setDisableActions:NO];
    [CATransaction setAnimationDuration:follow.duration];
    [CATransaction setAnimationTimingFunction:follow.timingFunction];
  } else {
    [CATransaction setDisableActions:YES];
  }
  layer.frame = rect;
  [CATransaction commit];
  layer.contentsScale = scale;

  const size_t width = (size_t)pixels.width, height = (size_t)pixels.height;
  const size_t floatCount = (to - from) + 4;
  if (floatCount > kSurfaceMaxFloats || width < 1 || height < 1) {
    // Too large to key: drawn into a surface of its own.
    RCTLoomSurface *own = [self renderSurfaceFor:nil section:section width:width height:height scale:scale renderer:renderer];
    if (own != nil) {
      [own->waiting addObject:layer];
    }
    return;
  }
  std::vector<float> key;
  key.reserve(floatCount);
  for (int i = 1; i <= 4; i++) {
    key.push_back(_frame[i]);
  }
  key.insert(key.end(), _frame.begin() + from, _frame.begin() + to);
  uint64_t hash = 1469598103934665603ULL;
  for (float v : key) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    hash = (hash ^ bits) * 1099511628211ULL;
  }
  hash = (hash ^ (width * 73856093u + height * 19349663u)) * 1099511628211ULL;
  hash = (hash ^ (uint64_t)(scale * 16)) * 1099511628211ULL;
  if (RCTLoomSurfaces == nil) {
    RCTLoomSurfaces = [NSMutableDictionary new];
  }
  NSNumber *bucketKey = @(hash);
  NSMutableArray<RCTLoomSurface *> *bucket = RCTLoomSurfaces[bucketKey];
  RCTLoomSurface *found = nil;
  for (RCTLoomSurface *s in bucket) {
    if (s->width == width && s->height == height && s->scale == (float)scale && s->floats == key) {
      found = s;
      break;
    }
  }
  if (found != nil) {
    found->lastUse = ++RCTLoomSurfaceUse;
    if (found->ready) {
      layer.contents = (__bridge id)CVPixelBufferGetIOSurface(found->buffer);
    } else {
      [found->waiting addObject:layer];
    }
    return;
  }
  RCTLoomSurface *made = [self renderSurfaceFor:&key section:section width:width height:height scale:scale renderer:renderer];
  if (made == nil) {
    return;
  }
  made->floats = key;
  made->lastUse = ++RCTLoomSurfaceUse;
  if (bucket == nil) {
    bucket = [NSMutableArray new];
    RCTLoomSurfaces[bucketKey] = bucket;
  }
  [bucket addObject:made];
  RCTLoomSurfaceBytes += made->bytes;
  RCTLoomSurfacesTrim();
  if (made->ready) {
    layer.contents = (__bridge id)CVPixelBufferGetIOSurface(made->buffer);
  } else {
    [made->waiting addObject:layer];
  }
}

// Draws the current frame's section into a new IOSurface. Blocks until the GPU is done when it can (`ready` is then set);
// otherwise the layers in `waiting` get the surface when it is.
- (RCTLoomSurface *)renderSurfaceFor:(const std::vector<float> *)key
                             section:(int)section
                               width:(size_t)width
                              height:(size_t)height
                               scale:(CGFloat)scale
                            renderer:(RCTLoomPaintRenderer *)renderer
{
  NSDictionary *attributes = @{
    (id)kCVPixelBufferIOSurfacePropertiesKey: @{},
    (id)kCVPixelBufferMetalCompatibilityKey: @YES,
  };
  CVPixelBufferRef buffer = NULL;
  if (CVPixelBufferCreate(kCFAllocatorDefault, width, height, kCVPixelFormatType_32BGRA, (__bridge CFDictionaryRef)attributes, &buffer) != kCVReturnSuccess ||
      buffer == NULL) {
    return nil;
  }
  IOSurfaceRef surface = CVPixelBufferGetIOSurface(buffer);
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                width:width
                                                                               height:height
                                                                            mipmapped:NO];
  td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
  td.storageMode = MTLStorageModeShared;
  id<MTLTexture> texture = [renderer.device newTextureWithDescriptor:td iosurface:surface plane:0];
  if (RCTLoomSurfaceBatch == nil) {
    RCTLoomSurfaceBatch = [renderer.queue commandBuffer];
    RCTLoomSurfaceBatchPending = [NSMutableArray new];
  }
  id<MTLCommandBuffer> cb = RCTLoomSurfaceBatch;
  if (texture == nil || ![renderer encodeFrame:_frame.data() count:_frame.size() section:section scale:(float)scale clear:YES texture:texture commandBuffer:cb]) {
    CVPixelBufferRelease(buffer);
    return nil;
  }
  RCTLoomSurface *made = [RCTLoomSurface new];
  made->width = width;
  made->height = height;
  made->scale = (float)scale;
  made->buffer = buffer;
  made->waiting = [NSMutableArray new];
  made->bytes = CVPixelBufferGetBytesPerRow(buffer) * height;
  [RCTLoomSurfaceBatchPending addObject:made];
  if (!RCTLoomSurfaceFlushScheduled) {
    RCTLoomSurfaceFlushScheduled = YES;
    dispatch_async(dispatch_get_main_queue(), ^{
      RCTLoomSurfacesFlush();
    });
  }
  return made;
}

#pragma mark - Warp

static NSString *const kWarpShader = @R"MSL(
#include <metal_stdlib>
using namespace metal;
struct WarpU { float4 a; float4 b; float kind; float scale; float2 size; float2 bleed; float2 pad; float4 margin; };
struct WarpV { float4 pos [[position]]; float2 uv; };
vertex WarpV warpVertex(uint vid [[vertex_id]]) {
  float2 p = float2((vid << 1) & 2, vid & 2);
  WarpV o;
  o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
  o.uv = float2(p.x, 1.0 - p.y);
  return o;
}
constexpr sampler s(filter::linear, address::clamp_to_zero, coord::pixel);
// The paint behind the children, the children, and the paint in front of them, as one image at a pixel.
// `pix` is in texture pixels: the textures are drawn at `u.pad.x` pixels per point, which can be below the screen's.
float4 comp(float2 pix, texture2d<float> tex, texture2d<float> back, texture2d<float> below, texture2d<float> above, texture2d<float> kids, constant WarpU &u) {
  float4 c = tex.sample(s, pix);
  float4 k = kids.sample(s, pix);
  c = k + c * (1.0 - k.a);
  float4 g = back.sample(s, pix);
  float4 b = below.sample(s, pix + u.bleed * u.pad.x);
  float4 a = above.sample(s, pix + u.bleed * u.pad.x);
  float4 under = b + g * (1.0 - b.a);
  return a + (c + under * (1.0 - c.a)) * (1.0 - a.a);
}
// `warp.curl`: where the film at screen point `q` comes from. `t` runs from the held edge along `dir`; the film is flat up
// to the fold `F`, rolls round a cylinder of radius `r`, and the rest lies back over itself, turned over.
struct CurlHit { float2 p; float theta; bool on; bool back; };
CurlHit curlMap(float2 q, float2 dir, float2 mid, float len, float F, float r) {
  const float PI = 3.14159265;
  CurlHit h;
  h.p = q; h.theta = 0.0; h.on = false; h.back = false;
  float t = dot(q - mid, dir) + len * 0.5;
  if (t < F) {
    float tau = F + PI * r + (F - t);
    h.on = true;
    if (tau <= len) { h.back = true; h.theta = PI; h.p = q + dir * (tau - t); }
  } else if (t < F + r) {
    float th1 = asin(clamp((t - F) / r, 0.0, 1.0));
    float th2 = PI - th1;
    if (F + r * th2 <= len) { h.on = true; h.back = true; h.theta = th2; h.p = q + dir * (F + r * th2 - t); }
    else if (F + r * th1 <= len) { h.on = true; h.theta = th1; h.p = q + dir * (F + r * th1 - t); }
  }
  return h;
}
float4 curlLit(float4 col, float theta, bool back, float light) {
  float nx = -sin(theta);
  float nz = cos(theta);
  float lam = nx * -0.55 + nz * 0.835;
  float d = max(0.0, back ? -lam : lam);
  float white = (back ? 0.1 : 0.03) + light * (0.16 * d * d + 0.95 * pow(d, 42.0));
  float black = theta > 0.0 ? (1.0 - d) * 0.16 * light : 0.0;
  float a = white - black;
  float3 ov = a >= 0.0 ? float3(1.0) : float3(12.0, 18.0, 40.0) / 255.0;
  float oa = min(1.0, abs(a));
  return float4(col.rgb * (1.0 - oa) + ov * oa * col.a, col.a);
}
fragment float4 warpFragment(WarpV in [[stage_in]], texture2d<float> tex [[texture(0)]], texture2d<float> below [[texture(1)]], texture2d<float> above [[texture(2)]], texture2d<float> back [[texture(3)]], texture2d<float> kids [[texture(4)]], constant WarpU &u [[buffer(0)]]) {
  // `margin` (left, top, right, bottom) is how far the output reaches past the view's box: a curl's folded-back part.
  float2 q = in.uv * (u.size + u.margin.xy + u.margin.zw) - u.margin.xy;
  float2 fc = q * u.scale;
  float2 src = q;
  float4 a = u.a;
  float4 b = u.b;
  int k = int(u.kind + 0.5);
  if (k == 1) {
    float2 d = q - a.xy;
    float r = length(d);
    float fall = b.y > 0.0 ? clamp(1.0 - r / b.y, 0.0, 1.0) : 1.0;
    float2 dir = r > 0.001 ? d / r : float2(0.0);
    src = q + dir * sin(r * 6.2831853 / max(a.w, 1.0) - b.x) * a.z * fall;
  } else if (k == 2) {
    float ang = a.w * 0.017453292;
    float2 dir = float2(cos(ang), sin(ang));
    float2 perp = float2(-dir.y, dir.x);
    src = q + perp * sin(dot(q, dir) * 6.2831853 / max(a.y, 1.0) - a.z) * a.x;
  } else if (k == 3) {
    float2 d = q - a.xy;
    float r = length(d);
    if (r < a.z) {
      float t = r / a.z;
      src = a.xy + d * (1.0 - a.w * (1.0 - t) * (1.0 - t));
    }
  } else if (k == 4) {
    float2 d = q - a.xy;
    float r = length(d);
    if (r < a.z) {
      float f = 1.0 - r / a.z;
      float t = a.w * 0.017453292 * f * f;
      float c = cos(t);
      float sn = sin(t);
      src = a.xy + float2(c * d.x - sn * d.y, sn * d.x + c * d.y);
    }
  } else if (k == 5) {
    float2 o = a.xy * u.pad.x;
    float2 tp = fc * (u.pad.x / u.scale);
    float4 r = comp(tp + o, tex, back, below, above, kids, u);
    float4 g = comp(tp, tex, back, below, above, kids, u);
    float4 bl = comp(tp - o, tex, back, below, above, kids, u);
    return float4(r.r, g.g, bl.b, max(r.a, max(g.a, bl.a)));
  } else if (k == 6) {
    float sz = max(a.x, 1.0);
    src = (floor(q / sz) + 0.5) * sz;
  } else if (k == 7) {
    float ang = a.z * 0.017453292;
    float2 dir = float2(cos(ang), sin(ang));
    float2 mid = u.size * 0.5;
    float len = abs(u.size.x * dir.x) + abs(u.size.y * dir.y);
    float F = clamp(a.x, 0.0, len);
    float r = max(a.y, 1.0);
    CurlHit h = curlMap(q, dir, mid, len, F, r);
    float4 col = float4(0.0);
    if (h.on) {
      col = curlLit(comp(h.p * u.pad.x, tex, back, below, above, kids, u), h.theta, h.back, a.w);
      float tq = dot(q - mid, dir) + len * 0.5;
      if (h.back && tq < F) {
        float4 flat = curlLit(comp(q * u.pad.x, tex, back, below, above, kids, u), 0.0, false, a.w);
        col = col + flat * (1.0 - col.a);
      } else if (h.back && tq < F + r) {
        // Over the roll the upper arc lies on the lower one, which shows through where the upper is clear.
        float th1 = asin(clamp((tq - F) / r, 0.0, 1.0));
        if (F + r * th1 <= len) {
          float4 lower = curlLit(comp((q + dir * (F + r * th1 - tq)) * u.pad.x, tex, back, below, above, kids, u), th1, false, a.w);
          col = col + lower * (1.0 - col.a);
        }
      }
    }
    bool raised = h.on && h.theta > 0.0;
    float t = dot(q - mid, dir) + len * 0.5;
    float flap = max(0.0, len - F - 3.14159265 * r);
    if (b.x > 0.0 && !raised && t < F + r + 16.0 && t > F - flap - 16.0) {
      float shade = 0.0;
      for (int i = 0; i < 9; i++) {
        float spread = float(i + 1) * 1.3;
        CurlHit sh = curlMap(q - float2(0.7, 1.4) * spread, dir, mid, len, F, r);
        if (sh.on && sh.theta > 0.001) {
          shade += comp(sh.p * u.pad.x, tex, back, below, above, kids, u).a * (12.0 / 255.0) * (1.0 - float(i) / 9.0);
        }
      }
      shade = min(shade * b.x, 1.0);
      float4 dark = float4(float3(16.0, 26.0, 70.0) / 255.0 * shade, shade);
      col = col + dark * (1.0 - col.a);
    }
    return col;
  }
  return comp(src * u.pad.x, tex, back, below, above, kids, u);
}
)MSL";

struct RCTLoomWarpU {
  simd_float4 a, b;
  float kind, scale;
  simd_float2 size;
  simd_float2 bleed;
  simd_float2 pad;
  simd_float4 margin;
};

static id<MTLRenderPipelineState> RCTLoomWarpPipeline(id<MTLDevice> device)
{
  static id<MTLRenderPipelineState> pipeline;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    NSError *error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:kWarpShader options:nil error:&error];
    if (library == nil) {
      return;
    }
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [library newFunctionWithName:@"warpVertex"];
    d.fragmentFunction = [library newFunctionWithName:@"warpFragment"];
    d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    pipeline = [device newRenderPipelineStateWithDescriptor:d error:&error];
  });
  return pipeline;
}

static inline void RCTLoomWarpMix(uint64_t &h, uint64_t v)
{
  h = (h ^ v) * 1099511628211ULL;
}

static inline void RCTLoomWarpMixFloat(uint64_t &h, CGFloat v)
{
  const float f = (float)v;
  uint32_t bits;
  std::memcpy(&bits, &f, sizeof(bits));
  RCTLoomWarpMix(h, bits);
}

// What decides how the layer tree looks, cheaply: geometry, opacity, contents and children. The paint layers (Metal) are
// not drawn into the warp. `needsContent` is set when a layer waits to be drawn or laid out, which changes its pixels
// without changing anything here. `animating` is set when a layer runs an animation, whose frames never reach the model.
// Set while hashing when the tree holds a scroll view, whose scrolling moves its layer's bounds with no mount.
static BOOL RCTLoomWarpSawScroll;

static void RCTLoomWarpHash(CALayer *layer, uint64_t &h, BOOL &animating, BOOL &needsContent, BOOL root)
{
  if ([layer isKindOfClass:[CAMetalLayer class]]) {
    return;
  }
  CALayer *source = layer;
  if (layer.animationKeys.count > 0) {
    animating = YES;
    source = layer.presentationLayer ?: layer;
  }
  if (layer.needsDisplay || layer.needsLayout) {
    needsContent = YES;
  }
  if ([layer.delegate isKindOfClass:[UIScrollView class]]) {
    RCTLoomWarpSawScroll = YES;
  }
  RCTLoomWarpMix(h, (uint64_t)(uintptr_t)(__bridge void *)layer);
  const CGRect b = source.bounds;
  RCTLoomWarpMixFloat(h, b.origin.x);
  RCTLoomWarpMixFloat(h, b.origin.y);
  RCTLoomWarpMixFloat(h, b.size.width);
  RCTLoomWarpMixFloat(h, b.size.height);
  RCTLoomWarpMixFloat(h, source.position.x);
  RCTLoomWarpMixFloat(h, source.position.y);
  RCTLoomWarpMixFloat(h, source.zPosition);
  if (!root) {
    RCTLoomWarpMixFloat(h, source.opacity);
  }
  RCTLoomWarpMix(h, source.hidden ? 1 : 0);
  RCTLoomWarpMixFloat(h, source.cornerRadius);
  RCTLoomWarpMixFloat(h, source.borderWidth);
  const CATransform3D t = source.transform;
  RCTLoomWarpMixFloat(h, t.m11);
  RCTLoomWarpMixFloat(h, t.m12);
  RCTLoomWarpMixFloat(h, t.m21);
  RCTLoomWarpMixFloat(h, t.m22);
  RCTLoomWarpMixFloat(h, t.m41);
  RCTLoomWarpMixFloat(h, t.m42);
  RCTLoomWarpMix(h, (uint64_t)(uintptr_t)(__bridge void *)layer.contents);
  if (layer.backgroundColor != NULL) {
    RCTLoomWarpMix(h, (uint64_t)CFHash(layer.backgroundColor));
  }
  RCTLoomWarpMixFloat(h, source.anchorPoint.x);
  RCTLoomWarpMixFloat(h, source.anchorPoint.y);
  RCTLoomWarpMix(h, source.masksToBounds ? 1 : 0);
  RCTLoomWarpMix(h, (uint64_t)(uintptr_t)(__bridge void *)layer.mask);
  const CGRect cr = source.contentsRect;
  RCTLoomWarpMixFloat(h, cr.origin.x);
  RCTLoomWarpMixFloat(h, cr.origin.y);
  RCTLoomWarpMixFloat(h, cr.size.width);
  RCTLoomWarpMixFloat(h, cr.size.height);
  if (layer.borderColor != NULL) {
    RCTLoomWarpMix(h, (uint64_t)CFHash(layer.borderColor));
  }
  if (source.shadowOpacity > 0) {
    RCTLoomWarpMixFloat(h, source.shadowOpacity);
    RCTLoomWarpMixFloat(h, source.shadowRadius);
    RCTLoomWarpMixFloat(h, source.shadowOffset.width);
    RCTLoomWarpMixFloat(h, source.shadowOffset.height);
    if (layer.shadowColor != NULL) {
      RCTLoomWarpMix(h, (uint64_t)CFHash(layer.shadowColor));
    }
  }
  if ([layer isKindOfClass:[CAShapeLayer class]]) {
    CAShapeLayer *shape = (CAShapeLayer *)layer;
    RCTLoomWarpMix(h, (uint64_t)(uintptr_t)shape.path);
    RCTLoomWarpMixFloat(h, shape.lineWidth);
    RCTLoomWarpMixFloat(h, shape.strokeStart);
    RCTLoomWarpMixFloat(h, shape.strokeEnd);
    if (shape.fillColor != NULL) {
      RCTLoomWarpMix(h, (uint64_t)CFHash(shape.fillColor));
    }
    if (shape.strokeColor != NULL) {
      RCTLoomWarpMix(h, (uint64_t)CFHash(shape.strokeColor));
    }
  } else if ([layer isKindOfClass:[CATextLayer class]]) {
    id string = ((CATextLayer *)layer).string;
    RCTLoomWarpMix(h, (uint64_t)[string hash]);
  }
  for (CALayer *sub in layer.sublayers) {
    RCTLoomWarpHash(sub, h, animating, needsContent, NO);
  }
}

- (uint64_t)warpFingerprintAnimating:(BOOL *)animating needsContent:(BOOL *)needsContent
{
  uint64_t h = 1469598103934665603ULL;
  RCTLoomWarpSawScroll = NO;
  RCTLoomWarpHash(_view.layer, h, *animating, *needsContent, YES);
  return h;
}

static NSHashTable<RCTLoomPaintHost *> *RCTLoomWarpHosts;
static uint64_t RCTLoomLayerEpoch;
// A warped view whose layers nothing reported changing is still checked this often: an image that finished loading
// sets its contents without a mount.
static const CFTimeInterval kWarpIdleCheck = 0.1;

void RCTLoomPaintLayersChanged(void)
{
  RCTLoomLayerEpoch++;
}
static CFRunLoopObserverRef RCTLoomWarpObserver;

// Before each trip of the main run loop to sleep, and before Core Animation lays out and draws (so a layer that waits for
// either is seen), each warped view checks whether its content changed. An idle screen runs nothing.
- (void)warpObserve
{
  if (RCTLoomWarpHosts == nil) {
    RCTLoomWarpHosts = [NSHashTable weakObjectsHashTable];
  }
  [RCTLoomWarpHosts addObject:self];
  if (RCTLoomWarpObserver == NULL) {
    RCTLoomWarpObserver = CFRunLoopObserverCreateWithHandler(NULL, kCFRunLoopBeforeWaiting, YES, 1000000, ^(CFRunLoopObserverRef, CFRunLoopActivity) {
      for (RCTLoomPaintHost *host in [RCTLoomWarpHosts allObjects]) {
        [host warpPoll];
      }
    });
    CFRunLoopAddObserver(CFRunLoopGetMain(), RCTLoomWarpObserver, kCFRunLoopCommonModes);
  }
}

- (void)warpUnobserve
{
  [RCTLoomWarpHosts removeObject:self];
  if (RCTLoomWarpHosts.count == 0 && RCTLoomWarpObserver != NULL) {
    CFRunLoopRemoveObserver(CFRunLoopGetMain(), RCTLoomWarpObserver, kCFRunLoopCommonModes);
    CFRelease(RCTLoomWarpObserver);
    RCTLoomWarpObserver = NULL;
  }
}

// Opacity is written to the view's layer (a prop, or a native value): it moves to the warp layer, and the view goes
// back to hidden before the next commit.
- (void)warpAdoptOpacity
{
  CALayer *layer = _view.layer;
  if (!_warpHidden || _warpLayer == nil || layer.opacity == kWarpHiddenOpacity) {
    return;
  }
  _warpOpacity = layer.opacity;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  layer.opacity = kWarpHiddenOpacity;
  _warpLayer.opacity = _warpOpacity;
  [CATransaction commit];
}

- (void)warpPoll
{
  if (_view == nil || _tag == 0 || !_warpDrawn) {
    return;
  }
  [self warpAdoptOpacity];
  const CFTimeInterval now = CACurrentMediaTime();
  if (!_warpWatch && _warpEpoch == RCTLoomLayerEpoch && now - _warpCheckedAt < kWarpIdleCheck) {
    return;
  }
  _warpEpoch = RCTLoomLayerEpoch;
  _warpCheckedAt = now;
  BOOL animating = NO;
  BOOL needsContent = NO;
  const uint64_t fingerprint = [self warpFingerprintAnimating:&animating needsContent:&needsContent];
  _warpWatch = animating || needsContent || RCTLoomWarpSawScroll;
  // A layer that keeps waiting to be drawn would redraw on every trip; at most once a frame.
  if ((needsContent && now - _warpLastForce > 0.015) || fingerprint != _warpFingerprint) {
    _warpLastForce = now;
    // Drawn after this trip's Core Animation commit has laid out and drawn the layers.
    _warpForce = YES;
    dispatch_async(dispatch_get_main_queue(), ^{
      [self markDirty];
    });
  }
}

- (void)warpTick:(CADisplayLink *)link
{
  [self markDirty];
}

// A transparent 1x1 texture, bound where there is no paint to draw.
- (id<MTLTexture>)warpDummyTexture:(RCTLoomPaintRenderer *)renderer
{
  static id<MTLTexture> dummy;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1 height:1 mipmapped:NO];
    d.storageMode = MTLStorageModeShared;
    dummy = [renderer.device newTextureWithDescriptor:d];
    const uint32_t clear = 0;
    [dummy replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&clear bytesPerRow:4];
  });
  return dummy;
}

- (void)warpRemove
{
  [self warpUnobserve];
  [_warpLink invalidate];
  _warpLink = nil;
  _warpDrawn = NO;
  _warpFingerprint = 0;
  _warpPaintDrawn.clear();
  _warpPaintWas = NO;
  if (_warpLayer != nil) {
    RCTLoomPaintWarpedCount--;
  }
  [_warpLayer removeFromSuperlayer];
  _warpLayer = nil;
  _warpSource = nil;
  _warpKids = nil;
  _warpKidFrames.clear();
  _warpKidTags.clear();
  _warpPixels = CGSizeZero;
  _warpBytes = nil;
  _warpBackBytes = nil;
  _warpBack = nil;
  _warpBelow = nil;
  _warpAbove = nil;
  _warpPaintPixels = CGSizeZero;
  UIView *view = _view;
  if (_warpHidden) {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    view.layer.opacity = _warpOpacity;
    [CATransaction commit];
    _warpHidden = NO;
  }
}

- (BOOL)warpCapture:(NSMutableData *)bytes into:(id<MTLTexture>)texture pixels:(CGSize)pixels size:(CGSize)size part:(int)part
{
  CALayer *root = _view.layer;
  NSMutableArray<CALayer *> *hidden = nil;
  CGColorRef background = NULL;
  if (part != 0) {
    hidden = [NSMutableArray array];
    for (CALayer *sub in root.sublayers) {
      const BOOL isBack = sub.zPosition < kBelowZPosition;
      if (!sub.hidden && ((part == 1 && !isBack) || (part == 2 && isBack))) {
        sub.hidden = YES;
        [hidden addObject:sub];
      }
    }
    if (part == 2) {
      background = CGColorRetain(root.backgroundColor);
      root.backgroundColor = nil;
    }
  }
  std::memset(bytes.mutableBytes, 0, bytes.length);
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  CGContextRef context = CGBitmapContextCreate(
      bytes.mutableBytes,
      (size_t)pixels.width,
      (size_t)pixels.height,
      8,
      (size_t)pixels.width * 4,
      space,
      kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
  CGColorSpaceRelease(space);
  if (context != NULL) {
    CGContextTranslateCTM(context, 0, pixels.height);
    CGContextScaleCTM(context, pixels.width / size.width, -pixels.height / size.height);
    [root renderInContext:context];
    CGContextRelease(context);
    [texture replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)pixels.width, (NSUInteger)pixels.height)
               mipmapLevel:0
                 withBytes:bytes.bytes
               bytesPerRow:(NSUInteger)pixels.width * 4];
  }
  for (CALayer *sub in hidden) {
    sub.hidden = NO;
  }
  if (part == 2) {
    root.backgroundColor = background;
    CGColorRelease(background);
  }
  return context != NULL;
}

// The paint of views inside the warped one is not part of the captured layers (it is Metal); it is drawn here into one
// texture, each at its place in the warped view, and the shader lays it over the children. Returns a clear texture when
// there is none.
- (id<MTLTexture>)warpEncodeKids:(id<MTLCommandBuffer>)cb
                        renderer:(RCTLoomPaintRenderer *)renderer
                            size:(CGSize)size
                        texScale:(CGFloat)texScale
                          redraw:(BOOL)redraw
{
  UIView *view = _view;
  std::vector<Tag> tags;
  std::vector<CGPoint> origins;
  for (RCTLoomPaintHost *host in RCTLoomPaintHosts.objectEnumerator.allObjects) {
    UIView *kid = host->_view;
    if (host == self || kid == nil || !LoomPaint::shared().has(host->_tag) || LoomPaint::shared().hasWarp(host->_tag) || !LoomPaint::shared().animating(host->_tag) ||
        ![kid isDescendantOfView:view]) {
      continue;
    }
    tags.push_back(host->_tag);
    origins.push_back([kid convertPoint:CGPointZero toView:view]);
  }
  if (tags.empty()) {
    _warpKids = nil;
    _warpKidFrames.clear();
    _warpKidTags.clear();
    return [self warpDummyTexture:renderer];
  }
  const NSUInteger w = MAX(1, (NSUInteger)MIN(ceil(size.width * texScale), kMaxDrawableSide));
  const NSUInteger h = MAX(1, (NSUInteger)MIN(ceil(size.height * texScale), kMaxDrawableSide));
  if (_warpKids == nil || _warpKids.width != w || _warpKids.height != h) {
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    td.storageMode = MTLStorageModePrivate;
    _warpKids = [renderer.device newTextureWithDescriptor:td];
    redraw = YES;
  }
  std::vector<std::vector<float>> frames(tags.size());
  const CFTimeInterval now = CACurrentMediaTime();
  for (size_t i = 0; i < tags.size(); i++) {
    UIView *kid = ((RCTLoomPaintHost *)[RCTLoomPaintHosts objectForKey:@(tags[i])])->_view;
    LoomPaint::shared().frameFor(tags[i], now, frames[i], kid.bounds.size.width, kid.bounds.size.height);
  }
  if (!redraw && frames == _warpKidFrames && tags == _warpKidTags) {
    return _warpKids;
  }
  BOOL first = YES;
  for (size_t i = 0; i < tags.size(); i++) {
    for (int section = 0; section < 2; section++) {
      RCTLoomPaintHeader head;
      if (!RCTLoomPaintReadHeader(frames[i].data(), frames[i].size(), &head)) {
        continue;
      }
      const BOOL has = section == 0 ? head.aboveStart > (size_t)LoomPaint::kHeader : head.total > head.aboveStart;
      if (!has) {
        continue;
      }
      if ([renderer encodeFrame:frames[i].data() count:frames[i].size() section:section part:0 origin:origins[i] scale:(float)texScale clear:first texture:_warpKids commandBuffer:cb]) {
        first = NO;
      }
    }
  }
  if (first) {
    // Nothing drawn: the texture still holds the last frame.
    id<MTLRenderCommandEncoder> clear = [cb renderCommandEncoderWithDescriptor:[self warpClearPass:_warpKids]];
    [clear endEncoding];
  }
  _warpKidFrames = std::move(frames);
  _warpKidTags = tags;
  return _warpKids;
}

- (MTLRenderPassDescriptor *)warpClearPass:(id<MTLTexture>)texture
{
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = texture;
  pass.colorAttachments[0].loadAction = MTLLoadActionClear;
  pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  return pass;
}

- (void)warpNowPainted:(BOOL)painted
{
  UIView *view = _view;
  RCTLoomPaintRenderer *renderer = [RCTLoomPaintRenderer shared];
  const CGSize size = view.bounds.size;
  const CGFloat scale = view.traitCollection.displayScale;
  // The capture is drawn at up to 2 pixels per point: a warp does not show more, and the cost follows the area.
  const CGFloat texScale = MIN(scale, kWarpMaxTextureScale);
  CALayer *host = view.layer.superlayer;
  if (renderer == nil || host == nil || size.width < 1 || size.height < 1) {
    return;
  }
  float u[LoomPaint::kWarpFloats];
  if (!LoomPaint::shared().warpFor(_tag, CACurrentMediaTime(), size.width, size.height, u)) {
    [self warpRemove];
    return;
  }
  id<MTLRenderPipelineState> pipeline = RCTLoomWarpPipeline(renderer.device);
  if (pipeline == nil) {
    return;
  }
  [self warpObserve];
  BOOL animating = NO;
  BOOL needsContent = NO;
  const uint64_t fingerprint = [self warpFingerprintAnimating:&animating needsContent:&needsContent];
  if (animating && _warpLink == nil) {
    _warpLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(warpTick:)];
    [_warpLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
  } else if (!animating && _warpLink != nil) {
    [_warpLink invalidate];
    _warpLink = nil;
  }
  const CGSize pixels = CGSizeMake(MIN(ceil(size.width * texScale), kMaxDrawableSide), MIN(ceil(size.height * texScale), kMaxDrawableSide));
  // A curl's folded-back part lies past the held edge: the output grows that way by the length it can reach.
  simd_float4 margin = simd_make_float4(0, 0, 0, 0);
  if ((int)(u[0] + 0.5f) == 7) {
    const float ang = u[3] * (float)M_PI / 180.0f;
    const float dx = cosf(ang);
    const float dy = sinf(ang);
    const float length = fabsf((float)size.width * dx) + fabsf((float)size.height * dy);
    const float reach = MIN(MAX(0.0f, length - (float)M_PI * MAX(u[2], 1.0f)), 600.0f);
    margin = simd_make_float4(MAX(0.0f, dx) * reach, MAX(0.0f, dy) * reach, MAX(0.0f, -dx) * reach, MAX(0.0f, -dy) * reach);
  }
  const CGSize outSize = CGSizeMake(size.width + margin.x + margin.z, size.height + margin.y + margin.w);
  const CGSize screenPixels = CGSizeMake(MIN(ceil(outSize.width * scale), kMaxDrawableSide), MIN(ceil(outSize.height * scale), kMaxDrawableSide));
  const BOOL resized = _warpLayer == nil || !CGSizeEqualToSize(_warpPixels, pixels) || !simd_equal(_warpMargin, margin);
  const BOOL paintChanged = painted ? (_frame != _warpPaintDrawn || _warpBelow == nil) : _warpPaintWas;
  const BOOL recapture = resized || _warpForce || fingerprint != _warpFingerprint || painted != _warpPaintWas;
  const BOOL uniformsChanged = std::memcmp(u, _warpDrawnUniforms, sizeof(u)) != 0;
  if (!recapture && !paintChanged && !uniformsChanged && _warpDrawn) {
    return;
  }
  _warpForce = NO;
  if (resized) {
    _warpPixels = pixels;
    _warpMargin = margin;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                  width:(NSUInteger)pixels.width
                                                                                 height:(NSUInteger)pixels.height
                                                                              mipmapped:NO];
    td.usage = MTLTextureUsageShaderRead;
    td.storageMode = MTLStorageModeShared;
    _warpSource = [renderer.device newTextureWithDescriptor:td];
    _warpBytes = [NSMutableData dataWithLength:(NSUInteger)(pixels.width * pixels.height * 4)];
    if (_warpLayer == nil) {
      _warpLayer = [self makeLayerZ:0];
      RCTLoomPaintWarpedCount++;
    }
    _warpLayer.drawableSize = screenPixels;
    _warpLayer.contentsScale = scale;
  }
  if (recapture) {
    // The view's layer tree, drawn without the overlay (a sibling). Its opacity is restored only while it is drawn and set
    // back before the transaction commits, so the screen never shows it. With paint, the background and border (below
    // the paint) and the children (above it) are drawn apart, so the paint can go between them.
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    // The root's opacity belongs to the warp layer, so the capture is drawn at full opacity.
    if (!_warpHidden || view.layer.opacity != kWarpHiddenOpacity) {
      _warpOpacity = view.layer.opacity;
    }
    view.layer.opacity = 1;
    if (![self warpCapture:_warpBytes into:_warpSource pixels:pixels size:size part:painted ? 2 : 0]) {
      view.layer.opacity = _warpHidden ? kWarpHiddenOpacity : _warpOpacity;
      [CATransaction commit];
      return;
    }
    if (painted) {
      if (_warpBack == nil || _warpBack.width != _warpSource.width || _warpBack.height != _warpSource.height) {
        MTLTextureDescriptor *bd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                      width:_warpSource.width
                                                                                     height:_warpSource.height
                                                                                  mipmapped:NO];
        bd.storageMode = MTLStorageModeShared;
        _warpBack = [renderer.device newTextureWithDescriptor:bd];
        _warpBackBytes = [NSMutableData dataWithLength:_warpBytes.length];
      }
      [self warpCapture:_warpBackBytes into:_warpBack pixels:pixels size:size part:1];
    }
    _warpHidden = YES;
    view.layer.opacity = kWarpHiddenOpacity;
    _warpLayer.opacity = _warpOpacity;
    if (_warpLayer.superlayer != host) {
      [host addSublayer:_warpLayer];
    }
    const CGRect box = view.layer.bounds;
    _warpLayer.bounds = CGRectMake(box.origin.x, box.origin.y, outSize.width, outSize.height);
    _warpLayer.position = view.layer.position;
    _warpLayer.anchorPoint = CGPointMake(
        (view.layer.anchorPoint.x * box.size.width + margin.x) / outSize.width,
        (view.layer.anchorPoint.y * box.size.height + margin.y) / outSize.height);
    _warpLayer.transform = view.layer.transform;
    _warpLayer.zPosition = view.layer.zPosition + 0.5;
    [CATransaction commit];
    // The fingerprint is taken again: drawing restored and set back the root's opacity, which it leaves out.
    _warpFingerprint = fingerprint;
  }
  std::memcpy(_warpDrawnUniforms, u, sizeof(u));
  _warpDrawn = YES;
  id<CAMetalDrawable> drawable = [_warpLayer nextDrawable];
  if (drawable == nil) {
    return;
  }
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = drawable.texture;
  pass.colorAttachments[0].loadAction = MTLLoadActionClear;
  pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  id<MTLCommandBuffer> cb = [renderer.queue commandBuffer];
  id<MTLTexture> below = [self warpDummyTexture:renderer];
  id<MTLTexture> above = below;
  simd_float2 bleed = simd_make_float2(0, 0);
  RCTLoomPaintHeader head;
  if (painted && RCTLoomPaintReadHeader(_frame.data(), _frame.size(), &head)) {
    bleed = simd_make_float2((float)head.bleedLeft, (float)head.bleedTop);
    const CGSize paintPixels = CGSizeMake(
        MIN(ceil((size.width + head.bleedLeft + head.bleedRight) * texScale), kMaxDrawableSide),
        MIN(ceil((size.height + head.bleedTop + head.bleedBottom) * texScale), kMaxDrawableSide));
    if (_warpBelow == nil || !CGSizeEqualToSize(_warpPaintPixels, paintPixels)) {
      _warpPaintPixels = paintPixels;
      MTLTextureDescriptor *pd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                    width:(NSUInteger)paintPixels.width
                                                                                   height:(NSUInteger)paintPixels.height
                                                                                mipmapped:NO];
      pd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
      pd.storageMode = MTLStorageModePrivate;
      _warpBelow = [renderer.device newTextureWithDescriptor:pd];
      _warpAbove = [renderer.device newTextureWithDescriptor:pd];
    }
    const BOOL redrawPaint = paintChanged || recapture || resized;
    if (head.aboveStart > (size_t)LoomPaint::kHeader) {
      if (!redrawPaint || [renderer encodeFrame:_frame.data() count:_frame.size() section:0 scale:(float)texScale clear:YES texture:_warpBelow commandBuffer:cb]) {
        below = _warpBelow;
      }
    }
    if (head.total > head.aboveStart) {
      if (!redrawPaint || [renderer encodeFrame:_frame.data() count:_frame.size() section:1 scale:(float)texScale clear:YES texture:_warpAbove commandBuffer:cb]) {
        above = _warpAbove;
      }
    }
    _warpPaintDrawn = _frame;
  } else {
    _warpPaintDrawn.clear();
  }
  _warpPaintWas = painted;
  id<MTLTexture> kidsTex = [self warpEncodeKids:cb renderer:renderer size:size texScale:texScale redraw:recapture || resized];
  id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
  RCTLoomWarpU uniforms;
  uniforms.kind = u[0];
  uniforms.a = simd_make_float4(u[1], u[2], u[3], u[4]);
  uniforms.b = simd_make_float4(u[5], u[6], u[7], u[8]);
  uniforms.scale = (float)scale;
  uniforms.size = simd_make_float2((float)size.width, (float)size.height);
  uniforms.bleed = bleed;
  uniforms.pad = simd_make_float2((float)texScale, 0);
  uniforms.margin = margin;
  [enc setRenderPipelineState:pipeline];
  [enc setFragmentTexture:_warpSource atIndex:0];
  [enc setFragmentTexture:below atIndex:1];
  [enc setFragmentTexture:above atIndex:2];
  [enc setFragmentTexture:(painted && _warpBack != nil ? _warpBack : below) atIndex:3];
  [enc setFragmentTexture:kidsTex atIndex:4];
  [enc setFragmentBytes:&uniforms length:sizeof(uniforms) atIndex:0];
  [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
  [enc endEncoding];
  [cb presentDrawable:drawable];
  [cb commit];
}

#pragma mark - Export

+ (BOOL)exportFrame:(const std::vector<float> &)frame
              width:(int)width
             height:(int)height
              scale:(double)scale
             format:(const std::string &)format
            quality:(double)quality
             result:(std::string *)result
{
  RCTLoomPaintRenderer *renderer = [RCTLoomPaintRenderer shared];
  RCTLoomPaintHeader head;
  if (renderer == nil || !RCTLoomPaintReadHeader(frame.data(), frame.size(), &head)) {
    *result = "paint: invalid frame";
    return NO;
  }
  const double w = ceil((width + head.bleedLeft + head.bleedRight) * scale);
  const double h = ceil((height + head.bleedTop + head.bleedBottom) * scale);
  if (!(w >= 1) || !(h >= 1) || w > 16384 || h > 16384) {
    *result = "paint: image size out of range";
    return NO;
  }
  const NSUInteger tw = (NSUInteger)w, th = (NSUInteger)h;
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:tw height:th mipmapped:NO];
  td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
  td.storageMode = MTLStorageModeShared;
  id<MTLTexture> texture = [renderer.device newTextureWithDescriptor:td];
  if (texture == nil) {
    *result = "paint: could not allocate the image";
    return NO;
  }
  id<MTLCommandBuffer> cb = [renderer.queue commandBuffer];
  BOOL ok = [renderer encodeFrame:frame.data() count:frame.size() section:0 scale:(float)scale clear:YES texture:texture commandBuffer:cb];
  if (ok && head.total > head.aboveStart) {
    ok = [renderer encodeFrame:frame.data() count:frame.size() section:1 scale:(float)scale clear:NO texture:texture commandBuffer:cb];
  }
  if (!ok) {
    *result = "paint: invalid frame";
    return NO;
  }
  [cb commit];
  [cb waitUntilCompleted];
  NSMutableData *pixels = [NSMutableData dataWithLength:tw * th * 4];
  [texture getBytes:pixels.mutableBytes bytesPerRow:tw * 4 fromRegion:MTLRegionMake2D(0, 0, tw, th) mipmapLevel:0];

  const bool jpeg = format == "jpeg";
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  CGContextRef ctx = CGBitmapContextCreate(pixels.mutableBytes, tw, th, 8, tw * 4, space, (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
  if (jpeg) {
    // JPEG has no alpha: the image is flattened over white.
    CGContextSetBlendMode(ctx, kCGBlendModeDestinationOver);
    CGContextSetFillColorWithColor(ctx, UIColor.whiteColor.CGColor);
    CGContextFillRect(ctx, CGRectMake(0, 0, tw, th));
  }
  CGImageRef image = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  CGColorSpaceRelease(space);

  NSURL *dir = [[[NSFileManager defaultManager] URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject URLByAppendingPathComponent:@"loom-paint"];
  [[NSFileManager defaultManager] createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:nil error:nil];
  NSURL *url = [dir URLByAppendingPathComponent:[NSString stringWithFormat:@"%@.%@", NSUUID.UUID.UUIDString, jpeg ? @"jpg" : @"png"]];
  CGImageDestinationRef dest = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, jpeg ? CFSTR("public.jpeg") : CFSTR("public.png"), 1, NULL);
  BOOL written = NO;
  if (dest != NULL && image != NULL) {
    NSDictionary *options = jpeg ? @{(__bridge NSString *)kCGImageDestinationLossyCompressionQuality : @(MIN(1.0, MAX(0.0, quality)))} : nil;
    CGImageDestinationAddImage(dest, image, (__bridge CFDictionaryRef)options);
    written = CGImageDestinationFinalize(dest);
  }
  if (dest != NULL) {
    CFRelease(dest);
  }
  if (image != NULL) {
    CGImageRelease(image);
  }
  if (!written) {
    *result = "paint: could not write the image";
    return NO;
  }
  *result = url.absoluteString.UTF8String;
  return YES;
}

@end

static BOOL RCTLoomPaintActive(void)
{
  return LoomPaint::used();
}

void RCTLoomPaintRegister(void)
{
  RCTLoomSetViewDecorator(
      ^id<RCTLoomViewDecoration>(
          id<RCTLoomViewDecoration> existing, UIView *view, NSInteger tag, dispatch_block_t overflowChanged) {
        return [RCTLoomPaintHost syncHost:existing forView:view tag:tag bleedChanged:overflowChanged];
      },
      RCTLoomPaintActive,
      RCTLoomPaintLayersChanged);
}

#else

@implementation RCTLoomPaintHost
+ (RCTLoomPaintHost *)syncHost:(id<RCTLoomViewDecoration>)existing
                       forView:(UIView *)view
                           tag:(NSInteger)tag
                  bleedChanged:(dispatch_block_t)bleedChanged
{
  return nil;
}
- (BOOL)overflowsBounds
{
  return NO;
}
- (void)viewDidLayout
{
}
- (void)detach
{
}
@end

void RCTLoomPaintLayersChanged(void) {}
void RCTLoomPaintRegister(void) {}

#endif
