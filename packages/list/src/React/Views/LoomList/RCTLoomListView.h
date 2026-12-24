/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import <React/RCTDefines.h>
#import <React/RCTView.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * The list core's inbox, which lives in React-Fabric. React-Core cannot link React-Fabric (it depends on React-Core),
 * so RCTLoomListComponentView hands these in at load.
 */
typedef struct {
  void (*publish)(int tag, double offset, double velocity, int touching, long long applied);
  void (*publishDrag)(int tag, int phase, int rowTag, double center, double cross);
  void (*publishRefresh)(int tag);
  int (*dragStatus)(int tag);
  int (*dragGroup)(int tag);
  void (*publishForeign)(int tag, int op, int sourceTag, double size, double center, double cross);
} RCTLoomListPublishers;

RCT_EXTERN void RCTLoomListSetPublishers(RCTLoomListPublishers publishers);

/**
 * LoomList's scroll host on iOS: a UIScrollView that holds the rows at their content positions. It publishes
 * its offset to the list core and applies what the core sends in a mount batch (offset, shift, sticky row, hold).
 */
@interface RCTLoomListView : RCTView

@property (nonatomic, assign) BOOL horizontal;
/** The list's resolved layout direction is right-to-left. */
@property (nonatomic, assign) BOOL loomRtl;
@property (nonatomic, assign) BOOL scrollEnabled;
@property (nonatomic, assign) BOOL showsIndicator;
@property (nonatomic, assign) BOOL bounces;
@property (nonatomic, assign) BOOL reorderable;
// The ScrollView surface. Snapping is computed here from the placed rows; no JS runs while scrolling.
@property (nonatomic, assign) CGFloat snapToInterval;
@property (nonatomic, assign) BOOL snapToItems;
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *snapToOffsets;
/** -1 disabled, 0 start, 1 centre, 2 end. */
@property (nonatomic, assign) NSInteger snapToAlignment;
@property (nonatomic, assign) BOOL pagingEnabled;
@property (nonatomic, assign) CGFloat decelerationRate;
@property (nonatomic, copy, nullable) NSString *keyboardDismissMode;
@property (nonatomic, copy, nullable) NSString *keyboardShouldPersistTaps;
@property (nonatomic, assign) UIEdgeInsets contentInset;
@property (nonatomic, assign) UIEdgeInsets scrollIndicatorInsets;
@property (nonatomic, copy, nullable) NSString *contentInsetAdjustmentBehavior;
@property (nonatomic, assign) BOOL automaticallyAdjustContentInsets;
@property (nonatomic, assign) CGFloat scrollEventThrottle;
@property (nonatomic, assign) BOOL scrollsToTop;
@property (nonatomic, assign) CGFloat loomContentSize;
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *loomMap;
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *loomOffset;
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *loomShift;
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *loomAnimateTo;
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *loomSticky;
@property (nonatomic, assign) BOOL loomHold;
// Bench-only stale-frame check (LoomList `loomTestHooks`): [tag, key, start, size, contentVersion] per bound row.
@property (nonatomic, copy, nullable) NSArray<NSArray<NSNumber *> *> *loomRows;
@property (nonatomic, assign) CGFloat loomBlank;
// The JS component's refreshControl props: the host's UIRefreshControl, no RN RefreshControl view needed.
@property (nonatomic, assign) BOOL loomRefresh;
@property (nonatomic, assign) BOOL loomRefreshing;
@property (nonatomic, copy, nullable) NSString *loomRefreshTint;
@property (nonatomic, copy, nullable) NSString *loomRefreshTitle;
@property (nonatomic, copy, nullable) NSString *loomRefreshTitleColor;
@property (nonatomic, copy, nullable) RCTDirectEventBlock onScroll;
@property (nonatomic, copy, nullable) RCTDirectEventBlock onScrollBeginDrag;
@property (nonatomic, copy, nullable) RCTDirectEventBlock onScrollEndDrag;
/** Every offset change, unthrottled: the content offset an app sees, for native sources. */
@property (nonatomic, copy, nullable) void (^onOffset)(double x, double y);
@property (nonatomic, copy, nullable) RCTDirectEventBlock onMomentumScrollBegin;
@property (nonatomic, copy, nullable) RCTDirectEventBlock onMomentumScrollEnd;

@end

NS_ASSUME_NONNULL_END
