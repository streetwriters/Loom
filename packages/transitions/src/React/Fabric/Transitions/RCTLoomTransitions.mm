/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// `<ViewTransition>` on iOS: snapshots of the old views are taken right before the commit's batch mounts; once it
// has mounted, a name on both sides moves from its old frame to the new one (the live view with a Core Animation
// transform, the old snapshot fading out over it when the view changed), a new name fades in and an old one fades
// out. Core Animation runs it on the render server, and the model layers are never changed.

#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>

#import <React/RCTLoomViewLookup.h>

#if LOOM_RENDERER
#import <react/renderer/loom/transitions/LoomViewTransitions.h>

using namespace facebook::react;

@interface RCTLoomViewTransitionOld : NSObject
@property (nonatomic, copy) NSString *name;
@property (nonatomic, assign) NSInteger tag;
@property (nonatomic, assign) CGRect frame;
@property (nonatomic, strong) UIView *snapshot;
@property (nonatomic, weak) UIWindow *window;
@property (nonatomic, assign) LoomViewTransitions::Entry timing;
@end

@implementation RCTLoomViewTransitionOld
@end

static BOOL RCTLoomSkips(const std::string &className)
{
  return className == "none";
}

static CAMediaTimingFunction *RCTLoomEase(const LoomViewTransitions::Entry &timing)
{
  const auto &c = timing.easing;
  return [CAMediaTimingFunction functionWithControlPoints:c[0]:c[1]:c[2]:c[3]];
}

/** Animates `keyPath` from `from` to its model value; during a delay the layer shows `from` (backwards fill). */
static void RCTLoomAnimateLayer(CALayer *layer, NSString *keyPath, id from, const LoomViewTransitions::Entry &timing)
{
  CABasicAnimation *animation = [CABasicAnimation animationWithKeyPath:keyPath];
  animation.fromValue = from;
  animation.toValue = [layer valueForKeyPath:keyPath];
  animation.duration = timing.duration;
  animation.timingFunction = RCTLoomEase(timing);
  if (timing.delay > 0) {
    animation.beginTime = [layer convertTime:CACurrentMediaTime() fromLayer:nil] + timing.delay;
    animation.fillMode = kCAFillModeBackwards;
  }
  [layer addAnimation:animation forKey:[@"loomViewTransition." stringByAppendingString:keyPath]];
}

static void RCTLoomFadeOut(UIView *snapshot, CGRect to, const LoomViewTransitions::Entry &timing)
{
  [CATransaction begin];
  [CATransaction setAnimationTimingFunction:RCTLoomEase(timing)];
  [UIView animateWithDuration:timing.duration
      delay:timing.delay
      options:UIViewAnimationOptionAllowUserInteraction
      animations:^{
        snapshot.frame = to;
        snapshot.alpha = 0;
      }
      completion:^(BOOL) {
        [snapshot removeFromSuperview];
      }];
  [CATransaction commit];
}

static std::shared_ptr<void> RCTLoomCapture(const LoomViewTransitions::Pending &pending)
{
  if (UIAccessibilityIsReduceMotionEnabled()) {
    return nullptr;
  }
  NSMutableArray<RCTLoomViewTransitionOld *> *captured = [NSMutableArray new];
  for (const auto &entry : pending.old) {
    if (RCTLoomSkips(entry.className)) {
      continue;
    }
    UIView *view = RCTLoomViewWithTag(entry.tag);
    if (view == nil || view.window == nil) {
      continue;
    }
    RCTLoomViewTransitionOld *old = [RCTLoomViewTransitionOld new];
    old.name = [NSString stringWithUTF8String:entry.name.c_str()];
    old.tag = entry.tag;
    old.frame = [view convertRect:view.bounds toView:nil];
    old.snapshot = [view snapshotViewAfterScreenUpdates:NO];
    old.window = view.window;
    old.timing = entry;
    [captured addObject:old];
  }
  CFTypeRef retained = CFBridgingRetain(captured);
  return std::shared_ptr<void>(const_cast<void *>(retained), [](void *pointer) { CFRelease(pointer); });
}

static void RCTLoomAnimate(const std::shared_ptr<LoomViewTransitions::Pending> &pending)
{
  NSArray<RCTLoomViewTransitionOld *> *olds = pending->captured != nullptr && pending->captured.use_count() > 0
      ? (__bridge NSArray<RCTLoomViewTransitionOld *> *)pending->captured.get()
      : nil;
  if (![olds isKindOfClass:[NSArray class]]) {
    return;
  }
  NSMutableDictionary<NSString *, RCTLoomViewTransitionOld *> *byName = [NSMutableDictionary new];
  for (RCTLoomViewTransitionOld *old in olds) {
    byName[old.name] = old;
  }
  for (const auto &entry : pending->next) {
    if (RCTLoomSkips(entry.className)) {
      continue;
    }
    UIView *view = RCTLoomViewWithTag(entry.tag);
    if (view == nil || view.window == nil) {
      continue;
    }
    [view.window layoutIfNeeded];
    NSString *name = [NSString stringWithUTF8String:entry.name.c_str()];
    RCTLoomViewTransitionOld *old = byName[name];
    [byName removeObjectForKey:name];
    const CGRect next = [view convertRect:view.bounds toView:nil];
    if (old == nil) {
      // Enter.
      RCTLoomAnimateLayer(view.layer, @"opacity", @0, entry);
      continue;
    }
    if (CGRectEqualToRect(old.frame, next) && old.tag == entry.tag) {
      continue; // nothing moved
    }
    if (next.size.width <= 0 || next.size.height <= 0) {
      continue;
    }
    // Update or share: the live view starts where the old one was.
    const CGFloat sx = old.frame.size.width / next.size.width;
    const CGFloat sy = old.frame.size.height / next.size.height;
    CATransform3D move = CATransform3DMakeTranslation(
        CGRectGetMidX(old.frame) - CGRectGetMidX(next), CGRectGetMidY(old.frame) - CGRectGetMidY(next), 0);
    move = CATransform3DScale(move, sx, sy, 1);
    RCTLoomAnimateLayer(view.layer, @"transform", [NSValue valueWithCATransform3D:CATransform3DConcat(view.layer.transform, move)], entry);
    if (old.tag != entry.tag || !CGSizeEqualToSize(old.frame.size, next.size)) {
      // A shared element (or a resized view): the old picture cross-fades into the new one along the same path.
      UIWindow *window = old.window ?: view.window;
      old.snapshot.frame = old.frame;
      [window addSubview:old.snapshot];
      RCTLoomAnimateLayer(view.layer, @"opacity", @0, entry);
      RCTLoomFadeOut(old.snapshot, next, entry);
    }
  }
  // Exits: names only on the old side.
  for (RCTLoomViewTransitionOld *old in byName.allValues) {
    UIWindow *window = old.window;
    if (window == nil || old.snapshot == nil) {
      continue;
    }
    old.snapshot.frame = old.frame;
    [window addSubview:old.snapshot];
    RCTLoomFadeOut(old.snapshot, old.frame, old.timing);
  }
}

namespace facebook::react {
void loomRegisterTransitions();
}

/** Defines the package's part of Loom when the app loads it. */
@interface RCTLoomTransitions : NSObject
@end

@implementation RCTLoomTransitions

+ (void)load
{
  loomRegisterTransitions();
  LoomViewTransitions::Platform platform;
  platform.capture = [](const LoomViewTransitions::Pending &pending) { return RCTLoomCapture(pending); };
  platform.animate = [](std::shared_ptr<LoomViewTransitions::Pending> pending) {
    if (NSThread.isMainThread) {
      RCTLoomAnimate(pending);
    } else {
      dispatch_async(dispatch_get_main_queue(), ^{
        RCTLoomAnimate(pending);
      });
    }
  };
  LoomViewTransitions::setPlatform(std::move(platform));
}

@end

#endif
