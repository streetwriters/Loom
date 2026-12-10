/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#import "RCTLoomSplash.h"

#import <React/RCTViewComponentView.h>

static NSString *gDirectory = nil;
static NSString *gEnvironment = nil;
static dispatch_group_t gLoading = nil;
// Written by the loading block, read on the main thread after waiting for it.
static NSDictionary *gStored = nil;
static NSArray *gImages = nil;

static NSString *LoomSplashFolder(void)
{
  return [[gDirectory stringByAppendingPathComponent:@"splash"] stringByAppendingPathComponent:gEnvironment];
}

/** The first view under `root` (itself excluded) whose `nativeID` is `nativeId`. */
static UIView *LoomSplashFind(UIView *root, NSString *nativeId)
{
  for (UIView *child in root.subviews) {
    if ([child isKindOfClass:RCTViewComponentView.class] &&
        [((RCTViewComponentView *)child).nativeId isEqualToString:nativeId]) {
      return child;
    }
    if (UIView *found = LoomSplashFind(child, nativeId)) {
      return found;
    }
  }
  return nil;
}


static NSDictionary<NSString *, NSString *> *LoomSplashKeyPaths(void)
{
  static NSDictionary<NSString *, NSString *> *paths = @{
    @"opacity" : @"opacity",
    @"scale" : @"transform.scale",
    @"translateX" : @"transform.translation.x",
    @"translateY" : @"transform.translation.y",
    @"rotate" : @"transform.rotation.z",
  };
  return paths;
}

@implementation RCTLoomSplash

+ (void)configureWithDirectory:(NSString *)directory environment:(NSString *)environment
{
  gDirectory = [directory copy];
  gEnvironment = [environment copy];
  NSString *folder = LoomSplashFolder();
  NSString *manifest = [folder stringByAppendingPathComponent:@"splash.json"];
  if (![NSFileManager.defaultManager fileExistsAtPath:manifest]) {
    return;
  }
  gLoading = dispatch_group_create();
  dispatch_group_async(gLoading, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
    NSData *data = [NSData dataWithContentsOfFile:manifest];
    NSDictionary *stored = data != nil ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    NSArray *targets = [stored isKindOfClass:NSDictionary.class] ? stored[@"targets"] : nil;
    if (![targets isKindOfClass:NSArray.class] || targets.count == 0) {
      return;
    }
    NSMutableArray *images = [NSMutableArray arrayWithCapacity:targets.count];
    for (NSDictionary *target in targets) {
      UIImage *image = [UIImage imageWithContentsOfFile:[folder stringByAppendingPathComponent:target[@"image"]]];
      if (image == nil) {
        return;
      }
      // Decoded here, not on the first frame.
      UIImage *decoded = [image imageByPreparingForDisplay];
      [images addObject:(id)(decoded ?: image).CGImage];
    }
    gImages = images;
    gStored = stored;
  });
}

+ (void)captureView:(UIView *)root animation:(NSDictionary *)animation
{
  NSArray *specs = animation[@"targets"];
  if (gDirectory == nil || root.window == nil || ![specs isKindOfClass:NSArray.class]) {
    return;
  }
  NSInteger samples = [animation[@"samples"] integerValue];
  // Targets: the root first (drawn even when it does not move: it is the splash's background), then each named view.
  NSMutableArray<UIView *> *views = [NSMutableArray arrayWithObject:root];
  NSMutableArray<NSDictionary *> *entries = [NSMutableArray arrayWithObject:@{@"id" : @"root"}];
  for (NSDictionary *spec in specs) {
    NSString *identifier = spec[@"id"];
    if (![identifier isKindOfClass:NSString.class]) {
      continue;
    }
    if ([identifier isEqualToString:@"root"]) {
      entries[0] = spec;
      continue;
    }
    UIView *view = LoomSplashFind(root, identifier);
    if (view == nil) {
      NSLog(@"[Loom] LoomSnapshotSplash: no view with nativeID \"%@\"; it is drawn with its parent", identifier);
      continue;
    }
    [views addObject:view];
    [entries addObject:spec];
  }

  CGFloat scale = root.window.screen.scale;
  UIGraphicsImageRendererFormat *format = [UIGraphicsImageRendererFormat preferredFormat];
  format.scale = scale;
  format.opaque = NO;
  NSMutableArray *targets = [NSMutableArray arrayWithCapacity:views.count];
  NSMutableArray<UIImage *> *images = [NSMutableArray arrayWithCapacity:views.count];
  for (NSUInteger index = 0; index < views.count; index++) {
    UIView *view = views[index];
    // The nearest target that holds this one: its layer is the parent of this one's.
    NSInteger parent = -1;
    for (NSUInteger other = 0; other < views.count; other++) {
      if (other != index && [view isDescendantOfView:views[other]] &&
          (parent < 0 || [views[other] isDescendantOfView:views[parent]])) {
        parent = static_cast<NSInteger>(other);
      }
    }
    // Drawn without the targets inside it: they are layers of their own.
    NSMutableArray<UIView *> *hidden = [NSMutableArray array];
    for (UIView *other in views) {
      if (other != view && [other isDescendantOfView:view] && !other.hidden) {
        other.hidden = YES;
        [hidden addObject:other];
      }
    }
    UIGraphicsImageRenderer *renderer = [[UIGraphicsImageRenderer alloc] initWithSize:view.bounds.size format:format];
    UIImage *image = [renderer imageWithActions:^(UIGraphicsImageRendererContext *context) {
      [view.layer renderInContext:context.CGContext];
    }];
    for (UIView *other in hidden) {
      other.hidden = NO;
    }
    // Position by center and size, so a transform the view has now does not move the stored frame.
    UIView *space = parent < 0 ? nil : views[parent];
    CGPoint center = [view.superview convertPoint:view.center toView:space];
    if (space != nil) {
      center.x -= space.bounds.origin.x;
      center.y -= space.bounds.origin.y;
    }
    NSMutableDictionary *target = [NSMutableDictionary dictionary];
    target[@"id"] = entries[index][@"id"];
    target[@"parent"] = @(parent);
    target[@"x"] = @(center.x);
    target[@"y"] = @(center.y);
    target[@"width"] = @(view.bounds.size.width);
    target[@"height"] = @(view.bounds.size.height);
    target[@"image"] = [NSString stringWithFormat:@"%lu.png", (unsigned long)index];
    for (NSString *track in LoomSplashKeyPaths()) {
      NSArray *values = entries[index][track];
      if ([values isKindOfClass:NSArray.class] && static_cast<NSInteger>(values.count) == samples) {
        target[track] = values;
      }
    }
    [targets addObject:target];
    [images addObject:image];
  }
  NSDictionary *stored = @{
    @"duration" : animation[@"duration"] ?: @0,
    @"samples" : @(samples),
    @"scale" : @(scale),
    @"targets" : targets,
  };
  NSString *folder = LoomSplashFolder();
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    // Written next to the folder and swapped in, so a launch never reads a half-written splash.
    NSFileManager *files = NSFileManager.defaultManager;
    NSString *staging = [folder stringByAppendingString:@".new"];
    [files removeItemAtPath:staging error:nil];
    if (![files createDirectoryAtPath:staging withIntermediateDirectories:YES attributes:nil error:nil]) {
      return;
    }
    for (NSUInteger index = 0; index < images.count; index++) {
      NSData *png = UIImagePNGRepresentation(images[index]);
      if (![png writeToFile:[staging stringByAppendingPathComponent:targets[index][@"image"]] atomically:NO]) {
        return;
      }
    }
    NSData *json = [NSJSONSerialization dataWithJSONObject:stored options:0 error:nil];
    if (![json writeToFile:[staging stringByAppendingPathComponent:@"splash.json"] atomically:NO]) {
      return;
    }
    [files removeItemAtPath:folder error:nil];
    [files moveItemAtPath:staging toPath:folder error:nil];
  });
}

+ (BOOL)presentInWindow:(UIWindow *)window
{
  static BOOL presented = NO;
  if (window == nil) {
    // The replay can mount before the surface's view is in a window: the scene's window shows it.
    for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
      if ([scene isKindOfClass:UIWindowScene.class]) {
        UIWindowScene *windowScene = (UIWindowScene *)scene;
        window = windowScene.keyWindow ?: windowScene.windows.firstObject;
        if (window != nil) {
          break;
        }
      }
    }
  }
  if (presented || gLoading == nil || window == nil) {
    return NO;
  }
  presented = YES;
  // Decoding started at launch, long before the replay's first frame; the wait is a bound, not a cost.
  if (dispatch_group_wait(gLoading, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)) != 0 || gStored == nil) {
    return NO;
  }
  NSArray *targets = gStored[@"targets"];
  const NSInteger samples = [gStored[@"samples"] integerValue];
  const double duration = [gStored[@"duration"] doubleValue] / 1000.0;
  const CGFloat scale = [gStored[@"scale"] doubleValue];

  UIView *overlay = [[UIView alloc] initWithFrame:window.bounds];
  overlay.userInteractionEnabled = NO;
  NSMutableArray<CALayer *> *layers = [NSMutableArray arrayWithCapacity:targets.count];
  for (NSUInteger index = 0; index < targets.count; index++) {
    NSDictionary *target = targets[index];
    CALayer *layer = [CALayer layer];
    layer.bounds = CGRectMake(0, 0, [target[@"width"] doubleValue], [target[@"height"] doubleValue]);
    layer.position = CGPointMake([target[@"x"] doubleValue], [target[@"y"] doubleValue]);
    layer.contents = gImages[index];
    layer.contentsScale = scale;
    [layers addObject:layer];
  }
  // A parent is always added before its children are attached to it, whatever the stored order.
  for (NSUInteger index = 0; index < targets.count; index++) {
    const NSInteger parent = [targets[index][@"parent"] integerValue];
    CALayer *host = parent >= 0 && parent < static_cast<NSInteger>(layers.count) ? layers[parent] : overlay.layer;
    [host addSublayer:layers[index]];
  }

  NSMutableArray<NSNumber *> *keyTimes = [NSMutableArray arrayWithCapacity:samples];
  for (NSInteger sample = 0; sample < samples; sample++) {
    [keyTimes addObject:@(samples > 1 ? static_cast<double>(sample) / (samples - 1) : 0.0)];
  }
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  for (NSUInteger index = 0; index < targets.count; index++) {
    for (NSString *track in LoomSplashKeyPaths()) {
      NSArray *values = targets[index][track];
      if (![values isKindOfClass:NSArray.class] || static_cast<NSInteger>(values.count) != samples || samples < 2) {
        continue;
      }
      NSString *keyPath = LoomSplashKeyPaths()[track];
      CAKeyframeAnimation *animation = [CAKeyframeAnimation animationWithKeyPath:keyPath];
      animation.values = values;
      animation.keyTimes = keyTimes;
      animation.duration = duration;
      animation.calculationMode = kCAAnimationLinear;
      animation.fillMode = kCAFillModeBoth;
      animation.removedOnCompletion = NO;
      [layers[index] setValue:values.lastObject forKeyPath:keyPath];
      [layers[index] addAnimation:animation forKey:keyPath];
    }
  }
  [window addSubview:overlay];
  [CATransaction commit];
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>((duration + 0.05) * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    [overlay removeFromSuperview];
  });
  return YES;
}

@end
