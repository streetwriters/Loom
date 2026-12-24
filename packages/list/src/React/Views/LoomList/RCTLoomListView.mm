/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTLoomListView.h"

#import <QuartzCore/QuartzCore.h>
#import <React/RCTUtils.h>
#import <React/UIView+React.h>

// A screen reader walks the rows on screen, in reading order. Cells that scrolled away stay in the view hierarchy (they
// keep their item for a scroll back), but they are not offered: focusing one would scroll the list to a stale row.
@interface RCTLoomListScrollView : UIScrollView
@end

@implementation RCTLoomListScrollView

- (NSArray *)accessibilityElements
{
  const CGRect visible = self.bounds;
  NSMutableArray<UIView *> *rows = [NSMutableArray new];
  for (UIView *view in self.subviews) {
    if (view.hidden || view.alpha < 0.01 || !CGRectIntersectsRect(view.frame, visible)) {
      continue;
    }
    if ([view isKindOfClass:[UIImageView class]] && view.frame.size.width < 8) {
      continue; // a scroll indicator
    }
    [rows addObject:view];
  }
  [rows sortUsingComparator:^NSComparisonResult(UIView *a, UIView *b) {
    if (a.frame.origin.y != b.frame.origin.y) {
      return a.frame.origin.y < b.frame.origin.y ? NSOrderedAscending : NSOrderedDescending;
    }
    return a.frame.origin.x < b.frame.origin.x ? NSOrderedAscending : (a.frame.origin.x > b.frame.origin.x ? NSOrderedDescending : NSOrderedSame);
  }];
  return rows;
}

@end


@interface RCTLoomListView () <UIScrollViewDelegate, UIGestureRecognizerDelegate>
@end

static RCTLoomListPublishers sPublishers;
static NSHashTable<RCTLoomListView *> *sLiveLists;

void RCTLoomListSetPublishers(RCTLoomListPublishers publishers)
{
  sPublishers = publishers;
}

@implementation RCTLoomListView {
  UIScrollView *_scrollView;
  CGFloat _contentSize;
  double _mapX0;
  double _mapBias;
  NSInteger _offsetSeq;
  NSInteger _shiftSeq;
  NSInteger _animateSeq;
  NSArray<NSNumber *> *_pendingOffset;
  CGFloat _pendingShift;
  BOOL _hasPendingShift;
  // A shift that arrives while the scroll view is decelerating cannot move `contentOffset` without stopping the
  // deceleration, so the momentum is carried on by hand.
  CADisplayLink *_momentum;
  CGFloat _momentumVelocity;
  CFTimeInterval _momentumLast;
  CFTimeInterval _lastTime;
  CGFloat _lastOffset;
  CGFloat _velocity;
  /** A finger is dragging the scroll view: the list is not at rest, even while the finger is held still. */
  BOOL _dragging;
  /** The core has set this scroll view's offset at least once; before that its own offset is not published. */
  BOOL _coreOffsetApplied;
  NSInteger _stickyTag;
  CGFloat _stickyFlow;
  CGFloat _stickySize;
  CGFloat _stickyNext;
  NSTimeInterval _lastDispatch;
  CFTimeInterval _lastScrollDispatch;
  // A tap dismisses the keyboard (keyboardShouldPersistTaps); a long press starts a reorder. Rows press through React.
  UITapGestureRecognizer *_tap;
  UILongPressGestureRecognizer *_longPress;
  // Drag to reorder: the finger's main-axis content coordinate and the row's centre move together.
  BOOL _reorderActive;
  UIView *_dragView;
  CGFloat _dragStartContent;
  CGFloat _dragStartCross;
  CGFloat _dragCenter;
  CGFloat _dragCenterCross;
  CGFloat _dragFinger;
  CGFloat _dragFingerCross;
  BOOL _dragFree;
  CADisplayLink *_dragLink;
  // Cross-list drag: the group of the lifted row's list, the list the finger is over, and the picture that follows it.
  int _dragGroup;
  __weak RCTLoomListView *_hover;
  UIView *_proxy;
  // The row's picture, taken once per drag: after the first hover the row is hidden and would snapshot empty.
  UIView *_proxyCache;
  CGPoint _grab;
  // The target side: the row of another list that is over this one.
  int _foreignSource;
  CGPoint _foreignWindowPoint;
  CGPoint _foreignGrab;
  CGSize _foreignSize;
  CGFloat _foreignScroll;
  CADisplayLink *_foreignLink;
  CGFloat _autoScroll;
  CADisplayLink *_reorderLink;
  // ScrollView surface.
  BOOL _automaticallyAdjustContentInsetsValue;
  NSString *_contentInsetAdjustmentBehaviorValue;
  // Bench-only stale-frame check (LoomList `loomTestHooks`), the same check the Android host runs in dispatchDraw.
  NSDictionary<NSNumber *, NSArray<NSNumber *> *> *_rowChecks;
  NSMutableDictionary<NSNumber *, NSNumber *> *_lastVersions;
  NSUInteger _checkFrames;
  NSUInteger _posMismatch;
  NSUInteger _staleContent;
  double _blankPxFrames;
  BOOL _scrollingToTop;
  NSNumber *_pendingAnimation; // where to scroll once the offset and the shift waiting for layout are applied
  // Pull-to-refresh: a plain UIRefreshControl driven by the JS component's refreshControl props.
  UIRefreshControl *_refreshControl;
}

- (instancetype)initWithFrame:(CGRect)frame
{
  if ((self = [super initWithFrame:frame])) {
    _scrollEnabled = YES;
    _showsIndicator = YES;
    _bounces = YES;
    _offsetSeq = _shiftSeq = _animateSeq = -1;
    _scrollView = [[RCTLoomListScrollView alloc] initWithFrame:self.bounds];
    _scrollView.delegate = self;
    _scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    _scrollsToTop = YES;
    if (@available(iOS 13.0, *)) {
      // VoiceOver treats the rows as a list; row text and roles are the rows' own, unchanged from React rows.
      _scrollView.accessibilityContainerType = UIAccessibilityContainerTypeList;
    }
    [super insertSubview:_scrollView atIndex:0];
    [self setClipsToBounds:YES];
    _tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(handleTap:)];
    _tap.cancelsTouchesInView = NO;
    [_scrollView addGestureRecognizer:_tap];
    _longPress = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(handleLongPress:)];
    _longPress.minimumPressDuration = 0.35;
    _longPress.allowableMovement = 24;
    _longPress.cancelsTouchesInView = NO;
    [_scrollView addGestureRecognizer:_longPress];
    // A held touch is a long press, a quick one a tap: never both (the Android host's longPressSent/touch-slop rule).
    [_tap requireGestureRecognizerToFail:_longPress];
  }
  return self;
}

#pragma mark - Children are the rows: they live in the scroll view, at their content positions

- (void)insertReactSubview:(UIView *)subview atIndex:(NSInteger)atIndex
{
  [_scrollView insertSubview:subview atIndex:atIndex];
}

- (void)removeReactSubview:(UIView *)subview
{
  [subview removeFromSuperview];
}

- (NSArray<UIView *> *)reactSubviews
{
  return _scrollView.subviews;
}

- (void)didUpdateReactSubviews
{
}

#pragma mark - Geometry

- (BOOL)isHorizontal
{
  return _horizontal;
}

/** The scroll view's offset includes the content inset; the core works in content coordinates. */
- (CGFloat)mainInset
{
  return _horizontal ? _scrollView.contentInset.left : _scrollView.contentInset.top;
}

- (CGFloat)mainVisibleViewport
{
  UIEdgeInsets insets = _scrollView.contentInset;
  CGFloat mainInsets = _horizontal ? insets.left + insets.right : insets.top + insets.bottom;
  return MAX(0, [self mainViewport] - mainInsets);
}

// Right-to-left: the core places a horizontal list's rows from the right edge. The list works in logical positions
// (0 = the first row's edge); the scroll view's offsets and the rows' frames are physical.
- (BOOL)rtl
{
  return _horizontal && _loomRtl;
}

/** A horizontal content offset, physical to logical or back (the mapping is its own inverse). */
- (CGFloat)mirroredOffsetX:(CGFloat)x
{
  if (![self rtl]) {
    return x;
  }
  const UIEdgeInsets insets = _scrollView.contentInset;
  return _scrollView.contentSize.width + insets.right - _scrollView.bounds.size.width - insets.left - x;
}

/** A content x, physical to logical or back. */
- (CGFloat)contentX:(CGFloat)x
{
  return [self rtl] ? _contentSize - x : x;
}

- (void)setLoomRtl:(BOOL)value
{
  if (value == _loomRtl) {
    return;
  }
  const CGFloat keep = [self mainOffset];
  _loomRtl = value;
  [self setMainOffset:keep];
}

- (CGFloat)mainOffset
{
  return (_horizontal ? [self mirroredOffsetX:_scrollView.contentOffset.x] : _scrollView.contentOffset.y) + [self mainInset];
}

- (CGFloat)mainViewport
{
  return _horizontal ? _scrollView.bounds.size.width : _scrollView.bounds.size.height;
}

- (void)setMainOffset:(CGFloat)offset
{
  CGFloat native = offset - [self mainInset];
  _scrollView.contentOffset = _horizontal ? CGPointMake([self mirroredOffsetX:native], 0) : CGPointMake(0, native);
}

- (void)layoutSubviews
{
  [super layoutSubviews];
  if ([self rtl] && _scrollView.bounds.size.width != self.bounds.size.width) {
    // The physical offset depends on the viewport width; the logical one stays.
    const CGFloat keep = [self mainOffset];
    _scrollView.frame = self.bounds;
    [self setMainOffset:keep];
  } else {
    _scrollView.frame = self.bounds;
  }
  [self applyContentSize];
  if (_pendingOffset != nil) {
    NSArray<NSNumber *> *pending = _pendingOffset;
    _pendingOffset = nil;
    [self setMainOffset:pending[0].doubleValue];
  }
  if (_hasPendingShift) {
    _hasPendingShift = NO;
    [self applyShift:_pendingShift];
  }
  [self applySticky];
  [self checkRows];
  // The viewport changed: the core plans again around the same anchor (once it owns the position).
  [self startPendingAnimation];
  [self publishScroll:0];
}

- (void)applyContentSize
{
  CGSize size = _horizontal ? CGSizeMake(_contentSize, 1) : CGSizeMake(1, _contentSize);
  if (!CGSizeEqualToSize(_scrollView.contentSize, size)) {
    const CGFloat keep = [self rtl] ? [self mainOffset] : 0;
    _scrollView.contentSize = size;
    if ([self rtl]) {
      [self setMainOffset:keep];
    }
  }
}

#pragma mark - Properties

- (void)setHorizontal:(BOOL)horizontal
{
  _horizontal = horizontal;
  _scrollView.alwaysBounceHorizontal = horizontal && _bounces;
  _scrollView.alwaysBounceVertical = !horizontal && _bounces;
}

- (void)setScrollEnabled:(BOOL)value
{
  _scrollEnabled = value;
/** Only a vertical list takes the status-bar tap: UIKit gives it to none when two scroll views ask for it. */
- (void)setScrollsToTop:(BOOL)value
{
  _scrollsToTop = value;
  if (_scrollView.scrollsToTop != (value && !_horizontal)) {
    _scrollView.scrollsToTop = value && !_horizontal;
  }
}

  _scrollView.scrollEnabled = value;
}

- (void)setShowsIndicator:(BOOL)value
{
  _showsIndicator = value;
  _scrollView.showsVerticalScrollIndicator = value;
  _scrollView.showsHorizontalScrollIndicator = value;
}

- (void)setBounces:(BOOL)value
{
  _bounces = value;
  _scrollView.bounces = value;
}

#pragma mark - ScrollView surface

- (void)setSnapToInterval:(CGFloat)value
{
  _snapToInterval = value;
  [self applyPaging];
}

- (void)setSnapToItems:(BOOL)value
{
  _snapToItems = value;
  [self applyPaging];
}

- (void)setSnapToOffsets:(NSArray<NSNumber *> *)value
{
  _snapToOffsets = [value copy];
  [self applyPaging];
}

- (void)setPagingEnabled:(BOOL)value
{
  _pagingEnabled = value;
  [self applyPaging];
}

/** Native paging only when no other snapping is configured: two snappers would fight over the target. */
- (void)applyPaging
{
  const BOOL other = _snapToItems || _snapToOffsets.count > 0 || _snapToInterval > 0;
  _scrollView.pagingEnabled = _pagingEnabled && !other;
}

- (void)setDecelerationRate:(CGFloat)value
{
  _decelerationRate = value;
  _scrollView.decelerationRate = value;
}

- (void)setKeyboardDismissMode:(NSString *)value
{
  _keyboardDismissMode = [value copy];
  if ([value isEqualToString:@"on-drag"]) {
    _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeOnDrag;
  } else if ([value isEqualToString:@"interactive"]) {
    _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeInteractive;
  } else {
    _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeNone;
  }
}

- (void)setContentInset:(UIEdgeInsets)insets
{
  _contentInset = insets;
  _scrollView.contentInset = insets;
}

- (void)setScrollIndicatorInsets:(UIEdgeInsets)insets
{
  _scrollIndicatorInsets = insets;
  _scrollView.scrollIndicatorInsets = insets;
}

- (void)setContentInsetAdjustmentBehavior:(NSString *)value
{
  _contentInsetAdjustmentBehaviorValue = [value copy];
  [self applyInsetBehavior];
}

- (void)setAutomaticallyAdjustContentInsets:(BOOL)value
{
  _automaticallyAdjustContentInsetsValue = value;
  [self applyInsetBehavior];
}

- (void)applyInsetBehavior
{
  if (!_automaticallyAdjustContentInsetsValue) {
    _scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    return;
  }
  NSString *value = _contentInsetAdjustmentBehaviorValue;
  if ([value isEqualToString:@"automatic"]) {
    _scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentAutomatic;
  } else if ([value isEqualToString:@"scrollableAxes"]) {
    _scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentScrollableAxes;
  } else if ([value isEqualToString:@"always"]) {
    _scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentAlways;
  } else {
    _scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
  }
}

/** RN's fling target snap, over the core's placed rows: one deceleration, no JS, no worker round trip. */
- (void)scrollViewWillEndDragging:(UIScrollView *)scrollView
                     withVelocity:(CGPoint)velocity
              targetContentOffset:(inout CGPoint *)targetContentOffset
{
  const BOOL itemsMode =
      _snapToItems ||
      (_snapToAlignment >= 0 && _snapToOffsets.count == 0 && _snapToInterval <= 0 && !_pagingEnabled);
  const BOOL intervalMode = !itemsMode && _snapToInterval > 0;
  const BOOL offsetsMode = !itemsMode && !intervalMode && _snapToOffsets.count > 0;
  if (!itemsMode && !intervalMode && !offsetsMode) {
    return;
  }
  const CGFloat inset = [self mainInset];
  const CGFloat targetCore = (_horizontal ? [self mirroredOffsetX:targetContentOffset->x] : targetContentOffset->y) + inset;
  const double projected = [self reportedForCore:targetCore];
  const CGFloat vp = [self mainViewport];
  const CGFloat visibleVp = [self mainVisibleViewport];
  const CGFloat velocityMain = _horizontal ? ([self rtl] ? -velocity.x : velocity.x) : velocity.y;
  const double maxCore = MAX(0, _contentSize - vp);

  if (itemsMode) {
    double smaller = 0;
    double larger = maxCore;
    double smallerChild = maxCore;
    double largerChild = 0;
    BOOL sawRow = NO;
    for (UIView *row in _scrollView.subviews) {
      if (row.hidden || row.alpha == 0) {
        continue;
      }
      const CGFloat start = _horizontal ? [self contentX:CGRectGetMaxX(row.frame)] - ([self rtl] ? 0 : row.frame.size.width) : row.frame.origin.y;
      const CGFloat size = _horizontal ? row.frame.size.width : row.frame.size.height;
      CGFloat aligned = start;
      if (_snapToAlignment == 1) {
        aligned = start - (visibleVp - size) * 0.5;
      } else if (_snapToAlignment == 2) {
        aligned = start - (visibleVp - size);
      }
      const double item = MIN(MAX(aligned, 0), maxCore);
      sawRow = YES;
      if (item <= targetCore && targetCore - item < targetCore - smaller) {
        smaller = item;
      }
      if (item >= targetCore && item - targetCore < larger - targetCore) {
        larger = item;
      }
      smallerChild = MIN(smallerChild, item);
      largerChild = MAX(largerChild, item);
    }
    if (!sawRow) {
      return;
    }
    smaller = MAX(smaller, smallerChild);
    larger = MIN(larger, largerChild);
    const double nearest = targetCore - smaller < larger - targetCore ? smaller : larger;
    double chosen = nearest;
    if (velocityMain > 0) {
      chosen = larger;
    } else if (velocityMain < 0) {
      chosen = smaller;
    }
    const CGFloat native = chosen - inset;
    if (_horizontal) {
      targetContentOffset->x = [self mirroredOffsetX:native];
    } else {
      targetContentOffset->y = native;
    }
    return;
  }

  double smaller = _mapX0 <= 0 ? 0 : [self reportedForCore:0];
  double larger = [self reportedForCore:maxCore];
  if (offsetsMode) {
    for (NSNumber *offset in _snapToOffsets) {
      const double value = MIN(MAX(offset.doubleValue, smaller), larger);
      if (value <= projected && projected - value < projected - smaller) {
        smaller = value;
      }
      if (value >= projected && value - projected < larger - projected) {
        larger = value;
      }
    }
  } else {
    // RN's interval formula: the interval's cell is aligned to the viewport's start, centre or end.
    const double interval = _snapToInterval;
    double alignmentOffset = 0;
    if (_snapToAlignment == 1) {
      alignmentOffset = visibleVp * 0.5 + interval * 0.5;
    } else if (_snapToAlignment == 2) {
      alignmentOffset = visibleVp;
    }
    const double fractional = (projected + alignmentOffset) / interval;
    const double index =
        velocityMain > 0 ? ceil(fractional) : velocityMain < 0 ? floor(fractional) : round(fractional);
    const double target = index * interval - alignmentOffset;
    smaller = target;
    larger = target;
  }
  const double nearest = projected - smaller < larger - projected ? smaller : larger;
  double chosen = nearest;
  if (velocityMain > 0) {
    chosen = larger;
  } else if (velocityMain < 0) {
    chosen = smaller;
  }
  const CGFloat native = [self coreForReported:chosen] - inset;
  if (_horizontal) {
    targetContentOffset->x = [self mirroredOffsetX:native];
  } else {
    targetContentOffset->y = native;
  }
}

- (void)dismissKeyboardForTap
{
  NSString *persist = _keyboardShouldPersistTaps;
  if ([persist isEqualToString:@"always"] || [persist isEqualToString:@"handled"]) {
    return;
  }
  [self.window endEditing:YES];
}

- (void)setLoomContentSize:(CGFloat)size
{
  _contentSize = size;
  [self applyContentSize];
}

- (void)setLoomMap:(NSArray<NSNumber *> *)map
{
  if (map.count >= 2) {
    _mapX0 = map[0].doubleValue;
    _mapBias = map[1].doubleValue;
  }
}

- (void)setLoomOffset:(NSArray<NSNumber *> *)value
{
  if (value.count < 2 || value[1].integerValue == _offsetSeq) {
    return;
  }
  _offsetSeq = value[1].integerValue;
  _coreOffsetApplied = YES;
  [self stopMomentum];
  // Applied in layoutSubviews, after the rows of the same batch are placed, so both reach the screen together.
  _pendingOffset = value;
  _pendingAnimation = nil;
  _scrollingToTop = NO;
  [self setNeedsLayout];
}

- (void)setLoomShift:(NSArray<NSNumber *> *)value
{
  if (value.count < 2 || value[1].integerValue == _shiftSeq) {
    return;
  }
  _shiftSeq = value[1].integerValue;
  _coreOffsetApplied = YES;
  _pendingShift = value[0].doubleValue;
  _hasPendingShift = YES;
  [self setNeedsLayout];
}

- (void)setLoomAnimateTo:(NSArray<NSNumber *> *)value
{
  if (value.count < 2 || value[1].integerValue == _animateSeq) {
    return;
  }
  _animateSeq = value[1].integerValue;
  _coreOffsetApplied = YES;
  _pendingAnimation = value[0];
  _scrollingToTop = NO;
  if (_pendingOffset != nil || _hasPendingShift) {
    // UIKit adds a jump made during the animation to where it ends: it starts after the ones waiting for layout.
    [self setNeedsLayout];
  } else {
    [self startPendingAnimation];
  }
}

- (void)startPendingAnimation
{
  if (_pendingAnimation == nil) {
    return;
  }
  const CGFloat native = _pendingAnimation.doubleValue - [self mainInset];
  _pendingAnimation = nil;
  CGPoint target = _horizontal ? CGPointMake([self mirroredOffsetX:native], 0) : CGPointMake(0, native);
  [_scrollView setContentOffset:target animated:YES];
}

- (void)setLoomHold:(BOOL)hold
{
  _loomHold = hold;
  _scrollView.alpha = hold ? 0 : 1;
}

- (void)setLoomRefresh:(BOOL)value
{
  _loomRefresh = value;
  if (value && _refreshControl == nil) {
    _refreshControl = [[UIRefreshControl alloc] init];
    [_refreshControl addTarget:self action:@selector(refreshPulled) forControlEvents:UIControlEventValueChanged];
    _scrollView.refreshControl = _refreshControl;
    [self applyRefreshStyle];
  } else if (!value && _refreshControl != nil) {
    _scrollView.refreshControl = nil;
    [_refreshControl removeFromSuperview];
    _refreshControl = nil;
  }
}

- (void)setLoomRefreshing:(BOOL)value
{
  _loomRefreshing = value;
  if (_refreshControl == nil) {
    return;
  }
  if (value) {
    [_refreshControl beginRefreshing];
    // Show the spinner, as a programmatic refresh does in RN's RefreshControl.
    [_scrollView setContentOffset:CGPointMake(0, -_scrollView.adjustedContentInset.top) animated:YES];
  } else {
    [_refreshControl endRefreshing];
  }
}

- (void)setLoomRefreshTint:(NSString *)value
{
  _loomRefreshTint = [value copy];
  [self applyRefreshStyle];
}

- (void)setLoomRefreshTitle:(NSString *)value
{
  _loomRefreshTitle = [value copy];
  [self applyRefreshStyle];
}

- (void)setLoomRefreshTitleColor:(NSString *)value
{
  _loomRefreshTitleColor = [value copy];
  [self applyRefreshStyle];
}

- (void)applyRefreshStyle
{
  if (_refreshControl == nil) {
    return;
  }
  UIColor *tint = [self colorFromString:_loomRefreshTint];
  if (tint != nil) {
    _refreshControl.tintColor = tint;
  }
  if (_loomRefreshTitle.length > 0) {
    UIColor *titleColor = [self colorFromString:_loomRefreshTitleColor] ?: [UIColor grayColor];
    _refreshControl.attributedTitle = [[NSAttributedString alloc]
        initWithString:_loomRefreshTitle
            attributes:@{NSForegroundColorAttributeName : titleColor}];
  } else {
    _refreshControl.attributedTitle = nil;
  }
}

/** `#RRGGBB`, `#RRGGBBAA` or `#AARRGGBB`; nil when it is not a color the host understands. */
- (UIColor *)colorFromString:(NSString *)value
{
  if (value.length == 0) {
    return nil;
  }
  NSString *hex = [value hasPrefix:@"#"] ? [value substringFromIndex:1] : value;
  unsigned long long raw = 0;
  NSScanner *scanner = [NSScanner scannerWithString:hex];
  if (![scanner scanHexLongLong:&raw] || !scanner.isAtEnd) {
    return nil;
  }
  if (hex.length == 6) {
    return [UIColor colorWithRed:((raw >> 16) & 0xFF) / 255.0
                           green:((raw >> 8) & 0xFF) / 255.0
                            blue:(raw & 0xFF) / 255.0
                           alpha:1];
  }
  if (hex.length == 8) {
    return [UIColor colorWithRed:((raw >> 16) & 0xFF) / 255.0
                           green:((raw >> 8) & 0xFF) / 255.0
                            blue:(raw & 0xFF) / 255.0
                           alpha:((raw >> 24) & 0xFF) / 255.0];
  }
  return nil;
}

- (void)refreshPulled
{
  if (sPublishers.publishRefresh) sPublishers.publishRefresh((int)self.reactTag.integerValue);
}

- (void)setLoomRows:(NSArray<NSArray<NSNumber *> *> *)rows
{
  _loomRows = [rows copy];
  if (rows.count == 0) {
    _rowChecks = nil;
    _lastVersions = nil;
    return;
  }
  NSMutableDictionary<NSNumber *, NSArray<NSNumber *> *> *checks = [NSMutableDictionary dictionary];
  for (NSArray<NSNumber *> *row in rows) {
    if (row.count < 5) {
      continue;
    }
    // [start, version]: the placement the core says this row has, and its content version.
    checks[row[0]] = @[ row[2], row[4] ];
  }
  _rowChecks = checks;
  if (_lastVersions == nil) {
    _lastVersions = [NSMutableDictionary dictionary];
  }
}

- (void)setLoomBlank:(CGFloat)value
{
  _loomBlank = value;
}

/** Bench-only: a drawn (or laid-out) frame whose visible row sits at a stale start, or whose content changed on screen.
 */
- (void)checkRows
{
  if (_rowChecks == nil) {
    return;
  }
  _checkFrames++;
  _blankPxFrames += _loomBlank;
  const CGFloat scroll = [self mainOffset];
  const CGFloat viewport = [self mainViewport];
  NSMutableDictionary<NSNumber *, NSNumber *> *visibleNow = [NSMutableDictionary dictionary];
  for (UIView *row in _scrollView.subviews) {
    NSArray<NSNumber *> *check = _rowChecks[@(row.tag)];
    if (check == nil) {
      continue;
    }
    // Layer position and bounds, not `frame`: a sticky row's transform must not look like a stale placement.
    const CGSize bounds = row.layer.bounds.size;
    const CGPoint center = row.layer.position;
    const CGFloat start = _horizontal ? [self contentX:center.x + ([self rtl] ? 1 : -1) * bounds.width * 0.5] : center.y - bounds.height * 0.5;
    const CGFloat size = _horizontal ? bounds.width : bounds.height;
    if (fabs(start - check[0].doubleValue) > 2) {
      _posMismatch++;
    }
    if (start + size > scroll && start < scroll + viewport) {
      const NSInteger version = check[1].integerValue;
      NSNumber *before = _lastVersions[@(row.tag)];
      if (before != nil && before.integerValue != version) {
        _staleContent++;
      }
      visibleNow[@(row.tag)] = @(version);
    }
  }
  _lastVersions = visibleNow;
  if (_checkFrames % 30 == 0) {
    NSLog(@"LoomListCheck frames=%lu posMismatch=%lu staleContent=%lu blankPxFrames=%.0f",
          (unsigned long)_checkFrames,
          (unsigned long)_posMismatch,
          (unsigned long)_staleContent,
          _blankPxFrames);
  }
}

- (void)setLoomSticky:(NSArray<NSNumber *> *)values
{
  if (_stickyTag != 0) {
    UIView *previous = [_scrollView viewWithTag:_stickyTag];
    previous.transform = CGAffineTransformIdentity;
    previous.layer.zPosition = 0;
  }
  if (values.count < 5 || values[0].doubleValue == 0) {
    _stickyTag = 0;
    return;
  }
  _stickyTag = values[1].integerValue;
  _stickyFlow = values[2].doubleValue;
  _stickySize = values[3].doubleValue;
  _stickyNext = values[4].doubleValue;
  [self applySticky];
}

- (void)applySticky
{
  if (_stickyTag == 0) {
    return;
  }
  UIView *view = [self rowWithReactTag:_stickyTag];
  if (view == nil) {
    return;
  }
  CGFloat y = MAX([self mainOffset], _stickyFlow);
  if (_stickyNext >= 0) {
    y = MIN(y, _stickyNext - _stickySize);
  }
  CGFloat shift = y - _stickyFlow;
  // A pinned row sits at the viewport edge, over rows created after it: subview order would draw them over it.
  view.layer.zPosition = 1;
  view.transform = _horizontal ? CGAffineTransformMakeTranslation([self rtl] ? -shift : shift, 0) : CGAffineTransformMakeTranslation(0, shift);
}

- (UIView *)rowWithReactTag:(NSInteger)tag
{
  // Fabric component views carry their tag in `tag` (RCTComponentViewRegistry); `reactTag` is only set on paper views.
  for (UIView *view in _scrollView.subviews) {
    if (view.tag == tag) {
      return view;
    }
  }
  return nil;
}

#pragma mark - Shift (an edge correction): the rows moved by the same delta in this batch

- (void)applyShift:(CGFloat)delta
{
  CGFloat target = [self mainOffset] + delta;
  if (_scrollView.isDecelerating) {
    CGFloat velocity = _velocity;
    [self setMainOffset:target];
    [self startMomentum:velocity];
  } else {
    [self setMainOffset:target];
  }
}

- (void)startMomentum:(CGFloat)velocity
{
  if (fabs(velocity) < 10) {
    return;
  }
  _momentumVelocity = velocity;
  _momentumLast = CACurrentMediaTime();
  if (_momentum == nil) {
    _momentum = [CADisplayLink displayLinkWithTarget:self selector:@selector(momentumStep:)];
    [_momentum addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
  }
}

- (void)momentumStep:(CADisplayLink *)link
{
  CFTimeInterval now = CACurrentMediaTime();
  CFTimeInterval dt = now - _momentumLast;
  _momentumLast = now;
  CGFloat max = MAX(0, _contentSize - [self mainViewport]);
  CGFloat next = [self mainOffset] + _momentumVelocity * dt;
  _momentumVelocity *= pow(UIScrollViewDecelerationRateNormal, dt * 1000.0);
  if (next < 0 || next > max || fabs(_momentumVelocity) < 20) {
    [self setMainOffset:MIN(MAX(next, 0), max)];
    [self stopMomentum];
    return;
  }
  [self setMainOffset:next];
}

- (void)stopMomentum
{
  [_momentum invalidate];
  _momentum = nil;
}

#pragma mark - UIScrollViewDelegate

- (double)reportedOffset
{
  return [self reportedForCore:[self mainOffset]];
}

- (double)reportedForCore:(double)core
{
  return (core >= _mapX0 || _mapX0 <= 0) ? core + _mapBias : core * (_mapX0 + _mapBias) / _mapX0;
}

- (double)coreForReported:(double)reported
{
  if (_mapX0 <= 0 || reported >= _mapX0 + _mapBias) {
    return reported - _mapBias;
  }
  const double scale = (_mapX0 + _mapBias) / _mapX0;
  return scale > 0 ? reported / scale : reported;
}

// The offset an app sees: the native content offset, which includes the content inset (RN ScrollView semantics).
// NO when there is no viewport yet to measure a right-to-left offset from.
- (BOOL)appOffset:(double *)out
{
  double offset = [self reportedOffset] - [self mainInset];
  if ([self rtl]) {
    CGFloat width = _scrollView.bounds.size.width;
    if (width <= 0) {
      return NO;
    }
    // Right-to-left, as a horizontal ScrollView reports it: from the content's left edge.
    offset = MAX(0, _contentSize - width - offset);
  }
  *out = offset;
  return YES;
}

- (void)emitScroll:(RCTDirectEventBlock)block
{
  double offset;
  if (block == nil || ![self appOffset:&offset]) {
    return;
  }
  CGSize viewport = _scrollView.bounds.size;
  block(@{
  _scrollingToTop = NO;
    @"contentOffset" : @{@"x" : @(_horizontal ? offset : 0), @"y" : @(_horizontal ? 0 : offset)},
    @"contentSize" : @{@"width" : @(_horizontal ? _contentSize : viewport.width), @"height" : @(_horizontal ? viewport.height : _contentSize)},
    @"layoutMeasurement" : @{@"width" : @(viewport.width), @"height" : @(viewport.height)},
    // Points a millisecond, as ScrollView reports.
    @"velocity" : @{@"x" : @(_horizontal ? _velocity / 1000 : 0), @"y" : @(_horizontal ? 0 : _velocity / 1000)},
    @"target" : self.reactTag,
  });
}

- (void)scrollViewDidScroll:(UIScrollView *)scrollView
{
  CFTimeInterval now = CACurrentMediaTime();
  CGFloat offset = [self mainOffset];
  if (_lastTime > 0 && now > _lastTime) {
    _velocity = (offset - _lastOffset) / (now - _lastTime);
  }
  _lastTime = now;
  _lastOffset = offset;
  [self publishScroll:_velocity];
  [self applySticky];
  double appOffset;
  if (_onOffset != nil && [self appOffset:&appOffset]) {
    _onOffset(_horizontal ? appOffset : 0, _horizontal ? 0 : appOffset);
  }
  // `scrollEventThrottle`: the same 16 ms floor the Android host uses; begin/end and momentum events always go out.
  if (_scrollEventThrottle > 0 && _onScroll != nil &&
      now - _lastScrollDispatch < MAX(0.017, _scrollEventThrottle / 1000.0)) {
    return;
  }
  _lastScrollDispatch = now;
  [self emitScroll:_onScroll];
  [self checkRows];
}

- (void)scrollViewWillBeginDragging:(UIScrollView *)scrollView
{
  _dragging = YES;
  [self stopMomentum];
  [self emitScroll:_onScrollBeginDrag];
}

- (void)scrollViewDidEndDragging:(UIScrollView *)scrollView willDecelerate:(BOOL)decelerate
{
  _dragging = NO;
  [self emitScroll:_onScrollEndDrag];
  if (!decelerate) {
    _velocity = 0;
- (void)animateToTop
{
  [_scrollView setContentOffset:CGPointMake(0, -[self mainInset]) animated:YES];
}

- (void)scrollViewDidEndScrollingAnimation:(UIScrollView *)scrollView
{
  if (_dragging) {
    return;
  }
  if (_scrollingToTop && [self mainOffset] > 0.5) {
    [self animateToTop]; // rows measured on the way moved the end
    return;
  }
  _scrollingToTop = NO;
  _velocity = 0;
  [self publishScroll:0];
  [self emitScroll:_onMomentumScrollEnd];
}

    [self publishScroll:0];
  }
}

- (void)scrollViewWillBeginDecelerating:(UIScrollView *)scrollView
{
  [self emitScroll:_onMomentumScrollBegin];
}

- (void)scrollViewDidEndDecelerating:(UIScrollView *)scrollView
{
  _velocity = 0;
  [self publishScroll:0];
  [self emitScroll:_onMomentumScrollEnd];
}

/**
 * Publishes the offset to the list core. Before the core has placed the first frame the scroll view's own offset is
 * not where the list is (the first offset arrives in the batch that completes it); publishing it would make the core
 * abandon its staged initial jump.
 */
- (void)publishScroll:(CGFloat)velocity
{
  if (!_coreOffsetApplied) {
    return;
  }
  if (sPublishers.publish) sPublishers.publish((int)self.reactTag.integerValue, [self mainOffset], velocity, _dragging ? 1 : 0, MAX(_offsetSeq, MAX(_shiftSeq, _animateSeq)));
}

// The status-bar tap is a jump like any other: the core prepares the start before the offset moves.
- (BOOL)scrollViewShouldScrollToTop:(UIScrollView *)scrollView
{
  _scrollingToTop = YES;
  [self animateToTop];
  return NO;
}

#pragma mark - Taps and long presses (native rows have no JS responder)

- (void)handleTap:(UITapGestureRecognizer *)gesture
{
  if (gesture.state != UIGestureRecognizerStateEnded || _reorderActive) {
    return;
  }
  // The row's Pressable handles the tap through React Native's touch dispatch; the list only dismisses the keyboard
  // (keyboardShouldPersistTaps).
  [self dismissKeyboardForTap];
}

- (void)handleLongPress:(UILongPressGestureRecognizer *)gesture
{
  CGPoint point = [gesture locationInView:_scrollView];
  switch (gesture.state) {
    case UIGestureRecognizerStateBegan:
      if (_reorderable) {
        [self beginReorderAtPoint:point];
      }
      break;
    case UIGestureRecognizerStateChanged:
      if (_reorderActive) {
        [self moveReorderToPoint:point];
      }
      break;
    case UIGestureRecognizerStateEnded:
      if (_reorderActive) {
        [self endReorder:NO];
      }
      break;
    case UIGestureRecognizerStateCancelled:
    case UIGestureRecognizerStateFailed:
      if (_reorderActive) {
        [self endReorder:YES];
      }
      break;
    default:
      break;
  }
}

#pragma mark - Drag to reorder

- (UIView *)rowAtPoint:(CGPoint)point
{
  for (UIView *view in _scrollView.subviews.reverseObjectEnumerator) {
    if (!view.hidden && CGRectContainsPoint(view.frame, point)) {
      return view;
    }
  }
  return nil;
}

- (void)beginReorderAtPoint:(CGPoint)point
{
  UIView *view = [self rowAtPoint:point];
  if (view == nil || view.tag == 0 || !sPublishers.publishDrag || !sPublishers.dragStatus) {
    return;
  }
  sPublishers.publishDrag((int)self.reactTag.integerValue, 1, (uint64_t)view.tag, 0, 0);
  [self awaitLiftOfView:view atPoint:point frames:0 gesture:_longPress];
}

// The core decides whether the row can be lifted (a locked row cannot); the row is lifted once it says so.
- (void)awaitLiftOfView:(UIView *)view atPoint:(CGPoint)point frames:(int)frames gesture:(UILongPressGestureRecognizer *)gesture
{
  const BOOL held = gesture.state == UIGestureRecognizerStateBegan || gesture.state == UIGestureRecognizerStateChanged;
  if (!held) {
    sPublishers.publishDrag((int)self.reactTag.integerValue, 4, (uint64_t)view.tag, 0, 0);
    return;
  }
  const int status = sPublishers.dragStatus((int)self.reactTag.integerValue);
  if (status == 1 || status == 3) {
    [self liftView:view atPoint:point free:status == 3];
  } else if (status == 0 && frames < 30) {
    __weak RCTLoomListView *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.008 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      [weakSelf awaitLiftOfView:view atPoint:point frames:frames + 1 gesture:gesture];
    });
  }
}

- (void)liftView:(UIView *)view atPoint:(CGPoint)point free:(BOOL)free
{
  _reorderActive = YES;
  _dragView = view;
  _dragStartContent = _horizontal ? [self contentX:point.x] : point.y;
  _dragStartCross = _horizontal ? point.y : point.x;
  _dragCenter = _horizontal ? [self contentX:CGRectGetMidX(view.frame)] : CGRectGetMidY(view.frame);
  _dragCenterCross = _horizontal ? CGRectGetMidY(view.frame) : CGRectGetMidX(view.frame);
  _dragFinger = _dragStartContent;
  _dragFingerCross = _dragStartCross;
  _dragFree = free;
  _dragGroup = sPublishers.dragGroup ? sPublishers.dragGroup((int)self.reactTag.integerValue) : 0;
  _grab = CGPointMake(point.x - view.frame.origin.x, point.y - view.frame.origin.y);
  view.layer.zPosition = 10;
  // The drag owns the touch until it ends; scrolling is the core's own command while it lasts.
  _scrollView.panGestureRecognizer.enabled = NO;
  _dragLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(dragFrameStep:)];
  [_dragLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

// A new slot arrives as a layout: the transform follows it each frame so the row stays under the finger.
- (void)dragFrameStep:(CADisplayLink *)link
{
  [self applyDragTransform];
}

- (void)moveReorderToPoint:(CGPoint)point
{
  _dragFinger = _horizontal ? [self contentX:point.x] : point.y;
  _dragFingerCross = _horizontal ? point.y : point.x;
  [self applyDragTransform];
  if (_dragGroup != 0) {
    [self routeToListAtWindowPoint:[_scrollView convertPoint:point toView:nil]];
  }
  [self publishDragCenter];
  [self updateAutoScroll:point];
}

- (void)applyDragTransform
{
  if (_dragView == nil) {
    return;
  }
  // `center` is the layout position: `frame` already carries the transform this sets.
  const CGPoint at = _dragView.center;
  CGFloat main = _dragCenter + (_dragFinger - _dragStartContent) - (_horizontal ? [self contentX:at.x] : at.y);
  if ([self rtl]) {
    main = -main;
  }
  CGFloat cross = 0;
  if (_dragFree) {
    cross = _dragCenterCross + (_dragFingerCross - _dragStartCross) - (_horizontal ? at.y : at.x);
  }
  _dragView.transform = _horizontal ? CGAffineTransformMakeTranslation(main, cross) : CGAffineTransformMakeTranslation(cross, main);
}

- (void)publishDragCenter
{
  if (_dragView == nil || _hover != nil) {
    return;
  }
  if (sPublishers.publishDrag) sPublishers.publishDrag((int)self.reactTag.integerValue, _dragGroup != 0 ? 6 : 2, (uint64_t)_dragView.tag, _dragCenter + (_dragFinger - _dragStartContent), _dragCenterCross + (_dragFree ? _dragFingerCross - _dragStartCross : 0));
}

/** Autoscroll near the edges, faster the closer the finger is to them (the Android host's 15% band and cap). */
- (void)updateAutoScroll:(CGPoint)point
{
  CGFloat viewport = [self mainViewport];
  CGFloat position = (_horizontal ? [self contentX:point.x] : point.y) - [self mainOffset];
  CGFloat edge = viewport * 0.15;
  if (position < edge) {
    _autoScroll = -((edge - position) / edge) * 18.0;
  } else if (position > viewport - edge) {
    _autoScroll = ((position - (viewport - edge)) / edge) * 18.0;
  } else {
    _autoScroll = 0;
  }
  if (_autoScroll != 0 && _reorderLink == nil) {
    _reorderLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(reorderAutoScrollStep:)];
    [_reorderLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
  } else if (_autoScroll == 0 && _reorderLink != nil) {
    [_reorderLink invalidate];
    _reorderLink = nil;
  }
}

- (void)reorderAutoScrollStep:(CADisplayLink *)link
{
  if (!_reorderActive || _autoScroll == 0) {
    return;
  }
  CGFloat max = MAX(0, _contentSize - [self mainViewport]);
  CGFloat next = MIN(MAX([self mainOffset] + _autoScroll, 0), max);
  CGFloat applied = next - [self mainOffset];
  if (applied == 0) {
    return;
  }
  [self setMainOffset:next];
  // The dragged row stays under the finger while the content moves.
  _dragFinger += applied;
  [self applyDragTransform];
  [self publishDragCenter];
}

- (void)endReorder:(BOOL)cancelled
{
  UIView *view = _dragView;
  if (view == nil) {
    return;
  }
  _dragView = nil;
  _reorderActive = NO;
  _autoScroll = 0;
  [_reorderLink invalidate];
  _reorderLink = nil;
  [_dragLink invalidate];
  _dragLink = nil;
  _scrollView.panGestureRecognizer.enabled = YES;
  RCTLoomListView *target = _hover;
  _hover = nil;
  if (target != nil) {
    if (cancelled) {
      [target foreignLeft:(int)self.reactTag.integerValue];
    } else {
      [target foreignDrop];
    }
    [self dropProxy:!cancelled];
    view.hidden = NO;
  }
  _proxyCache = nil;
  [UIView animateWithDuration:0.16
                   animations:^{
                     view.transform = CGAffineTransformIdentity;
                   }
                   completion:^(BOOL finished) {
                     view.layer.zPosition = 0;
                   }];
  if (sPublishers.publishDrag) sPublishers.publishDrag((int)self.reactTag.integerValue, cancelled ? 4 : (target != nil ? 8 : 3), (uint64_t)view.tag, 0, 0);
}

#pragma mark - Cross-list drag

- (RCTLoomListView *)listAtWindowPoint:(CGPoint)point
{
  RCTLoomListView *best = nil;
  CGFloat bestArea = CGFLOAT_MAX;
  for (RCTLoomListView *candidate in sLiveLists) {
    if (candidate.window == nil || candidate.hidden || !sPublishers.dragGroup ||
        sPublishers.dragGroup((int)candidate.reactTag.integerValue) != _dragGroup) {
      continue;
    }
    const CGRect rect = [candidate convertRect:candidate.bounds toView:nil];
    if (!CGRectContainsPoint(rect, point)) {
      continue;
    }
    const CGFloat area = rect.size.width * rect.size.height;
    if (area < bestArea) {
      best = candidate;
      bestArea = area;
    }
  }
  return best;
}

- (void)routeToListAtWindowPoint:(CGPoint)point
{
  RCTLoomListView *over = [self listAtWindowPoint:point];
  RCTLoomListView *target = over == self ? nil : over;
  if (target != _hover) {
    if (_hover != nil) {
      [_hover foreignLeft:(int)self.reactTag.integerValue];
      [self dropProxy:NO];
      _dragView.hidden = NO;
      _hover = nil;
    }
    if (target != nil) {
      _hover = target;
      sPublishers.publishDrag((int)self.reactTag.integerValue, 5, (uint64_t)_dragView.tag, 0, 0);
      UIView *picture = _proxyCache ?: [_dragView snapshotViewAfterScreenUpdates:NO];
      _proxyCache = picture;
      picture.alpha = 1;
      picture.userInteractionEnabled = NO;
      [self.window addSubview:picture];
      _proxy = picture;
      _dragView.hidden = YES;
    }
  }
  if (_hover == nil) {
    return;
  }
  _proxy.frame = CGRectMake(point.x - _grab.x, point.y - _grab.y, _dragView.bounds.size.width, _dragView.bounds.size.height);
  [_hover foreignHoverFrom:(int)self.reactTag.integerValue windowPoint:point grab:_grab size:_dragView.bounds.size];
}

- (void)dropProxy:(BOOL)fade
{
  UIView *picture = _proxy;
  _proxy = nil;
  if (!fade) {
    [picture removeFromSuperview];
    return;
  }
  [UIView animateWithDuration:0.16 animations:^{ picture.alpha = 0; } completion:^(BOOL finished) { [picture removeFromSuperview]; }];
}

- (void)foreignHoverFrom:(int)source windowPoint:(CGPoint)point grab:(CGPoint)grab size:(CGSize)size
{
  _foreignSource = source;
  _foreignWindowPoint = point;
  _foreignGrab = grab;
  _foreignSize = size;
  [self publishForeign:1];
  const CGFloat viewport = [self mainViewport];
  const CGPoint inView = [self convertPoint:point fromView:nil];
  const CGFloat local = _horizontal ? ([self rtl] ? viewport - inView.x : inView.x) : inView.y;
  const CGFloat edge = viewport * 0.15;
  _foreignScroll = local < edge ? -((edge - local) / edge) * 18.0 : (local > viewport - edge ? ((local - (viewport - edge)) / edge) * 18.0 : 0);
  if (_foreignScroll != 0 && _foreignLink == nil) {
    _foreignLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(foreignScrollStep:)];
    [_foreignLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
  }
}

- (void)foreignScrollStep:(CADisplayLink *)link
{
  if (_foreignSource == 0 || _foreignScroll == 0) {
    [link invalidate];
    _foreignLink = nil;
    return;
  }
  const CGFloat max = MAX(0, _contentSize - [self mainViewport]);
  [self setMainOffset:MIN(MAX([self mainOffset] + _foreignScroll, 0), max)];
  [self publishForeign:1];
}

- (void)publishForeign:(int)op
{
  if (!sPublishers.publishForeign) {
    return;
  }
  const CGPoint local = [_scrollView convertPoint:_foreignWindowPoint fromView:nil];
  const CGFloat main = _horizontal ? _foreignSize.width : _foreignSize.height;
  const CGFloat cross = _horizontal ? _foreignSize.height : _foreignSize.width;
  const CGFloat rowMain = _horizontal ? [self contentX:local.x - _foreignGrab.x + main / 2] : local.y - _foreignGrab.y + main / 2;
  const CGFloat rowCross = (_horizontal ? local.y - _foreignGrab.y : local.x - _foreignGrab.x) + cross / 2;
  sPublishers.publishForeign((int)self.reactTag.integerValue, op, _foreignSource, main, rowMain, rowCross);
}

- (void)foreignLeft:(int)source
{
  _foreignScroll = 0;
  [_foreignLink invalidate];
  _foreignLink = nil;
  if (sPublishers.publishForeign) sPublishers.publishForeign((int)self.reactTag.integerValue, 2, source, 0, 0, 0);
  _foreignSource = 0;
}

- (void)foreignDrop
{
  _foreignScroll = 0;
  [_foreignLink invalidate];
  _foreignLink = nil;
  [self publishForeign:3];
  _foreignSource = 0;
}

#pragma mark - Accessibility

- (BOOL)accessibilityScroll:(UIAccessibilityScrollDirection)direction
{
  CGFloat step = [self mainViewport] * 0.75;
  CGFloat delta = (direction == UIAccessibilityScrollDirectionDown || direction == UIAccessibilityScrollDirectionRight) ? step : -step;
  CGFloat max = MAX(0, _contentSize - [self mainViewport]);
  CGFloat target = MIN(MAX([self mainOffset] + delta, 0), max);
  [_scrollView setContentOffset:_horizontal ? CGPointMake([self mirroredOffsetX:target], 0) : CGPointMake(0, target) animated:YES];
  return YES;
}

- (void)willMoveToWindow:(UIWindow *)newWindow
{
  // A host that goes away mid-drag must not leave the core in an overlay: the app never receives the drop.
  if (newWindow == nil && _reorderActive) {
    [self endReorder:YES];
  }
  if (newWindow == nil) {
    // A display link retains its target: one left running keeps this view alive and ticking after it left the window.
    [self stopMomentum];
    _foreignScroll = 0;
    [_foreignLink invalidate];
    _foreignLink = nil;
  }
  if (sLiveLists == nil) {
    sLiveLists = [NSHashTable weakObjectsHashTable];
  }
  if (newWindow != nil) {
    [sLiveLists addObject:self];
  } else {
    [sLiveLists removeObject:self];
  }
  [super willMoveToWindow:newWindow];
}

- (void)dealloc
{
  [self stopMomentum];
  [_reorderLink invalidate];
  [_dragLink invalidate];
  [_foreignLink invalidate];
}

@end
