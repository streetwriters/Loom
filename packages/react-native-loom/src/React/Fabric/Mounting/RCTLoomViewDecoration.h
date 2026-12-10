/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// What a feature package adds to how a View draws (`paint` and `warp` are one): layers kept in step with the view's
// layout. Without a package that decorates, no view holds a decoration and nothing here runs.

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@protocol RCTLoomViewDecoration <NSObject>

/** True while what the decoration draws extends beyond the view's box. */
@property (nonatomic, readonly) BOOL overflowsBounds;

/** The view was laid out or moved to a window. */
- (void)viewDidLayout;
/** The decoration's layers are removed: the view is recycled or loses what it was decorated with. */
- (void)detach;

@end

/**
 * The view's decoration after reconciling it with what the feature wants for `tag`: created when first wanted, updated
 * when it changes, nil (and `existing` detached) when there is none. `overflowChanged` is called when
 * `overflowsBounds` changes outside a sync. Main thread.
 */
typedef id<RCTLoomViewDecoration> _Nullable (^RCTLoomViewDecorator)(
    id<RCTLoomViewDecoration> _Nullable existing,
    UIView *view,
    NSInteger tag,
    dispatch_block_t overflowChanged);

/**
 * Registers the feature that decorates views. `isActive` says whether any view is decorated (views skip the sync until
 * it is true); `layersChanged` is called when views' layers changed outside the decorator's sight (a mount, a
 * synchronous prop update). Once, at start.
 */
FOUNDATION_EXPORT void RCTLoomSetViewDecorator(
    RCTLoomViewDecorator decorator,
    BOOL (*_Nullable isActive)(void),
    void (*_Nullable layersChanged)(void));

FOUNDATION_EXPORT BOOL RCTLoomViewDecoratorActive(void);
FOUNDATION_EXPORT RCTLoomViewDecorator _Nullable RCTLoomViewDecoratorGet(void);
FOUNDATION_EXPORT void RCTLoomLayersChanged(void);
/** Reconciles a mounted view's decoration with what the feature has for it now (a program that arrived after the mount). */
FOUNDATION_EXPORT void RCTLoomDecorationSync(UIView *view);

NS_ASSUME_NONNULL_END
