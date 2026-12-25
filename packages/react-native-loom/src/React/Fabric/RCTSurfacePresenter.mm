/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTLoomViewLookup.h"
#import "RCTSurfacePresenter.h"
#import "RCTSurfacePresenter+Loom.h"
#include <react/renderer/loom/core/LoomFunction.h>
#include <array>
#include <stdexcept>
#include <chrono>
#import <UIKit/UIKit.h>

#import <React/RCTFont.h>

#import <mutex>
#import <cmath>
#import <limits>
#import <shared_mutex>
#import <unordered_set>

#import <React/RCTAssert.h>
#import <React/RCTBridge+Private.h>
#import <React/RCTComponentViewFactory.h>
#import <React/RCTComponentViewRegistry.h>
#import <React/RCTConstants.h>
#import <React/RCTFabricSurface.h>
#import <React/RCTI18nUtil.h>
#import <React/RCTLog.h>
#import <React/RCTMountingManager.h>
#import <React/RCTMountingManagerDelegate.h>
#import <React/RCTMountingTransactionObserving.h>
#import <React/RCTScheduler.h>
#import <React/RCTSurfaceRegistry.h>
#import <React/RCTSurfaceView+Internal.h>
#import <React/RCTSurfaceView.h>
#import <React/RCTComponent.h>
#import <React/RCTUtils.h>
#import <React/RCTViewComponentView.h>
#import <react/utils/FollyConvert.h>
#import "RCTLoomStartup.h"

#import <react/featureflags/ReactNativeFeatureFlags.h>
#import <react/renderer/animationbackend/AnimatedProps.h>
#import <react/renderer/componentregistry/ComponentDescriptorFactory.h>
#import <react/renderer/components/image/ImageComponentDescriptor.h>
#import <react/renderer/components/image/ImageShadowNode.h>
#import <react/renderer/components/image/ImageState.h>
#import <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#import <react/renderer/components/scrollview/ScrollViewState.h>
#import <react/renderer/components/text/BaseTextProps.h>
#import <react/renderer/components/text/ParagraphComponentDescriptor.h>
#import <react/renderer/components/text/ParagraphEventEmitter.h>
#import <react/renderer/components/text/ParagraphShadowNode.h>
#import <react/renderer/components/text/TextComponentDescriptor.h>
#import <react/renderer/components/iostextinput/TextInputShadowNode.h>
#import <react/renderer/components/text/TextProps.h>
#import <react/renderer/components/view/ViewEventEmitter.h>
#import <react/renderer/core/DynamicEventPayload.h>
#import <react/renderer/core/ShadowNodeFamily.h>
#import <react/renderer/mounting/MountingTransaction.h>
#import <react/renderer/textlayoutmanager/TextLayoutContext.h>
#import <react/renderer/textlayoutmanager/TextLayoutManager.h>
#import <react/renderer/runtimescheduler/RuntimeScheduler.h>
#import <react/renderer/scheduler/SchedulerToolbox.h>
#import <react/utils/ContextContainer.h>
#import <react/utils/ManagedObjectWrapper.h>
#import <react/renderer/componentregistry/componentNameByReactViewName.h>
#import <react/renderer/loom/mounting/LoomMountBatch.h>
#import <react/renderer/components/view/conversions.h>
#import <react/renderer/graphics/fromRawValueShared.h>
#import <react/renderer/core/RawPropsParser.h>
#import <react/renderer/imagemanager/ImageManager.h>
#import <react/renderer/imagemanager/ImageRequestParams.h>
#import <react/renderer/imagemanager/primitives.h>
#if LOOM_RENDERER
#import <react/renderer/loom/binding/LoomBinding.h>
#import <react/renderer/runtimescheduler/LoomJavaScriptThread.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#import <react/renderer/loom/binding/LoomEventManager.h>
#import <react/renderer/loom/core/LoomRenderer.h>
#import <react/renderer/loom/core/LoomInteraction.h>

size_t RCTLoomPooledViewCount(void);
#import <react/renderer/loom/core/LoomMarks.h>
#import <react/renderer/loom/host/LoomHost.h>
#import <react/renderer/runtimescheduler/JankReporter.h>
#import <react/renderer/runtimescheduler/LoomFrameMonitor.h>
#import <react/renderer/loom/text/LoomTextLayoutManagerServices.h>
#import <react/renderer/loom/host/LoomViewManagerNames.h>
#import <dispatch/dispatch.h>
#import <os/log.h>
#import <pthread.h>
#endif
#import "AppleEventBeat.h"

#import "PlatformRunLoopObserver.h"
#import "RCTConversions.h"

using namespace facebook;
using namespace facebook::react;

@interface RCTSurfacePresenter () <RCTSchedulerDelegate, RCTMountingManagerDelegate>
- (void)_drainPendingReactRevisionMerges;
#if LOOM_RENDERER
// What the Loom host (LoomIOSHost, below) forwards to.
- (BOOL)schedulerDirectRendererCanMeasureTextOnWorker;
- (void)schedulerDirectRendererApplyBatch:(SurfaceId)surfaceId batch:(LoomMountBatch)batch;
- (void)loomFlushDirectBatchesAwaitingRootForSurface:(SurfaceId)surfaceId;
- (void)schedulerDirectRendererFailSurface:(SurfaceId)surfaceId reason:(const std::string &)reason;
- (void)loomApplyViewProps:(const std::vector<std::pair<Tag, LoomProps>> &)updates;
- (Props::Shared)loomCloneProps:(const Props::Shared &)oldProps
                     descriptor:(const ComponentDescriptor &)descriptor
                        context:(const PropsParserContext &)context
                          patch:(const LoomProps &)patch;
- (void)schedulerDirectRendererRegisterEventTarget:(SurfaceId)surfaceId
                                               tag:(Tag)tag
                                    instanceHandle:(InstanceHandle::Shared)instanceHandle;
- (void)schedulerDirectRendererUnregisterEventTarget:(SurfaceId)surfaceId tag:(Tag)tag;
- (void)schedulerDirectRendererDispatchEvent:(SurfaceId)surfaceId
                                         tag:(Tag)tag
                                        name:(const std::string &)name
                                     payload:(folly::dynamic)payload
                                    category:(RawEvent::Category)category
                                      unique:(BOOL)unique;
- (void)schedulerDirectRendererDispatchPayload:(SurfaceId)surfaceId
                                           tag:(Tag)tag
                                          name:(const std::string &)name
                                       payload:(SharedEventPayload)payload
                                      category:(RawEvent::Category)category
                                        unique:(BOOL)unique;
- (LoomTextMeasurement)schedulerDirectRendererMeasureTextRun:(SurfaceId)surfaceId
                                             attributedString:(const AttributedString &)attributedString
                                          paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                  minimumSize:(const facebook::react::Size &)minimumSize
                                                  maximumSize:(const facebook::react::Size &)maximumSize;
- (std::optional<facebook::react::Size>)schedulerDirectRendererMeasureText:(SurfaceId)surfaceId
                                                          attributedString:(const AttributedString &)attributedString
                                                       paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                               minimumSize:(const facebook::react::Size &)minimumSize
                                                               maximumSize:(const facebook::react::Size &)maximumSize;
- (std::optional<facebook::react::Size>)schedulerDirectRendererMeasureNativeContent:(SurfaceId)surfaceId
                                                                              box:(const AttributedStringBox &)box
                                                              paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                                      minimumSize:(const facebook::react::Size &)minimumSize
                                                                      maximumSize:(const facebook::react::Size &)maximumSize;
- (LoomTextMeasurement)schedulerDirectRendererPrepareText:(SurfaceId)surfaceId
                                         attributedString:(const AttributedString &)attributedString
                                      paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                              minimumSize:(const facebook::react::Size &)minimumSize
                                              maximumSize:(const facebook::react::Size &)maximumSize;
- (LoomTextMeasurement)schedulerDirectRendererPrepareTextForMount:(SurfaceId)surfaceId
                                                 attributedString:(const AttributedString &)attributedString
                                              paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                      minimumSize:(const facebook::react::Size &)minimumSize
                                                      maximumSize:(const facebook::react::Size &)maximumSize;
- (LoomTextLines)schedulerDirectRendererMeasureLines:(const AttributedString &)attributedString
                                 paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                size:(const facebook::react::Size &)size;
- (void)schedulerDirectRendererUpdateTextState:(const LoomTextStateUpdate &)update;
- (void)schedulerDirectRendererUpdateComponentState:(SurfaceId)surfaceId
                                                tag:(Tag)tag
                                              state:(const State::Shared &)state;
- (void)schedulerDirectRendererUpdateScrollContentBounds:(SurfaceId)surfaceId
                                                     tag:(Tag)tag
                                                   props:(const folly::dynamic &)props
                                                  bounds:(const facebook::react::Rect &)bounds;
- (void)schedulerDirectRendererDispatchCommand:(SurfaceId)surfaceId
                                           tag:(Tag)tag
                                          name:(const std::string &)name
                                          args:(const folly::dynamic &)args;
- (void)schedulerDirectRendererAccessibilityEvent:(SurfaceId)surfaceId tag:(Tag)tag name:(const std::string &)name;
/** Origin of `tag`'s view in its surface's root view, on the main thread. NO if it is not mounted. */
- (BOOL)schedulerDirectRendererViewLocationInSurface:(SurfaceId)surfaceId tag:(Tag)tag location:(CGPoint *)location;
- (BOOL)schedulerDirectRendererScrollOffset:(SurfaceId)surfaceId tag:(Tag)tag offset:(CGPoint *)offset;
- (void)schedulerDirectRendererSetJSResponder:(SurfaceId)surfaceId
                                          tag:(Tag)tag
                                  isResponder:(BOOL)isResponder
                         blockNativeResponder:(BOOL)blockNativeResponder;
- (float)loomFontSizeMultiplier;
#endif
@end

namespace {
class ReactRevisionMergeRunLoopObserverDelegate final : public RunLoopObserver::Delegate {
 public:
  explicit ReactRevisionMergeRunLoopObserverDelegate(RCTSurfacePresenter *surfacePresenter)
      : surfacePresenter_(surfacePresenter)
  {
  }

  void activityDidChange(const RunLoopObserver::Delegate * /*delegate*/, RunLoopObserver::Activity /*activity*/)
      const noexcept override
  {
    [surfacePresenter_ _drainPendingReactRevisionMerges];
  }

 private:
  __weak RCTSurfacePresenter *surfacePresenter_;
};
} // namespace


#if LOOM_RENDERER
// Resolves the runtime settings (LoomSettings.h) before any surface starts: the built-in
// defaults, then the Info.plist `Loom` dictionary (key = the setting's name, e.g. `earlyCreate`),
// then the legacy overrides: NSUserDefaults (so launch arguments such as `-LoomEarlyCreate NO`)
// and the LOOM_PROFILE_WORKER environment variable. JavaScript writes (`Loom.x = y`) come after.
// NSString "NO"/"YES" (launch arguments) and NSNumber both answer boolValue.
static int LoomSettingNumber(id value, facebook::react::LoomSettingType type, bool *found)
{
  const bool isBool = type == facebook::react::LoomSettingType::Bool;
  if (isBool && [value isKindOfClass:NSString.class] && [value caseInsensitiveCompare:@"loom"] == NSOrderedSame) {
    *found = true; // `-LoomJsRenderer loom`
    return 1;
  }
  *found = [value respondsToSelector:isBool ? @selector(boolValue) : @selector(intValue)];
  if (!*found) {
    return 0;
  }
  return isBool ? ([value boolValue] ? 1 : 0) : [value intValue];
}

static void LoomIOSLoadSettings()
{
  using namespace facebook::react;
  LoomSettings::configurePlatform(kLoomPlatformIOS);
  NSDictionary *config = [NSBundle.mainBundle objectForInfoDictionaryKey:@"Loom"];
  if (![config isKindOfClass:NSDictionary.class]) {
    config = nil;
  }
  for (size_t i = 0; i < LoomSettings::kCount; i++) {
    const auto setting = static_cast<LoomSettingId>(i);
    const auto &info = LoomSettings::info(setting);
    if (info.readOnly || !LoomSettings::applies(setting)) {
      continue;
    }
    bool found = false;
    int number = LoomSettingNumber(config[@(info.name)], info.type, &found);
    if (found) {
      LoomSettings::set(setting, number);
    }
    if (info.iosKey != nullptr) {
      number = LoomSettingNumber([NSUserDefaults.standardUserDefaults objectForKey:@(info.iosKey)], info.type, &found);
      if (found) {
        LoomSettings::set(setting, number);
      }
    }
  }
  const char *profile = getenv("LOOM_PROFILE_WORKER");
  if (profile != nullptr && profile[0] == '1') {
    LoomSettings::set(LoomSettingId::ProfileWorker, 1);
  }
}

// Applies an update as `cloneProps(oldProps, rawProps)`, which keeps every key the raw
// props leave out (what Fabric does with React's diff), so every component can take only
// the changed keys. Image is the exception: its state is rebuilt from the raw props the
// applier was given.
static bool LoomSendsPropDiffs(const std::string &hostName)
{
  return hostName.find("Image") == std::string::npos;
}

static void LoomLog(LoomLogLevel level, const char *tag, const char *message)
{
  os_log(OS_LOG_DEFAULT, "%{public}s: %{public}s", tag, message);
}

static void LoomFlushEventsNow();

// RCTTextLayoutManager.mm: deletes the text saved for the next launch and stops saving in this process.
void RCTLoomClearLaunchText();

// RCTScrollViewComponentView: the scroll position of a mounted ScrollView, on any thread.
extern "C" bool RCTLoomScrollOffset(NSInteger tag, CGPoint *offset);

static LoomPlatformTraits LoomIOSTraits()
{
  LoomPlatformTraits traits;
  traits.components = loomViewManagerComponentTable();
  // The table names Android's view managers; iOS registers the spinner under its component name.
  traits.components.hostNames.erase("ActivityIndicatorView");
  traits.sendsPropDiffs = LoomSendsPropDiffs;
  // Paragraph views lay their text out in the state's content size.
  traits.republishTextStateOnResize = true;
  traits.rtlScrollContentAtOrigin = true;
  traits.clearLaunchText = RCTLoomClearLaunchText;
  traits.layoutAppliesInsets = true;
  traits.inPlatformAnimation = [] { return [UIView inheritedAnimationDuration] > 0; };
  traits.measureReadsLivePosition = false;
  traits.liveScrollOffsetsOnAnyThread = true;
  // ParagraphComponentView draws attributed-string state through TextLayoutManager; the
  // measurement API has no renderable prepared-layout handle to publish.
  traits.hasPreparedTextLayout = false;
  traits.parallelFor = [](size_t count, const LoomFunction<void(size_t)> &body) {
    const auto *work = &body;
    dispatch_apply(count, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^(size_t index) {
      (*work)(index);
    });
  };
  traits.log = LoomLog;
  // `presentFirst`: hand the frame to the render server at once, not at the end of the run loop turn. Synchronous
  // events raised by this commit's layout still run JavaScript at the end of the turn, as without it.
  traits.presentNow = [] {
    AppleEventBeat::setDisplayInduceDeferred(true);
    [CATransaction flush];
    AppleEventBeat::setDisplayInduceDeferred(false);
  };
  traits.flushEvents = [] { LoomFlushEventsNow(); };
  traits.layoutEventsFromCompute = true;
  traits.isUIThread = [] { return pthread_main_np() != 0; };
  // std::thread's 512 KB default is too small for Yoga plus the worker's recursive tree
  // walks; the stack is at least as large as the JS thread's, which React Native doubles
  // under RCT_DEBUG.
  traits.workerStackSize = 2 * 1024 * 1024;
  traits.workerThreadName = "com.loom.worker";
  traits.setCurrentThreadName = [](const char *name) { pthread_setname_np(name); };
  return traits;
}

namespace {
/** The presenter's text engine: its measurement and prepared-layout paths, and RN's own attribute parser. */
class LoomIOSTextServices final : public LoomTextLayoutManagerServices {
 public:
  LoomIOSTextServices(std::shared_ptr<const ContextContainer> contextContainer, RCTSurfacePresenter *presenter)
      : LoomTextLayoutManagerServices(std::move(contextContainer), nullptr, false), presenter_(presenter)
  {
  }

  std::optional<facebook::react::Size> measureText(
      SurfaceId surfaceId,
      const AttributedString &attributedString,
      const ParagraphAttributes &paragraphAttributes,
      const facebook::react::Size &minimumSize,
      const facebook::react::Size &maximumSize) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return std::nullopt;
    }
    return [presenter schedulerDirectRendererMeasureText:surfaceId
                                         attributedString:attributedString
                                      paragraphAttributes:paragraphAttributes
                                              minimumSize:minimumSize
                                              maximumSize:maximumSize];
  }

  std::optional<facebook::react::Size> measureNativeContent(
      SurfaceId surfaceId,
      int64_t /*contentId*/,
      const AttributedStringBox *box,
      const ParagraphAttributes &paragraphAttributes,
      const facebook::react::Size &minimumSize,
      const facebook::react::Size &maximumSize) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter || box == nullptr) {
      return std::nullopt;
    }
    return [presenter schedulerDirectRendererMeasureNativeContent:surfaceId
                                                              box:*box
                                              paragraphAttributes:paragraphAttributes
                                                      minimumSize:minimumSize
                                                      maximumSize:maximumSize];
  }

  std::optional<facebook::react::Size> measureTextWithAttachments(
      SurfaceId surfaceId,
      const AttributedString &attributedString,
      const ParagraphAttributes &paragraphAttributes,
      const facebook::react::Size &minimumSize,
      const facebook::react::Size &maximumSize,
      facebook::react::LoomTextAttachments &outAttachments) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return std::nullopt;
    }
    auto measurement = [presenter schedulerDirectRendererMeasureTextRun:surfaceId
                                                      attributedString:attributedString
                                                   paragraphAttributes:paragraphAttributes
                                                           minimumSize:minimumSize
                                                           maximumSize:maximumSize];
    outAttachments = measurement.attachments;
    return measurement.size;
  }

  std::optional<LoomTextLines> measureLines(
      SurfaceId /*surfaceId*/,
      const AttributedString &attributedString,
      const ParagraphAttributes &paragraphAttributes,
      const facebook::react::Size &size) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return std::nullopt;
    }
    return [presenter schedulerDirectRendererMeasureLines:attributedString
                                      paragraphAttributes:paragraphAttributes
                                                     size:size];
  }

  bool canMeasureOnWorker() override
  {
    RCTSurfacePresenter *presenter = presenter_;
    return presenter != nil && [presenter schedulerDirectRendererCanMeasureTextOnWorker];
  }

  TextAttributes parseTextAttributes(
      SurfaceId surfaceId,
      const std::string &componentName,
      const LoomProps &props,
      const TextAttributes &inherited,
      ParagraphAttributes &outParagraphAttributes) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return inherited;
    }
    auto adjusted = inherited;
    adjusted.fontSizeMultiplier = [presenter loomFontSizeMultiplier];
    return LoomTextLayoutManagerServices::parseTextAttributes(
        surfaceId, componentName, props, adjusted, outParagraphAttributes);
  }

  LoomTextMeasurement prepareText(
      SurfaceId surfaceId,
      const AttributedString &attributedString,
      const ParagraphAttributes &paragraphAttributes,
      const facebook::react::Size &minimumSize,
      const facebook::react::Size &maximumSize) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return LoomTextMeasurement{};
    }
    return [presenter schedulerDirectRendererPrepareText:surfaceId
                                         attributedString:attributedString
                                      paragraphAttributes:paragraphAttributes
                                              minimumSize:minimumSize
                                              maximumSize:maximumSize];
  }

  LoomTextMeasurement prepareTextForMount(
      SurfaceId surfaceId,
      const AttributedString &attributedString,
      const ParagraphAttributes &paragraphAttributes,
      const facebook::react::Size &minimumSize,
      const facebook::react::Size &maximumSize) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return LoomTextMeasurement{};
    }
    return [presenter schedulerDirectRendererPrepareTextForMount:surfaceId
                                                 attributedString:attributedString
                                              paragraphAttributes:paragraphAttributes
                                                      minimumSize:minimumSize
                                                      maximumSize:maximumSize];
  }

 private:
  __weak RCTSurfacePresenter *presenter_;
};

/** The iOS `LoomHost`: the main queue is the UI thread, and the presenter owns the views. */
class LoomIOSHost final : public LoomHost {
 public:
  size_t pooledViewCount() override
  {
    return RCTLoomPooledViewCount();
  }

  LoomIOSHost(RCTSurfacePresenter *presenter, std::shared_ptr<const ContextContainer> contextContainer)
      : presenter_(presenter), text_(std::move(contextContainer), presenter)
  {
  }

  LoomPlatformTraits traits() const override
  {
    return LoomIOSTraits();
  }

  LoomFunction<void(LoomFunction<void()>)> uiExecutor() override
  {
    return [](LoomFunction<void()> callback) {
      dispatch_async(dispatch_get_main_queue(), ^{ callback(); });
    };
  }

  void applyBatch(SurfaceId surfaceId, LoomMountBatch batch) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererApplyBatch:surfaceId batch:std::move(batch)];
  }

  void failSurface(SurfaceId surfaceId, const std::string &reason) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererFailSurface:surfaceId reason:reason];
  }

  void updateViewProps(Tag tag, const LoomProps &props) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter loomApplyViewProps:{{tag, props}}];
  }

  void updateViewPropsBatch(const std::vector<std::pair<Tag, LoomProps>> &updates) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter loomApplyViewProps:updates];
  }

  void registerEventTarget(SurfaceId surfaceId, Tag tag, InstanceHandle::Shared instanceHandle) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererRegisterEventTarget:surfaceId tag:tag instanceHandle:std::move(instanceHandle)];
  }

  void unregisterEventTarget(SurfaceId surfaceId, Tag tag) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererUnregisterEventTarget:surfaceId tag:tag];
  }

  void dispatchPayload(
      SurfaceId surfaceId,
      Tag tag,
      const std::string &eventName,
      SharedEventPayload payload,
      RawEvent::Category category,
      bool unique) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererDispatchPayload:surfaceId
                                                  tag:tag
                                                 name:eventName
                                              payload:std::move(payload)
                                             category:category
                                               unique:unique];
  }

  void dispatchEvent(
      SurfaceId surfaceId,
      Tag tag,
      const std::string &eventName,
      folly::dynamic payload,
      RawEvent::Category category,
      bool unique) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererDispatchEvent:surfaceId
                                                 tag:tag
                                                name:eventName
                                             payload:std::move(payload)
                                            category:category
                                              unique:unique];
  }

  void updateComponentState(SurfaceId surfaceId, Tag tag, const std::shared_ptr<const State> &state) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererUpdateComponentState:surfaceId tag:tag state:state];
  }

  void updateTextState(const LoomTextStateUpdate &update) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererUpdateTextState:update];
  }

  void updateScrollContentBounds(
      SurfaceId surfaceId,
      Tag tag,
      const LoomProps &props,
      const facebook::react::Rect &bounds) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererUpdateScrollContentBounds:surfaceId
                                                            tag:tag
                                                          props:props.toDynamic()
                                                         bounds:bounds];
  }

  void dispatchCommand(SurfaceId surfaceId, Tag tag, const std::string &commandName, const folly::dynamic &args)
      override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererDispatchCommand:surfaceId tag:tag name:commandName args:args];
  }

  void sendAccessibilityEvent(SurfaceId surfaceId, Tag tag, const std::string &eventType) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererAccessibilityEvent:surfaceId tag:tag name:eventType];
  }

  void setIsJSResponder(SurfaceId surfaceId, Tag tag, bool isJSResponder, bool blockNativeResponder) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return;
    }
    [presenter schedulerDirectRendererSetJSResponder:surfaceId
                                                  tag:tag
                                          isResponder:isJSResponder
                                 blockNativeResponder:blockNativeResponder];
  }

  std::pair<float, float> getScrollOffset(SurfaceId surfaceId, Tag tag) override
  {
    CGPoint offset;
    if (!NSThread.isMainThread) {
      return RCTLoomScrollOffset(tag, &offset)
          ? std::pair<float, float>{static_cast<float>(offset.x), static_cast<float>(offset.y)}
          : std::pair<float, float>{0, 0};
    }
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter || ![presenter schedulerDirectRendererScrollOffset:surfaceId tag:tag offset:&offset]) {
      return {0, 0};
    }
    return {static_cast<float>(offset.x), static_cast<float>(offset.y)};
  }

  std::optional<std::pair<float, float>> getViewLocationInSurface(SurfaceId surfaceId, Tag tag) override
  {
    RCTSurfacePresenter *presenter = presenter_;
    if (!presenter) {
      return std::nullopt;
    }
    CGPoint location;
    if (![presenter schedulerDirectRendererViewLocationInSurface:surfaceId tag:tag location:&location]) {
      return std::nullopt;
    }
    return std::pair<float, float>{static_cast<float>(location.x), static_cast<float>(location.y)};
  }

  LoomTextServices *textServices() override
  {
    return &text_;
  }

 private:
  __weak RCTSurfacePresenter *presenter_;
  LoomIOSTextServices text_;
};
} // namespace
#endif

extern "C" void LoomTextSetApplyingAnimationFrame(bool animationFrame);
// A commit may have moved the texts left undrawn far from the screen.
extern "C" void LoomTextPlacesChanged();

// Loom: a view Loom dropped lets go of its event emitter (see `directDropFinalize:`).
@interface RCTViewComponentView (LoomDroppedView)
- (void)loom_dropEventEmitter;
@end

@implementation RCTViewComponentView (LoomDroppedView)
- (void)loom_dropEventEmitter
{
  _eventEmitter.reset();
}
@end



#if LOOM_RENDERER
namespace {
/** The scheduler's event beat, with a way to hand its queued events to JavaScript right now. */
class LoomAppleEventBeat final : public facebook::react::AppleEventBeat {
 public:
  using AppleEventBeat::AppleEventBeat;

  /**
   * Flushes the queued events now instead of at the end of the run loop's turn. With \p synchronous (main thread
   * only) the handlers run before this returns (main-thread mode: the runtime is this thread's); otherwise, on any
   * thread, their task is queued on the JavaScript thread.
   */
  void flushNow(bool synchronous) const
  {
    if (synchronous) {
      EventBeat::requestSynchronous();
    }
    induce();
  }
};

/** Finds the scheduler's event beat once its factory made it. */
struct LoomEventBeatHandle {
  std::shared_ptr<facebook::react::EventBeat::OwnerBox> ownerBox;
  const LoomAppleEventBeat *beat{nullptr};
};

/** The event beat of the scheduler JavaScript commits through: the latest one made. */
std::mutex loomCurrentEventBeatMutex;
std::weak_ptr<LoomEventBeatHandle> loomCurrentEventBeat;

bool loomUrgentInput(const facebook::react::RawEvent &event)
{
  using Category = facebook::react::RawEvent::Category;
  switch (event.category) {
    case Category::Discrete:
    case Category::ContinuousStart:
    case Category::ContinuousEnd:
      return true;
    case Category::Unspecified:
      // TextInput's own events carry no category; for React they are discrete, as on the web.
      return event.type == "topChange" || event.type == "topKeyPress" || event.type == "topTextInput" ||
          event.type == "topSelectionChange" || event.type == "topSubmitEditing" || event.type == "topEndEditing";
    default:
      return false;
  }
}
} // namespace

static void LoomFlushEventsNow()
{
  std::shared_ptr<LoomEventBeatHandle> handle;
  {
    std::lock_guard lock(loomCurrentEventBeatMutex);
    handle = loomCurrentEventBeat.lock();
  }
  auto owner = handle && handle->ownerBox ? handle->ownerBox->owner.lock() : nullptr;
  if (owner != nullptr && handle->beat != nullptr) {
    handle->beat->flushNow(false);
  }
}

/**
 * Input answered in the frame it arrives in, on iOS. Two parts:
 *
 * - From the edit (`RCTLoomAnswerTextInputNow`, both modes): a TextInput's change is handed to JavaScript
 *   while UIKit is still processing the key, not at the end of the run loop's turn, so JavaScript answers
 *   (a formatted value, a rejected character) while UIKit does the rest of the key's work, and the
 *   before-commit wait below finds the answer ready. With JavaScript on the main thread the handlers simply
 *   run there and then and their result is applied inside the edit. With JavaScript on its own thread the
 *   main thread does not wait, unless the input's text cannot be written in place (styled text, an IME
 *   composition): writing `attributedText` outside the edit resets the keyboard (30-60 ms), inside it is
 *   cheap, so then it waits inside the edit for at most half a frame period, applying results meanwhile
 *   (so JavaScript waiting on the main thread is served, not deadlocked), and not while JavaScript has been
 *   answering slower.
 *
 * - Before the commit (JavaScript on its own thread): other urgent input (touches, discrete events) is
 *   handed to JavaScript by the event beat at the end of the main run loop's turn; an observer right after
 *   it and before Core Animation's commit waits for the answer, up to half a frame period after the frame's
 *   vsync, so it is in this commit instead of the next. Same skip rule.
 *
 * The frame's vsync and period come from a display link: ProMotion displays change rate on their own, and
 * `targetTimestamp - timestamp` is the actual frame duration (`duration` is the maximum rate's). The link
 * runs only while input is arriving (it pauses a second after the last), so an idle app gets no per-frame
 * wakeups. Before it has a tick, the turn's first input is the frame start and the budget is the screen's
 * fastest rate's, the smaller one. `-LoomInputSync 0` turns all of it off.
 */
@interface RCTLoomInputFrameSync : NSObject
- (instancetype)initWithDispatcher:(const facebook::react::EventDispatcher::Shared &)dispatcher
                  runtimeScheduler:(std::weak_ptr<facebook::react::RuntimeScheduler>)runtimeScheduler
                         eventBeat:(std::shared_ptr<LoomEventBeatHandle>)eventBeat;
- (void)answerNow:(BOOL)waitInEdit;
@end

@interface RCTLoomInputFrameSyncTicker : NSObject
@property (nonatomic, weak) RCTLoomInputFrameSync *owner;
@end

@interface RCTLoomInputFrameSync ()
- (void)tick:(CADisplayLink *)link;
@end

@implementation RCTLoomInputFrameSyncTicker
- (void)tick:(CADisplayLink *)link
{
  [_owner tick:link];
}
@end

/** The live input sync (main thread); a TextInput reaches it through `RCTLoomAnswerTextInputNow`. */
static __weak RCTLoomInputFrameSync *gLoomInputFrameSync;

@implementation RCTLoomInputFrameSync {
  std::weak_ptr<facebook::react::RuntimeScheduler> _runtimeScheduler;
  std::shared_ptr<LoomEventBeatHandle> _eventBeat;
  std::shared_ptr<const facebook::react::EventListener> _listener;
  facebook::react::EventDispatcher::Weak _dispatcher;
  BOOL _jsOnMainThread;
  CFRunLoopObserverRef _observer;
  CADisplayLink *_link;
  CFTimeInterval _fastestPeriod;
  CFTimeInterval _tickTimestamp; // the last tick's vsync, 0 when stale
  CFTimeInterval _tickPeriod;
  CFTimeInterval _lastInput;
  CFTimeInterval _turnInput; // the first urgent input of this turn, 0 when none
  BOOL _turnSent; // this turn's input was already handed to JavaScript (inside an edit)
}

- (instancetype)initWithDispatcher:(const facebook::react::EventDispatcher::Shared &)dispatcher
                  runtimeScheduler:(std::weak_ptr<facebook::react::RuntimeScheduler>)runtimeScheduler
                         eventBeat:(std::shared_ptr<LoomEventBeatHandle>)eventBeat
{
  if (self = [super init]) {
    _runtimeScheduler = std::move(runtimeScheduler);
    _eventBeat = std::move(eventBeat);
    _dispatcher = dispatcher;
    _jsOnMainThread = facebook::react::LoomJavaScriptThread::onUIThread();
    NSInteger fastest = UIScreen.mainScreen.maximumFramesPerSecond;
    _fastestPeriod = 1.0 / (fastest > 0 ? fastest : 60);
    gLoomInputFrameSync = self;
    if (!_jsOnMainThread) {
      __weak RCTLoomInputFrameSync *weakSelf = self;
      _listener = std::make_shared<const facebook::react::EventListener>(
          [weakSelf](const facebook::react::RawEvent &event) {
            if (loomUrgentInput(event) && [NSThread isMainThread]) {
              [weakSelf noteInput];
            }
            return false;
          });
      dispatcher->addListener(_listener);
      // After the event beat (order 0) hands the turn's events to JavaScript, before Core Animation's
      // commit (order 2000000).
      _observer = CFRunLoopObserverCreateWithHandler(
          kCFAllocatorDefault, kCFRunLoopBeforeWaiting, true, 1000, ^(CFRunLoopObserverRef, CFRunLoopActivity) {
            [weakSelf beforeCommit];
          });
      CFRunLoopAddObserver(CFRunLoopGetMain(), _observer, kCFRunLoopCommonModes);
    }
  }
  return self;
}

- (void)dealloc
{
  if (_listener) {
    if (auto dispatcher = _dispatcher.lock()) {
      dispatcher->removeListener(_listener);
    }
  }
  CFRunLoopObserverRef observer = _observer;
  CADisplayLink *link = _link;
  if (observer != nullptr || link != nil) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (observer != nullptr) {
        CFRunLoopObserverInvalidate(observer);
        CFRelease(observer);
      }
      [link invalidate];
    });
  }
}

/** Main thread: an urgent input event was dispatched in this turn. */
- (void)noteInput
{
  const CFTimeInterval now = CACurrentMediaTime();
  if (_turnInput == 0) {
    _turnInput = now;
  }
  _lastInput = now;
  if (_link == nil) {
    RCTLoomInputFrameSyncTicker *ticker = [RCTLoomInputFrameSyncTicker new];
    ticker.owner = self;
    _link = [CADisplayLink displayLinkWithTarget:ticker selector:@selector(tick:)];
    [_link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
  }
  _link.paused = NO;
}

- (void)tick:(CADisplayLink *)link
{
  _tickTimestamp = link.timestamp;
  _tickPeriod = link.targetTimestamp - link.timestamp;
  if (_tickTimestamp - _lastInput > 1.0) {
    link.paused = YES;
    _tickTimestamp = 0;
  }
}

/** The current frame's start (media time) and period, from the display link while it is fresh. */
- (void)frameAt:(CFTimeInterval)now start:(CFTimeInterval *)start period:(CFTimeInterval *)period
{
  *period = _fastestPeriod;
  *start = _turnInput > 0 ? _turnInput : now;
  if (_tickTimestamp > 0 && _tickPeriod > 0 && now - _tickTimestamp < 0.5) {
    *period = _tickPeriod;
    *start = _tickTimestamp + std::floor((now - _tickTimestamp) / _tickPeriod) * _tickPeriod;
  }
}

static std::chrono::steady_clock::time_point LoomSteadyFromMedia(CFTimeInterval mediaTime, CFTimeInterval now)
{
  return std::chrono::steady_clock::now() -
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(now - mediaTime));
}

static std::chrono::nanoseconds LoomNanos(CFTimeInterval seconds)
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(seconds));
}

- (void)answerNow:(BOOL)waitInEdit
{
  auto owner = _eventBeat->ownerBox ? _eventBeat->ownerBox->owner.lock() : nullptr;
  if (owner == nullptr || _eventBeat->beat == nullptr) {
    return;
  }
  const CFTimeInterval now = CACurrentMediaTime();
  if (_jsOnMainThread) {
    // One thread: the handlers run now, then their commits are applied, all inside the edit.
    _eventBeat->beat->flushNow(true);
    facebook::react::LoomBinding::applyResultsUntil(LoomSteadyFromMedia(now + _fastestPeriod / 2, now));
    return;
  }
  _eventBeat->beat->flushNow(false);
  auto runtimeScheduler = _runtimeScheduler.lock();
  facebook::react::LoomBinding::inputSent(runtimeScheduler.get());
  _turnSent = YES;
  if (!waitInEdit) {
    return;
  }
  CFTimeInterval frameStart = 0;
  CFTimeInterval period = 0;
  [self frameAt:now start:&frameStart period:&period];
  facebook::react::LoomBinding::waitForInputResponseUntil(
      LoomSteadyFromMedia(now + period / 2, now), LoomNanos(period / 2));
}

- (void)beforeCommit
{
  const BOOL sent = _turnSent;
  _turnSent = NO;
  if (_turnInput == 0) {
    return;
  }
  const CFTimeInterval now = CACurrentMediaTime();
  CFTimeInterval frameStart = 0;
  CFTimeInterval period = 0;
  [self frameAt:now start:&frameStart period:&period];
  _turnInput = 0;
  if (!sent) {
    auto runtimeScheduler = _runtimeScheduler.lock();
    facebook::react::LoomBinding::inputSent(runtimeScheduler.get());
  }
  facebook::react::LoomBinding::waitForInputResponse(LoomSteadyFromMedia(frameStart, now), LoomNanos(period));
}
@end

/**
 * Loom: called by a TextInput inside UIKit's edit, right after it dispatched the change, to hand it to
 * JavaScript now; `waitInEdit` when its answer cannot be written in place and is waited for inside the edit
 * (see RCTLoomInputFrameSync). Main thread only.
 */
void RCTLoomAnswerTextInputNow(BOOL waitInEdit)
{
  [gLoomInputFrameSync answerNow:waitInEdit];
}

static char kLoomInputFrameSyncKey;
#endif

#if LOOM_RENDERER
@interface RCTFabricSurface (LoomReplay)
- (void)loomReplayDidMount;
@end
#endif

namespace {
/** The insets a padding or overflow-inset operation recorded for a tag, read when its layout arrives. */
struct DirectInsets {
  std::array<float, 4> content{};
  std::array<float, 4> border{};
  std::array<float, 4> overflow{};
};
} // namespace

@interface RCTViewComponentView (LoomFrameProps)
- (BOOL)loomSetOpacity:(const Float *)opacity transform:(const Transform *)transform;
@end

#if LOOM_RENDERER
/** A platform colour in the values: its object must be parsed again when the traits change. */
static bool LoomHasPlatformColor(const LoomValue &value)
{
  if (const auto *object = value.object()) {
    for (const auto &item : object->items) {
      if (item.first == "semantic" || item.first == "dynamic" || LoomHasPlatformColor(item.second)) {
        return true;
      }
    }
  } else if (const auto *array = value.array()) {
    for (const auto &item : array->items) {
      if (LoomHasPlatformColor(item)) {
        return true;
      }
    }
  }
  return false;
}

/** The last props objects made at creates of one component, so that views with equal props hold one. */
struct LoomRecentProps {
  std::array<std::pair<LoomProps, Props::Shared>, 8> entries;
  size_t next{0};

  Props::Shared find(const LoomProps &props) const
  {
    for (const auto &[key, value] : entries) {
      if (value != nullptr && key == props) {
        return value;
      }
    }
    return nullptr;
  }

  void add(const LoomProps &props, const Props::Shared &value)
  {
    for (const auto &entry : props) {
      if (LoomHasPlatformColor(entry.value)) {
        return;
      }
    }
    entries[next] = {props, value};
    next = (next + 1) % entries.size();
  }
};
#endif

@implementation RCTSurfacePresenter {
  RCTMountingManager *_mountingManager; // Thread-safe.
  RCTSurfaceRegistry *_surfaceRegistry; // Thread-safe.

  std::mutex _schedulerAccessMutex;
  std::mutex _schedulerLifeCycleMutex;
  // Serializes suspend/resume. Never taken by the main-thread accessors (`contextContainer`,
  // `setRuntimeExecutor`): suspend waits on the main queue while holding it, so it must not be a lock
  // the main thread can be blocked on.
  std::mutex _schedulerTransitionMutex;
  RCTScheduler *_Nullable _scheduler; // Thread-safe. Pointer is protected by `_schedulerAccessMutex`.
  std::shared_ptr<const ContextContainer> _contextContainer; // Protected by `_schedulerLifeCycleMutex`.
  RuntimeExecutor _runtimeExecutor; // Protected by `_schedulerLifeCycleMutex`.
  std::optional<RuntimeExecutor> _bridgelessBindingsExecutor; // Only used for installing bindings.

  std::shared_mutex _observerListMutex;
  std::vector<__weak id<RCTSurfacePresenterObserver>> _observers; // Protected by `_observerListMutex`.

  std::mutex _pendingReactRevisionMergesMutex;
  // Pending React revision merges, drained on the main run loop just before it sleeps.
  std::unordered_set<SurfaceId> _pendingReactRevisionMerges; // Protected by `_pendingReactRevisionMergesMutex`.
  std::shared_ptr<ReactRevisionMergeRunLoopObserverDelegate> _mergeRunLoopObserverDelegate;
  std::unique_ptr<const MainRunLoopObserver> _mergeRunLoopObserver;
#if LOOM_RENDERER
  std::shared_ptr<const TextLayoutManager> _directTextLayoutManager;
  std::atomic<float> _directTextScale;
  std::atomic<float> _directFontSizeMultiplier;
  // The system's text size as last read, 0 when it has to be read again. Main thread.
  float _contentSizeMultiplier;
  std::shared_ptr<ImageManager> _directImageManager;
  // Targets live here rather than in the component-view registry so that
  // view-less (flattened) tags still receive events such as onLayout. The
  // family map below only keeps alive the typed emitter installed on the
  // component views that actually exist.
  std::shared_ptr<LoomEventManager> _directEventManager;
  std::unordered_map<Tag, ShadowNodeFamily::Shared> _directEventFamilies;
  // Descriptors bound to the replay dispatcher, one per component (see directReplayEmitterForSurface).
  std::unordered_map<ComponentHandle, ComponentDescriptor::Unique> _directReplayDescriptors;
  std::unordered_map<Tag, InstanceHandle::Shared> _directInstanceHandles;
  std::unordered_map<Tag, std::string> _directComponentNames;
  // The tags whose component is an Image: its props and state go through `_directImageProps`.
  std::unordered_set<Tag> _directImageTags;
  // Props last applied to a view whose own descriptor parsed them; such a view may not implement `props`.
  std::unordered_map<Tag, Props::Shared> _directParsedProps;
  std::unordered_map<SurfaceId, std::unordered_map<ComponentHandle, LoomRecentProps>> _directSharedProps;
  // As Fabric: a created view gets its props, event emitter, state and first frame at its insert.
  std::unordered_map<Tag, DirectCreateOperation> _directPendingInitial;
  std::unordered_map<Tag, std::vector<DirectMountOperation>> _directPendingFrames;
  // The batch being applied: its creates and first frames waiting for their insert, as (tag, operation index) sorted
  // by tag. Reused across batches; what a batch leaves uninserted moves to the maps above.
  std::vector<std::pair<Tag, size_t>> _directBatchCreates;
  std::vector<std::pair<Tag, size_t>> _directBatchFrames;
  std::unordered_map<Tag, SurfaceId> _directSurfaceByTag;
  // Direct renderer batches that arrived before the surface's root view existed (an early replay at
  // registerSurface time). Main thread only; flushed right after the root is attached.
  std::unordered_map<SurfaceId, std::vector<LoomMountBatch>> _directBatchesAwaitingRoot;
  /** The replay slice being applied: it bypasses the queue that holds later batches behind the replay. */
  BOOL _applyingReplaySlice;
  std::unordered_set<Tag> _directViewlessTags;
  std::unordered_map<Tag, State::Shared> _directPendingStates;
  // The last paragraph state delivered per tag, with what it was built from. A republish whose
  // string (by identity), paragraph attributes and layout size are unchanged reuses it instead of
  // copying the attributed string into a new ParagraphState.
  struct DirectTextState {
    std::shared_ptr<const AttributedString> attributedString;
    ParagraphAttributes paragraphAttributes;
    facebook::react::Size layoutSize;
    ParagraphShadowNode::ConcreteState::Shared state;
  };
  std::unordered_map<Tag, DirectTextState> _directTextStates;
  std::unordered_map<Tag, Props::Shared> _directImageProps;
  std::unordered_set<Tag> _directImageStateDeferred;
  std::unordered_map<Tag, ImageShadowNode::ConcreteState::Shared> _directImageStates;
  std::unordered_map<Tag, ScrollViewShadowNode::ConcreteState::Shared> _directScrollStates;
  // Fabric compatibility layer: the last state object of each compat node's own ShadowNode.
  std::unordered_map<Tag, State::Shared> _directCompatStates;
  std::unordered_map<Tag, LayoutMetrics> _directLayoutMetrics;
  std::unordered_map<Tag, DirectInsets> _directInsets;
  // Views updated by the commit being mounted, and what changed in each: like Fabric's mounting
  // manager, a view gets one finalizeUpdates: with everything applied, after the commit's last
  // operation, instead of one per operation (a commit delivers text states before the batch that
  // carries their layout).
  NSMutableArray<UIView<RCTComponentViewProtocol> *> *_directFinalizeViews;
  BOOL _directInBatch;
  std::unordered_map<const void *, RNComponentViewUpdateMask> _directFinalizeMasks;
  // Mounted views that implement RCTMountingTransactionObserving, per surface. Like Fabric's
  // mounting manager, each batch is announced to them before and after it is applied, described
  // as ShadowViewMutations. Surfaces without such a view never build that description.
  std::unordered_map<SurfaceId, std::unordered_map<Tag, __weak UIView<RCTComponentViewProtocol> *>>
      _directTransactionObservers;
  MountingTransaction::Number _directTransactionNumber;
#endif
}

#if LOOM_RENDERER
- (LoomEventManager *)directEventManager:(RCTScheduler *)scheduler
{
  if (!_directEventManager) {
    _directEventManager = std::make_shared<LoomEventManager>(scheduler.directRendererEventDispatcher);
  }
  return _directEventManager.get();
}

- (EventEmitter::Shared)directReplayEmitterForSurface:(SurfaceId)surfaceId
                                                  tag:(Tag)tag
                                       viewDescriptor:(const RCTComponentViewDescriptor &)viewDescriptor
                                            scheduler:(RCTScheduler *)scheduler
{
  auto weakRuntimeScheduler = _contextContainer->find<std::weak_ptr<RuntimeScheduler>>(RuntimeSchedulerKey);
  auto runtimeScheduler = weakRuntimeScheduler.has_value() ? weakRuntimeScheduler.value().lock() : nullptr;
  if (!runtimeScheduler) {
    return nullptr;
  }
  auto dispatcher = [self directEventManager:scheduler]->replayDispatcher(*runtimeScheduler);
  const auto provider = [viewDescriptor.view.class componentDescriptorProvider];
  auto &descriptor = _directReplayDescriptors[provider.handle];
  if (!descriptor) {
    descriptor = provider.constructor(ComponentDescriptorParameters{dispatcher, _contextContainer, provider.flavor});
  }
  auto family = descriptor->createFamily(ShadowNodeFamilyFragment{tag, surfaceId, nullptr});
  auto eventEmitter = family->getEventEmitter();
  eventEmitter->getEventTarget()->setEnabled(true);
  _directEventFamilies[tag] = std::move(family);
  return eventEmitter;
}

- (EventEmitter::Shared)directEventEmitterForSurface:(SurfaceId)surfaceId
                                                 tag:(Tag)tag
                                 componentDescriptor:(const ComponentDescriptor &)componentDescriptor
                                      instanceHandle:(InstanceHandle::Shared)instanceHandle
{
  auto family = componentDescriptor.createFamily(
      ShadowNodeFamilyFragment{tag, surfaceId, std::move(instanceHandle)});
  auto eventEmitter = family->getEventEmitter();
  eventEmitter->getEventTarget()->setEnabled(true);
  _directEventFamilies[tag] = std::move(family);
  return eventEmitter;
}
#endif

- (instancetype)initWithContextContainer:(std::shared_ptr<const ContextContainer>)contextContainer
                         runtimeExecutor:(RuntimeExecutor)runtimeExecutor
              bridgelessBindingsExecutor:(std::optional<RuntimeExecutor>)bridgelessBindingsExecutor
{
  if (self = [super init]) {
    assert(contextContainer && "RuntimeExecutor must be not null.");
    _runtimeExecutor = runtimeExecutor;
    _bridgelessBindingsExecutor = bridgelessBindingsExecutor;
    _contextContainer = contextContainer;
#if LOOM_RENDERER
    // Published once. TextKit allocates storage/layout/container per measure;
    // its attributed-string and C++ measure caches are synchronized.
    _directTextScale.store(1.0f);
    _directFontSizeMultiplier.store(1.0f);
    _directTextLayoutManager = std::make_shared<TextLayoutManager>(_contextContainer);
    LoomIOSLoadSettings();
    __weak RCTSurfacePresenter *weakSelf = self;
    RCTLoomSetViewLookup(^UIView *(NSInteger tag) {
      RCTSurfacePresenter *strongSelf = weakSelf;
      return strongSelf == nil ? nil : [strongSelf->_mountingManager.componentViewRegistry findComponentViewWithTag:tag];
    });
    RCTLoomStartupConfigure();
    // Registered before any surface, so the value is dropped before a surface lays out for the new size.
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(loomContentSizeDidChange)
                                                 name:UIContentSizeCategoryDidChangeNotification
                                               object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(loomDropSharedProps)
                                                 name:UIApplicationDidReceiveMemoryWarningNotification
                                               object:nil];
    LoomHost::registerIn(*_contextContainer, std::make_shared<LoomIOSHost>(self, _contextContainer));
#endif

    _surfaceRegistry = [RCTSurfaceRegistry new];
    _mountingManager = [RCTMountingManager new];
    _mountingManager.contextContainer = contextContainer;
    _mountingManager.delegate = self;

    if (ReactNativeFeatureFlags::enableFabricCommitBranchingMergeOnMainThread()) {
      _mergeRunLoopObserverDelegate = std::make_shared<ReactRevisionMergeRunLoopObserverDelegate>(self);
      _mergeRunLoopObserver = std::make_unique<const MainRunLoopObserver>(
          RunLoopObserver::Activity::BeforeWaiting, _mergeRunLoopObserverDelegate);
      _mergeRunLoopObserver->setDelegate(_mergeRunLoopObserverDelegate.get());
      _mergeRunLoopObserver->enable();
    }

    _scheduler = [self _createScheduler];

    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(_applicationWillTerminate)
                                                 name:UIApplicationWillTerminateNotification
                                               object:nil];
  }

  return self;
}

- (RCTMountingManager *)mountingManager
{
  return _mountingManager;
}

- (RCTScheduler *_Nullable)scheduler
{
  std::lock_guard<std::mutex> lock(_schedulerAccessMutex);
  return _scheduler;
}

- (std::shared_ptr<const ContextContainer>)contextContainer
{
  std::lock_guard<std::mutex> lock(_schedulerLifeCycleMutex);
  return _contextContainer;
}

- (void)setRuntimeExecutor:(RuntimeExecutor)runtimeExecutor
{
  std::lock_guard<std::mutex> lock(_schedulerLifeCycleMutex);
  _runtimeExecutor = runtimeExecutor;
}

#pragma mark - Internal Surface-dedicated Interface

- (void)registerSurface:(RCTFabricSurface *)surface
{
  [_surfaceRegistry registerSurface:surface];
  RCTScheduler *scheduler = [self scheduler];
  if (scheduler) {
    [scheduler registerSurface:surface.surfaceHandler];
#if LOOM_RENDERER
    // First-screen snapshots: a surface registered after startup begins with its tree replayed,
    // before it starts and before JS runs.
    if (scheduler.uiManager != nullptr) {
      LoomBinding::startSnapshotReplay(
          *scheduler.uiManager, surface.surfaceHandler.getSurfaceId(), surface.surfaceHandler.getModuleName());
    }
#endif
  }
}

- (void)unregisterSurface:(RCTFabricSurface *)surface
{
#if LOOM_RENDERER
  const auto surfaceId = surface.surfaceHandler.getSurfaceId();
  dispatch_block_t releaseDirectViews = ^{
    self->_directBatchesAwaitingRoot.erase(surfaceId);
    [self _releaseDirectViewsOfSurface:surfaceId];
  };
  if (RCTIsMainQueue()) {
    releaseDirectViews();
  } else {
    dispatch_sync(dispatch_get_main_queue(), releaseDirectViews);
  }
#endif
  RCTScheduler *scheduler = [self scheduler];
  if (scheduler) {
    [scheduler unregisterSurface:surface.surfaceHandler];
  }
  [_surfaceRegistry unregisterSurface:surface];
}

- (RCTFabricSurface *)surfaceForRootTag:(ReactTag)rootTag
{
  return [_surfaceRegistry surfaceForRootTag:rootTag];
}

- (id<RCTSurfaceProtocol>)createFabricSurfaceForModuleName:(NSString *)moduleName
                                         initialProperties:(NSDictionary *)initialProperties
{
  return [[RCTFabricSurface alloc] initWithSurfacePresenter:self
                                                 moduleName:moduleName
                                          initialProperties:initialProperties];
}

- (UIView *)findComponentViewWithTag_DO_NOT_USE_DEPRECATED:(NSInteger)tag
{
  UIView<RCTComponentViewProtocol> *componentView =
      [_mountingManager.componentViewRegistry findComponentViewWithTag:tag];
  return componentView;
}

- (void)synchronouslyUpdateViewOnUIThread:(NSNumber *)reactTag props:(NSDictionary *)props
{
  ReactTag tag = [reactTag integerValue];
  [self schedulerDidSynchronouslyUpdateViewOnUIThread:tag props:convertIdToFollyDynamic(props)];
}

- (void)schedulerDidSynchronouslyUpdateViewOnUIThread:(ReactTag)tag props:(folly::dynamic)props
{
#if LOOM_RENDERER
  LoomBinding::recordNativeProps(tag, props);
#endif
  RCTScheduler *scheduler = [self scheduler];
  if (!scheduler) {
    return;
  }

  UIView<RCTComponentViewProtocol> *componentView =
      [_mountingManager.componentViewRegistry findComponentViewWithTag:tag];
  if (componentView == nil) {
    return; // This view probably isn't managed by Fabric
  }
  ComponentHandle handle = [[componentView class] componentDescriptorProvider].handle;
  auto *componentDescriptor = [scheduler findComponentDescriptorByHandle_DO_NOT_USE_THIS_IS_BROKEN:handle];

  if (!componentDescriptor) {
    return;
  }

  [_mountingManager synchronouslyUpdateViewOnUIThread:tag
                                         changedProps:std::move(props)
                                  componentDescriptor:*componentDescriptor];
}

#if LOOM_RENDERER
/**
 * Loom: `cloneProps` from typed props. A core props type is set key by key from the typed values (no props map); any
 * other converts the props to `RawProps` once, at this boundary.
 */
static Props::Shared LoomCloneTypedProps(
    const ComponentDescriptor &descriptor,
    const PropsParserContext &context,
    const Props::Shared &oldProps,
    const LoomProps &props)
{
  auto next = descriptor.loomCloneProps(context, oldProps, [&](const ComponentDescriptor::LoomPropFn &set) {
    for (const auto &entry : props) {
      set(LoomPropKeys::nameOf(entry.key), RawValue(entry.value.toDynamic()));
    }
  });
  return next != nullptr ? next : descriptor.cloneProps(context, oldProps, RawProps(props.toDynamic()));
}

/** Loom: a value read by Fabric's parser; the type's default when it is null or the parser throws on it. */
template <typename T>
static T LoomReadValue(const char *name, const PropsParserContext &context, const LoomValue &value)
{
  T result{};
  if (!value.isNull()) {
    loomReadProp(name, RawValue(value.toDynamic()), [&](const RawValue &read) {
      result = T{};
      if (read.hasValue()) {
        fromRawValue(context, read, result);
      }
    });
  }
  return result;
}

/**
 * Loom: new props for `oldProps` with `patch` applied. A plain view (`ViewProps`) whose patch holds
 * only keys this method sets typed (opacity, transform, background colour) is copied and the
 * fields set in place: no RawProps and no parse of every field. Anything else goes through the
 * descriptor's parser, with the patch converted once.
 */
- (Props::Shared)loomCloneProps:(const Props::Shared &)oldProps
                     descriptor:(const ComponentDescriptor &)descriptor
                        context:(const PropsParserContext &)context
                          patch:(const LoomProps &)patch
{
  if (oldProps != nullptr && typeid(*oldProps) == typeid(ViewProps)) {
    bool typed = true;
    for (const auto &entry : patch) {
      if (entry.key != LoomKey::Opacity && entry.key != LoomKey::Transform &&
          entry.key != LoomKey::BackgroundColor) {
        typed = false;
        break;
      }
    }
    if (typed) {
      auto next = std::make_shared<ViewProps>(static_cast<const ViewProps &>(*oldProps));
      for (const auto &entry : patch) {
        switch (entry.key) {
          case LoomKey::Opacity:
            next->opacity = entry.value.isNumber() ? static_cast<Float>(entry.value.asDouble()) : 1.0;
            break;
          case LoomKey::Transform: {
            next->transform = LoomReadValue<Transform>("transform", context, entry.value);
            break;
          }
          case LoomKey::BackgroundColor: {
            next->backgroundColor = LoomReadValue<SharedColor>("backgroundColor", context, entry.value);
            break;
          }
          default:
            break;
        }
      }
      return next;
    }
  }
  return LoomCloneTypedProps(descriptor, context, oldProps, patch);
}

/** Loom: writes a patch of opacity and transform alone without cloning the view's props; NO for any other. */
static BOOL LoomSetFrameProps(
    UIView<RCTComponentViewProtocol> *view,
    const LoomProps &patch,
    const ContextContainer &contextContainer)
{
  if (![view isMemberOfClass:[RCTViewComponentView class]]) {
    return NO;
  }
  Float opacity = 1.0;
  Transform transform{};
  bool hasOpacity = false;
  bool hasTransform = false;
  for (const auto &entry : patch) {
    if (entry.key == LoomKey::Opacity) {
      opacity = entry.value.isNumber() ? static_cast<Float>(entry.value.asDouble()) : 1.0;
      hasOpacity = true;
    } else if (entry.key == LoomKey::Transform) {
      transform = LoomReadValue<Transform>("transform", PropsParserContext{-1, contextContainer}, entry.value);
      hasTransform = true;
    } else {
      return NO;
    }
  }
  return [(RCTViewComponentView *)view loomSetOpacity:hasOpacity ? &opacity : nullptr
                                            transform:hasTransform ? &transform : nullptr];
}

/**
 * Loom: typed props written to mounted views now (an animation frame's paint, a native props
 * write). The renderer already recorded them, so this only writes the views.
 */
- (void)loomApplyViewProps:(const std::vector<std::pair<Tag, LoomProps>> &)updates
{
  RCTAssertMainQueue();
  RCTScheduler *scheduler = [self scheduler];
  if (!scheduler || !_contextContainer) {
    return;
  }
  auto *registry = _mountingManager.componentViewRegistry;
  for (const auto &[tag, props] : updates) {
    UIView<RCTComponentViewProtocol> *view = [registry findComponentViewWithTag:tag];
    if (view == nil || LoomSetFrameProps(view, props, *_contextContainer)) {
      continue;
    }
    const auto handle = [[view class] componentDescriptorProvider].handle;
    const auto *descriptor = [scheduler findComponentDescriptorByHandle_DO_NOT_USE_THIS_IS_BROKEN:handle];
    if (descriptor == nullptr) {
      const auto name = _directComponentNames.find(tag);
      auto descriptors = scheduler.directRendererComponentDescriptorRegistry;
      if (name == _directComponentNames.end() || !descriptors) {
        continue;
      }
      descriptor = &descriptors->at(ComponentName{name->second.c_str()});
    }
    SurfaceId surfaceId = -1;
    if (const auto surface = _directSurfaceByTag.find(tag); surface != _directSurfaceByTag.end()) {
      surfaceId = surface->second;
    } else {
      for (UIView *ancestor = view; ancestor != nil; ancestor = ancestor.superview) {
        if (RCTIsReactRootView(@(ancestor.tag))) {
          surfaceId = static_cast<SurfaceId>(ancestor.tag);
          break;
        }
      }
    }
    const PropsParserContext context{surfaceId, *_contextContainer};
    const auto oldProps = [view props];
    auto newProps = [self loomCloneProps:oldProps descriptor:*descriptor context:context patch:props];
    // A view skips the keys an earlier synchronous update marked as managed by Animated; like that
    // update, this one is the animation writing them.
    NSSet<NSString *> *managedKeys = view.propKeysManagedByAnimated_DO_NOT_USE_THIS_IS_BROKEN;
    view.propKeysManagedByAnimated_DO_NOT_USE_THIS_IS_BROKEN = nil;
    [view updateProps:newProps oldProps:oldProps];
    view.propKeysManagedByAnimated_DO_NOT_USE_THIS_IS_BROKEN = managedKeys;
    [view finalizeUpdates:RNComponentViewUpdateMaskProps];
  }
}

- (void)schedulerDidSynchronouslyUpdateAnimatedProps:
    (const std::unordered_map<facebook::react::Tag, facebook::react::AnimatedProps> &)updates
{
  // Loom's animation lane already recorded these frames; this only writes them
  // to the views. Each view's current props are copied and the animated fields
  // set in place, which costs no dictionary and no parse.
  RCTAssertMainQueue();
  RCTScheduler *scheduler = [self scheduler];
  if (!scheduler || !_contextContainer) {
    return;
  }
  auto *registry = _mountingManager.componentViewRegistry;
  for (const auto &[tag, animated] : updates) {
    UIView<RCTComponentViewProtocol> *view = [registry findComponentViewWithTag:tag];
    if (view == nil) {
      continue;
    }
    const auto handle = [[view class] componentDescriptorProvider].handle;
    const auto *descriptor = [scheduler findComponentDescriptorByHandle_DO_NOT_USE_THIS_IS_BROKEN:handle];
    if (descriptor == nullptr) {
      continue;
    }
    const auto oldProps = [view props];
    SurfaceId surfaceId = -1;
    for (UIView *ancestor = view; ancestor != nil; ancestor = ancestor.superview) {
      if (RCTIsReactRootView(@(ancestor.tag))) {
        surfaceId = static_cast<SurfaceId>(ancestor.tag);
        break;
      }
    }
    const PropsParserContext context{surfaceId, *_contextContainer};
    auto newProps = animated.rawProps
        ? descriptor->cloneProps(context, oldProps, RawProps(*animated.rawProps))
        : descriptor->cloneProps(context, oldProps, RawProps(folly::dynamic::object()));
    if (auto viewProps = std::dynamic_pointer_cast<const BaseViewProps>(newProps)) {
      auto &mutableProps = const_cast<BaseViewProps &>(*viewProps);
      for (const auto &animatedProp : animated.props) {
        cloneProp(mutableProps, *animatedProp);
      }
    }
    // A view skips the keys an earlier synchronous update marked as managed by
    // Animated; like that update, this one is the animation writing them.
    NSSet<NSString *> *managedKeys = view.propKeysManagedByAnimated_DO_NOT_USE_THIS_IS_BROKEN;
    view.propKeysManagedByAnimated_DO_NOT_USE_THIS_IS_BROKEN = nil;
    [view updateProps:newProps oldProps:oldProps];
    view.propKeysManagedByAnimated_DO_NOT_USE_THIS_IS_BROKEN = managedKeys;
    [view finalizeUpdates:RNComponentViewUpdateMaskProps];
  }
}

- (void)directDeferFinalize:(UIView<RCTComponentViewProtocol> *)view mask:(RNComponentViewUpdateMask)mask
{
  if (!_directFinalizeViews) {
    _directFinalizeViews = [NSMutableArray new];
  }
  auto [entry, inserted] = _directFinalizeMasks.try_emplace((__bridge const void *)view, mask);
  if (inserted) {
    [_directFinalizeViews addObject:view];
    if (!_directInBatch && _directFinalizeViews.count == 1) {
      // A commit's operations end with its batch, which finalizes them; this only covers updates
      // that arrive without one.
      __weak RCTSurfacePresenter *weakSelf = self;
      dispatch_async(dispatch_get_main_queue(), ^{
        [weakSelf directFinalizeUpdates];
      });
    }
  } else {
    entry->second = entry->second | mask;
  }
}

// A view that is recycled before the commit finalizes it is not finalized.
- (void)directDropFinalize:(UIView<RCTComponentViewProtocol> *)view
{
  if (_directFinalizeMasks.erase((__bridge const void *)view) != 0) {
    [_directFinalizeViews removeObjectIdenticalTo:view];
  }
  // A dropped view can outlive its runtime: a view that is not recycled (react-native-screens opts
  // out, and a full pool discards) is only invalidated, and a library can keep it (a navigation
  // controller, a header config). Its event emitter holds an event target with a jsi::WeakObject,
  // which must die while the runtime is alive, so it goes now, recycled or not.
  if ([view isKindOfClass:[RCTViewComponentView class]]) {
    [(RCTViewComponentView *)view loom_dropEventEmitter];
  }
}

- (void)directFinalizeUpdates
{
  if (_directFinalizeViews.count == 0) {
    return;
  }
  const NSUInteger count = _directFinalizeViews.count;
  for (NSUInteger i = 0; i < count; ++i) {
    UIView<RCTComponentViewProtocol> *view = _directFinalizeViews[i];
    // Absent: `directFinalizeView:` already finalized it.
    auto it = _directFinalizeMasks.find((__bridge const void *)view);
    if (it != _directFinalizeMasks.end()) {
      const RNComponentViewUpdateMask mask = it->second;
      _directFinalizeMasks.erase(it);
      [view finalizeUpdates:mask];
    }
  }
  if (_directFinalizeViews.count == count) {
    [_directFinalizeViews removeAllObjects];
    _directFinalizeMasks.clear();
  } else {
    [_directFinalizeViews removeObjectsInRange:NSMakeRange(0, count)];
  }
}

- (void)directFinalizeView:(UIView<RCTComponentViewProtocol> *)view
{
  auto it = _directFinalizeMasks.find((__bridge const void *)view);
  if (it != _directFinalizeMasks.end()) {
    const RNComponentViewUpdateMask mask = it->second;
    _directFinalizeMasks.erase(it);
    [view finalizeUpdates:mask];
  }
}

#pragma mark - Launch work deferred past the first mount

static NSMutableArray<dispatch_block_t> *RCTLoomAfterFirstMountBlocks;
static BOOL RCTLoomFirstMountDone;

static void RCTLoomFlushAfterFirstMount()
{
  if (RCTLoomFirstMountDone) {
    return;
  }
  RCTLoomFirstMountDone = YES;
  NSArray<dispatch_block_t> *blocks = RCTLoomAfterFirstMountBlocks;
  RCTLoomAfterFirstMountBlocks = nil;
  for (dispatch_block_t block in blocks) {
    dispatch_async(dispatch_get_main_queue(), block);
  }
}

void RCTLoomRunAfterFirstMount(dispatch_block_t block)
{
  RCTExecuteOnMainQueue(^{
    if (RCTLoomFirstMountDone) {
      dispatch_async(dispatch_get_main_queue(), block);
      return;
    }
    if (RCTLoomAfterFirstMountBlocks == nil) {
      RCTLoomAfterFirstMountBlocks = [NSMutableArray new];
      // Without a mount (no surface, a failed launch) the work still runs.
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        RCTLoomFlushAfterFirstMount();
      });
    }
    [RCTLoomAfterFirstMountBlocks addObject:block];
  });
}

// Runs the deferred work once the run loop is about to sleep after the first mount: after Core Animation's commit
// observer, so the mounted views go to the render server first.
static void RCTLoomNoteFirstMount()
{
  static BOOL observed;
  if (observed) {
    return;
  }
  observed = YES;
  CFRunLoopObserverRef observer = CFRunLoopObserverCreateWithHandler(
      kCFAllocatorDefault, kCFRunLoopBeforeWaiting, false, LONG_MAX, ^(CFRunLoopObserverRef self_, CFRunLoopActivity) {
        CFRunLoopObserverInvalidate(self_);
        RCTLoomFlushAfterFirstMount();
      });
  CFRunLoopAddObserver(CFRunLoopGetMain(), observer, kCFRunLoopCommonModes);
  CFRelease(observer);
}

- (void)schedulerDirectRendererApplyBatch:(SurfaceId)surfaceId batch:(LoomMountBatch)batch
{
  RCTAssertMainQueue();
  LoomFramePhase framePhase(LoomPhase::Mount);
#if RN_JANK_REPORTER
  // Debug: the jank reporter times the apply, as on Android (LoomViewApplier.applyBatchNow).
  jank::Reporter::beginApply();
  struct JankApplyEnd {
    ~JankApplyEnd()
    {
      jank::Reporter::instance().endApply();
    }
  } jankApplyEnd;
#endif
  static bool firstMountRecorded = false;
  if (!firstMountRecorded && !batch.operations.empty()) {
    firstMountRecorded = true;
    LoomLaunchTimings::record("first_mount");
  }
  const bool rootMissing = [_mountingManager.componentViewRegistry findComponentViewWithTag:surfaceId] == nil;
  // Replay batches still waiting (the root is missing, or the replay mount is queued): later batches
  // queue behind them, so a JS commit never reaches views the replay has not created yet.
  if (rootMissing || (!_applyingReplaySlice && _directBatchesAwaitingRoot.find(surfaceId) != _directBatchesAwaitingRoot.end())) {
    // No root component view yet: this surface was started early (a replay from registerSurface).
    // Applying here would create children with no parent; keep the batch in order and apply it when
    // the surface view attaches.
    auto &queued = _directBatchesAwaitingRoot[surfaceId];
    if (rootMissing && queued.size() >= 8) {
      queued.erase(queued.begin());
      LoomMarks::trace("direct batch dropped", "surface=" + std::to_string(surfaceId));
    }
    queued.push_back(std::move(batch));
    LoomMarks::trace(
        "direct batch awaiting root",
        "surface=" + std::to_string(surfaceId) + " queued=" + std::to_string(queued.size()));
    return;
  }
  if (!batch.operations.empty()) {
    RCTLoomNoteFirstMount();
  }
  RCTScheduler *scheduler = [self scheduler];
  if (!scheduler) {
    return;
  }
  auto descriptors = scheduler.directRendererComponentDescriptorRegistry;
  if (!descriptors) {
    return;
  }
  // Text resized by an animation frame is drawn in this frame (RCTParagraphComponentView). Cleared on any way out.
  struct AnimationFrameScope {
    explicit AnimationFrameScope(bool animationFrame) { LoomTextSetApplyingAnimationFrame(animationFrame); }
    ~AnimationFrameScope() { LoomTextSetApplyingAnimationFrame(false); }
  } animationFrameScope(batch.animationFrame);

  struct BatchFinalizeScope {
    RCTSurfacePresenter *presenter;
    explicit BatchFinalizeScope(RCTSurfacePresenter *p) : presenter(p) { presenter->_directInBatch = YES; }
    ~BatchFinalizeScope() { presenter->_directInBatch = NO; }
  } batchFinalizeScope(self);
  auto registry = _mountingManager.componentViewRegistry;
  auto context = PropsParserContext{surfaceId, *_contextContainer};
  [_mountingManager.delegate mountingManager:_mountingManager willMountComponentsWithRootTag:surfaceId];
  // Built at most once per batch, and only when the surface has a transaction observer.
  std::optional<MountingTransaction> observedTransaction;
  auto transactionForObservers = [&]() -> const MountingTransaction & {
    if (!observedTransaction) {
      observedTransaction.emplace(
          surfaceId, ++_directTransactionNumber, [self directMutationsForBatch:batch descriptors:*descriptors],
          TransactionTelemetry{});
    }
    return *observedTransaction;
  };
  // Only the observers the batch reaches: a scroll view re-clips its children (and adjusts for
  // maintainVisibleContentPosition) after every transaction that mounted, which is a walk of its whole
  // subtree; a batch that changed nothing inside it (a list binding rows every frame elsewhere on the
  // screen) cannot change what it clips.
  NSHashTable *touchedObservers = [self directObserversTouchedBy:batch surfaceId:surfaceId registry:registry];
  [self directNotifyTransactionObservers:surfaceId
                                  before:YES
                             transaction:transactionForObservers
                                    only:touchedObservers];
  auto updateImageState = [&](Tag tag, const Props::Shared &props) {
    [self directUpdateImageStateForTag:tag surfaceId:surfaceId props:props];
  };
  size_t applyingPhase = 0;
  bool replayedTreeMounted = false;
  const CGFloat screenScale = RCTScreenScale();
  const size_t createOpsCount = batch.phaseOperationIndexes[LoomMountBatch::CreateAndProps].size();
  if (createOpsCount > 16) {
    _directComponentNames.reserve(_directComponentNames.size() + createOpsCount);
    _directSurfaceByTag.reserve(_directSurfaceByTag.size() + createOpsCount);
    _directLayoutMetrics.reserve(_directLayoutMetrics.size() + createOpsCount);
  }
  // As Fabric: a new view is only dequeued at its create; its props, event emitter, state and first frame reach it at
  // its insert, right before it is mounted, and inserts run children first, so a container holds its children when
  // it sees its first props.
  static constexpr size_t kApplied = SIZE_MAX;
  const auto byTag = [](const std::pair<Tag, size_t> &entry, Tag tag) { return entry.first < tag; };
  bool applyingInitial = false;
  auto applyPendingInitial = [&](auto &applyMount, Tag tag) {
    if (_directBatchCreates.empty() && _directPendingInitial.empty() && _directPendingFrames.empty() &&
        _directBatchFrames.empty()) {
      return;
    }
    if (!_directBatchCreates.empty()) {
      auto it = std::lower_bound(_directBatchCreates.begin(), _directBatchCreates.end(), tag, byTag);
      // A batch's creates run before its inserts, so the view exists unless its dequeue failed.
      if (it != _directBatchCreates.end() && it->first == tag && it->second != kApplied &&
          [registry findComponentViewWithTag:tag] != nil) {
        const auto operationIndex = it->second;
        it->second = kApplied;
        applyingInitial = true;
        applyMount(applyMount, batch.operations[operationIndex]);
        applyingInitial = false;
      }
    }
    if (!_directPendingInitial.empty()) {
      auto initial = _directPendingInitial.find(tag);
      if (initial != _directPendingInitial.end()) {
        DirectMountOperation create{std::move(initial->second)};
        _directPendingInitial.erase(initial);
        applyingInitial = true;
        applyMount(applyMount, create);
        applyingInitial = false;
      }
    }
    if (!_directPendingFrames.empty()) {
      auto frames = _directPendingFrames.find(tag);
      if (frames != _directPendingFrames.end()) {
        auto operations = std::move(frames->second);
        _directPendingFrames.erase(frames);
        for (const auto &operation : operations) {
          applyMount(applyMount, operation);
        }
      }
    }
    if (!_directBatchFrames.empty()) {
      for (auto it = std::lower_bound(_directBatchFrames.begin(), _directBatchFrames.end(), tag, byTag);
           it != _directBatchFrames.end() && it->first == tag;
           ++it) {
        if (it->second != kApplied) {
          const auto operationIndex = it->second;
          it->second = kApplied;
          applyMount(applyMount, batch.operations[operationIndex]);
        }
      }
    }
  };
  auto applyMountOperation = [&](auto &applyMount, const DirectMountOperation &mountOperation) -> void {
    std::visit(
        [&](const auto &operation) {
          using Operation = std::decay_t<decltype(operation)>;
          if constexpr (std::is_same_v<Operation, DirectCreateOperation>) {
            if (!applyingInitial) {
            auto unifiedName = componentNameByReactViewName(operation.componentName);
            if (unifiedName == "Image") {
              _directImageTags.insert(operation.tag);
            } else {
              _directImageTags.erase(operation.tag);
            }
            _directComponentNames.insert_or_assign(operation.tag, std::move(unifiedName));
            _directSurfaceByTag[operation.tag] = surfaceId;
            // A create may re-use a tag: React switches a View between flattened and
            // native (for example when it gains a backgroundColor), or re-uses a tag
            // for another component. The batch has already detached the previous
            // incarnation (its retire removes come first, its delete is left to this
            // create); retire its view here and keep the tag's bookkeeping.
            auto *oldView = [registry findComponentViewWithTag:operation.tag];
            const bool wasViewless = _directViewlessTags.erase(operation.tag) != 0;
            if (oldView != nil || wasViewless) {
              _directLayoutMetrics.erase(operation.tag);
              if (oldView != nil) {
                [oldView removeFromSuperview];
                [self directDropFinalize:oldView];
                if (!_directTransactionObservers.empty()) {
                  [self directUnregisterTransactionObserver:operation.tag surfaceId:surfaceId];
                }
                auto oldDescriptor = [registry componentViewDescriptorWithTag:operation.tag];
                auto oldHandle = [oldDescriptor.view.class componentDescriptorProvider].handle;
                [registry enqueueComponentViewWithComponentHandle:oldHandle
                                                              tag:operation.tag
                                          componentViewDescriptor:oldDescriptor];
                if (operation.state == nullptr && operation.layoutable &&
                    oldHandle == descriptors->at(operation.componentName).getComponentHandle()) {
                  [self directKeepState:operation.tag];
                }
              }
            }
            if (!operation.layoutable) {
              _directViewlessTags.insert(operation.tag);
              return;
            }
            const auto &dequeued = [registry
                dequeueComponentViewWithComponentHandle:descriptors->at(operation.componentName).getComponentHandle()
                                                    tag:operation.tag];
            if (dequeued.observesMountingTransactionWillMount || dequeued.observesMountingTransactionDidMount) {
              _directTransactionObservers[surfaceId][dequeued.view.tag] = dequeued.view;
            }
            _directPendingFrames.erase(operation.tag);
            _directPendingInitial.erase(operation.tag);
            return;
            }
            const auto &componentDescriptor = descriptors->at(operation.componentName);
            const auto &viewDescriptor = [registry componentViewDescriptorWithTag:operation.tag];
            // A component with its own descriptor arrives with the props that descriptor parsed
            // from the JSI value; re-parsing the folly copy would lose JS-only values.
            Props::Shared props = operation.parsedProps;
            if (props == nullptr) {
              auto &recent = _directSharedProps[surfaceId][componentDescriptor.getComponentHandle()];
              props = recent.find(operation.props);
              if (props == nullptr) {
                props = LoomCloneTypedProps(componentDescriptor, context, nullptr, operation.props);
                recent.add(operation.props, props);
              }
            }
            if (_directImageTags.count(operation.tag) != 0) {
              _directImageProps[operation.tag] = props;
              _directImageStates.erase(operation.tag);
            }
            if (operation.parsedProps != nullptr) {
              _directParsedProps[operation.tag] = props;
            } else {
              _directParsedProps.erase(operation.tag);
            }
            [viewDescriptor.view updateProps:props oldProps:nullptr];
            EventEmitter::Shared eventEmitter;
            auto instanceHandle = _directInstanceHandles.find(operation.tag);
            if (instanceHandle != _directInstanceHandles.end()) {
              eventEmitter = [self directEventEmitterForSurface:surfaceId
                                                            tag:operation.tag
                                            componentDescriptor:componentDescriptor
                                                 instanceHandle:instanceHandle->second];
              [viewDescriptor.view updateEventEmitter:eventEmitter];
            } else if (operation.tag >= LoomRenderer::kReplayTagOffset) {
              // A replayed view has no JS instance yet, but the view may report right away (a once-only
              // reporter such as safe-area-context's provider). Its emitter comes from a descriptor bound
              // to LoomEventManager's replay dispatcher, which parks those events until the node is
              // adopted (registerTarget) and never lets them reach the app's shared dispatcher.
              eventEmitter = [self directReplayEmitterForSurface:surfaceId
                                                             tag:operation.tag
                                                    viewDescriptor:viewDescriptor
                                                        scheduler:scheduler];
              if (eventEmitter) {
                [viewDescriptor.view updateEventEmitter:eventEmitter];
              }
            }
            [self directDeferFinalize:viewDescriptor.view
                                 mask:RNComponentViewUpdateMaskProps |
                                 (eventEmitter ? RNComponentViewUpdateMaskEventEmitter : RNComponentViewUpdateMaskNone)];
            auto pendingState = _directPendingStates.find(operation.tag);
            if (operation.state != nullptr && pendingState == _directPendingStates.end()) {
              // A component's state arrives with its create, as in Fabric: a view that reads it in its
              // first finalizeUpdates (the legacy interop's coordinator) must not be finalized without it.
              [viewDescriptor.view updateState:operation.state oldState:nullptr];
              [self directDeferFinalize:viewDescriptor.view mask:RNComponentViewUpdateMaskState];
              _directCompatStates[operation.tag] = operation.state;
              if (pendingState != _directPendingStates.end()) {
                _directPendingStates.erase(pendingState);
              }
            } else if (pendingState != _directPendingStates.end()) {
              [viewDescriptor.view updateState:pendingState->second oldState:nullptr];
              [self directDeferFinalize:viewDescriptor.view mask:RNComponentViewUpdateMaskState];
              _directPendingStates.erase(pendingState);
            }
          } else if constexpr (std::is_same_v<Operation, DirectUpdatePropsOperation>) {
            applyPendingInitial(applyMount, operation.tag);
            auto *view = [registry findComponentViewWithTag:operation.tag];
            if (!view) {
              if (!loom_diagnostics::reportViewProblem(
                      operation.tag,
                      "a props update reached view " + std::to_string(operation.tag) +
                          ", which has no native view (it was never created or was already removed). Loom skipped "
                          "the update; the view keeps its old props. This is a Loom bug: please report it with this "
                          "component path.",
                      true)) {
                RCTLogError(@"Loom renderer props update references missing iOS component view tag %d", operation.tag);
              }
              return;
            }
            const auto handle = [view.class componentDescriptorProvider].handle;
            const auto *componentDescriptor = [scheduler findComponentDescriptorByHandle_DO_NOT_USE_THIS_IS_BROKEN:handle];
            if (!componentDescriptor) {
              // A legacy view manager reached through the interop layer has one descriptor per component name (the
              // class's own provider is the generic interop one), so the class handle is not in the registry: look the
              // tag's component up by the name the create recorded.
              const auto name = _directComponentNames.find(operation.tag);
              if (name != _directComponentNames.end()) {
                componentDescriptor = &descriptors->at(ComponentName{name->second.c_str()});
              }
            }
            if (!componentDescriptor) {
              const auto name = _directComponentNames.find(operation.tag);
              const std::string component = name != _directComponentNames.end() ? name->second : std::string("?");
              if (!loom_diagnostics::reportViewProblem(
                      operation.tag,
                      "native component \"" + component +
                          "\" has no registered component descriptor, so its props cannot be updated. Loom skipped "
                          "the update. Check that the library providing \"" + component +
                          "\" is installed and linked (pod install), and that its codegen ran.",
                      true)) {
                RCTLogError(@"Loom renderer has no component descriptor for iOS view tag %d", operation.tag);
              }
              return;
            }
            const auto parsed = _directParsedProps.find(operation.tag);
            auto oldProps = parsed != _directParsedProps.end() ? parsed->second : [view props];
            auto newProps = operation.parsedProps != nullptr
                ? operation.parsedProps
                : [self loomCloneProps:oldProps
                                   descriptor:*componentDescriptor
                                      context:context
                                        patch:operation.props];
            if (operation.parsedProps != nullptr || parsed != _directParsedProps.end()) {
              _directParsedProps[operation.tag] = newProps;
            }
            [view updateProps:newProps oldProps:oldProps];
            [self directDeferFinalize:view mask:RNComponentViewUpdateMaskProps];
            if (_directImageTags.count(operation.tag) != 0) {
              _directImageProps[operation.tag] = newProps;
              updateImageState(operation.tag, newProps);
            }
          } else if constexpr (std::is_same_v<Operation, DirectRemoveOperation>) {
            auto *parent = [registry findComponentViewWithTag:operation.parentTag];
            auto *child = [registry findComponentViewWithTag:operation.tag];
            if (parent && child) {
              [parent unmountChildComponentView:child index:static_cast<NSInteger>(operation.index)];
            }
          } else if constexpr (std::is_same_v<Operation, DirectInsertOperation>) {
            if (operation.tag >= 1000000000) {
              // A replayed node (LoomRenderer::kReplayTagOffset) placed in the tree: this batch shows the replay.
              // Creating one is not enough, a sliced replay creates first.
              replayedTreeMounted = true;
            }
            applyPendingInitial(applyMount, operation.tag);
            auto *parent = [registry findComponentViewWithTag:operation.parentTag];
            auto *child = [registry findComponentViewWithTag:operation.tag];
            if (parent && child) {
              // As Fabric: a view is finalized before it has a parent, so what it reads from its surroundings there (a
              // web view's automatic insets) is not read halfway through the commit.
              [self directFinalizeView:child];
              [parent mountChildComponentView:child index:static_cast<NSInteger>(operation.index)];
            } else {
              if (!loom_diagnostics::reportViewProblem(
                      parent ? operation.tag : operation.parentTag,
                      std::string("inserting view ") + std::to_string(operation.tag) + " into view " +
                          std::to_string(operation.parentTag) + " failed: the " + (parent ? "child" : "parent") +
                          " has no native view. Loom skipped the insert, so this view is not on screen. This is a "
                          "Loom bug: please report it with this component path.",
                      true)) {
                RCTLogError(@"Loom renderer insert references an unmounted iOS view (parent=%d child=%d)",
                            operation.parentTag,
                            operation.tag);
              }
            }
          } else if constexpr (std::is_same_v<Operation, DirectPaddingOperation>) {
            auto &recorded = _directInsets[operation.tag];
            recorded.content = operation.insets;
            recorded.border = operation.borderWidths;
          } else if constexpr (std::is_same_v<Operation, DirectOverflowInsetOperation>) {
            _directInsets[operation.tag].overflow = operation.insets;
          } else if constexpr (std::is_same_v<Operation, DirectLayoutOperation>) {
            auto *view = [registry findComponentViewWithTag:operation.tag];
            if (!view) {
              if (_directViewlessTags.count(operation.tag) == 0) {
                loom_diagnostics::reportViewProblem(
                    operation.tag,
                    "a layout reached view " + std::to_string(operation.tag) +
                        ", which has no native view (it was never created or was already removed). Loom skipped "
                        "the layout; the view keeps its old frame. This is a Loom bug: please report it with this "
                        "component path.",
                    true);
              }
              return;
            }
            LayoutMetrics metrics;
            metrics.frame = {{operation.x, operation.y}, {operation.width, operation.height}};
            metrics.displayType = static_cast<DisplayType>(operation.displayType);
            metrics.layoutDirection = operation.layoutDirection == 2 ? LayoutDirection::RightToLeft
                                                                      : LayoutDirection::LeftToRight;
            metrics.pointScaleFactor = screenScale;
            if (auto recorded = _directInsets.find(operation.tag); recorded != _directInsets.end()) {
              const auto &insets = recorded->second;
              metrics.contentInsets.left = insets.content[0];
              metrics.contentInsets.top = insets.content[1];
              metrics.contentInsets.right = insets.content[2];
              metrics.contentInsets.bottom = insets.content[3];
              metrics.borderWidth.left = insets.border[0];
              metrics.borderWidth.top = insets.border[1];
              metrics.borderWidth.right = insets.border[2];
              metrics.borderWidth.bottom = insets.border[3];
              metrics.overflowInset.left = insets.overflow[0];
              metrics.overflowInset.top = insets.overflow[1];
              metrics.overflowInset.right = insets.overflow[2];
              metrics.overflowInset.bottom = insets.overflow[3];
            }
            auto oldMetrics = _directLayoutMetrics.find(operation.tag);
            [view updateLayoutMetrics:metrics
                     oldLayoutMetrics:oldMetrics == _directLayoutMetrics.end() ? EmptyLayoutMetrics : oldMetrics->second];
            [self directDeferFinalize:view mask:RNComponentViewUpdateMaskLayoutMetrics];
            _directLayoutMetrics[operation.tag] = metrics;
            if (auto nameIt = _directComponentNames.find(operation.tag);
                nameIt != _directComponentNames.end() && nameIt->second == "Image") {
              auto imageProps = _directImageProps.find(operation.tag);
              if (imageProps != _directImageProps.end()) {
                updateImageState(operation.tag, imageProps->second);
              }
            }
          } else if constexpr (std::is_same_v<Operation, DirectDeleteOperation>) {
            _directImageStateDeferred.erase(operation.tag);
            if (applyingPhase != LoomMountBatch::CreateAndProps) {
              _directPendingInitial.erase(operation.tag);
              _directPendingFrames.erase(operation.tag);
            }
            // A delete in the create phase retires a view replaced under the same tag:
            // the create that follows retires the old view and keeps the tag's
            // bookkeeping (instance handle, event target) for the new one.
            if (applyingPhase == LoomMountBatch::CreateAndProps) {
              return;
            }
            if (_directViewlessTags.erase(operation.tag) != 0) {
              _directComponentNames.erase(operation.tag);
              _directImageTags.erase(operation.tag);
              _directParsedProps.erase(operation.tag);
              _directSurfaceByTag.erase(operation.tag);
              if (_directEventManager) {
                _directEventManager->unregisterTarget(surfaceId, operation.tag);
              }
              _directEventFamilies.erase(operation.tag);
              _directInstanceHandles.erase(operation.tag);
              _directImageProps.erase(operation.tag);
              _directImageStates.erase(operation.tag);
              _directScrollStates.erase(operation.tag);
              _directTextStates.erase(operation.tag);
              _directCompatStates.erase(operation.tag);
              // Padding and overflow-inset operations are recorded for flattened
              // tags too, but only the mounted-view branch below erased them, so they grew with
              // every flattened node ever created.
              _directPendingStates.erase(operation.tag);
              _directLayoutMetrics.erase(operation.tag);
              _directInsets.erase(operation.tag);
              return;
            }
            // A speculative Loom renderer revision can retire a tag before
            // its create operation reaches the component-view registry. Such
            // a delete has no native descriptor to recycle. Keep this boundary
            // defensive because descriptor lookup assumes the tag is mounted.
            if (![registry findComponentViewWithTag:operation.tag]) {
              _directEventFamilies.erase(operation.tag);
              _directInstanceHandles.erase(operation.tag);
              _directComponentNames.erase(operation.tag);
              _directImageTags.erase(operation.tag);
              _directParsedProps.erase(operation.tag);
              _directSurfaceByTag.erase(operation.tag);
              if (_directEventManager) {
                _directEventManager->unregisterTarget(surfaceId, operation.tag);
              }
              _directPendingStates.erase(operation.tag);
              _directImageProps.erase(operation.tag);
              _directImageStates.erase(operation.tag);
              _directScrollStates.erase(operation.tag);
              _directTextStates.erase(operation.tag);
              _directCompatStates.erase(operation.tag);
              _directLayoutMetrics.erase(operation.tag);
              _directInsets.erase(operation.tag);
              return;
            }
            auto descriptor = [registry componentViewDescriptorWithTag:operation.tag];
            [self directDropFinalize:descriptor.view];
            if (!_directTransactionObservers.empty()) {
              [self directUnregisterTransactionObserver:operation.tag surfaceId:surfaceId];
            }
            const auto handle = [descriptor.view.class componentDescriptorProvider].handle;
            [registry enqueueComponentViewWithComponentHandle:handle
                                                          tag:operation.tag
                                      componentViewDescriptor:descriptor];
            _directEventFamilies.erase(operation.tag);
            _directInstanceHandles.erase(operation.tag);
            _directComponentNames.erase(operation.tag);
              _directImageTags.erase(operation.tag);
              _directParsedProps.erase(operation.tag);
            // This branch used to leave `_directSurfaceByTag` behind, so the map
            // grew with every tag the surface ever created and `unregisterSurface`
            // kept iterating dead entries.
            _directSurfaceByTag.erase(operation.tag);
            if (_directEventManager) {
              _directEventManager->unregisterTarget(surfaceId, operation.tag);
            }
            _directPendingStates.erase(operation.tag);
            _directImageProps.erase(operation.tag);
            _directImageStates.erase(operation.tag);
            _directScrollStates.erase(operation.tag);
            _directTextStates.erase(operation.tag);
            _directCompatStates.erase(operation.tag);
            _directLayoutMetrics.erase(operation.tag);
            _directInsets.erase(operation.tag);
          }
        },
        mountOperation);
  };
  auto applyOperation = [&](size_t operationIndex) {
    applyMountOperation(applyMountOperation, batch.operations.at(operationIndex));
  };

  // The padding and layout of a view that is still waiting for its insert reach it there; the others keep their
  // place after the inserts.
  const bool createsViews = !batch.phaseOperationIndexes[LoomMountBatch::CreateAndProps].empty() ||
      !_directPendingInitial.empty();
  std::vector<size_t> placedFirst;
  std::vector<size_t> placedLater;
  _directBatchCreates.clear();
  _directBatchFrames.clear();
  const auto byTagOnly = [](const std::pair<Tag, size_t> &a, const std::pair<Tag, size_t> &b) { return a.first < b.first; };
  if (createsViews) {
    for (const auto operationIndex : batch.phaseOperationIndexes[LoomMountBatch::CreateAndProps]) {
      if (const auto *create = std::get_if<DirectCreateOperation>(&batch.operations[operationIndex]);
          create != nullptr && create->layoutable) {
        _directBatchCreates.emplace_back(create->tag, operationIndex);
      }
    }
    std::stable_sort(_directBatchCreates.begin(), _directBatchCreates.end(), byTagOnly);
    for (const auto phase : {LoomMountBatch::Padding, LoomMountBatch::Layout}) {
      for (const auto operationIndex : batch.phaseOperationIndexes[phase]) {
        const Tag tag = std::visit([](const auto &op) { return static_cast<Tag>(op.tag); }, batch.operations[operationIndex]);
        const auto created = std::lower_bound(_directBatchCreates.begin(), _directBatchCreates.end(), tag, byTag);
        if ((created != _directBatchCreates.end() && created->first == tag) ||
            (!_directPendingInitial.empty() && _directPendingInitial.count(tag) != 0)) {
          _directBatchFrames.emplace_back(tag, operationIndex);
        } else if (_directLayoutMetrics.find(tag) == _directLayoutMetrics.end()) {
          placedFirst.push_back(operationIndex);
        } else {
          placedLater.push_back(operationIndex);
        }
      }
    }
    const auto &inserts = batch.phaseOperationIndexes[LoomMountBatch::Inserts];
    if (inserts.size() > 1) {
      // Assemble newly-created subtrees bottom-up so children are attached while their parent is still
      // off-window; UIKit then runs didMoveToWindow and trait propagation once per subtree instead of
      // once per view. Sibling order within each parent is preserved.
      std::unordered_set<Tag> createdTags;
      createdTags.reserve(batch.phaseOperationIndexes[LoomMountBatch::CreateAndProps].size());
      for (const auto opIdx : batch.phaseOperationIndexes[LoomMountBatch::CreateAndProps]) {
        if (const auto *create = std::get_if<DirectCreateOperation>(&batch.operations[opIdx]);
            create != nullptr && create->layoutable) {
          createdTags.insert(create->tag);
        }
      }
      std::unordered_set<Tag> createdAndInserted;
      std::unordered_map<Tag, std::vector<size_t>> childrenByParent;
      childrenByParent.reserve(inserts.size());
      for (const auto opIdx : inserts) {
        const auto &ins = std::get<DirectInsertOperation>(batch.operations[opIdx]);
        if (createdTags.count(ins.tag) != 0) {
          createdAndInserted.insert(ins.tag);
        }
        if (createdTags.count(ins.parentTag) != 0) {
          childrenByParent[ins.parentTag].push_back(opIdx);
        }
      }
      if (!childrenByParent.empty()) {
        std::unordered_set<Tag> emittedParents;
        emittedParents.reserve(childrenByParent.size());
        std::vector<size_t> orderedInserts;
        orderedInserts.reserve(inserts.size());
        auto emitChildren = [&](auto &&self, Tag parentTag) -> void {
          if (!emittedParents.insert(parentTag).second) {
            return;
          }
          auto it = childrenByParent.find(parentTag);
          if (it == childrenByParent.end()) {
            return;
          }
          for (const auto childOpIdx : it->second) {
            const auto &childIns = std::get<DirectInsertOperation>(batch.operations[childOpIdx]);
            if (createdAndInserted.count(childIns.tag) != 0 && childrenByParent.count(childIns.tag) != 0) {
              self(self, childIns.tag);
            }
            orderedInserts.push_back(childOpIdx);
          }
        };
        for (const auto opIdx : inserts) {
          const auto &ins = std::get<DirectInsertOperation>(batch.operations[opIdx]);
          if (createdAndInserted.count(ins.parentTag) != 0) {
            continue;
          }
          if (createdAndInserted.count(ins.tag) != 0 && childrenByParent.count(ins.tag) != 0) {
            emitChildren(emitChildren, ins.tag);
          }
          orderedInserts.push_back(opIdx);
        }
        if (orderedInserts.size() == inserts.size()) {
          placedFirst.insert(placedFirst.end(), orderedInserts.begin(), orderedInserts.end());
        } else {
          // Defensive fallback if a newly created parent was not itself inserted in this batch.
          placedFirst.insert(placedFirst.end(), inserts.begin(), inserts.end());
        }
      } else {
        placedFirst.insert(placedFirst.end(), inserts.begin(), inserts.end());
      }
    } else {
      placedFirst.insert(placedFirst.end(), inserts.begin(), inserts.end());
    }
  }
  std::stable_sort(_directBatchFrames.begin(), _directBatchFrames.end(), byTagOnly);
  static const std::vector<size_t> kNone;
  for (applyingPhase = 0; applyingPhase < LoomMountBatch::PhaseCount; ++applyingPhase) {
    const auto &indexes = !createsViews ? batch.phaseOperationIndexes[applyingPhase]
        : applyingPhase == LoomMountBatch::Inserts ? placedFirst
        : applyingPhase == LoomMountBatch::Padding ? kNone
        : applyingPhase == LoomMountBatch::Layout ? placedLater
        : batch.phaseOperationIndexes[applyingPhase];
    for (const auto operationIndex : indexes) {
      @try {
        applyOperation(operationIndex);
      } @catch (NSException *exception) {
        // The surface fails with what was being applied, not only the exception.
        static const char *const kinds[] = {
            "create", "update props", "insert", "remove", "layout", "delete", "padding", "overflow inset"};
        const auto &operation = batch.operations.at(operationIndex);
        const Tag tag = std::visit([](const auto &op) { return static_cast<Tag>(op.tag); }, operation);
        const auto name = _directComponentNames.find(tag);
        std::string message = std::string("applying ") + kinds[operation.index()] + " to view " + std::to_string(tag);
        if (name != _directComponentNames.end()) {
          message += " (" + name->second + ")";
        }
        message += " threw " + std::string(exception.name.UTF8String) + ": " +
            std::string(exception.reason != nil ? exception.reason.UTF8String : "no reason");
        throw std::runtime_error(message);
      }
    }
  }
  // A view created here but inserted by a later batch keeps what it waits for.
  for (const auto &[tag, operationIndex] : _directBatchCreates) {
    if (operationIndex != kApplied && [registry findComponentViewWithTag:tag] != nil) {
      _directPendingInitial.insert_or_assign(tag, std::get<DirectCreateOperation>(batch.operations[operationIndex]));
    }
  }
  for (const auto &[tag, operationIndex] : _directBatchFrames) {
    if (operationIndex != kApplied && [registry findComponentViewWithTag:tag] != nil) {
      _directPendingFrames[tag].push_back(batch.operations[operationIndex]);
    }
  }
  _directBatchCreates.clear();
  _directBatchFrames.clear();
  [self directFinalizeUpdates];
  LoomTextSetApplyingAnimationFrame(false);
  if (!batch.animationFrame) {
    LoomTextPlacesChanged();
  }
  // Views this batch created had no ancestors before it ran, and ones it deleted have none now: an observer
  // is touched if either walk reached it.
  NSHashTable *touchedAfter = [self directObserversTouchedBy:batch surfaceId:surfaceId registry:registry];
  if (touchedObservers != nil && touchedAfter != nil) {
    for (id view in touchedObservers) {
      [touchedAfter addObject:view];
    }
  }
  [self directNotifyTransactionObservers:surfaceId
                                  before:NO
                             transaction:transactionForObservers
                                    only:touchedAfter];
  [_mountingManager.delegate mountingManager:_mountingManager didMountComponentsWithRootTag:surfaceId];
  if (replayedTreeMounted) {
    // The surface starts only once the bundle has run; until then its hosting view keeps the surface view out of
    // the window. A mounted replay is the surface's first mount, so it shows now.
    [[self surfaceForRootTag:surfaceId] loomReplayDidMount];
    // The replayed tree is on screen with this commit: the native splash may hide with it.
    RCTLoomStartupFirstFrame([_mountingManager.componentViewRegistry findComponentViewWithTag:surfaceId].window);
  }
}

- (void)directRegisterTransactionObserver:(UIView<RCTComponentViewProtocol> *)view surfaceId:(SurfaceId)surfaceId
{
  if ([view respondsToSelector:@selector(mountingTransactionWillMount:withSurfaceTelemetry:)] ||
      [view respondsToSelector:@selector(mountingTransactionDidMount:withSurfaceTelemetry:)]) {
    _directTransactionObservers[surfaceId][view.tag] = view;
  }
}

- (void)directUnregisterTransactionObserver:(Tag)tag surfaceId:(SurfaceId)surfaceId
{
  auto observers = _directTransactionObservers.find(surfaceId);
  if (observers != _directTransactionObservers.end()) {
    observers->second.erase(tag);
    if (observers->second.empty()) {
      _directTransactionObservers.erase(observers);
    }
  }
}

/**
 * The transaction observers of the surface that contain a view the batch creates, updates, lays out,
 * inserts into, removes from or deletes (an observer is told about a transaction that can change its
 * subtree). Nil when the surface has none. Each view's ancestor chain is walked once per batch.
 */
- (NSHashTable *)directObserversTouchedBy:(const LoomMountBatch &)batch
                                surfaceId:(SurfaceId)surfaceId
                                 registry:(RCTComponentViewRegistry *)registry
{
  auto observers = _directTransactionObservers.find(surfaceId);
  if (observers == _directTransactionObservers.end() || observers->second.empty()) {
    return nil;
  }
  std::unordered_set<const void *> candidates;
  candidates.reserve(observers->second.size());
  for (const auto &[tag, view] : observers->second) {
    UIView *strongView = view;
    if (strongView != nil) {
      candidates.insert((__bridge const void *)strongView);
    }
  }
  NSHashTable *touched = [NSHashTable weakObjectsHashTable];
  if (candidates.empty()) {
    return touched;
  }
  // Holds pointers only and grows in blocks: a node of an std::unordered_set is an allocation per view.
  const auto visited = CFAutorelease(CFSetCreateMutable(kCFAllocatorDefault, 0, nullptr));
  size_t touchedCount = 0;
  auto walk = [&](Tag tag) {
    for (UIView *view = [registry findComponentViewWithTag:tag];
         view != nil && !CFSetContainsValue((CFSetRef)visited, (__bridge const void *)view);
         view = view.superview) {
      CFSetAddValue((CFMutableSetRef)visited, (__bridge const void *)view);
      if (candidates.count((__bridge const void *)view) != 0) {
        [touched addObject:view];
        ++touchedCount;
      }
    }
  };
  for (const auto &operation : batch.operations) {
    std::visit(
        [&](const auto &op) {
          walk(op.tag);
          if constexpr (requires { op.parentTag; }) {
            walk(op.parentTag);
          }
        },
        operation);
    if (touchedCount == candidates.size()) {
      break;
    }
  }
  return touched;
}

- (void)directNotifyTransactionObservers:(SurfaceId)surfaceId
                                  before:(BOOL)before
                             transaction:(const std::function<const MountingTransaction &()> &)transaction
                                    only:(NSHashTable *)only
{
  auto observers = _directTransactionObservers.find(surfaceId);
  if (observers == _directTransactionObservers.end() || (only != nil && only.count == 0)) {
    return;
  }
  // Observers may mount or unmount views (and so change this map) while being notified.
  NSMutableArray<UIView<RCTMountingTransactionObserving> *> *views = [NSMutableArray new];
  for (const auto &[tag, view] : observers->second) {
    UIView<RCTComponentViewProtocol> *strongView = view;
    if (strongView != nil && (only == nil || [only containsObject:strongView])) {
      [views addObject:(UIView<RCTMountingTransactionObserving> *)strongView];
    }
  }
  const SurfaceTelemetry telemetry;
  // A ScrollView reads nothing from the transaction, so it is not built for one: an object per operation.
  static const auto *const emptyTransaction = new MountingTransaction(0, 0, {}, TransactionTelemetry{});
  Class scrollViewClass = NSClassFromString(@"RCTScrollViewComponentView");
  for (UIView<RCTMountingTransactionObserving> *view in views) {
    const bool readsIt = view.class != scrollViewClass;
    if (before) {
      if ([view respondsToSelector:@selector(mountingTransactionWillMount:withSurfaceTelemetry:)]) {
        [view mountingTransactionWillMount:readsIt ? transaction() : *emptyTransaction withSurfaceTelemetry:telemetry];
      }
    } else if ([view respondsToSelector:@selector(mountingTransactionDidMount:withSurfaceTelemetry:)]) {
      [view mountingTransactionDidMount:readsIt ? transaction() : *emptyTransaction withSurfaceTelemetry:telemetry];
    }
  }
}

// The batch as the ShadowViewMutations Fabric would have produced for it, in the order they are
// applied. Shadow views carry the tag and component name; Loom keeps no props or state objects
// for them.
- (ShadowViewMutationList)directMutationsForBatch:(const LoomMountBatch &)batch
                                      descriptors:(const ComponentDescriptorRegistry &)descriptors
{
  ShadowViewMutationList mutations;
  auto shadowView = [](Tag tag, ComponentName componentName) {
    ShadowView view;
    view.tag = tag;
    view.componentName = componentName;
    return view;
  };
  std::unordered_map<Tag, ComponentName> names;
  for (const auto &phase : batch.phaseOperationIndexes) {
    for (const auto operationIndex : phase) {
      std::visit(
          [&](const auto &operation) {
            using Operation = std::decay_t<decltype(operation)>;
            if constexpr (std::is_same_v<Operation, DirectCreateOperation>) {
              if (operation.layoutable) {
                const auto name = descriptors.at(operation.componentName).getComponentName();
                names[operation.tag] = name;
                mutations.push_back(ShadowViewMutation::CreateMutation(shadowView(operation.tag, name)));
              }
            } else if constexpr (std::is_same_v<Operation, DirectUpdatePropsOperation>) {
              auto view = shadowView(operation.tag, names.count(operation.tag) ? names[operation.tag] : nullptr);
              mutations.push_back(ShadowViewMutation::UpdateMutation(view, view, kNoTag));
            } else if constexpr (std::is_same_v<Operation, DirectInsertOperation>) {
              mutations.push_back(ShadowViewMutation::InsertMutation(
                  operation.parentTag, shadowView(operation.tag, nullptr), static_cast<int>(operation.index)));
            } else if constexpr (std::is_same_v<Operation, DirectRemoveOperation>) {
              mutations.push_back(ShadowViewMutation::RemoveMutation(
                  operation.parentTag, shadowView(operation.tag, nullptr), static_cast<int>(operation.index)));
            } else if constexpr (std::is_same_v<Operation, DirectDeleteOperation>) {
              mutations.push_back(ShadowViewMutation::DeleteMutation(shadowView(operation.tag, nullptr)));
            }
          },
          batch.operations.at(operationIndex));
    }
  }
  return mutations;
}

- (void)schedulerDirectRendererFailSurface:(SurfaceId)surfaceId reason:(const std::string &)reason
{
  RCTLogError(@"Loom renderer failed surface %d: %s", surfaceId, reason.c_str());
}

- (void)directUpdateImageStateForTag:(Tag)tag surfaceId:(SurfaceId)surfaceId props:(const Props::Shared &)props
{
  RCTScheduler *scheduler = [self scheduler];
  if (!scheduler) {
    return;
  }
  struct BatchFinalizeScope {
    RCTSurfacePresenter *presenter;
    explicit BatchFinalizeScope(RCTSurfacePresenter *p) : presenter(p) { presenter->_directInBatch = YES; }
    ~BatchFinalizeScope() { presenter->_directInBatch = NO; }
  } batchFinalizeScope(self);
  auto registry = _mountingManager.componentViewRegistry;
  const auto componentName = _directComponentNames.find(tag);
  const auto layoutMetrics = _directLayoutMetrics.find(tag);
  auto *view = [registry findComponentViewWithTag:tag];
  if (view == nullptr || componentName == _directComponentNames.end() ||
      componentName->second != "Image" ||
      layoutMetrics == _directLayoutMetrics.end()) {
    return;
  }
  // As Fabric: an image requests its source when it is laid out, and a node with no display (an inline image
  // that text truncation clips) is not laid out, so it keeps the image state it had.
  if (layoutMetrics->second.displayType == DisplayType::None) {
    return;
  }
  // A replayed view has no event emitter until its node is adopted, and RCTImageComponentView sends
  // `onLoadStart` as soon as it has a state: wait for the emitter (see RegisterEventTarget).
  if (_directEventFamilies.find(tag) == _directEventFamilies.end()) {
    _directImageStateDeferred.insert(tag);
    return;
  }

  const auto &imageProps = static_cast<const ImageProps &>(*props);
  const auto contentSize = layoutMetrics->second.getContentFrame().size;
  const auto scale = layoutMetrics->second.pointScaleFactor;

  ImageSource imageSource{ImageSource::Type::Invalid};
  if (imageProps.sources.size() == 1) {
    imageSource = imageProps.sources.front();
    imageSource.size = contentSize;
    imageSource.scale = scale;
  } else if (!imageProps.sources.empty()) {
    const auto targetArea = contentSize.width * contentSize.height * scale * scale;
    auto bestFit = std::numeric_limits<Float>::infinity();
    for (const auto &source : imageProps.sources) {
      const auto sourceScale = source.scale == 0 ? scale : source.scale;
      const auto sourceArea = source.size.width * source.size.height *
          sourceScale * sourceScale;
      const auto fit = std::abs(1 - sourceArea / targetArea);
      if (fit < bestFit) {
        bestFit = fit;
        imageSource = source;
      }
    }
    imageSource.size = contentSize;
    imageSource.scale = scale;
  }

  const ImageRequestParams requestParams{imageProps.blurRadius};
  const auto oldState = _directImageStates.find(tag);
  if (oldState != _directImageStates.end() &&
      oldState->second->getData().getImageSource() == imageSource &&
      oldState->second->getData().getImageRequestParams() == requestParams) {
    return;
  }

  if (!_directImageManager) {
    _directImageManager = getManagerByName<ImageManager>(
        _contextContainer, ImageManagerKey);
  }
  ImageState imageState{
      imageSource,
      _directImageManager->requestImage(
          imageSource, surfaceId, requestParams, tag),
      requestParams};
  auto stateData = std::make_shared<const ImageState>(std::move(imageState));
  auto state = std::make_shared<const LoomSinkState<ImageShadowNode::ConcreteState>>(std::move(stateData));
  [view updateState:state oldState:nullptr];
  [self directDeferFinalize:view mask:RNComponentViewUpdateMaskState];
  _directImageStates[tag] = std::move(state);
}

// States are sent ahead of the batch, so the latest one of a tag whose view the batch replaces went to the old view.
- (void)directKeepState:(Tag)tag
{
  State::Shared state;
  if (auto text = _directTextStates.find(tag); text != _directTextStates.end()) {
    state = text->second.state;
  } else if (auto scroll = _directScrollStates.find(tag); scroll != _directScrollStates.end()) {
    state = scroll->second;
  } else if (auto component = _directCompatStates.find(tag); component != _directCompatStates.end()) {
    state = component->second;
  }
  if (state != nullptr) {
    _directPendingStates.try_emplace(tag, std::move(state));
  }
}

// A created view still waiting for its insert, where it gets its props, emitter and state (as Fabric).
- (BOOL)directAwaitsInsert:(Tag)tag
{
  if (!_directPendingInitial.empty() && _directPendingInitial.count(tag) != 0) {
    return YES;
  }
  if (_directBatchCreates.empty()) {
    return NO;
  }
  const auto created = std::lower_bound(
      _directBatchCreates.begin(), _directBatchCreates.end(), tag, [](const auto &entry, Tag t) { return entry.first < t; });
  return created != _directBatchCreates.end() && created->first == tag && created->second != SIZE_MAX;
}

- (void)schedulerDirectRendererRegisterEventTarget:(SurfaceId)surfaceId
                                               tag:(Tag)tag
                                    instanceHandle:(InstanceHandle::Shared)instanceHandle
{
  if (!instanceHandle) {
    return;
  }
  _directSurfaceByTag[tag] = surfaceId;
  _directInstanceHandles[tag] = instanceHandle;
  auto scheduler = [self scheduler];
  if (scheduler) {
    [self directEventManager:scheduler];
    // Register before the component-view lookup: flattened tags have no view,
    // and they are exactly the ones whose onLayout/responder events were being
    // dropped.
    _directEventManager->registerTarget(surfaceId, tag, instanceHandle);
  }
  if ([self directAwaitsInsert:tag]) {
    return;
  }
  const auto componentName = _directComponentNames.find(tag);
  if (auto *view = [_mountingManager.componentViewRegistry findComponentViewWithTag:tag];
      view && componentName != _directComponentNames.end() && scheduler) {
    auto descriptors = scheduler.directRendererComponentDescriptorRegistry;
    if (!descriptors) {
      return;
    }
    auto eventEmitter = [self directEventEmitterForSurface:surfaceId
                                                       tag:tag
                                       componentDescriptor:descriptors->at(componentName->second)
                                            instanceHandle:std::move(instanceHandle)];
    [view updateEventEmitter:eventEmitter];
    [self directDeferFinalize:view mask:RNComponentViewUpdateMaskEventEmitter];
    // An image state that had to wait for this emitter (a replayed view, adopted just now).
    if (_directImageStateDeferred.erase(tag) != 0) {
      if (const auto props = _directImageProps.find(tag); props != _directImageProps.end()) {
        [self directUpdateImageStateForTag:tag surfaceId:surfaceId props:props->second];
      }
    }
  }
}

- (void)schedulerDirectRendererUnregisterEventTarget:(SurfaceId)surfaceId tag:(Tag)tag
{
  if (_directEventManager) {
    _directEventManager->unregisterTarget(surfaceId, tag);
  }
  _directEventFamilies.erase(tag);
  _directInstanceHandles.erase(tag);
  // Component views require a typed, non-null EventEmitter in
  // updateEventEmitter:. The corresponding delete/recycle operation resets
  // the emitter through prepareForRecycle; a replacement target will install
  // its emitter when it is registered. Clearing it here passes nullptr to
  // RCTViewComponentView, whose type assertion intentionally rejects it.
}

- (void)schedulerDirectRendererDispatchEvent:(SurfaceId)surfaceId
                                         tag:(Tag)tag
                                       name:(const std::string &)name
                                     payload:(folly::dynamic)payload
                                    category:(RawEvent::Category)category
                                      unique:(BOOL)unique
{
  if (!_directEventManager) {
    return;
  }
  // The manager owns the target registry, so a tag without a component view
  // (flattened View, virtual text) still dispatches.
  _directEventManager->dispatch(
      surfaceId,
      tag,
      name,
      std::move(payload),
      category,
      unique,
      HighResTimeStamp::now());
}

- (void)schedulerDirectRendererDispatchPayload:(SurfaceId)surfaceId
                                           tag:(Tag)tag
                                          name:(const std::string &)name
                                       payload:(SharedEventPayload)payload
                                      category:(RawEvent::Category)category
                                        unique:(BOOL)unique
{
  if (!_directEventManager) {
    return;
  }
  _directEventManager->dispatchPayload(surfaceId, tag, name, std::move(payload), category, unique);
}

- (BOOL)schedulerDirectRendererCanMeasureTextOnWorker
{
  RCTAssertMainQueue();
  const auto scale = RCTScreenScale();
#if LOOM_RENDERER
  // Reading it looks up the main bundle's path every time, and this is asked on every commit.
  if (_contentSizeMultiplier == 0) {
    _contentSizeMultiplier = RCTFontSizeMultiplier();
  }
  const float multiplier = _contentSizeMultiplier;
#else
  const auto multiplier = RCTFontSizeMultiplier();
#endif
#if LOOM_RENDERER
  if (_directTextScale.load() != scale || _directFontSizeMultiplier.load() != multiplier) {
    // Do not mutate settings observed by an already published text packet.
    if (RCTScheduler *scheduler = [self scheduler]) {
      LoomBinding::synchronizeWorkerForUIManager(*scheduler.uiManager);
    }
  }
#endif
  _directTextScale.store(scale);
  _directFontSizeMultiplier.store(multiplier);
  return !RCTHasFontHandlerSet();
}

- (void)loomContentSizeDidChange
{
  _contentSizeMultiplier = 0;
  _directSharedProps.clear();
}

- (void)loomDropSharedProps
{
  _directSharedProps.clear();
}

- (float)loomFontSizeMultiplier
{
#if LOOM_RENDERER
  return _directFontSizeMultiplier.load();
#else
  return RCTFontSizeMultiplier();
#endif
}

- (LoomTextMeasurement)schedulerDirectRendererMeasureTextRun:(SurfaceId)surfaceId
                                          attributedString:(const AttributedString &)attributedString
                                       paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                              minimumSize:(const facebook::react::Size &)minimumSize
                                              maximumSize:(const facebook::react::Size &)maximumSize
{
  @autoreleasepool {
  if (!_directTextLayoutManager) {
    _directTextLayoutManager = std::make_shared<TextLayoutManager>(_contextContainer);
  }
  TextLayoutContext layoutContext;
  layoutContext.surfaceId = surfaceId;
#if LOOM_RENDERER
  layoutContext.pointScaleFactor = _directTextScale.load();
#else
  layoutContext.pointScaleFactor = RCTScreenScale();
#endif
  LayoutConstraints constraints;
  constraints.minimumSize = minimumSize;
  constraints.maximumSize = maximumSize;
  auto measurement = _directTextLayoutManager
      ->measure(AttributedStringBox{attributedString}, paragraphAttributes, layoutContext, constraints);
  LoomTextMeasurement result;
  result.size = measurement.size;
  result.minimumSize = minimumSize;
  result.maximumSize = maximumSize;
  result.pointScaleFactor = layoutContext.pointScaleFactor;
  result.valid = true;
  result.attachments = LoomTextLayoutManagerServices::loomAttachmentsFrom(measurement.attachments);
  return result;
  }
}

- (LoomTextLines)schedulerDirectRendererMeasureLines:(const AttributedString &)attributedString
                                 paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                size:(const facebook::react::Size &)size
{
  @autoreleasepool {
    if (!_directTextLayoutManager) {
      _directTextLayoutManager = std::make_shared<TextLayoutManager>(_contextContainer);
    }
    return LoomTextLayoutManagerServices::linesFrom(
               *_directTextLayoutManager, attributedString, paragraphAttributes, size)
        .value_or(LoomTextLines{});
  }
}

- (std::optional<facebook::react::Size>)schedulerDirectRendererMeasureText:(SurfaceId)surfaceId
                                          attributedString:(const AttributedString &)attributedString
                                       paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                               minimumSize:(const facebook::react::Size &)minimumSize
                                               maximumSize:(const facebook::react::Size &)maximumSize
{
  LoomTextMeasurement measurement = [self schedulerDirectRendererMeasureTextRun:surfaceId
                                                               attributedString:attributedString
                                                            paragraphAttributes:paragraphAttributes
                                                                    minimumSize:minimumSize
                                                                    maximumSize:maximumSize];
  if (!measurement.valid) {
    return std::nullopt;
  }
  return measurement.size;
}

- (std::optional<facebook::react::Size>)schedulerDirectRendererMeasureNativeContent:(SurfaceId)surfaceId
                                                                              box:(const AttributedStringBox &)box
                                                              paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                                      minimumSize:(const facebook::react::Size &)minimumSize
                                                                      maximumSize:(const facebook::react::Size &)maximumSize
{
  @autoreleasepool {
    if (!_directTextLayoutManager) {
      _directTextLayoutManager = std::make_shared<TextLayoutManager>(_contextContainer);
    }
    TextLayoutContext layoutContext;
    layoutContext.surfaceId = surfaceId;
    layoutContext.pointScaleFactor = _directTextScale.load();
    LayoutConstraints constraints;
    constraints.minimumSize = minimumSize;
    constraints.maximumSize = maximumSize;
    return _directTextLayoutManager->measure(box, paragraphAttributes, layoutContext, constraints).size;
  }
}

- (LoomTextMeasurement)schedulerDirectRendererPrepareText:(SurfaceId)surfaceId
                                           attributedString:(const AttributedString &)attributedString
                                        paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                               minimumSize:(const facebook::react::Size &)minimumSize
                                               maximumSize:(const facebook::react::Size &)maximumSize
{
  LoomTextMeasurement result = [self schedulerDirectRendererMeasureTextRun:surfaceId
                                                         attributedString:attributedString
                                                      paragraphAttributes:paragraphAttributes
                                                              minimumSize:minimumSize
                                                              maximumSize:maximumSize];
  result.minimumSize = minimumSize;
  result.maximumSize = maximumSize;
#if LOOM_RENDERER
  result.pointScaleFactor = _directTextScale.load();
#else
  result.pointScaleFactor = RCTScreenScale();
#endif
  result.valid = true;
  return result;
}

- (LoomTextMeasurement)schedulerDirectRendererPrepareTextForMount:(SurfaceId)surfaceId
                                                  attributedString:(const AttributedString &)attributedString
                                               paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
                                                      minimumSize:(const facebook::react::Size &)minimumSize
                                                      maximumSize:(const facebook::react::Size &)maximumSize
{
  return [self schedulerDirectRendererPrepareText:surfaceId
                                  attributedString:attributedString
                               paragraphAttributes:paragraphAttributes
                                      minimumSize:minimumSize
                                      maximumSize:maximumSize];
}

- (void)schedulerDirectRendererUpdateTextState:(const facebook::react::LoomTextStateUpdate &)update
{
  if (update.kind == LoomTextStateKind::TextInput) {
    // Published only for the initial content, a controlled `value` and animated text: each is the field's content.
    const Tag inputTag = update.tag;
    auto previousInputState = _directCompatStates.find(inputTag);
    State::Shared oldInputState = previousInputState == _directCompatStates.end() ? nullptr : previousInputState->second;
    _directSurfaceByTag[inputTag] = update.surfaceId;
    auto inputData = std::make_shared<const TextInputState>(
        AttributedStringBox{*update.attributedString},
        *update.attributedString,
        update.paragraphAttributes,
        update.mostRecentEventCount);
    // The field reports its own typing through its state; the renderer measures what it now holds.
    const SurfaceId inputSurface = update.surfaceId;
    State::Shared inputState = std::make_shared<const LoomSinkState<TextInputShadowNode::ConcreteState>>(
        std::move(inputData), [inputSurface, inputTag](StateData::Shared next) {
      const auto &data = *static_cast<const TextInputState *>(next.get());
      LoomBinding::recordNativeTextInput(
          inputSurface,
          inputTag,
          1,
          std::make_shared<const AttributedStringBox>(data.attributedStringBox));
    });
    _directCompatStates[inputTag] = inputState;
    if (auto *view = [self directAwaitsInsert:inputTag] ? nil : [_mountingManager.componentViewRegistry findComponentViewWithTag:inputTag]) {
      [view updateState:inputState oldState:oldInputState];
      [self directDeferFinalize:view mask:RNComponentViewUpdateMaskState];
    } else {
      _directPendingStates[inputTag] = std::move(inputState);
    }
    return;
  }
  switch (update.kind) {
    case LoomTextStateKind::Text:
    case LoomTextStateKind::Paragraph:
    case LoomTextStateKind::SelectableParagraph:
      break;
    case LoomTextStateKind::TextInput:
    case LoomTextStateKind::Other:
      return;
  }
  const SurfaceId surfaceId = update.surfaceId;
  const Tag tag = update.tag;
  const auto &layoutSize = update.prepared.size;
  _directSurfaceByTag[tag] = surfaceId;
  if (!_directTextLayoutManager) {
    _directTextLayoutManager = std::make_shared<TextLayoutManager>(_contextContainer);
  }
  ParagraphShadowNode::ConcreteState::Shared state;
  auto &last = _directTextStates[tag];
  if (last.state && last.attributedString == update.attributedString &&
      last.paragraphAttributes == update.paragraphAttributes && last.layoutSize == layoutSize) {
    state = last.state;
  } else {
    // RCTParagraphComponentView draws into state.layoutSize (the content box, as ParagraphShadowNode
    // sets it); a zero size would draw the paragraph unwrapped. The string copy here is the one the
    // platform state type requires.
    ParagraphState data{
        .attributedString = *update.attributedString,
        .paragraphAttributes = update.paragraphAttributes,
        .layoutManager = _directTextLayoutManager,
        .layoutSize = layoutSize};
    auto sharedData = std::make_shared<const ParagraphState>(std::move(data));
    state = std::make_shared<const LoomSinkState<ParagraphShadowNode::ConcreteState>>(sharedData);
    last.attributedString = update.attributedString;
    last.paragraphAttributes = update.paragraphAttributes;
    last.layoutSize = layoutSize;
    last.state = state;
  }
  if (auto *view = [self directAwaitsInsert:tag] ? nil : [_mountingManager.componentViewRegistry findComponentViewWithTag:tag]) {
    [view updateState:state oldState:nullptr];
    [self directDeferFinalize:view mask:RNComponentViewUpdateMaskState];
  } else {
    _directPendingStates[tag] = std::move(state);
  }
}

- (void)schedulerDirectRendererUpdateComponentState:(SurfaceId)surfaceId
                                                tag:(Tag)tag
                                              state:(const State::Shared &)state
{
  // Fabric compatibility layer: the state object of the component's own ShadowNode (made by its
  // ComponentDescriptor, with a live family), so the view's `state->updateState(...)` reaches
  // the Loom renderer the way it reaches the shadow tree in Fabric.
  _directSurfaceByTag[tag] = surfaceId;
  auto oldState = _directCompatStates.find(tag);
  if (oldState != _directCompatStates.end() && oldState->second == state) {
    return; // already applied with the view's create
  }
  if (auto *view = [self directAwaitsInsert:tag] ? nil : [_mountingManager.componentViewRegistry findComponentViewWithTag:tag]) {
    [view updateState:state oldState:oldState == _directCompatStates.end() ? nullptr : oldState->second];
    [self directDeferFinalize:view mask:RNComponentViewUpdateMaskState];
  } else {
    _directPendingStates[tag] = state;
  }
  _directCompatStates[tag] = state;
}

- (void)schedulerDirectRendererUpdateScrollContentBounds:(SurfaceId)surfaceId
                                                       tag:(Tag)tag
                                                      props:(const folly::dynamic &)props
                                                     bounds:(const facebook::react::Rect &)bounds
{
  _directSurfaceByTag[tag] = surfaceId;
  facebook::react::Point contentOffset{};
  if (props.isObject() && props.count("contentOffset") != 0) {
    const auto &offset = props["contentOffset"];
    if (offset.isObject()) {
      const auto *x = offset.get_ptr("x");
      const auto *y = offset.get_ptr("y");
      if (x != nullptr && x->isNumber()) {
        contentOffset.x = static_cast<Float>(x->asDouble());
      }
      if (y != nullptr && y->isNumber()) {
        contentOffset.y = static_cast<Float>(y->asDouble());
      }
    }
  }
  ScrollViewState data{contentOffset, bounds, 0};
  auto stateData = std::make_shared<const ScrollViewState>(std::move(data));
  // Loom reads the live scroll offset from the view, so the state the view reports has no one to go to.
  auto state = std::make_shared<const LoomSinkState<ScrollViewShadowNode::ConcreteState>>(std::move(stateData));
  auto oldState = _directScrollStates.find(tag);
  if (auto *view = [self directAwaitsInsert:tag] ? nil : [_mountingManager.componentViewRegistry findComponentViewWithTag:tag]) {
    [view updateState:state
             oldState:oldState == _directScrollStates.end() ? nullptr : oldState->second];
    [self directDeferFinalize:view mask:RNComponentViewUpdateMaskState];
  } else {
    _directPendingStates[tag] = state;
  }
  _directScrollStates[tag] = std::move(state);
}

- (void)schedulerDirectRendererDispatchCommand:(SurfaceId)surfaceId
                                           tag:(Tag)tag
                                         name:(const std::string &)name
                                         args:(const folly::dynamic &)args
{
  (void)surfaceId;
  [_mountingManager dispatchCommand:tag
                        commandName:RCTNSStringFromString(name)
                               args:convertFollyDynamicToId(args)];
}

- (void)schedulerDirectRendererAccessibilityEvent:(SurfaceId)surfaceId tag:(Tag)tag name:(const std::string &)name
{
  (void)surfaceId;
  [_mountingManager sendAccessibilityEvent:tag eventType:RCTNSStringFromString(name)];
}

- (BOOL)schedulerDirectRendererScrollOffset:(SurfaceId)surfaceId tag:(Tag)tag offset:(CGPoint *)offset
{
  (void)surfaceId;
  if (!NSThread.isMainThread) {
    return NO;
  }
  // The live content offset of a mounted scroll view (RCTScrollViewComponentView hosts a UIScrollView).
  UIView *view = [_mountingManager.componentViewRegistry findComponentViewWithTag:tag];
  if (![view respondsToSelector:@selector(scrollView)]) {
    return NO;
  }
  UIScrollView *scrollView = [(id)view scrollView];
  if (![scrollView isKindOfClass:[UIScrollView class]]) {
    return NO;
  }
  *offset = scrollView.contentOffset;
  return YES;
}

- (BOOL)schedulerDirectRendererViewLocationInSurface:(SurfaceId)surfaceId tag:(Tag)tag location:(CGPoint *)location
{
  if (!NSThread.isMainThread) {
    return NO;
  }
  RCTComponentViewRegistry *registry = _mountingManager.componentViewRegistry;
  UIView *view = [registry findComponentViewWithTag:tag];
  UIView *root = [registry findComponentViewWithTag:surfaceId];
  if (view == nil || root == nil || view.window == nil || view.window != root.window) {
    return NO;
  }
  // From the center, so the view's own transform (which an animation of its
  // props carries) does not move the origin.
  const CGRect bounds = view.bounds;
  const CGPoint center = [view convertPoint:CGPointMake(CGRectGetMidX(bounds), CGRectGetMidY(bounds)) toView:root];
  *location = CGPointMake(center.x - bounds.size.width / 2, center.y - bounds.size.height / 2);
  return YES;
}

- (void)schedulerDirectRendererSetJSResponder:(SurfaceId)surfaceId
                                           tag:(Tag)tag
                                     isResponder:(BOOL)isResponder
                            blockNativeResponder:(BOOL)blockNativeResponder
{
  (void)surfaceId;
  (void)blockNativeResponder;
  [[_mountingManager.componentViewRegistry findComponentViewWithTag:tag] setIsJSResponder:isResponder];
}

#endif

- (void)setupAnimationDriverWithSurfaceHandler:(const facebook::react::SurfaceHandler &)surfaceHandler
{
  [[self scheduler] setupAnimationDriver:surfaceHandler];
}

- (BOOL)suspend
{
  // Suspend stops surfaces and releases runtime-bound handles, both of which wait on the main queue
  // (dispatch_sync). That wait must not happen while `_schedulerLifeCycleMutex` is held, or a main
  // thread inside `contextContainer`/`setRuntimeExecutor` deadlocks against it. The lifecycle lock now
  // only guards the scheduler swap; `_schedulerTransitionMutex` orders whole suspend/resume transitions.
  std::unique_lock<std::mutex> transition(_schedulerTransitionMutex, std::defer_lock);
  if (RCTIsMainQueue()) {
    // Another thread holding the transition lock may be waiting on the main queue right now; blocking
    // here would deadlock. That thread is already suspending, so there is nothing left to do.
    if (!transition.try_lock()) {
      return NO;
    }
  } else {
    transition.lock();
  }

  RCTScheduler *scheduler = nil;
  {
    std::lock_guard<std::mutex> lock(_schedulerLifeCycleMutex);
    std::lock_guard<std::mutex> accessLock(_schedulerAccessMutex);
    scheduler = _scheduler;
    _scheduler = nil;
  }

  if (!scheduler) {
    // Already suspended: a target can still have been registered since (the JS thread registers
    // them asynchronously), and it must not outlive the runtime either.
    [self _releaseDirectRendererRuntimeHandles];
    return NO;
  }

#if LOOM_RENDERER
  LoomBinding::shutdownWorkerForUIManager(*scheduler.uiManager);
#endif
  [self _stopAllSurfacesWithScheduler:scheduler];
  [self _releaseDirectRendererRuntimeHandles];
  scheduler.delegate = nil;

  return YES;
}

// Removes and recycles the views Loom mounted for `surfaceId` and drops its per-tag state. Recycling
// resets each view's event emitter, whose event target holds a jsi::WeakObject: this must run while
// the surface's runtime is alive (`unregisterSurface:`, and `suspend` before a reload destroys the
// runtime), as Fabric's surface stop recycles its views.
- (void)_releaseDirectViewsOfSurface:(SurfaceId)surfaceId
{
#if LOOM_RENDERER
  RCTAssertMainQueue();
  auto registry = self->_mountingManager.componentViewRegistry;
  std::vector<Tag> tags;
  for (const auto &[tag, ownerSurface] : self->_directSurfaceByTag) {
    if (ownerSurface == surfaceId) {
      tags.push_back(tag);
    }
  }
  for (const auto tag : tags) {
    if (auto *view = [registry findComponentViewWithTag:tag]) {
      [view removeFromSuperview];
    }
  }
  for (const auto tag : tags) {
    if (self->_directViewlessTags.erase(tag) == 0) {
      if (auto *view = [registry findComponentViewWithTag:tag]) {
        [self directDropFinalize:view];
        auto descriptor = [registry componentViewDescriptorWithTag:tag];
        auto handle = [descriptor.view.class componentDescriptorProvider].handle;
        [registry enqueueComponentViewWithComponentHandle:handle
                                                      tag:tag
                                  componentViewDescriptor:descriptor];
      }
    }
    if (self->_directEventManager) {
      self->_directEventManager->unregisterTarget(surfaceId, tag);
    }
    self->_directEventFamilies.erase(tag);
    self->_directInstanceHandles.erase(tag);
    self->_directPendingStates.erase(tag);
    self->_directImageProps.erase(tag);
    self->_directImageStateDeferred.erase(tag);
    self->_directImageStates.erase(tag);
    self->_directScrollStates.erase(tag);
    self->_directTextStates.erase(tag);
    self->_directCompatStates.erase(tag);
    self->_directComponentNames.erase(tag);
    self->_directImageTags.erase(tag);
    self->_directParsedProps.erase(tag);
    self->_directLayoutMetrics.erase(tag);
    self->_directInsets.erase(tag);
    self->_directSurfaceByTag.erase(tag);
  }
  self->_directTransactionObservers.erase(surfaceId);
  self->_directSharedProps.erase(surfaceId);
  LoomBinding::releaseSurface(surfaceId);
#endif
}

// Event targets hold jsi::WeakObject instance handles, which can only be destroyed while their
// runtime is alive. RCTInstance destroys the runtime right after suspending this presenter, but
// the presenter itself is released later (scene teardown), so everything runtime-bound must be
// dropped here, not in the destructor. Fabric gets the same by destroying its shadow trees when the
// surfaces stop.
- (void)_releaseDirectRendererRuntimeHandles
{
#if LOOM_RENDERER
  dispatch_block_t release = ^{
    // The mounted views first: their event emitters hold event targets too.
    std::unordered_set<SurfaceId> surfaceIds;
    for (const auto &[tag, surfaceId] : self->_directSurfaceByTag) {
      surfaceIds.insert(surfaceId);
    }
    for (const auto surfaceId : surfaceIds) {
      [self _releaseDirectViewsOfSurface:surfaceId];
    }
    // The manager's destructor drops every target it still holds.
    self->_directEventManager.reset();
    self->_directEventFamilies.clear();
    self->_directReplayDescriptors.clear();
    self->_directInstanceHandles.clear();
  };
  if (RCTIsMainQueue()) {
    release();
  } else {
    dispatch_sync(dispatch_get_main_queue(), release);
  }
#endif
}

- (BOOL)resume
{
  std::lock_guard<std::mutex> transition(_schedulerTransitionMutex);
  std::lock_guard<std::mutex> lock(_schedulerLifeCycleMutex);

  RCTScheduler *scheduler;
  {
    std::lock_guard<std::mutex> accessLock(_schedulerAccessMutex);

    if (_scheduler) {
      return NO;
    }
    scheduler = [self _createScheduler];
  }

  [self _startAllSurfacesWithScheduler:scheduler];

  {
    std::lock_guard<std::mutex> accessLock(_schedulerAccessMutex);
    _scheduler = scheduler;
  }

  return YES;
}

#pragma mark - Private

- (RCTScheduler *)_createScheduler
{
  auto componentRegistryFactory = [factory =
                                       wrapManagedObject(_mountingManager.componentViewRegistry.componentViewFactory)](
                                      const EventDispatcher::Weak &eventDispatcher,
                                      const std::shared_ptr<const ContextContainer> &contextContainer) {
    return [(RCTComponentViewFactory *)unwrapManagedObject(factory)
        createComponentDescriptorRegistryWithParameters:{.eventDispatcher = eventDispatcher,
                                                         .contextContainer = contextContainer}];
  };

  auto runtimeExecutor = _runtimeExecutor;

  auto toolbox = SchedulerToolbox{};
  toolbox.contextContainer = _contextContainer;
  toolbox.componentRegistryFactory = componentRegistryFactory;

  auto weakRuntimeScheduler = _contextContainer->find<std::weak_ptr<RuntimeScheduler>>(RuntimeSchedulerKey);
  auto runtimeScheduler = weakRuntimeScheduler.has_value() ? weakRuntimeScheduler.value().lock() : nullptr;
  if (runtimeScheduler) {
    runtimeExecutor = [runtimeScheduler](std::function<void(jsi::Runtime & runtime)> &&callback) {
      runtimeScheduler->scheduleWork(std::move(callback));
    };
  }

  toolbox.runtimeExecutor = runtimeExecutor;
  toolbox.bridgelessBindingsExecutor = _bridgelessBindingsExecutor;

  __weak RCTMountingManager *weakMountingManager = _mountingManager;
#if LOOM_RENDERER
  auto loomEventBeat = std::make_shared<LoomEventBeatHandle>();
#endif
  toolbox.eventBeatFactory = [runtimeScheduler,
                              weakMountingManager
#if LOOM_RENDERER
                              ,
                              loomEventBeat
#endif
  ](std::shared_ptr<EventBeat::OwnerBox> ownerBox) -> std::unique_ptr<EventBeat> {
    auto runLoopObserver =
        std::make_unique<const MainRunLoopObserver>(RunLoopObserver::Activity::BeforeWaiting, ownerBox->owner);
    auto windowLayerResolver = [weakMountingManager](Tag tag) -> CALayer * {
      RCTMountingManager *mountingManager = weakMountingManager;
      return [mountingManager.componentViewRegistry findComponentViewWithTag:tag].window.layer;
    };
#if LOOM_RENDERER
    loomEventBeat->ownerBox = ownerBox;
    auto beat = std::make_unique<LoomAppleEventBeat>(
        std::move(ownerBox), std::move(runLoopObserver), *runtimeScheduler, std::move(windowLayerResolver));
    loomEventBeat->beat = beat.get();
    {
      std::lock_guard lock(loomCurrentEventBeatMutex);
      loomCurrentEventBeat = loomEventBeat;
    }
    return beat;
#else
    return std::make_unique<AppleEventBeat>(
        std::move(ownerBox), std::move(runLoopObserver), *runtimeScheduler, std::move(windowLayerResolver));
#endif
  };

  RCTScheduler *scheduler = [[RCTScheduler alloc] initWithToolbox:toolbox];
  scheduler.delegate = self;
#if LOOM_RENDERER
  // `-LoomInputSync 0` (a launch argument, or the user default) turns it off.
  id inputSyncSetting = [NSUserDefaults.standardUserDefaults objectForKey:@"LoomInputSync"];
  const BOOL inputSyncOff = inputSyncSetting != nil && ![inputSyncSetting boolValue];
  if (runtimeScheduler && !inputSyncOff) {
    // Lives and dies with the scheduler, whose event dispatcher and event beat it uses.
    RCTLoomInputFrameSync *inputFrameSync =
        [[RCTLoomInputFrameSync alloc] initWithDispatcher:scheduler.directRendererEventDispatcher
                                         runtimeScheduler:runtimeScheduler
                                                eventBeat:loomEventBeat];
    objc_setAssociatedObject(scheduler, &kLoomInputFrameSyncKey, inputFrameSync, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
  }
  // The first commit's layout events are sent before the main thread applies it.
  [self directEventManager:scheduler];
#endif

  return scheduler;
}

- (void)_startAllSurfacesWithScheduler:(RCTScheduler *)scheduler
{
  [_surfaceRegistry enumerateWithBlock:^(NSEnumerator<RCTFabricSurface *> *enumerator) {
    for (RCTFabricSurface *surface in enumerator) {
      [scheduler registerSurface:surface.surfaceHandler];
#if LOOM_RENDERER
      // First-screen snapshots: replay before the surface starts, so the captured tree is on
      // screen while the bundle loads. A miss is a normal launch.
      if (scheduler.uiManager != nullptr) {
        LoomBinding::startSnapshotReplay(
          *scheduler.uiManager, surface.surfaceHandler.getSurfaceId(), surface.surfaceHandler.getModuleName());
      }
#endif
      [surface start];
    }
  }];
}

- (void)_stopAllSurfacesWithScheduler:(RCTScheduler *)scheduler
{
  [_surfaceRegistry enumerateWithBlock:^(NSEnumerator<RCTFabricSurface *> *enumerator) {
    for (RCTFabricSurface *surface in enumerator) {
      [surface stop];
      [scheduler unregisterSurface:surface.surfaceHandler];
    }
  }];
}

- (void)_applicationWillTerminate
{
  [self suspend];
}

#pragma mark - RCTSchedulerDelegate

- (void)schedulerDidFinishTransaction:(std::shared_ptr<const MountingCoordinator>)mountingCoordinator
{
  // no-op, we will flush the transaction from schedulerShouldRenderTransactions
}

- (void)schedulerShouldRenderTransactions:(std::shared_ptr<const MountingCoordinator>)mountingCoordinator
{
  [_mountingManager scheduleTransaction:mountingCoordinator];
}

- (void)schedulerShouldMergeReactRevision:(SurfaceId)surfaceId
{
  if (RCTIsMainQueue() || !ReactNativeFeatureFlags::enableFabricCommitBranchingMergeOnMainThread()) {
    [self _mergeReactRevisionForSurfaceId:surfaceId];
    return;
  }

  bool needsWake = false;
  {
    std::lock_guard<std::mutex> lock(_pendingReactRevisionMergesMutex);
    needsWake = _pendingReactRevisionMerges.empty();
    _pendingReactRevisionMerges.insert(surfaceId);
  }

  if (needsWake) {
    CFRunLoopWakeUp(CFRunLoopGetMain());
  }
}

- (void)_mergeReactRevisionForSurfaceId:(SurfaceId)surfaceId
{
  RCTScheduler *scheduler = [self scheduler];
  if (!scheduler) {
    return;
  }

  auto uiManager = scheduler.uiManager;
  if (!uiManager) {
    return;
  }

  uiManager->getShadowTreeRegistry().visit(
      surfaceId, [](const ShadowTree &shadowTree) { shadowTree.mergeReactRevision(); });
}

- (void)_drainPendingReactRevisionMerges
{
  RCTAssertMainQueue();

  std::unordered_set<SurfaceId> pending;
  {
    std::lock_guard<std::mutex> lock(_pendingReactRevisionMergesMutex);
    if (_pendingReactRevisionMerges.empty()) {
      return;
    }

    pending.swap(_pendingReactRevisionMerges);
  }

  for (auto surfaceId : pending) {
    [self _mergeReactRevisionForSurfaceId:surfaceId];
  }
}

- (void)schedulerDidDispatchCommand:(const ShadowView &)shadowView
                        commandName:(const std::string &)commandName
                               args:(const folly::dynamic &)args
{
  ReactTag tag = shadowView.tag;
  NSString *commandStr = [[NSString alloc] initWithUTF8String:commandName.c_str()];
  NSArray *argsArray = convertFollyDynamicToId(args);

  [_mountingManager dispatchCommand:tag commandName:commandStr args:argsArray];
}

- (void)schedulerDidSendAccessibilityEvent:(const facebook::react::ShadowView &)shadowView
                                 eventType:(const std::string &)eventType
{
  ReactTag tag = shadowView.tag;
  NSString *eventTypeStr = [[NSString alloc] initWithUTF8String:eventType.c_str()];

  [_mountingManager sendAccessibilityEvent:tag eventType:eventTypeStr];
}

- (void)schedulerDidSetIsJSResponder:(BOOL)isJSResponder
                blockNativeResponder:(BOOL)blockNativeResponder
                       forShadowView:(const facebook::react::ShadowView &)shadowView;
{
  [_mountingManager setIsJSResponder:isJSResponder blockNativeResponder:blockNativeResponder forShadowView:shadowView];
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-implementations"
- (void)addObserver:(id<RCTSurfacePresenterObserver>)observer
{
  std::unique_lock lock(_observerListMutex);
  _observers.push_back(observer);
}
#pragma clang diagnostic pop

- (void)removeObserver:(id<RCTSurfacePresenterObserver>)observer
{
  std::unique_lock lock(_observerListMutex);
  std::vector<__weak id<RCTSurfacePresenterObserver>>::const_iterator it =
      std::find(_observers.begin(), _observers.end(), observer);
  if (it != _observers.end()) {
    _observers.erase(it);
  }
}

/**
 * Mounts the replayed batches in time-boxed slices, one main-queue task each. The replay creates a few
 * hundred views (about 100 ms on a fast machine); done in one task it holds the main thread while the
 * JS thread, which makes short synchronous hops to the main queue as the app starts, waits behind it.
 * Between slices the main queue runs whatever JS asked for, so JS starts while the replay is mounted.
 * Batches JS sends meanwhile stay queued behind the replay (the entry exists until the last slice).
 */
- (void)loomFlushDirectBatchesAwaitingRootForSurface:(SurfaceId)surfaceId
{
#if LOOM_RENDERER
  RCTAssertMainQueue();
  // `-LoomReplaySliceMs <ms>` tunes the slice budget (100 or more mounts the replay in one pass).
  static const double kSliceBudgetMs =
      [[NSUserDefaults standardUserDefaults] objectForKey:@"LoomReplaySliceMs"] != nil
      ? [[NSUserDefaults standardUserDefaults] doubleForKey:@"LoomReplaySliceMs"]
      : 4.0;
  static const size_t kSliceOperations = kSliceBudgetMs >= 100.0 ? SIZE_MAX : 48;
  const auto start = std::chrono::steady_clock::now();
  auto elapsedMs = [&start] {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  };
  bool first = true;
  while (true) {
    auto entry = _directBatchesAwaitingRoot.find(surfaceId);
    if (entry == _directBatchesAwaitingRoot.end()) {
      return;
    }
    auto &queue = entry->second;
    if (queue.empty()) {
      _directBatchesAwaitingRoot.erase(entry);
      break;
    }
    // The next slice: up to kSliceOperations operations of the front batch, in phase order.
    LoomMountBatch &front = queue.front();
    LoomMountBatch slice;
    slice.animationFrame = front.animationFrame;
    size_t taken = 0;
    for (size_t phase = 0; phase < LoomMountBatch::PhaseCount && taken < kSliceOperations; phase++) {
      auto &indexes = front.phaseOperationIndexes[phase];
      size_t used = 0;
      while (used < indexes.size() && taken < kSliceOperations) {
        slice.append(std::move(front.operations[indexes[used]]), phase);
        used++;
        taken++;
      }
      indexes.erase(indexes.begin(), indexes.begin() + static_cast<long>(used));
    }
    bool drained = true;
    for (const auto &indexes : front.phaseOperationIndexes) {
      if (!indexes.empty()) {
        drained = false;
        break;
      }
    }
    if (drained) {
      queue.erase(queue.begin());
    }
    if (first) {
      LoomMarks::trace("replay mount begin", "surface=" + std::to_string(surfaceId));
      first = false;
    }
    _applyingReplaySlice = YES;
    [self schedulerDirectRendererApplyBatch:surfaceId batch:std::move(slice)];
    _applyingReplaySlice = NO;
    if (_directBatchesAwaitingRoot[surfaceId].empty()) {
      _directBatchesAwaitingRoot.erase(surfaceId);
      break;
    }
    if (elapsedMs() >= kSliceBudgetMs) {
      // Yield: the main queue serves JS's requests, then the next slice.
      dispatch_async(dispatch_get_main_queue(), ^{
        [self loomFlushDirectBatchesAwaitingRootForSurface:surfaceId];
      });
      return;
    }
  }
  LoomMarks::trace("replay mount end", "surface=" + std::to_string(surfaceId));
  // First frame of a replayed tree: the app's native splash may hide now. Fires once per process,
  // only when a replay actually produced batches; a miss never reaches here.
  UIView *rootView = [_mountingManager.componentViewRegistry findComponentViewWithTag:surfaceId];
  RCTLoomStartupFirstFrame(rootView.window);
#endif
}

#pragma mark - RCTMountingManagerDelegate

- (void)mountingManager:(RCTMountingManager *)mountingManager willMountComponentsWithRootTag:(ReactTag)rootTag
{
  RCTAssertMainQueue();

  NSArray<id<RCTSurfacePresenterObserver>> *observersCopy;
  {
    std::shared_lock lock(_observerListMutex);
    observersCopy = [self _getObservers];
  }

  for (id<RCTSurfacePresenterObserver> observer in observersCopy) {
    if ([observer respondsToSelector:@selector(willMountComponentsWithRootTag:)]) {
      [observer willMountComponentsWithRootTag:rootTag];
    }
  }
}

- (void)mountingManager:(RCTMountingManager *)mountingManager didMountComponentsWithRootTag:(ReactTag)rootTag
{
  RCTAssertMainQueue();

  NSArray<id<RCTSurfacePresenterObserver>> *observersCopy;
  {
    std::shared_lock lock(_observerListMutex);
    observersCopy = [self _getObservers];
  }

  for (id<RCTSurfacePresenterObserver> observer in observersCopy) {
    if ([observer respondsToSelector:@selector(didMountComponentsWithRootTag:)]) {
      [observer didMountComponentsWithRootTag:rootTag];
    }
  }

  RCTScheduler *scheduler = [self scheduler];
  if (scheduler) {
    // Notify mount when the effects are visible and prevent mount hooks to
    // delay paint.
    dispatch_async(dispatch_get_main_queue(), ^{
      [scheduler reportMount:rootTag];
    });
  }
}

- (NSArray<id<RCTSurfacePresenterObserver>> *)_getObservers
{
  NSMutableArray<id<RCTSurfacePresenterObserver>> *observersCopy = [NSMutableArray new];
  for (id<RCTSurfacePresenterObserver> observer : _observers) {
    if (observer) {
      [observersCopy addObject:observer];
    }
  }

  return observersCopy;
}

@end
