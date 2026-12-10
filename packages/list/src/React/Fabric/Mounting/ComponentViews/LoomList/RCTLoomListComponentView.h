/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import <React/RCTViewComponentView.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * LoomList's iOS host as a Fabric component view: the LoomList scroll host inside, driven by
 * `LoomListViewProps` (the `loom*` commands the core writes) and reporting scroll events through its event emitter.
 * A classic RCTViewManager cannot serve this component under Loom's renderer: the legacy interop wrapper never gets
 * its descriptor state (the coordinator), so no paper view is created.
 */
@interface RCTLoomListComponentView : RCTViewComponentView

@end

NS_ASSUME_NONNULL_END
