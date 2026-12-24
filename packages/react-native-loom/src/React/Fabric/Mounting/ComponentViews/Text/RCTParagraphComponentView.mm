/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTParagraphComponentView.h"
#import "RCTParagraphComponentAccessibilityProvider.h"

#import <MobileCoreServices/UTCoreTypes.h>
#import <React/RCTUtils.h>
#import <react/featureflags/ReactNativeFeatureFlags.h>
#import <react/renderer/components/text/ParagraphComponentDescriptor.h>
#import <react/renderer/components/text/ParagraphProps.h>
#import <react/renderer/components/text/ParagraphState.h>
#import <react/renderer/components/text/RawTextComponentDescriptor.h>
#import <react/renderer/components/text/TextComponentDescriptor.h>
#if LOOM_RENDERER
#import <react/renderer/loom/binding/LoomEventManager.h>
#endif
#import <react/renderer/textlayoutmanager/RCTAttributedTextUtils.h>
#import <react/renderer/textlayoutmanager/RCTTextLayoutManager.h>
#import <react/renderer/textlayoutmanager/TextLayoutManager.h>
#import <react/utils/ManagedObjectWrapper.h>

#import "RCTConversions.h"
#import "RCTFabricComponentsPlugins.h"

using namespace facebook::react;

@interface RCTTextLayoutManager (RCTParagraphComponentViewPrivate)

- (CGRect)drawingFrameForAttributedString:(facebook::react::AttributedString)attributedString
                      paragraphAttributes:(facebook::react::ParagraphAttributes)paragraphAttributes
                                    frame:(CGRect)frame
                           containerFrame:(CGRect *)containerFrame;

#if LOOM_RENDERER
- (CGFloat)loomGlyphOverflowInsetForAttributedString:(const facebook::react::AttributedString &)attributedString
                                paragraphAttributes:(const facebook::react::ParagraphAttributes &)paragraphAttributes;
#endif

@end

#if LOOM_RENDERER
#define LOOM_TEXT_NEEDS_DISPLAY(view) [view loomMarkNeedsDisplay]
#else
#define LOOM_TEXT_NEEDS_DISPLAY(view) [view setNeedsDisplay]
#endif

static BOOL RCTAttributedStringHasAttachments(const AttributedString &attributedString)
{
  for (const auto &fragment : attributedString.getFragments()) {
    if (fragment.isAttachment()) {
      return YES;
    }
  }
  return NO;
}

// ParagraphTextView is an auxiliary view we set as contentView so the drawing
// can happen on top of the layers manipulated by RCTViewComponentView (the parent view)
@interface RCTParagraphTextView : UIView

@property (nonatomic) ParagraphShadowNode::ConcreteState::Shared state;
@property (nonatomic) ParagraphAttributes paragraphAttributes;
@property (nonatomic) LayoutMetrics layoutMetrics;
@property (nonatomic) CGRect drawingFrame;

#if LOOM_RENDERER
// Selectable text is never held back.
@property (nonatomic) BOOL selectable;
// Asks for the text to be drawn again. loomFlushDisplay, once the final frame of the view is known, asks UIKit for
// the drawing now or in the next frame.
- (void)loomMarkNeedsDisplay;
- (void)loomFlushDisplay;
// Draws a text that was held back for this frame.
- (void)loomPaintHeldBack;
// Asked by the layer of a text that was never drawn: YES leaves it undrawn, in `loomFarTexts`, while it is far from
// the screen.
- (BOOL)loomLeavesDisplay;
- (BOOL)loomIsNearScreen;
// Left by loomLeavesDisplay and not drawn since.
@property (nonatomic, readonly) BOOL loomLeft;
- (void)loomPaintLeft;
// The view is being recycled: drop what it shows and any held drawing.
- (void)loomReset;
#endif

@end

#if !TARGET_OS_TV
@interface RCTParagraphComponentView () <UIEditMenuInteractionDelegate>

@property (nonatomic, nullable) UIEditMenuInteraction *editMenuInteraction API_AVAILABLE(ios(16.0));

@end
#else
@interface RCTParagraphComponentView ()
@end
#endif

@implementation RCTParagraphComponentView {
  ParagraphAttributes _paragraphAttributes;
  RCTParagraphComponentAccessibilityProvider *_accessibilityProvider;
  UILongPressGestureRecognizer *_longPressGestureRecognizer;
  RCTParagraphTextView *_textView;
  CGRect _textLayoutFrame;
  // The state `_overflowInset` was measured for.
  std::shared_ptr<const void> _overflowInsetState;
  CGFloat _overflowInset;
}

- (instancetype)initWithFrame:(CGRect)frame
{
  if (self = [super initWithFrame:frame]) {
    _props = ParagraphShadowNode::defaultSharedProps();

    self.opaque = NO;
    _textView = [RCTParagraphTextView new];
    _textView.backgroundColor = UIColor.clearColor;
    _textView.drawingFrame = self.bounds;
    self.contentView = _textView;
  }

  return self;
}

- (NSString *)description
{
  NSString *superDescription = [super description];

  // Cutting the last `>` character.
  if (superDescription.length > 0 && [superDescription characterAtIndex:superDescription.length - 1] == '>') {
    superDescription = [superDescription substringToIndex:superDescription.length - 1];
  }

  return [NSString stringWithFormat:@"%@; attributedText = %@>", superDescription, self.attributedText];
}

- (NSAttributedString *_Nullable)attributedText
{
  if (!_textView.state) {
    return nil;
  }

  return RCTNSAttributedStringFromAttributedString(_textView.state->getData().attributedString);
}

#pragma mark - RCTComponentViewProtocol

+ (ComponentDescriptorProvider)componentDescriptorProvider
{
  return concreteComponentDescriptorProvider<ParagraphComponentDescriptor>();
}

+ (std::vector<facebook::react::ComponentDescriptorProvider>)supplementalComponentDescriptorProviders
{
  return {
      concreteComponentDescriptorProvider<RawTextComponentDescriptor>(),
      concreteComponentDescriptorProvider<TextComponentDescriptor>()};
}

- (void)updateProps:(const Props::Shared &)props oldProps:(const Props::Shared &)oldProps
{
  const auto &oldParagraphProps = static_cast<const ParagraphProps &>(*_props);
  const auto &newParagraphProps = static_cast<const ParagraphProps &>(*props);

  _paragraphAttributes = newParagraphProps.paragraphAttributes;
  _textView.paragraphAttributes = _paragraphAttributes;
#if LOOM_RENDERER
  _textView.selectable = newParagraphProps.isSelectable;
#endif

  if (newParagraphProps.isSelectable != oldParagraphProps.isSelectable) {
    if (newParagraphProps.isSelectable) {
      [self enableContextMenu];
    } else {
      [self disableContextMenu];
    }
  }

  [super updateProps:props oldProps:oldProps];
}

- (void)updateState:(const State::Shared &)state oldState:(const State::Shared &)oldState
{
  auto newState = std::static_pointer_cast<const ParagraphShadowNode::ConcreteState>(state);
  // A relayout yields a new state even for unchanged text (the attributed
  // string records fragment layout metrics); redraw only when content or
  // paragraph attributes changed. Attachments are sized from those metrics.
  BOOL needsDisplay = YES;
  if (newState && _textView.state) {
    const auto &newData = newState->getData();
    // Compare with the state the view last drew, which recycling can make differ from `oldState`.
    const auto &oldData = _textView.state->getData();
    needsDisplay = !newData.attributedString.isContentEqual(oldData.attributedString) ||
        newData.paragraphAttributes != oldData.paragraphAttributes ||
        RCTAttributedStringHasAttachments(newData.attributedString);
  }
  _textView.state = newState;
  if (needsDisplay) {
    LOOM_TEXT_NEEDS_DISPLAY(_textView);
  }

  // If the attributed string has changed, we need to notify the accessibility system that something changed,
  // otherwise it may hold on to stale values (this happens most often when an element is updated async)
  // https://github.com/react/react-native/issues/58145
  if (state && oldState) {
    const auto &newData = std::static_pointer_cast<const ParagraphShadowNode::ConcreteState>(state)->getData();
    const auto &oldData = std::static_pointer_cast<const ParagraphShadowNode::ConcreteState>(oldState)->getData();
    if (!newData.attributedString.isContentEqual(oldData.attributedString)) {
      UIAccessibilityPostNotification(UIAccessibilityLayoutChangedNotification, nil);
    }
  }
}

- (void)updateLayoutMetrics:(const LayoutMetrics &)layoutMetrics
           oldLayoutMetrics:(const LayoutMetrics &)oldLayoutMetrics
{
  // Drawing depends on size, content frame and scale, not on position.
  BOOL needsDisplay = _layoutMetrics.frame.size != layoutMetrics.frame.size ||
      _layoutMetrics.getContentFrame() != layoutMetrics.getContentFrame() ||
      _layoutMetrics.pointScaleFactor != layoutMetrics.pointScaleFactor;

  // Using stored `_layoutMetrics` as `oldLayoutMetrics` here to avoid
  // re-applying individual sub-values which weren't changed.
  [super updateLayoutMetrics:layoutMetrics oldLayoutMetrics:_layoutMetrics];
  _textView.layoutMetrics = _layoutMetrics;
  if (needsDisplay) {
    LOOM_TEXT_NEEDS_DISPLAY(_textView);
    // Its elements hold frames of the previous size; they are rebuilt when accessibility asks again.
    _accessibilityProvider = nil;
  }
}

- (void)finalizeUpdates:(RNComponentViewUpdateMask)updateMask
{
  [super finalizeUpdates:updateMask];
  if ((updateMask & (RNComponentViewUpdateMaskState | RNComponentViewUpdateMaskLayoutMetrics |
                     RNComponentViewUpdateMaskProps)) != 0) {
    [self _updateTextViewFrame];
  }
#if LOOM_RENDERER
  [_textView loomFlushDisplay];
#endif
}

- (void)prepareForRecycle
{
  [super prepareForRecycle];
  _textView.state = nullptr;
#if LOOM_RENDERER
  [_textView loomReset];
#endif
  _accessibilityProvider = nil;
}

#if LOOM_RENDERER
- (void)invalidate
{
  [super invalidate];
  [_textView loomReset]; // off the far texts, which would keep it
}

- (CGFloat)_glyphOverflowInset
{
  if (_overflowInsetState == _textView.state) {
    return _overflowInset;
  }
  _overflowInsetState = _textView.state;
  _overflowInset = 0;
  const auto &data = _textView.state->getData();
  if (auto textLayoutManager = data.layoutManager.lock()) {
    RCTTextLayoutManager *nativeTextLayoutManager =
        (RCTTextLayoutManager *)unwrapManagedObject(textLayoutManager->getNativeTextLayoutManager());
    _overflowInset = [nativeTextLayoutManager loomGlyphOverflowInsetForAttributedString:data.attributedString
                                                                    paragraphAttributes:data.paragraphAttributes];
  }
  return _overflowInset;
}
#endif

- (void)_updateTextViewFrame
{
  CGRect textViewFrame = self.bounds;
  CGRect drawingFrame = RCTCGRectFromRect(_layoutMetrics.getContentFrame());

  if (ReactNativeFeatureFlags::enableIOSCompressedTextFrameAdjustment() && _textView.state &&
      drawingFrame.size.height > 0) {
    const auto &stateData = _textView.state->getData();
    auto textLayoutManager = stateData.layoutManager.lock();
    if (textLayoutManager) {
      RCTTextLayoutManager *nativeTextLayoutManager =
          (RCTTextLayoutManager *)unwrapManagedObject(textLayoutManager->getNativeTextLayoutManager());
      CGRect drawingContainerFrame = drawingFrame;
      drawingFrame = [nativeTextLayoutManager drawingFrameForAttributedString:stateData.attributedString
                                                          paragraphAttributes:_paragraphAttributes
                                                                        frame:drawingFrame
                                                               containerFrame:&drawingContainerFrame];
      textViewFrame = CGRectUnion(textViewFrame, drawingContainerFrame);
    }
  }

#if LOOM_RENDERER
  // With a line height below the font's, glyphs draw past the line box. The text view is as large as its
  // content unless it grows by the overflow; it is transparent, so layout and hit testing are unchanged.
  if (_textView.state && !_props->getClipsContentToBounds()) {
    const CGFloat inset = [self _glyphOverflowInset];
    if (inset > 0) {
      textViewFrame = CGRectUnion(textViewFrame, CGRectInset(drawingFrame, 0, -inset));
      textViewFrame = CGRectUnion(textViewFrame, CGRectInset(self.bounds, 0, -inset));
    }
  }
#endif

  _textLayoutFrame = drawingFrame;
  _textView.frame = textViewFrame;
  _textView.drawingFrame = CGRectOffset(drawingFrame, -textViewFrame.origin.x, -textViewFrame.origin.y);
}

#pragma mark - Accessibility

- (NSString *)accessibilityLabel
{
  NSString *label = super.accessibilityLabel;
  if ([label length] > 0) {
    return label;
  }
  return self.attributedText.string;
}

- (NSString *)accessibilityLabelForCoopting
{
  return self.accessibilityLabel;
}

- (BOOL)isAccessibilityElement
{
  // All accessibility functionality of the component is implemented in `accessibilityElements` method below.
  // Hence to avoid calling all other methods from `UIAccessibilityContainer` protocol (most of them have default
  // implementations), we return here `NO`.
  return NO;
}

- (NSArray *)accessibilityElements
{
  const auto &paragraphProps = static_cast<const ParagraphProps &>(*_props);

  // If the component is not `accessible`, we return an empty array.
  // We do this because logically all nested <Text> components represent the content of the <Paragraph> component;
  // in other words, all nested <Text> components individually have no sense without the <Paragraph>.
  if (!_textView.state || !paragraphProps.accessible) {
    return [NSArray new];
  }

  auto &data = _textView.state->getData();

  if (![_accessibilityProvider isUpToDate:data.attributedString]) {
    auto textLayoutManager = data.layoutManager.lock();
    if (textLayoutManager) {
      RCTTextLayoutManager *nativeTextLayoutManager =
          (RCTTextLayoutManager *)unwrapManagedObject(textLayoutManager->getNativeTextLayoutManager());
      CGRect frame = _textLayoutFrame;
      _accessibilityProvider =
          [[RCTParagraphComponentAccessibilityProvider alloc] initWithString:data.attributedString
                                                               layoutManager:nativeTextLayoutManager
                                                         paragraphAttributes:data.paragraphAttributes
                                                                       frame:frame
                                                                        view:self];
    }
  }

  NSArray<UIAccessibilityElement *> *elements = _accessibilityProvider.accessibilityElements;
  if ([elements count] > 0) {
    elements[0].isAccessibilityElement =
        elements[0].accessibilityTraits & UIAccessibilityTraitLink || ![self isAccessibilityCoopted];
  }
  return elements;
}

- (BOOL)isAccessibilityCoopted
{
  UIView *ancestor = self.superview;
  NSMutableSet<UIView *> *cooptingCandidates = [NSMutableSet new];
  while (ancestor) {
    if ([ancestor isKindOfClass:[RCTViewComponentView class]]) {
      if ([((RCTViewComponentView *)ancestor) accessibilityLabelForCoopting]) {
        // We found a label above us. That would be coopted before we would be
        return NO;
      } else if ([((RCTViewComponentView *)ancestor) wantsToCooptLabel]) {
        // We found an view that is looking to coopt a label below it
        [cooptingCandidates addObject:ancestor];
      }

      NSArray *elements = ancestor.accessibilityElements;
      if ([elements count] > 0 && [cooptingCandidates count] > 0) {
        for (NSObject *element in elements) {
          if ([element isKindOfClass:[UIView class]] && [cooptingCandidates containsObject:((UIView *)element)]) {
            return YES;
          }
        }
      }
    } else if (![ancestor isKindOfClass:[RCTViewComponentView class]] && ancestor.accessibilityLabel) {
      // Same as above, for UIView case. Cannot call this on RCTViewComponentView
      // as it is recursive and quite expensive.
      return NO;
    }
    ancestor = ancestor.superview;
  }

  return NO;
}

- (UIAccessibilityTraits)accessibilityTraits
{
  return [super accessibilityTraits] | UIAccessibilityTraitStaticText;
}

#pragma mark - RCTTouchableComponentViewProtocol

- (SharedTouchEventEmitter)touchEventEmitterAtPoint:(CGPoint)point
{
  const auto &state = _textView.state;
  if (!state) {
    return _eventEmitter;
  }

  const auto &stateData = state->getData();
  auto textLayoutManager = stateData.layoutManager.lock();

  if (!textLayoutManager) {
    return _eventEmitter;
  }

  RCTTextLayoutManager *nativeTextLayoutManager =
      (RCTTextLayoutManager *)unwrapManagedObject(textLayoutManager->getNativeTextLayoutManager());
  CGRect frame = _textLayoutFrame;

  auto eventEmitter = [nativeTextLayoutManager getEventEmitterWithAttributeString:stateData.attributedString
                                                              paragraphAttributes:_paragraphAttributes
                                                                            frame:frame
                                                                          atPoint:point];

#if LOOM_RENDERER
  if (!eventEmitter && _eventEmitter) {
    const Tag spanTag = [self loomTagAtPoint:point];
    if (spanTag != 0 && spanTag != (Tag)self.tag) {
      if (auto spanEmitter = LoomEventManager::touchEmitter(_eventEmitter->getEventTarget()->getSurfaceId(), spanTag)) {
        return spanEmitter;
      }
    }
  }
#endif
  if (!eventEmitter) {
    return _eventEmitter;
  }

  assert(std::dynamic_pointer_cast<const TouchEventEmitter>(eventEmitter));
  return std::static_pointer_cast<const TouchEventEmitter>(eventEmitter);
}

#if LOOM_RENDERER
- (Tag)loomTagAtPoint:(CGPoint)point
{
  const auto &state = _textView.state;
  if (!state) {
    return 0;
  }
  const auto &stateData = state->getData();
  auto textLayoutManager = stateData.layoutManager.lock();
  if (!textLayoutManager) {
    return 0;
  }
  RCTTextLayoutManager *nativeTextLayoutManager =
      (RCTTextLayoutManager *)unwrapManagedObject(textLayoutManager->getNativeTextLayoutManager());
  return [nativeTextLayoutManager getTagWithAttributeString:stateData.attributedString
                                        paragraphAttributes:_paragraphAttributes
                                                      frame:_textLayoutFrame
                                                    atPoint:point];
}
#endif

#pragma mark - Context Menu

#if !TARGET_OS_TV
- (void)enableContextMenu
{
  _longPressGestureRecognizer = [[UILongPressGestureRecognizer alloc] initWithTarget:self
                                                                              action:@selector(handleLongPress:)];

  if (@available(iOS 16.0, *)) {
    _editMenuInteraction = [[UIEditMenuInteraction alloc] initWithDelegate:self];
    [self addInteraction:_editMenuInteraction];
  }
  [self addGestureRecognizer:_longPressGestureRecognizer];
}

- (void)disableContextMenu
{
  [self removeGestureRecognizer:_longPressGestureRecognizer];
  if (@available(iOS 16.0, *)) {
    [self removeInteraction:_editMenuInteraction];
    _editMenuInteraction = nil;
  }
  _longPressGestureRecognizer = nil;
}

- (void)handleLongPress:(UILongPressGestureRecognizer *)gesture
{
  if (@available(iOS 16.0, macCatalyst 16.0, *)) {
    CGPoint location = [gesture locationInView:self];
    UIEditMenuConfiguration *config = [UIEditMenuConfiguration configurationWithIdentifier:nil sourcePoint:location];
    if (_editMenuInteraction) {
      [_editMenuInteraction presentEditMenuWithConfiguration:config];
    }
  } else {
    UIMenuController *menuController = [UIMenuController sharedMenuController];

    if (menuController.isMenuVisible) {
      return;
    }

    [menuController showMenuFromView:self rect:self.bounds];
  }
}

- (BOOL)canBecomeFirstResponder
{
  const auto &paragraphProps = static_cast<const ParagraphProps &>(*_props);
  return paragraphProps.isSelectable;
}

- (BOOL)canPerformAction:(SEL)action withSender:(id)sender
{
  const auto &paragraphProps = static_cast<const ParagraphProps &>(*_props);

  if (paragraphProps.isSelectable && action == @selector(copy:)) {
    return YES;
  }

  return [self.nextResponder canPerformAction:action withSender:sender];
}

- (void)copy:(id)sender
{
  NSAttributedString *attributedText = self.attributedText;

  NSMutableDictionary *item = [NSMutableDictionary new];

  NSData *rtf = [attributedText dataFromRange:NSMakeRange(0, attributedText.length)
                           documentAttributes:@{NSDocumentTypeDocumentAttribute : NSRTFDTextDocumentType}
                                        error:nil];

  if (rtf) {
    [item setObject:rtf forKey:(id)kUTTypeFlatRTFD];
  }

  [item setObject:attributedText.string forKey:(id)kUTTypeUTF8PlainText];

  UIPasteboard *pasteboard = [UIPasteboard generalPasteboard];
  pasteboard.items = @[ item ];
}
#else
- (void)enableContextMenu
{
}

- (void)disableContextMenu
{
}
#endif

@end

Class<RCTComponentViewProtocol> RCTParagraphCls(void)
{
  return RCTParagraphComponentView.class;
}

// Set by the surface presenter while it applies a batch that is an animation frame (see
// LoomMountBatch::animationFrame): text resized by it is drawn in this frame.
static bool gLoomTextApplyingAnimationFrame = false;

extern "C" void LoomTextSetApplyingAnimationFrame(bool animationFrame)
{
  gLoomTextApplyingAnimationFrame = animationFrame;
}

#if LOOM_RENDERER
// Where a drawing made at the previous size sits in the resized view until its replacement is
// drawn: pinned to the text's alignment instead of stretched.
static UIViewContentMode LoomTextContentMode(const AttributedString &attributedString, LayoutDirection direction)
{
  const auto alignment = attributedString.getBaseTextAttributes().alignment.value_or(TextAlignment::Natural);
  const bool rightToLeft = direction == LayoutDirection::RightToLeft;
  switch (alignment) {
    case TextAlignment::Center:
      return UIViewContentModeTop;
    case TextAlignment::Right:
      return UIViewContentModeTopRight;
    case TextAlignment::Left:
      return UIViewContentModeTopLeft;
    default:
      return rightToLeft ? UIViewContentModeTopRight : UIViewContentModeTopLeft;
  }
}

static BOOL LoomTextNeedsSynchronousDraw(const AttributedString &attributedString)
{
  // Highlighted ranges (pressed links) add a highlight layer from the draw; inline views are laid
  // out from the fragment metrics.
  for (const auto &fragment : attributedString.getFragments()) {
    if (fragment.isAttachment() || fragment.textAttributes.isHighlighted.value_or(false)) {
      return YES;
    }
  }
  return NO;
}

// How much of a frame the main thread may have used before a text drawing is left to the next one.
static constexpr CFTimeInterval kLoomTextPaintBudget = 0.010;

// Text is drawn on the main thread by UIKit, as any view. A frame that has used up its budget when a text asks to be
// drawn leaves it to the start of the next frame, so that drawing the text does not make the frame that mounts it miss
// a vsync. Nothing is held in the background: no frames come there, and iOS takes the app switcher's pictures. The
// frame's work starts when the main run loop wakes; the vsync grid comes from the last display link
// timestamp, and the display link runs only while texts are waiting.
@interface LoomTextPaintPacer : NSObject
+ (instancetype)shared;
- (BOOL)frameBudgetSpent;
- (BOOL)frameHasTime;
- (void)hold:(RCTParagraphTextView *)view;
@end

@implementation LoomTextPaintPacer {
  NSMutableArray<RCTParagraphTextView *> *_held;
  CADisplayLink *_link;
  CFTimeInterval _reference;
  CFTimeInterval _period;
  CFTimeInterval _wake;
}

+ (instancetype)shared
{
  static LoomTextPaintPacer *shared;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    shared = [LoomTextPaintPacer new];
  });
  return shared;
}

- (instancetype)init
{
  if ((self = [super init])) {
    _held = [NSMutableArray new];
    _period = 1.0 / 60;
    __weak LoomTextPaintPacer *weakSelf = self;
    CFRunLoopObserverRef observer = CFRunLoopObserverCreateWithHandler(
        kCFAllocatorDefault, kCFRunLoopAfterWaiting, true, 0, ^(CFRunLoopObserverRef, CFRunLoopActivity) {
          LoomTextPaintPacer *strongSelf = weakSelf;
          if (strongSelf != nil) {
            strongSelf->_wake = CACurrentMediaTime();
          }
        });
    CFRunLoopAddObserver(CFRunLoopGetMain(), observer, kCFRunLoopCommonModes);
    CFRelease(observer);
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(paintHeld)
                                                 name:UIApplicationDidEnterBackgroundNotification
                                               object:nil];
  }
  return self;
}

- (void)ensureLink
{
  if (_link == nil) {
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(frame:)];
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
  }
  _link.paused = NO;
}

// The main thread has worked longer than the budget since it woke, or the vsync interval it is in is past the budget
// (a frame that began its work earlier than the wake).
- (BOOL)frameBudgetSpent
{
  const CFTimeInterval now = CACurrentMediaTime();
  const CFTimeInterval budget = MIN(kLoomTextPaintBudget, 0.6 * _period);
  if (_wake > 0 && now - _wake > budget) {
    return YES;
  }
  if (_reference == 0) {
    [self ensureLink]; // learn the vsync grid
    return NO;
  }
  const CFTimeInterval sinceVsync = fmod(now - _reference, _period);
  return (sinceVsync < 0 ? sinceVsync + _period : sinceVsync) > budget;
}

// Known to be within the budget: before the first frame has been timed (the launch), it is not.
- (BOOL)frameHasTime
{
  return _reference != 0 && ![self frameBudgetSpent];
}

- (void)hold:(RCTParagraphTextView *)view
{
  [_held addObject:view];
  [self ensureLink];
}

- (void)frame:(CADisplayLink *)link
{
  _reference = link.timestamp;
  _period = link.duration > 0 ? link.duration : _period;
  link.paused = YES;
  [self paintHeld];
}

- (void)paintHeld
{
  NSArray<RCTParagraphTextView *> *views = [_held copy];
  [_held removeAllObjects];
  for (RCTParagraphTextView *view in views) {
    [view loomPaintHeldBack];
  }
}

@end

// The texts that were mounted more than half a screen away from the screen, in a frame that had no time left, and have
// not come nearer since. They have no drawing: a long document would otherwise draw, and hold a bitmap of, every
// paragraph. A text is drawn when it comes near, which is looked for when a ScrollView scrolls and at the end of every
// run loop turn (nothing moves without one), and when a picture is taken of a view it is in.
//
// A text's place is kept in the coordinates of the ScrollView it is in, which scrolling does not change, so a look costs
// one conversion per ScrollView. Places are taken again after a commit, and every 100 ms for what moves otherwise.
namespace {
struct LoomFarText {
  RCTParagraphTextView *text;
  UIView *space;
  CGRect frame;
};
std::vector<LoomFarText> loomFarTexts;
CFRunLoopObserverRef loomFarTextsObserver;
CFTimeInterval loomFarTextsPlacedAt = 0;
bool loomFarTextsLooked = false;

CGRect LoomNearScreen(UIWindow *window)
{
  const CGRect screen = window.bounds;
  return CGRectInset(screen, -0.5 * screen.size.width, -0.5 * screen.size.height);
}

template <typename Matches>
void LoomPaintFarTexts(Matches matches)
{
  if (loomFarTexts.empty()) {
    return;
  }
  auto texts = std::exchange(loomFarTexts, {});
  auto rest = texts.begin();
  for (auto &far : texts) {
    if (!far.text.loomLeft) {
      continue;
    }
    if (matches(far)) {
      [far.text loomPaintLeft];
    } else {
      *rest++ = far;
    }
  }
  texts.erase(rest, texts.end());
  loomFarTexts = std::move(texts);
  if (loomFarTexts.empty()) {
    CFRunLoopRemoveObserver(CFRunLoopGetMain(), loomFarTextsObserver, kCFRunLoopCommonModes);
  }
}

void LoomPaintFarTextsNearScreen()
{
  if (loomFarTexts.empty()) {
    return;
  }
  const CFTimeInterval now = CACurrentMediaTime();
  const bool place = now - loomFarTextsPlacedAt > 0.1;
  if (place) {
    loomFarTextsPlacedAt = now;
  }
  UIView *space = nil;
  CGRect near = CGRectNull;
  LoomPaintFarTexts([&](LoomFarText &far) {
    if (place || far.space == nil) {
      UIView *view = far.text.superview;
      while (view != nil && ![view isKindOfClass:UIScrollView.class] && view.superview != nil) {
        view = view.superview;
      }
      far.space = view;
      far.frame = [far.text convertRect:far.text.bounds toView:view];
    }
    if (far.space != space) {
      space = far.space;
      near = space.window == nil ? CGRectNull : [space convertRect:LoomNearScreen(space.window) fromView:nil];
    }
    return static_cast<bool>(CGRectIntersectsRect(far.frame, near));
  });
}

void LoomLeaveFarText(RCTParagraphTextView *text)
{
  if (loomFarTextsObserver == nullptr) {
    loomFarTextsObserver = CFRunLoopObserverCreateWithHandler(
        kCFAllocatorDefault, kCFRunLoopBeforeWaiting, true, 0, ^(CFRunLoopObserverRef, CFRunLoopActivity) {
          if (!loomFarTextsLooked) {
            LoomPaintFarTextsNearScreen();
          }
          loomFarTextsLooked = false;
        });
  }
  if (loomFarTexts.empty()) {
    CFRunLoopAddObserver(CFRunLoopGetMain(), loomFarTextsObserver, kCFRunLoopCommonModes);
  }
  loomFarTexts.push_back({text, nil, CGRectNull});
}
} // namespace

extern "C" void LoomTextPaintNearScreen()
{
  loomFarTextsLooked = true;
  LoomPaintFarTextsNearScreen();
}

extern "C" void LoomTextPlacesChanged()
{
  loomFarTextsPlacedAt = 0;
}

extern "C" void LoomTextPaintInside(UIView *view)
{
  LoomPaintFarTexts([view](LoomFarText &far) { return static_cast<bool>([far.text isDescendantOfView:view]); });
}

@interface LoomTextLayer : CALayer
@end

@implementation LoomTextLayer

- (void)display
{
  if (![(RCTParagraphTextView *)self.delegate loomLeavesDisplay]) {
    [super display];
  }
}

- (void)renderInContext:(CGContextRef)context
{
  [(RCTParagraphTextView *)self.delegate loomPaintLeft];
  [super renderInContext:context];
}

@end
#endif

@implementation RCTParagraphTextView {
  CAShapeLayer *_highlightLayer;
#if LOOM_RENDERER
  BOOL _loomDirty;
  // What the layer shows: a drawing made at this size and scale (none: nothing drawn yet).
  BOOL _loomShown;
  CGSize _loomShownSize;
  CGFloat _loomShownScale;
  // When the view's size last changed (a size change in the frames after it is drawn in this frame).
  CFTimeInterval _loomLastResizeTime;
  // Waiting in LoomTextPaintPacer for the next frame.
  BOOL _loomHeld;
#endif
}

#if LOOM_RENDERER
+ (Class)layerClass
{
  return LoomTextLayer.class;
}

- (BOOL)loomIsNearScreen
{
  UIWindow *window = self.window;
  return window != nil && CGRectIntersectsRect([self convertRect:self.bounds toView:nil], LoomNearScreen(window));
}

- (BOOL)loomLeavesDisplay
{
  if (_loomShown || _state == nullptr || _selectable || self.window == nil ||
      (!_loomLeft && [[LoomTextPaintPacer shared] frameHasTime]) || [self loomIsNearScreen] ||
      LoomTextNeedsSynchronousDraw(_state->getData().attributedString)) {
    _loomLeft = NO;
    return NO;
  }
  if (!_loomLeft) {
    _loomLeft = YES;
    LoomLeaveFarText(self);
  }
  return YES;
}

- (void)loomPaintLeft
{
  if (!_loomLeft) {
    return;
  }
  _loomLeft = NO;
  // Drawn wherever it is by now, in or out of the window.
  _loomShown = YES;
  [super setNeedsDisplay];
  [self.layer displayIfNeeded];
}

- (void)loomMarkNeedsDisplay
{
  _loomDirty = YES;
}

- (void)loomReset
{
  _loomHeld = NO;
  _loomLeft = NO;
  _loomDirty = NO;
  _loomShown = NO;
  // The next text of a recycled view may be held back: it must not show this one meanwhile.
  self.layer.contents = nil;
  self.contentMode = UIViewContentModeScaleToFill;
}

- (void)loomFlushDisplay
{
  const CGSize size = self.bounds.size;
  if (!_loomDirty || _state == nullptr || size.width <= 0 || size.height <= 0) {
    // Nothing to draw before the view has text and a size; it is drawn once it has both.
    return;
  }
  _loomDirty = NO;
  if (_loomShown) {
    const CGFloat scale = self.traitCollection.displayScale > 0 ? self.traitCollection.displayScale : UIScreen.mainScreen.scale;
    if (!CGSizeEqualToSize(size, _loomShownSize) || scale != _loomShownScale) {
      // Text that is animating (an animation frame, or a size that changed in the last frames too) is drawn in this
      // frame: the previous drawing would trail the view on every frame. A one-off change (a commit) may be held, the
      // previous drawing pinned to the text's alignment until then.
      const CFTimeInterval now = CACurrentMediaTime();
      const bool recentlyResized = now - _loomLastResizeTime < 0.05;
      _loomLastResizeTime = now;
      if (gLoomTextApplyingAnimationFrame || recentlyResized || scale != _loomShownScale) {
        [self setNeedsDisplay];
        return;
      }
      self.contentMode = LoomTextContentMode(_state->getData().attributedString, _layoutMetrics.layoutDirection);
    }
  }
  if (_selectable || _highlightLayer != nil || LoomTextNeedsSynchronousDraw(_state->getData().attributedString)) {
    [self setNeedsDisplay];
    return;
  }
  // Held: the previous drawing, if any, stays up until the next frame.
  LoomTextPaintPacer *pacer = [LoomTextPaintPacer shared];
  if (RCTSharedApplication().applicationState == UIApplicationStateBackground || ![pacer frameBudgetSpent]) {
    [self setNeedsDisplay];
  } else if (!_loomHeld) {
    _loomHeld = YES;
    [pacer hold:self];
  }
}

- (void)loomPaintHeldBack
{
  if (_loomHeld && _state != nullptr) {
    [self setNeedsDisplay];
  }
  _loomHeld = NO;
}

- (void)setNeedsDisplay
{
  // A drawing asked for directly supersedes a held one.
  _loomHeld = NO;
  [super setNeedsDisplay];
}
#endif

- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event
{
  return nil;
}

- (void)drawRect:(CGRect)rect
{
#if LOOM_RENDERER
  _loomShown = YES;
  _loomShownSize = self.bounds.size;
  _loomShownScale = self.layer.contentsScale;
#endif
  if (!_state) {
    return;
  }

  const auto &stateData = _state->getData();
  auto textLayoutManager = stateData.layoutManager.lock();
  if (!textLayoutManager) {
    return;
  }

  RCTTextLayoutManager *nativeTextLayoutManager =
      (RCTTextLayoutManager *)unwrapManagedObject(textLayoutManager->getNativeTextLayoutManager());

  CGRect frame = _drawingFrame;

  [nativeTextLayoutManager drawAttributedString:stateData.attributedString
                            paragraphAttributes:_paragraphAttributes
                                          frame:frame
                              drawHighlightPath:^(UIBezierPath *highlightPath) {
                                if (highlightPath) {
                                  if (!self->_highlightLayer) {
                                    self->_highlightLayer = [CAShapeLayer layer];
                                    self->_highlightLayer.fillColor = [UIColor colorWithWhite:0 alpha:0.25].CGColor;
                                    [self.layer addSublayer:self->_highlightLayer];
                                  }
                                  self->_highlightLayer.position = frame.origin;
                                  self->_highlightLayer.path = highlightPath.CGPath;
                                } else {
                                  [self->_highlightLayer removeFromSuperlayer];
                                  self->_highlightLayer = nil;
                                }
                              }];
}

@end
