/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// First-screen snapshots without @react-native-loom/startup. `loom materialize` replaces this file with the package's.

#import "RCTLoomStartup.h"

#import "RCTSurfacePresenter+Loom.h"

void RCTLoomStartupConfigure(void) {}

void RCTLoomStartupFirstFrame(UIWindow *window) {}

extern "C" void LoomSnapshotNoteBundle(const char *identity) {}

@implementation RCTSurfacePresenter (Loom)

+ (void)loomSetSnapshotLaunchKey:(NSString *)launchKey {}

+ (void)loomSetSnapshotLaunchURL:(NSURL *)url {}

+ (void)loomSetSnapshotVariant:(NSString *)variant {}

+ (void)loomClearSnapshots {}

@end
