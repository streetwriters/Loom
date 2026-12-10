/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * `<LoomSnapshotSplash>` on iOS. A normal launch draws the splash once: one image per animated part (the root and
 * each view the animation names by `nativeID`, each drawn without the parts inside it) and their frames, saved with
 * the sampled animation for this environment. A replayed launch decodes those images off the main thread and, on
 * the replay's first frame, shows them over the window as layers and plays the animation with Core Animation.
 */
@interface RCTLoomSplash : NSObject

/** The store directory and this launch's environment key; starts decoding a stored splash in the background. */
+ (void)configureWithDirectory:(NSString *)directory environment:(NSString *)environment;

/** Draws `view` (the splash root) and saves it with `animation`. Main thread. */
+ (void)captureView:(UIView *)view animation:(NSDictionary *)animation;

/** Shows the stored splash over `window` and plays it; NO when none is stored. Main thread, at most once. */
+ (BOOL)presentInWindow:(UIWindow *)window;

@end

NS_ASSUME_NONNULL_END
