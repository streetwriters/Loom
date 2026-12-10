/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// The UIKit side of a View's `paint` prop: Metal layers below and above the children, kept in step with the
// view's layout, redrawn only on invalidation or while a program animates, plus touch observation and image export.

#import <UIKit/UIKit.h>

#import <React/RCTLoomViewDecoration.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * A view's layers changed outside the paint host's sight (a mount, a synchronous prop update): warped views check
 * their content again. Main thread.
 */
FOUNDATION_EXPORT void RCTLoomPaintLayersChanged(void);

/** Registers `paint` and `warp` as the decoration of Views (`loomFeature.ios` of this package). */
FOUNDATION_EXPORT void RCTLoomPaintRegister(void);

@interface RCTLoomPaintHost : NSObject <RCTLoomViewDecoration>

/**
 * The view's paint host after reconciling it with the program set for `tag`: created on the first program, updated
 * when it changes, nil (and `existing` torn down) when there is none. Main thread.
 */
+ (nullable RCTLoomPaintHost *)syncHost:(nullable id<RCTLoomViewDecoration>)existing
                                forView:(UIView *)view
                                    tag:(NSInteger)tag
                           bleedChanged:(dispatch_block_t)bleedChanged;

/** Starts or stops the motion sensors (main thread); they write the motion channels of `LoomPaint`. */
+ (void)setMotion:(BOOL)on;

@end

NS_ASSUME_NONNULL_END
