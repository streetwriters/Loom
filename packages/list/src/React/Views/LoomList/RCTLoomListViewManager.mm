/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import <React/RCTViewManager.h>

#import "RCTLoomListView.h"

@interface RCTLoomListViewManager : RCTViewManager
@end

@implementation RCTLoomListViewManager

RCT_EXPORT_MODULE(LoomListView)

- (UIView *)view
{
  return [RCTLoomListView new];
}

RCT_EXPORT_VIEW_PROPERTY(horizontal, BOOL)
RCT_EXPORT_VIEW_PROPERTY(scrollEnabled, BOOL)
RCT_EXPORT_VIEW_PROPERTY(showsIndicator, BOOL)
RCT_EXPORT_VIEW_PROPERTY(bounces, BOOL)
RCT_EXPORT_VIEW_PROPERTY(reorderable, BOOL)
RCT_EXPORT_VIEW_PROPERTY(loomContentSize, CGFloat)
RCT_EXPORT_VIEW_PROPERTY(loomMap, NSArray)
RCT_EXPORT_VIEW_PROPERTY(loomOffset, NSArray)
RCT_EXPORT_VIEW_PROPERTY(loomShift, NSArray)
RCT_EXPORT_VIEW_PROPERTY(loomAnimateTo, NSArray)
RCT_EXPORT_VIEW_PROPERTY(loomSticky, NSArray)
RCT_EXPORT_VIEW_PROPERTY(loomHold, BOOL)
RCT_EXPORT_VIEW_PROPERTY(onScroll, RCTDirectEventBlock)
RCT_EXPORT_VIEW_PROPERTY(onScrollBeginDrag, RCTDirectEventBlock)
RCT_EXPORT_VIEW_PROPERTY(onScrollEndDrag, RCTDirectEventBlock)
RCT_EXPORT_VIEW_PROPERTY(onMomentumScrollBegin, RCTDirectEventBlock)
RCT_EXPORT_VIEW_PROPERTY(onMomentumScrollEnd, RCTDirectEventBlock)

@end
