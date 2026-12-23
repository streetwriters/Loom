/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTLoomListComponentView.h"

#import <React/RCTComponentViewFactory.h>
#import "RCTLoomListView.h"
#import <React/UIView+React.h>

#import <react/renderer/components/view/ConcreteViewShadowNode.h>
#import <react/renderer/components/view/ViewEventEmitter.h>
#import <react/renderer/core/ConcreteComponentDescriptor.h>
#import <react/utils/FollyConvert.h>

#import "LoomListViewProps.h"
#import <react/renderer/loom/list/LoomListC.h>
#if LOOM_RENDERER
#import <react/renderer/loom/core/LoomInteraction.h>
#import <react/renderer/loom/core/LoomSources.h>
#endif

using namespace facebook::react;

namespace facebook::react {

void loomRegisterLists();

// A ComponentName is a pointer to an array with linkage: a string literal cannot be a template argument.
extern const char LoomListViewComponentName[];
const char LoomListViewComponentName[] = "LoomListView";

namespace {

using LoomListViewShadowNode = ConcreteViewShadowNode<LoomListViewComponentName, LoomListViewProps, ViewEventEmitter>;
using LoomListViewComponentDescriptor = ConcreteComponentDescriptor<LoomListViewShadowNode>;

} // namespace

} // namespace facebook::react

@implementation RCTLoomListComponentView {
  /** The LoomList scroll host (the same view the view-manager path used): the UIScrollView is inside it. */
  RCTLoomListView *_host;
}

+ (ComponentDescriptorProvider)componentDescriptorProvider
{
  return concreteComponentDescriptorProvider<LoomListViewComponentDescriptor>();
}

+ (void)load
{
  // Registers the descriptor provider under "LoomListView" with the factory Loom's descriptor registry is built from.
  [RCTComponentViewFactory.currentComponentViewFactory registerComponentViewClass:self];
  loomRegisterLists();
  RCTLoomListSetPublishers({LoomListPublish, LoomListPublishDrag, LoomListPublishRefresh, LoomListDragStatus, LoomListDragGroup, LoomListPublishForeign});
}

- (instancetype)initWithFrame:(CGRect)frame
{
  if (self = [super initWithFrame:frame]) {
    _props = LoomListViewShadowNode::defaultSharedProps();
    [self setupHost];
    self.clipsToBounds = YES;
  }
  return self;
}

/** Creates the scroll host and wires its scroll events to this component view's emitter. */
- (void)setupHost
{
  _host = [RCTLoomListView new];
  _host.loomHold = YES; // held until the core's first complete frame
  _host.frame = self.bounds;
  _host.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  [self addSubview:_host];
  __weak RCTLoomListComponentView *weakSelf = self;
#if LOOM_RENDERER
  _host.onOffset = ^(double x, double y) {
    RCTLoomListComponentView *strongSelf = weakSelf;
    if (strongSelf != nil) {
      facebook::react::loom::reportScroll((facebook::react::Tag)strongSelf.tag, x, y);
    }
  };
#endif
  _host.onScroll = ^(NSDictionary *payload) {
    [weakSelf dispatch:@"topScroll" payload:payload];
  };
  _host.onScrollBeginDrag = ^(NSDictionary *payload) {
    [weakSelf dispatch:@"topScrollBeginDrag" payload:payload];
  };
  _host.onScrollEndDrag = ^(NSDictionary *payload) {
    [weakSelf dispatch:@"topScrollEndDrag" payload:payload];
  };
  _host.onMomentumScrollBegin = ^(NSDictionary *payload) {
    [weakSelf dispatch:@"topMomentumScrollBegin" payload:payload];
  };
  _host.onMomentumScrollEnd = ^(NSDictionary *payload) {
    [weakSelf dispatch:@"topMomentumScrollEnd" payload:payload];
  };
}

- (void)dispatch:(NSString *)name payload:(NSDictionary *)payload
{
  if (_eventEmitter == nullptr) {
    return;
  }
  static_cast<const ViewEventEmitter &>(*_eventEmitter)
      .dispatchEvent(std::string(name.UTF8String), facebook::react::convertIdToFollyDynamic(payload));
}

- (void)updateProps:(const Props::Shared &)props oldProps:(const Props::Shared &)oldProps
{
  const auto &newProps = *std::static_pointer_cast<const LoomListViewProps>(props);
  // The scroll host publishes to the list core by tag: it is a plain UIView, so it takes this component view's tag.
  _host.reactTag = @(self.tag);
  _host.horizontal = newProps.horizontal;
  _host.scrollEnabled = newProps.scrollEnabled;
  _host.showsIndicator = newProps.showsIndicator;
  _host.bounces = newProps.bounces;
  _host.reorderable = newProps.reorderable;
  // The ScrollView surface: snapping, paging, deceleration, insets and the keyboard.
  _host.snapToInterval = newProps.snapToInterval;
  _host.snapToItems = newProps.snapToItems;
  if (newProps.hasSnapToOffsets) {
    NSMutableArray<NSNumber *> *offsets = [NSMutableArray arrayWithCapacity:newProps.snapToOffsets.size()];
    for (const double value : newProps.snapToOffsets) {
      [offsets addObject:@(value)];
    }
    _host.snapToOffsets = offsets;
  }
  _host.snapToAlignment = newProps.snapToAlignment;
  _host.pagingEnabled = newProps.pagingEnabled;
  _host.decelerationRate = newProps.decelerationRate;
  _host.keyboardDismissMode =
      newProps.keyboardDismissModePresent ? @(newProps.keyboardDismissMode.c_str()) : nil;
  _host.keyboardShouldPersistTaps = @(newProps.keyboardShouldPersistTaps.c_str());
  _host.scrollEventThrottle = newProps.scrollEventThrottle;
  if (newProps.hasContentInset) {
    _host.contentInset = UIEdgeInsetsMake(
        newProps.contentInset[0], newProps.contentInset[1], newProps.contentInset[2], newProps.contentInset[3]);
  }
  if (newProps.hasScrollIndicatorInsets) {
    _host.scrollIndicatorInsets = UIEdgeInsetsMake(
        newProps.scrollIndicatorInsets[0],
        newProps.scrollIndicatorInsets[1],
        newProps.scrollIndicatorInsets[2],
        newProps.scrollIndicatorInsets[3]);
  }
  if (newProps.contentInsetAdjustmentBehaviorPresent) {
    _host.contentInsetAdjustmentBehavior = @(newProps.contentInsetAdjustmentBehavior.c_str());
  }
  if (newProps.automaticallyAdjustContentInsetsPresent) {
    _host.automaticallyAdjustContentInsets = newProps.automaticallyAdjustContentInsets;
  }
  // The loom fields are one-way writes from the list core; a JS commit reparses them from the JS-side tree without
  // them, so apply only what this update carries (LoomListViewProps has*).
  if (newProps.hasContentSize) {
    _host.loomContentSize = newProps.contentSize;
  }
  if (newProps.hasMap) {
    _host.loomMap = @[ @(newProps.map[0]), @(newProps.map[1]) ];
  }
  if (newProps.hasOffset) {
    _host.loomOffset = @[ @(newProps.offset[0]), @(newProps.offset[1]) ];
  }
  if (newProps.hasShift) {
    _host.loomShift = @[ @(newProps.shift[0]), @(newProps.shift[1]) ];
  }
  if (newProps.hasAnimateTo) {
    _host.loomAnimateTo = @[ @(newProps.animateTo[0]), @(newProps.animateTo[1]) ];
  }
  if (newProps.hasSticky) {
    NSMutableArray<NSNumber *> *sticky = [NSMutableArray arrayWithCapacity:newProps.sticky.size()];
    for (const double value : newProps.sticky) {
      [sticky addObject:@(value)];
    }
    _host.loomSticky = sticky;
  }
  if (newProps.hasHold) {
    _host.loomHold = newProps.hold;
  }
  if (newProps.hasRowChecks) {
    NSMutableArray<NSArray<NSNumber *> *> *rows =
        [NSMutableArray arrayWithCapacity:newProps.rowChecks.size()];
    for (const auto& row : newProps.rowChecks) {
      [rows addObject:@[ @(row[0]), @(row[1]), @(row[2]), @(row[3]), @(row[4]) ]];
    }
    _host.loomRows = rows;
  }
  if (newProps.hasBlankPx) {
    _host.loomBlank = newProps.blankPx;
  }
  _host.loomRefresh = newProps.refresh;
  _host.loomRefreshing = newProps.refreshing;
  _host.loomRefreshTint = newProps.refreshTint.empty() ? nil : @(newProps.refreshTint.c_str());
  _host.loomRefreshTitle = newProps.refreshTitle.empty() ? nil : @(newProps.refreshTitle.c_str());
  _host.loomRefreshTitleColor = newProps.refreshTitleColor.empty() ? nil : @(newProps.refreshTitleColor.c_str());
  [super updateProps:props oldProps:oldProps];
}

- (void)updateLayoutMetrics:(const LayoutMetrics &)layoutMetrics oldLayoutMetrics:(const LayoutMetrics &)oldLayoutMetrics
{
  [super updateLayoutMetrics:layoutMetrics oldLayoutMetrics:oldLayoutMetrics];
  _host.loomRtl = layoutMetrics.layoutDirection == LayoutDirection::RightToLeft;
}

- (void)layoutSubviews
{
  [super layoutSubviews];
  _host.frame = self.bounds;
}

#pragma mark - Children live in the scroll view

- (void)mountChildComponentView:(UIView<RCTComponentViewProtocol> *)childComponentView index:(NSInteger)index
{
  [_host insertReactSubview:childComponentView atIndex:index];
}

- (void)unmountChildComponentView:(UIView<RCTComponentViewProtocol> *)childComponentView index:(NSInteger)index
{
  [_host removeReactSubview:childComponentView];
}

- (void)prepareForRecycle
{
  // Sequence numbers (offset/shift/animate) restart with every mount's list core, so the host must not keep them.
  [_host removeFromSuperview];
  _host = nil;
  [self setupHost];
  [super prepareForRecycle];
}

@end
