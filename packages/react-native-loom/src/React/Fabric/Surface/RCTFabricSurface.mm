/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTFabricSurface.h"

#import <atomic>
#import <mutex>

#import <React/RCTAssert.h>
#import <React/RCTConstants.h>
#import <React/RCTConversions.h>
#import <React/RCTI18nUtil.h>
#import <React/RCTMountingManager.h>
#import <React/RCTSurfaceDelegate.h>
#import <React/RCTSurfaceRootView.h>
#import <React/RCTSurfaceTouchHandler.h>
#import <React/RCTSurfaceView+Internal.h>
#import <React/RCTSurfaceView.h>
#import <React/RCTUIManagerUtils.h>
#import <React/RCTUtils.h>
#if LOOM_RENDERER
#import <react/renderer/loom/binding/LoomBinding.h>
#endif
#import <react/renderer/core/ReactRootViewTagGenerator.h>
#import <react/renderer/mounting/MountingCoordinator.h>
#import <react/utils/FollyConvert.h>

#import "RCTSurfacePresenter.h"

#if LOOM_RENDERER
// Implemented by RCTSurfacePresenter: applies the direct renderer batches that arrived before this
// surface's root view existed (a snapshot replay started at registerSurface time).
@interface RCTSurfacePresenter (LoomEarlyReplay)
- (void)loomFlushDirectBatchesAwaitingRootForSurface:(facebook::react::SurfaceId)surfaceId;
@end
#endif

using namespace facebook::react;

@implementation RCTFabricSurface {
  __weak RCTSurfacePresenter *_surfacePresenter;

  // `SurfaceHandler` is a thread-safe object, so we don't need additional synchronization.
  // Objective-C++ classes cannot have instance variables without default constructors,
  // hence we wrap a value into `optional` to workaround it.
  std::optional<SurfaceHandler> _surfaceHandler;

  // Protects Surface's start and stop processes.
  // Even though SurfaceHandler is tread-safe, it will crash if we try to stop a surface that is not running.
  // To make the API easy to use, we check the status of the surface before calling `start` or `stop`,
  // and we need this mutex to prevent races.
  std::mutex _surfaceMutex;
  // The root component view is attached to `_view` (set on the main thread when the view is created, so a start on
  // the JS thread needs no main-thread hop before the app runs).
  std::atomic<bool> _rootAttached;
  // A snapshot replay is mounted on the root view before the surface has started.
  std::atomic<bool> _replayMounted;

  // Can be accessed from the main thread only.
  RCTSurfaceView *_Nullable _view;
#if !TARGET_OS_TV
  RCTSurfaceTouchHandler *_Nullable _touchHandler;
#endif
}

@synthesize delegate = _delegate;

- (instancetype)initWithSurfacePresenter:(RCTSurfacePresenter *)surfacePresenter
                              moduleName:(NSString *)moduleName
                       initialProperties:(NSDictionary *)initialProperties
{
  if (self = [super init]) {
    _surfacePresenter = surfacePresenter;

    _surfaceHandler.emplace(RCTStringFromNSString(moduleName), getNextRootViewTag());
    _surfaceHandler->setProps(convertIdToFollyDynamic(initialProperties));

    [_surfacePresenter registerSurface:self];

    [self setMinimumSize:CGSizeZero maximumSize:RCTViewportSize()];

    [self _updateLayoutContext];

    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(handleContentSizeCategoryDidChangeNotification:)
                                                 name:UIContentSizeCategoryDidChangeNotification
                                               object:nil];
  }

  return self;
}

- (void)resetWithSurfacePresenter:(RCTSurfacePresenter *)surfacePresenter
{
  _view = nil;
  _rootAttached = false;
  _surfacePresenter = surfacePresenter;
  [_surfacePresenter registerSurface:self];
}

- (void)dealloc
{
  [_surfacePresenter unregisterSurface:self];
}

#pragma mark - Life-cycle management

- (void)start
{
  std::lock_guard<std::mutex> lock(_surfaceMutex);

  if (_surfaceHandler->getStatus() != SurfaceHandler::Status::Registered) {
    return;
  }

  if (!RCTIsMainQueue() && _rootAttached) {
    _surfaceHandler->start();
    dispatch_async(dispatch_get_main_queue(), ^{
      [self->_surfacePresenter setupAnimationDriverWithSurfaceHandler:*self->_surfaceHandler];
      [self _propagateStageChange];
#if LOOM_RENDERER
      if ([self->_surfacePresenter respondsToSelector:@selector(loomFlushDirectBatchesAwaitingRootForSurface:)]) {
        [self->_surfacePresenter loomFlushDirectBatchesAwaitingRootForSurface:self->_surfaceHandler->getSurfaceId()];
      }
#endif
    });
    return;
  }

  // We need to register a root view component here synchronously because right after
  // we start a surface, it can initiate an update that can query the root component.
  RCTExecuteOnMainQueue(^{
    RCTSurfaceView *view = self.view;
    if (!self->_rootAttached) {
      [self->_surfacePresenter.mountingManager attachSurfaceToView:view
                                                         surfaceId:self->_surfaceHandler->getSurfaceId()];
      self->_rootAttached = true;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
      self->_surfaceHandler->start();
      [self _propagateStageChange];

      [self->_surfacePresenter setupAnimationDriverWithSurfaceHandler:*self->_surfaceHandler];
#if LOOM_RENDERER
      // A snapshot replay started at registerSurface time: its batches waited for this root view.
      // Mounted after the surface start and the stage change went out; a batch JS sends before this
      // runs queues behind them (see schedulerDirectRendererApplyBatch), so the order holds.
      if ([self->_surfacePresenter respondsToSelector:@selector(loomFlushDirectBatchesAwaitingRootForSurface:)]) {
        const auto surfaceId = self->_surfaceHandler->getSurfaceId();
        dispatch_async(dispatch_get_main_queue(), ^{
          [self->_surfacePresenter loomFlushDirectBatchesAwaitingRootForSurface:surfaceId];
        });
      }
#endif
    });
  });
}

- (void)stop
{
  std::lock_guard<std::mutex> lock(_surfaceMutex);

  _startPending = NO;
  _replayMounted = false;

  if (_surfaceHandler->getStatus() != SurfaceHandler::Status::Running) {
    return;
  }

  _surfaceHandler->stop();
  [self _propagateStageChange];

  RCTExecuteOnMainQueue(^{
    [self->_surfacePresenter.mountingManager detachSurfaceFromView:self.view
                                                         surfaceId:self->_surfaceHandler->getSurfaceId()];
    self->_rootAttached = false;
  });
}

#pragma mark - Immutable Properties (no need to enforce synchronization)

- (NSString *)moduleName
{
  return RCTNSStringFromString(_surfaceHandler->getModuleName());
}

#pragma mark - Main-Threaded Routines

- (RCTSurfaceView *)view
{
  RCTAssertMainQueue();

  if (!_view) {
    _view = [[RCTSurfaceView alloc] initWithSurface:self];
    [self _updateLayoutContext];
#if !TARGET_OS_TV
    _touchHandler = [RCTSurfaceTouchHandler new];
    [_touchHandler attachToView:_view];
#endif
    if (!_rootAttached && _surfacePresenter != nil &&
        _surfaceHandler->getStatus() == SurfaceHandler::Status::Registered) {
      [_surfacePresenter.mountingManager attachSurfaceToView:_view surfaceId:_surfaceHandler->getSurfaceId()];
      _rootAttached = true;
    }
  }

  return _view;
}

#pragma mark - Stage management

- (RCTSurfaceStage)stage
{
  const auto status = _surfaceHandler->getStatus();
  return status == SurfaceHandler::Status::Running ||
          (_replayMounted && status == SurfaceHandler::Status::Registered)
      ? RCTSurfaceStageRunning
      : RCTSurfaceStagePreparing;
}
#endif

#if LOOM_RENDERER
- (void)loomReplayDidMount
{
  if (_replayMounted.exchange(true)) {
    return;
  }
  [self _propagateStageChange];
}
#endif

- (void)_propagateStageChange
{
  RCTSurfaceStage stage = self.stage;

  // Notifying the `delegate`
  id<RCTSurfaceDelegate> delegate = self.delegate;
  if ([delegate respondsToSelector:@selector(surface:didChangeStage:)]) {
    [delegate surface:(RCTSurface *)self didChangeStage:stage];
  }
}

- (void)_updateLayoutContext
{
  auto layoutConstraints = _surfaceHandler->getLayoutConstraints();
  layoutConstraints.layoutDirection = RCTLayoutDirection([[RCTI18nUtil sharedInstance] isRTL]);

  auto layoutContext = _surfaceHandler->getLayoutContext();

  layoutContext.pointScaleFactor = RCTScreenScale();
  layoutContext.swapLeftAndRightInRTL =
      [[RCTI18nUtil sharedInstance] isRTL] && [[RCTI18nUtil sharedInstance] doLeftAndRightSwapInRTL];
  layoutContext.fontSizeMultiplier = RCTFontSizeMultiplier();

  _surfaceHandler->constraintLayout(layoutConstraints, layoutContext);
#if LOOM_RENDERER
  LoomBinding::setPointScaleFactor(layoutContext.pointScaleFactor);
  LoomBinding::setFontSizeMultiplier(layoutContext.fontSizeMultiplier);
  LoomBinding::setSurfaceConstraints(
      _surfaceHandler->getSurfaceId(),
      layoutConstraints.minimumSize.width,
      layoutConstraints.minimumSize.height,
      layoutConstraints.maximumSize.width,
      layoutConstraints.maximumSize.height,
      layoutConstraints.layoutDirection == LayoutDirection::RightToLeft,
      layoutContext.viewportOffset.x,
      layoutContext.viewportOffset.y);
#endif
}

#pragma mark - Properties Management

- (NSDictionary *)properties
{
  return convertFollyDynamicToId(_surfaceHandler->getProps());
}

- (void)setProperties:(NSDictionary *)properties
{
  _surfaceHandler->setProps(convertIdToFollyDynamic(properties));
}

#pragma mark - Layout

- (void)setMinimumSize:(CGSize)minimumSize maximumSize:(CGSize)maximumSize viewportOffset:(CGPoint)viewportOffset
{
  auto layoutConstraints = _surfaceHandler->getLayoutConstraints();
  auto layoutContext = _surfaceHandler->getLayoutContext();

  layoutConstraints.minimumSize = RCTSizeFromCGSize(minimumSize);
  layoutConstraints.maximumSize = RCTSizeFromCGSize(maximumSize);

  if (!isnan(viewportOffset.x) && !isnan(viewportOffset.y)) {
    layoutContext.viewportOffset = RCTPointFromCGPoint(viewportOffset);
  }
  layoutContext.viewportSize = layoutConstraints.maximumSize;

  _surfaceHandler->constraintLayout(layoutConstraints, layoutContext);
#if LOOM_RENDERER
  LoomBinding::setPointScaleFactor(layoutContext.pointScaleFactor);
  LoomBinding::setSurfaceConstraints(
      _surfaceHandler->getSurfaceId(),
      layoutConstraints.minimumSize.width,
      layoutConstraints.minimumSize.height,
      layoutConstraints.maximumSize.width,
      layoutConstraints.maximumSize.height,
      layoutConstraints.layoutDirection == LayoutDirection::RightToLeft,
      layoutContext.viewportOffset.x,
      layoutContext.viewportOffset.y);
#endif
}

- (void)setMinimumSize:(CGSize)minimumSize maximumSize:(CGSize)maximumSize
{
  [self setMinimumSize:minimumSize maximumSize:maximumSize viewportOffset:CGPointMake(NAN, NAN)];
}

- (void)setSize:(CGSize)size
{
  [self setMinimumSize:size maximumSize:size];
}

- (CGSize)sizeThatFitsMinimumSize:(CGSize)minimumSize maximumSize:(CGSize)maximumSize
{
  auto layoutConstraints = _surfaceHandler->getLayoutConstraints();
  auto layoutContext = _surfaceHandler->getLayoutContext();

  layoutConstraints.minimumSize = RCTSizeFromCGSize(minimumSize);
  layoutConstraints.maximumSize = RCTSizeFromCGSize(maximumSize);

  layoutContext.viewportSize = layoutConstraints.maximumSize;

  return RCTCGSizeFromSize(_surfaceHandler->measure(layoutConstraints, layoutContext));
}

- (CGSize)minimumSize
{
  return RCTCGSizeFromSize(_surfaceHandler->getLayoutConstraints().minimumSize);
}

- (CGSize)maximumSize
{
  return RCTCGSizeFromSize(_surfaceHandler->getLayoutConstraints().maximumSize);
}

- (CGPoint)viewportOffset
{
  return RCTCGPointFromPoint(_surfaceHandler->getLayoutContext().viewportOffset);
}

#pragma mark - Synchronous Waiting

- (BOOL)synchronouslyWaitFor:(NSTimeInterval)timeout
{
  auto mountingCoordinator = _surfaceHandler->getMountingCoordinator();

  if (!mountingCoordinator) {
    return NO;
  }

  if (!mountingCoordinator->waitForTransaction(std::chrono::duration<NSTimeInterval>(timeout))) {
    return NO;
  }

  [_surfacePresenter.mountingManager scheduleTransaction:mountingCoordinator];

  return YES;
}

- (void)handleContentSizeCategoryDidChangeNotification:(NSNotification *)notification
{
  [self _updateLayoutContext];
}

#pragma mark - Private

- (const SurfaceHandler &)surfaceHandler;
{
  return *_surfaceHandler;
}

#pragma mark - Deprecated

- (instancetype)initWithBridge:(RCTBridge *)bridge
                    moduleName:(NSString *)moduleName
             initialProperties:(NSDictionary *)initialProperties
{
  return [self initWithSurfacePresenter:bridge.surfacePresenter
                             moduleName:moduleName
                      initialProperties:initialProperties];
}

- (NSNumber *)rootViewTag
{
  return @(_surfaceHandler->getSurfaceId());
}

- (NSInteger)rootTag
{
  return (NSInteger)(_surfaceHandler->getSurfaceId());
}

@end
