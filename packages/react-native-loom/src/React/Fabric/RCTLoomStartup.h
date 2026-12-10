/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/** Configures first-screen snapshots at presenter start (the store's directory, launch environment, splash capture). */
void RCTLoomStartupConfigure(void);

/** The first replayed frame is mounted in `window`: the splash goes up and the first-frame mark and notification follow. */
void RCTLoomStartupFirstFrame(UIWindow *_Nullable window);

NS_ASSUME_NONNULL_END
