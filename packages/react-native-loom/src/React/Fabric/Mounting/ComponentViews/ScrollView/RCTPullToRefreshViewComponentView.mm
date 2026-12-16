/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTPullToRefreshViewComponentView.h"

#import <react/renderer/components/FBReactNativeSpec/ComponentDescriptors.h>
#import <react/renderer/components/FBReactNativeSpec/EventEmitters.h>
#import <react/renderer/components/FBReactNativeSpec/Props.h>
#import <react/renderer/components/FBReactNativeSpec/RCTComponentViewHelpers.h>

#import <React/RCTConversions.h>
#import <React/RCTRefreshableProtocol.h>
#import <React/RCTScrollViewComponentView.h>

#import "RCTFabricComponentsPlugins.h"

using namespace facebook::react;

@interface RCTPullToRefreshViewComponentView () <RCTPullToRefreshViewViewProtocol, RCTRefreshableProtocol>
@end

#if TARGET_OS_TV

@implementation RCTPullToRefreshViewComponentView

- (void)setNativeRefreshing:(BOOL)refreshing
{
}

- (void)setRefreshing:(BOOL)refreshing
{
}

@end

#else

@implementation RCTPullToRefreshViewComponentView {
  UIRefreshControl *_refreshControl;
  RCTScrollViewComponentView *__weak _scrollViewComponentView;
  /*
   * Deferred props: updateProps runs during the Create mount mutation, before
   * _attach puts the control on the scroll view, and writes to a detached
   * UIRefreshControl are hazardous:
   *
   * - tintColor: writing it to a detached control permanently suppresses the
   *   pull-to-refresh trigger haptic on iOS 17.4+
   *   (https://github.com/facebook/react-native/issues/43388).
   *
   * - progressViewOffset (the bounds.origin shift): on iOS 26 the control's
   *   _UIRefreshControlModernContentView positions itself at whatever
   *   bounds.origin it observes when it is CREATED - at insertion into the
   *   scroll view, or earlier if a pre-attach property write materializes it -
   *   and keeps that y forever (width tracks, y never re-pins; verified via
   *   on-device frame logging, Aug 2026). A pre-attach shift is therefore
   *   baked into the content view's own frame and cancelled exactly, hiding
   *   the spinner. Applied post-attach, the content view has already been
   *   created at origin 0 and the same bounds shift works as intended.
   *
   * Both props are parked here and applied only once the control is inside
   * the scroll view.
   */
  UIColor *_pendingTintColor;
  BOOL _hasPendingTintColor;
  CGFloat _pendingProgressViewOffset;
  BOOL _hasPendingProgressViewOffset;
  // This variable keeps track of whether the view is recycled or not. Once the view is recycled, the component
  // creates a new instance of UIRefreshControl, resetting the native props to the default values.
  // However, when recycling, we are keeping around the old _props. The flag is used to force the application
  // of the current props to the newly created UIRefreshControl the first time that updateProps is called.
  BOOL _recycled;
}

- (instancetype)initWithFrame:(CGRect)frame
{
  if (self = [super initWithFrame:frame]) {
    // This view is not designed to be visible, it only serves UIViewController-like purpose managing
    // attaching and detaching of a pull-to-refresh view to a scroll view.
    // The pull-to-refresh view is not a subview of this view.
    self.hidden = YES;
    _props = PullToRefreshViewShadowNode::defaultSharedProps();
    _recycled = NO;
    [self _initializeUIRefreshControl];
  }

  return self;
}

- (void)_initializeUIRefreshControl
{
  _refreshControl = [UIRefreshControl new];
  [_refreshControl addTarget:self
                      action:@selector(handleUIControlEventValueChanged)
            forControlEvents:UIControlEventValueChanged];
}

#pragma mark - RCTComponentViewProtocol

+ (ComponentDescriptorProvider)componentDescriptorProvider
{
  return concreteComponentDescriptorProvider<PullToRefreshViewComponentDescriptor>();
}

// Recycled instances get all props force-applied in updateProps, which runs
// before the new UIRefreshControl is inserted into the scroll view hierarchy;
// touching the control that early suppresses the pull-to-refresh haptic on
// iOS 17.4+ (react-native#43388). Opting out of recycling keeps every mount on
// the untouched-before-attach path. Refresh controls are rare and cheap, so
// losing recycling for them is negligible.
+ (BOOL)shouldBeRecycled
{
  return NO;
}

- (void)prepareForRecycle
{
  [super prepareForRecycle];
  _scrollViewComponentView = nil;
  _pendingTintColor = nil;
  _hasPendingTintColor = NO;
  _pendingProgressViewOffset = 0;
  _hasPendingProgressViewOffset = NO;
  [self _initializeUIRefreshControl];
  _recycled = YES;
}

- (void)updateProps:(const Props::Shared &)props oldProps:(const Props::Shared &)oldProps
{
  const auto &oldConcreteProps = static_cast<const PullToRefreshViewProps &>(*_props);
  const auto &newConcreteProps = static_cast<const PullToRefreshViewProps &>(*props);

  if (_recycled || newConcreteProps.tintColor != oldConcreteProps.tintColor) {
    // Deferred until the control is inside the scroll view (#43388).
    [self _updateTintColor:RCTUIColorFromSharedColor(newConcreteProps.tintColor)];
  }

  if (_recycled || newConcreteProps.progressViewOffset != oldConcreteProps.progressViewOffset) {
    [self _updateProgressViewOffset:newConcreteProps.progressViewOffset];
  }

  BOOL needsUpdateTitle = NO;

  if (_recycled || newConcreteProps.title != oldConcreteProps.title) {
    needsUpdateTitle = YES;
  }

  if (_recycled || newConcreteProps.titleColor != oldConcreteProps.titleColor) {
    needsUpdateTitle = YES;
  }

  [super updateProps:props oldProps:oldProps];

  if (_recycled || needsUpdateTitle) {
    [self _updateTitle];
  }

  // All prop updates must happen above the call to begin refreshing, or else _refreshControl will ignore the updates
  if (_recycled || newConcreteProps.refreshing != oldConcreteProps.refreshing) {
    if (newConcreteProps.refreshing) {
      [self beginRefreshingProgrammatically];
    } else {
      [_refreshControl endRefreshing];
    }
  }

  if (_recycled || newConcreteProps.zIndex != oldConcreteProps.zIndex) {
    _refreshControl.layer.zPosition = newConcreteProps.zIndex.value_or(0);
  }

  _recycled = NO;
}

#pragma mark -

- (void)handleUIControlEventValueChanged
{
  static_cast<const PullToRefreshViewEventEmitter &>(*_eventEmitter).onRefresh({});
}

- (void)_updateProgressViewOffset:(Float)progressViewOffset
{
  _pendingProgressViewOffset = progressViewOffset;
  _hasPendingProgressViewOffset = YES;
  // Applies immediately for runtime changes while the control is attached;
  // pre-attach sets wait until the control is inside the scroll view (see the
  // _pendingProgressViewOffset declaration).
  [self _applyPendingProgressViewOffsetIfPossible];
  if (_hasPendingProgressViewOffset) {
    [self setNeedsLayout];
  }
}

- (void)_applyPendingProgressViewOffsetIfPossible
{
  if (!_hasPendingProgressViewOffset || ![_refreshControl.superview isKindOfClass:[UIScrollView class]]) {
    return;
  }
  _refreshControl.bounds = CGRectMake(
      _refreshControl.bounds.origin.x,
      -_pendingProgressViewOffset,
      _refreshControl.bounds.size.width,
      _refreshControl.bounds.size.height);
  _hasPendingProgressViewOffset = NO;
}

- (void)_updateTintColor:(UIColor *)tintColor
{
  _pendingTintColor = tintColor;
  _hasPendingTintColor = YES;
  // Applies immediately for runtime changes while the control is attached;
  // pre-attach sets wait until the control is inside the scroll view.
  [self _applyPendingTintColorIfPossible];
  if (_hasPendingTintColor) {
    [self setNeedsLayout];
  }
}

- (void)_applyPendingTintColorIfPossible
{
  if (!_hasPendingTintColor || ![_refreshControl.superview isKindOfClass:[UIScrollView class]]) {
    return;
  }
  _refreshControl.tintColor = _pendingTintColor;
  _pendingTintColor = nil;
  _hasPendingTintColor = NO;
}

- (void)_updateTitle
{
  const auto &concreteProps = static_cast<const PullToRefreshViewProps &>(*_props);

  if (concreteProps.title.empty()) {
    // Avoid touching the control when there is nothing to clear - writing
    // attributedTitle (even nil) before the control is in the scroll view
    // hierarchy can suppress the pull-to-refresh haptic (#43388).
    if (_refreshControl.attributedTitle != nil) {
      _refreshControl.attributedTitle = nil;
    }
    return;
  }

  NSMutableDictionary *attributes = [NSMutableDictionary dictionary];
  if (concreteProps.titleColor) {
    attributes[NSForegroundColorAttributeName] = RCTUIColorFromSharedColor(concreteProps.titleColor);
  }

  _refreshControl.attributedTitle =
      [[NSAttributedString alloc] initWithString:RCTNSStringFromString(concreteProps.title) attributes:attributes];
}

#pragma mark - Attaching & Detaching

- (void)layoutSubviews
{
  [super layoutSubviews];

  /*
   * Fallback for the pending props: _attach applies them right after the
   * refreshControl assignment (insertion is synchronous there on current iOS),
   * but should UIKit ever defer the insertion to a later layout pass, re-arm
   * and retry until the control is actually inside the scroll view.
   */
  [self _applyPendingTintColorIfPossible];
  [self _applyPendingProgressViewOffsetIfPossible];
  if ((_hasPendingTintColor || _hasPendingProgressViewOffset) && _scrollViewComponentView != nil) {
    [self setNeedsLayout];
  }

  // Attempts to begin refreshing before the initial layout are ignored by _refreshControl. So if the control is
  // refreshing when mounted, we need to call beginRefreshing in layoutSubviews or it won't work.
  if (self.window) {
    const auto &concreteProps = static_cast<const PullToRefreshViewProps &>(*_props);

    if (concreteProps.refreshing) {
      [self beginRefreshingProgrammatically];
    }
  }
}

- (void)didMoveToSuperview
{
  [super didMoveToSuperview];
  if (self.superview) {
    [self _attach];
  } else {
    [self _detach];
  }
}

- (void)_attach
{
  if (_scrollViewComponentView) {
    [self _detach];
  }

  _scrollViewComponentView = [RCTScrollViewComponentView findScrollViewComponentViewForView:self];
  if (!_scrollViewComponentView) {
    return;
  }

  if (@available(macCatalyst 13.1, *)) {
    _scrollViewComponentView.scrollView.refreshControl = _refreshControl;

    // This ensures that layoutSubviews is called. Without this, recycled instances won't refresh on mount
    [self setNeedsLayout];

    /*
     * The assignment above inserts the control (and creates its content view)
     * synchronously on current iOS - verified via frame logging - so the
     * pending props can be applied immediately. layoutSubviews is the fallback
     * if insertion is ever deferred.
     */
    [self _applyPendingTintColorIfPossible];
    [self _applyPendingProgressViewOffsetIfPossible];
  }
}

- (void)_detach
{
  if (!_scrollViewComponentView) {
    return;
  }

  // iOS requires to end refreshing before unmounting.
  [_refreshControl endRefreshing];

  if (@available(macCatalyst 13.1, *)) {
    _scrollViewComponentView.scrollView.refreshControl = nil;
  }
  _scrollViewComponentView = nil;
}

- (void)beginRefreshingProgrammatically
{
  if (!_scrollViewComponentView) {
    return;
  }

  // When refreshing programmatically (i.e. without pulling down), we must explicitly adjust the ScrollView content
  // offset, or else the _refreshControl won't be visible
  if (!_refreshControl.isRefreshing) {
    UIScrollView *scrollView = _scrollViewComponentView.scrollView;
    CGPoint offset = {scrollView.contentOffset.x, scrollView.contentOffset.y - _refreshControl.frame.size.height};
    [scrollView setContentOffset:offset];
    [_refreshControl beginRefreshing];
  }
}

#pragma mark - Native commands

- (void)handleCommand:(const NSString *)commandName args:(const NSArray *)args
{
  RCTPullToRefreshViewHandleCommand(self, commandName, args);
}

- (void)setNativeRefreshing:(BOOL)refreshing
{
  if (refreshing) {
    [self beginRefreshingProgrammatically];
  } else {
    [_refreshControl endRefreshing];
  }
}

#pragma mark - RCTRefreshableProtocol

- (void)setRefreshing:(BOOL)refreshing
{
  [self setNativeRefreshing:refreshing];
}

#pragma mark -

- (NSString *)componentViewName_DO_NOT_USE_THIS_IS_BROKEN
{
  return @"RefreshControl";
}

@end

#endif

Class<RCTComponentViewProtocol> RCTPullToRefreshViewCls(void)
{
  return RCTPullToRefreshViewComponentView.class;
}
