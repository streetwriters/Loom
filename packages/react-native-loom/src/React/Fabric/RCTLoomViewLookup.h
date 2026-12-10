/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef UIView *_Nullable (^RCTLoomViewForTag)(NSInteger tag);

/** Sets how a mounted component view is found by tag (the surface presenter does; UI thread). */
void RCTLoomSetViewLookup(RCTLoomViewForTag lookup);

/** The mounted component view with `tag`, or nil. UI thread. */
UIView *_Nullable RCTLoomViewWithTag(NSInteger tag);

NS_ASSUME_NONNULL_END
