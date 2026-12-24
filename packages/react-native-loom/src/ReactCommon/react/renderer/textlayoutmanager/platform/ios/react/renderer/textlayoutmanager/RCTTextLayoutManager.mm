/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <algorithm>
#import "RCTTextLayoutManager.h"

#import <array>

#import "RCTAttributedTextUtils.h"
#import "RCTTextLayoutManagerWithBorderRadius.h"

#import <React/NSTextStorage+FontScaling.h>
#import <React/RCTUtils.h>
#import <react/featureflags/ReactNativeFeatureFlags.h>
#import <react/renderer/textlayoutmanager/TextMeasurementRounding.h>
#import <react/utils/ManagedObjectWrapper.h>
#import <react/utils/SimpleThreadSafeCache.h>
#if LOOM_RENDERER
#import <QuartzCore/QuartzCore.h>
#include <sys/stat.h>
#include <atomic>
#include <deque>
#include <optional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#endif

using namespace facebook::react;

#if LOOM_RENDERER
// Loom: a paragraph that is drawn again (the same text, attributes and frame size, in this view or
// in another one) reuses its laid-out NSTextStorage instead of rebuilding it. Drawing used to
// convert the AttributedString and lay the whole text out again on every draw, on the main thread
// (60% of a text-heavy frame). The storage is only used for the exact frame size it was laid out
// for, so the glyphs are identical to a fresh layout. Paragraphs with a line limit or font fitting
// are left alone: drawing them edits the storage (truncation, scaling).
struct LoomLaidOutText {
  NSTextStorage *storage;
  // Draw-built entries: the frame size the storage was laid out for (exact match only).
  // Measure-built entries (fromMeasure): laid out in a container of containerWidth and unbounded
  // height, `size` is the used size; valid for a draw frame in [used, container] (see below).
  CGSize size;
  CGFloat containerWidth;
  bool fromMeasure;
  // Every line starts at the container's left edge, so the glyphs sit where they are in any container
  // at least as wide as the text (not so for centered, right or right-to-left text).
  bool leftEdge;
  AttributedString text;
  ParagraphAttributes paragraph;
  // A draw is using the storage (a TextKit stack must not be used by two threads at once, and measuring
  // runs on other threads). A draw that overlaps it misses and lays the text out itself.
  bool inUse = false;
  // The glyph overflow inset computed with the measurement; negative when it was not.
  CGFloat overflowInset = -1;
};

// How far, above and below, a glyph can draw outside the line box: the most a font's line height exceeds the
// paragraph's `lineHeight`. Zero for text without a smaller `lineHeight`.
static bool LoomHasSmallLineHeight(const AttributedString &attributedString)
{
  for (const auto &fragment : attributedString.getFragments()) {
    const auto lineHeight = fragment.textAttributes.lineHeight;
    if (!std::isnan(lineHeight) && lineHeight > 0 && lineHeight < 2.0 * fragment.textAttributes.fontSize) {
      return true;
    }
  }
  return false;
}

static CGFloat LoomGlyphOverflowInset(NSAttributedString *text)
{
  __block CGFloat lineHeight = 0;
  __block CGFloat fontHeight = 0;
  [text enumerateAttributesInRange:NSMakeRange(0, text.length)
                           options:NSAttributedStringEnumerationLongestEffectiveRangeNotRequired
                        usingBlock:^(NSDictionary<NSAttributedStringKey, id> *attributes, NSRange, BOOL *) {
                          NSParagraphStyle *style = attributes[NSParagraphStyleAttributeName];
                          UIFont *font = attributes[NSFontAttributeName];
                          if (style.maximumLineHeight > 0 && font != nil && style.maximumLineHeight < font.lineHeight) {
                            fontHeight = MAX(fontHeight, font.lineHeight);
                            lineHeight = lineHeight == 0 ? style.maximumLineHeight : MIN(lineHeight, style.maximumLineHeight);
                          }
                        }];
  return fontHeight > lineHeight ? ceil(fontHeight - lineHeight) + 2 : 0;
}
#endif

#if LOOM_RENDERER
// Loom: text warming across launches. The paragraphs measured in the first second after the first
// measure are saved (their attributed string without event emitters, and the container width) for the
// next launch of the same app build on the same OS. That launch lays them out again on a background
// thread from process start, which also sets up their fonts, and a measure takes such a layout when its
// attributed string is equal to the saved one (fonts, paragraph styles, colors, every attribute but the
// event emitter, which no layout or draw reads) and its width is the same. Anything else is laid out
// as before. Only paragraphs measured in two launches in a row are saved whole; one seen once is saved
// as its hash, so text that changes every launch (relative times, new content) is never archived or
// replayed. The saved paragraphs are one archive, so the fonts, colors and paragraph styles they share
// are decoded once, and the replay skips any paragraph this launch already measured without it.
struct LoomWarmText {
  NSAttributedString *identity;
  CGFloat width;
  NSTextStorage *storage;
};
static constexpr CFTimeInterval kLoomTextRecordSeconds = 1.0;
static constexpr NSUInteger kLoomTextRecordMax = 400;
static std::mutex gLoomWarmMutex;
static std::unordered_multimap<size_t, LoomWarmText> gLoomWarm;
static std::atomic<bool> gLoomWarmOpen{true};
static std::mutex gLoomRecordMutex;
static NSMutableArray<NSArray *> *gLoomRecord;
static CFTimeInterval gLoomRecordStart = 0;
static NSUInteger gLoomRecordMisses = 0;
// Hashes of the paragraphs the previous launch measured once.
static NSSet<NSNumber *> *gLoomWarmSeen;
// Hashes of the paragraphs this launch measured without a warm layout; the replay skips them.
static std::unordered_set<size_t> gLoomMeasured;
static std::atomic<bool> gLoomRecording{true};
// Held while the file is written or deleted; set once nothing may be saved in this process.
static std::mutex gLoomFileMutex;
static bool gLoomSavingStopped = false;

static size_t LoomWarmKey(NSAttributedString *identity, CGFloat width)
{
  size_t seed = identity.hash;
  facebook::react::hash_combine(seed, (double)width);
  return seed;
}

static NSString *LoomTextWarmPath()
{
  // The search path lookup walks the file system; the path never changes while the app runs.
  static NSString *path;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    NSString *caches = NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject;
    path = [caches stringByAppendingPathComponent:@"Loom/text-warm.plist"];
  });
  return path;
}

static NSString *LoomTextWarmConfiguration()
{
  NSBundle *bundle = [NSBundle mainBundle];
  struct stat st {};
  const double mtime =
      bundle.executablePath != nil && stat(bundle.executablePath.fileSystemRepresentation, &st) == 0
      ? static_cast<double>(st.st_mtimespec.tv_sec) + static_cast<double>(st.st_mtimespec.tv_nsec) * 1e-9
      : 0.0;
  return [NSString stringWithFormat:@"%@|%@|%@|%f",
                                    [NSProcessInfo processInfo].operatingSystemVersionString,
                                    bundle.infoDictionary[@"CFBundleShortVersionString"],
                                    bundle.infoDictionary[@"CFBundleVersion"],
                                    mtime];
}

static NSAttributedString *LoomWarmIdentity(NSAttributedString *string)
{
  const NSUInteger length = string.length;
  NSRange effective;
  if (length > 0) {
    id attr = [string attribute:RCTAttributedStringEventEmitterKey atIndex:0 effectiveRange:&effective];
    if (attr == nil && effective.length == length) {
      return string;
    }
  }
  NSMutableAttributedString *identity = [string mutableCopy];
  [identity removeAttribute:RCTAttributedStringEventEmitterKey range:NSMakeRange(0, length)];
  return identity;
}

static NSTextStorage *LoomTakeWarmText(NSAttributedString *identity, CGFloat width)
{
  std::lock_guard<std::mutex> lock(gLoomWarmMutex);
  auto range = gLoomWarm.equal_range(LoomWarmKey(identity, width));
  for (auto it = range.first; it != range.second; ++it) {
    if (it->second.width == width && [it->second.identity isEqualToAttributedString:identity]) {
      NSTextStorage *storage = it->second.storage;
      gLoomWarm.erase(it);
      return storage;
    }
  }
  return nil;
}

static void LoomEndTextRecord()
{
  gLoomRecording = false;
  gLoomWarmOpen = false;
  std::unordered_multimap<size_t, LoomWarmText> unused;
  {
    std::lock_guard<std::mutex> lock(gLoomWarmMutex);
    unused.swap(gLoomWarm);
  }
  NSArray<NSArray *> *record;
  NSUInteger misses;
  NSSet<NSNumber *> *seenBefore;
  {
    std::lock_guard<std::mutex> lock(gLoomRecordMutex);
    record = gLoomRecord;
    misses = gLoomRecordMisses;
    seenBefore = gLoomWarmSeen;
    gLoomRecord = nil;
    gLoomWarmSeen = nil;
    gLoomMeasured.clear();
  }
  // Every paragraph of this launch came from the saved set: it is still the right one.
  if (record.count == 0 || (misses == 0 && unused.empty())) {
    return;
  }
  NSMutableArray<NSAttributedString *> *identities = [NSMutableArray array];
  NSMutableArray<NSNumber *> *widths = [NSMutableArray array];
  NSMutableArray<NSNumber *> *seen = [NSMutableArray array];
  for (NSArray *entry in record) {
    NSAttributedString *identity = entry[0];
    NSNumber *width = entry[1];
    const bool hit = [entry[2] boolValue];
    NSNumber *key = @(LoomWarmKey(identity, width.doubleValue));
    if (!hit && ![seenBefore containsObject:key]) {
      [seen addObject:key];
      continue;
    }
    [identities addObject:identity];
    [widths addObject:width];
  }
  NSData *archive = identities.count == 0
      ? nil
      : [NSKeyedArchiver archivedDataWithRootObject:identities requiringSecureCoding:YES error:nil];
  NSString *path = LoomTextWarmPath();
  [[NSFileManager defaultManager] createDirectoryAtPath:[path stringByDeletingLastPathComponent]
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  NSMutableDictionary *saved = [@{@"config" : LoomTextWarmConfiguration(), @"seen" : seen} mutableCopy];
  if (archive != nil) {
    saved[@"archive"] = archive;
    saved[@"widths"] = widths;
  }
  std::lock_guard<std::mutex> lock(gLoomFileMutex);
  if (!gLoomSavingStopped) {
    [saved writeToFile:path atomically:YES];
  }
}

void RCTLoomClearLaunchText()
{
  gLoomRecording = false;
  gLoomWarmOpen = false;
  {
    std::lock_guard<std::mutex> lock(gLoomRecordMutex);
    gLoomRecord = nil;
  }
  {
    std::lock_guard<std::mutex> lock(gLoomWarmMutex);
    gLoomWarm.clear();
  }
  std::lock_guard<std::mutex> lock(gLoomFileMutex);
  gLoomSavingStopped = true;
  [[NSFileManager defaultManager] removeItemAtPath:LoomTextWarmPath() error:nil];
}

// `launchText` in the Info.plist `Loom` dictionary, overridden by the `LoomLaunchText` user default.
static bool LoomLaunchTextEnabled()
{
  id value = [NSUserDefaults.standardUserDefaults objectForKey:@"LoomLaunchText"];
  if (![value respondsToSelector:@selector(boolValue)]) {
    NSDictionary *loom = [NSBundle.mainBundle objectForInfoDictionaryKey:@"Loom"];
    value = [loom isKindOfClass:NSDictionary.class] ? loom[@"launchText"] : nil;
  }
  return ![value respondsToSelector:@selector(boolValue)] || [value boolValue];
}

static void LoomRecordText(NSAttributedString *identity, CGFloat width, bool hit)
{
  std::lock_guard<std::mutex> lock(gLoomRecordMutex);
  const CFTimeInterval now = CACurrentMediaTime();
  if (gLoomRecordStart == 0) {
    gLoomRecordStart = now;
    gLoomRecord = [NSMutableArray new];
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kLoomTextRecordSeconds * NSEC_PER_SEC)),
        dispatch_get_global_queue(QOS_CLASS_UTILITY, 0),
        ^{
          LoomEndTextRecord();
        });
  }
  if (gLoomRecord == nil || now - gLoomRecordStart > kLoomTextRecordSeconds || gLoomRecord.count >= kLoomTextRecordMax) {
    return;
  }
  [gLoomRecord addObject:@[ identity, @(width), @(hit) ]];
  if (!hit) {
    gLoomRecordMisses++;
    gLoomMeasured.insert(LoomWarmKey(identity, width));
  }
}
#endif

@implementation RCTTextLayoutManager {
  // Replaces SimpleThreadSafeCache<AttributedString, ..., 256>, whose map grew without
  // bound here (about 2.6 allocations per text node ever shown, measured with a memgraph diff). One
  // slot per hash with a full-equality check, evicted oldest first.
  struct NSAttributedStringSlot {
    AttributedString key;
    std::shared_ptr<void> value;
  };
  std::mutex _nsCacheMutex;
  std::unordered_map<size_t, NSAttributedStringSlot> _nsCache;
  std::deque<size_t> _nsCacheOrder;
#if LOOM_RENDERER
  std::mutex _laidOutMutex;
  std::unordered_map<size_t, LoomLaidOutText> _laidOut;
  std::deque<size_t> _laidOutOrder;
  // Keys of the entries that have been drawn, oldest first: a paragraph is measured once and drawn once, so
  // only the last few drawn ones are kept, for rows that are recycled and draw the same text again.
  std::deque<size_t> _laidOutDrawn;
  bool _laidOutTouched;
  bool _laidOutTrimScheduled;
#endif
}

#if LOOM_RENDERER
- (instancetype)init
{
  if (self = [super init]) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
      if (LoomLaunchTextEnabled()) {
        [self _replayTextWarm];
      } else {
        RCTLoomClearLaunchText();
      }
    });
  }
  return self;
}

- (void)_replayTextWarm
{
  // Run on efficiency cores so unarchiving and pre-layout never compete with main or JS on the P-cores.
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    NSDictionary *saved = [NSDictionary dictionaryWithContentsOfFile:LoomTextWarmPath()];
    if (![saved[@"config"] isEqual:LoomTextWarmConfiguration()]) {
      return;
    }
    NSArray *seen = saved[@"seen"];
    if ([seen isKindOfClass:[NSArray class]]) {
      std::lock_guard<std::mutex> lock(gLoomRecordMutex);
      gLoomWarmSeen = [NSSet setWithArray:seen];
    }
    NSSet *classes = [NSSet setWithArray:@[
      [NSAttributedString class], [NSString class], [NSNumber class], [NSDictionary class], [NSArray class],
      [UIFont class], [UIColor class], [NSParagraphStyle class], [NSShadow class], [NSTextTab class], [NSValue class]
    ]];
    NSData *archive = saved[@"archive"];
    NSArray<NSNumber *> *widths = saved[@"widths"];
    if (![archive isKindOfClass:[NSData class]] || ![widths isKindOfClass:[NSArray class]]) {
      return;
    }
    NSArray *identities = [NSKeyedUnarchiver unarchivedObjectOfClasses:classes fromData:archive error:nil];
    if (![identities isKindOfClass:[NSArray class]] || identities.count != widths.count) {
      return;
    }
    for (NSUInteger index = 0; index < identities.count; index++) {
      if (!gLoomWarmOpen) {
        return;
      }
      NSAttributedString *identity = identities[index];
      if (![identity isKindOfClass:[NSAttributedString class]] || identity.length == 0) {
        continue;
      }
      const CGFloat width = [widths[index] doubleValue];
      const size_t key = LoomWarmKey(identity, width);
      {
        std::lock_guard<std::mutex> lock(gLoomRecordMutex);
        if (gLoomMeasured.count(key) != 0) {
          continue;
        }
      }
      NSTextStorage *storage = [self _textStorageAndLayoutManagerWithAttributesString:identity
                                                                  paragraphAttributes:ParagraphAttributes{}
                                                                                 size:CGSize{width, CGFLOAT_MAX}];
      NSLayoutManager *layoutManager = storage.layoutManagers.firstObject;
      [layoutManager ensureLayoutForTextContainer:layoutManager.textContainers.firstObject];
      std::lock_guard<std::mutex> lock(gLoomWarmMutex);
      if (gLoomWarmOpen) {
        gLoomWarm.emplace(key, LoomWarmText{identity, width, storage});
      }
    }
  });
}
#endif

static NSLineBreakMode RCTNSLineBreakModeFromEllipsizeMode(EllipsizeMode ellipsizeMode)
{
  switch (ellipsizeMode) {
    case EllipsizeMode::Clip:
      return NSLineBreakByClipping;
    case EllipsizeMode::Head:
      return NSLineBreakByTruncatingHead;
    case EllipsizeMode::Tail:
      return NSLineBreakByTruncatingTail;
    case EllipsizeMode::Middle:
      return NSLineBreakByTruncatingMiddle;
  }
}

- (TextMeasurement)measureNSAttributedString:(NSAttributedString *)attributedString
                         paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                               layoutContext:(TextLayoutContext)layoutContext
                           layoutConstraints:(LayoutConstraints)layoutConstraints
{
  if (attributedString.length == 0) {
    // This is not really an optimization because that should be checked much earlier on the call stack.
    // Sometimes, very irregularly, measuring an empty string crashes/freezes iOS internal text infrastructure.
    // This is our last line of defense.
    return {};
  }

  CGSize maximumSize = CGSize{layoutConstraints.maximumSize.width, CGFLOAT_MAX};
  NSTextStorage *textStorage = [self _textStorageAndLayoutManagerWithAttributesString:attributedString
                                                                  paragraphAttributes:paragraphAttributes
                                                                                 size:maximumSize];

  return [self _measureTextStorage:textStorage paragraphAttributes:paragraphAttributes layoutContext:layoutContext];
}

#if LOOM_RENDERER
static constexpr size_t kLoomLaidOutIdleEntries = 32;

static bool LoomLinesStartAtLeftEdge(NSTextStorage *storage)
{
  NSLayoutManager *layoutManager = storage.layoutManagers.firstObject;
  __block bool leftEdge = true;
  [layoutManager enumerateLineFragmentsForGlyphRange:NSMakeRange(0, layoutManager.numberOfGlyphs)
                                          usingBlock:^(CGRect, CGRect usedRect, NSTextContainer *, NSRange, BOOL *stop) {
                                            if (usedRect.origin.x > 0.01) {
                                              leftEdge = false;
                                              *stop = YES;
                                            }
                                          }];
  return leftEdge;
}

// Content identity of a paragraph: text and attributes only. AttributedString's own hash and
// operator== also include every fragment's shadow view tag and layout metrics, so two views that
// show the same text never compared equal. Attachments (inline views) carry their size in the
// shadow view, so paragraphs containing one are not cached.
static bool LoomCacheableText(const AttributedString &attributedString)
{
  for (const auto &fragment : attributedString.getFragments()) {
    if (fragment.isAttachment()) {
      return false;
    }
  }
  return true;
}

static size_t LoomLaidOutKey(const AttributedString &attributedString, const ParagraphAttributes &paragraphAttributes)
{
  size_t seed = 0;
  facebook::react::hash_combine(seed, attributedString.getBaseTextAttributes());
  for (const auto &fragment : attributedString.getFragments()) {
    facebook::react::hash_combine(seed, fragment.string, fragment.textAttributes);
  }
  facebook::react::hash_combine(seed, paragraphAttributes);
  return seed;
}

static bool LoomSameText(const AttributedString &a, const AttributedString &b)
{
  return a.getBaseTextAttributes() == b.getBaseTextAttributes() && a.isContentEqual(b);
}

// The hash only picks the slot: a hit also requires full equality of the text and the paragraph
// attributes, and a compatible frame size, so a collision can never draw the wrong text.
- (nullable NSTextStorage *)_laidOutStorageForKey:(size_t)key
                                            text:(const AttributedString &)text
                                       paragraph:(const ParagraphAttributes &)paragraph
                                            size:(CGSize)size
                                     allowResize:(BOOL)allowResize
{
  std::lock_guard<std::mutex> lock(_laidOutMutex);
  auto it = _laidOut.find(key);
  if (it == _laidOut.end()) {
    return nil;
  }
  const LoomLaidOutText &entry = it->second;
  bool sizeMatches;
  if (entry.fromMeasure) {
    // Left-aligned text laid out in a container W1 breaks into the same lines in any container W2
    // with used width <= W2 <= W1 (a longer line would not have fit W1 either), so the measuring
    // layout is the drawing layout.
    // Text that does not start at the left edge (centered, right-aligned, right-to-left, justified) breaks into
    // the same lines too, but its glyphs sit relative to the container: the draw lays the storage out again in
    // the frame's width (_drawAttributedString), which keeps the glyphs and only repositions the lines.
    sizeMatches = entry.size.width <= size.width + 0.5 && size.width <= entry.containerWidth + 0.5 &&
        entry.size.height <= size.height + 0.5;
  } else {
    sizeMatches = std::abs(entry.size.width - size.width) < 0.01 && std::abs(entry.size.height - size.height) < 0.01;
  }
  if (!entry.inUse && (sizeMatches || allowResize) && entry.paragraph == paragraph && LoomSameText(entry.text, text)) {
    return entry.storage;
  }
  return nil;
}

// Like _laidOutStorageForKey, but marks the entry in use so the caller has the storage to itself
// until it hands it back with _keepLaidOut.
- (std::optional<LoomLaidOutText>)_claimLaidOutForKey:(size_t)key
                                                 text:(const AttributedString &)text
                                            paragraph:(const ParagraphAttributes &)paragraph
                                                 size:(CGSize)size
                                          allowResize:(BOOL)allowResize
{
  NSTextStorage *match = [self _laidOutStorageForKey:key
                                                text:text
                                           paragraph:paragraph
                                                size:size
                                         allowResize:allowResize];
  if (match == nil) {
    return std::nullopt;
  }
  std::lock_guard<std::mutex> lock(_laidOutMutex);
  auto it = _laidOut.find(key);
  if (it == _laidOut.end() || it->second.storage != match || it->second.inUse) {
    return std::nullopt;
  }
  it->second.inUse = true;
  return it->second;
}

// An entry that has been drawn leaves the measured group: only the newest kLoomLaidOutIdleEntries of
// them stay. Entries that were measured and not drawn yet are trimmed by the timer.
- (void)_noteLaidOutDrawn:(size_t)key
{
  std::vector<LoomLaidOutText> evicted;
  {
    std::lock_guard<std::mutex> lock(_laidOutMutex);
    const auto known = std::find(_laidOutDrawn.begin(), _laidOutDrawn.end(), key);
    if (known != _laidOutDrawn.end()) {
      _laidOutDrawn.erase(known);
    }
    _laidOutDrawn.push_back(key);
    while (_laidOutDrawn.size() > kLoomLaidOutIdleEntries) {
      const auto old = _laidOutDrawn.front();
      _laidOutDrawn.pop_front();
      auto it = _laidOut.find(old);
      if (it != _laidOut.end() && !it->second.inUse) {
        evicted.push_back(std::move(it->second));
        _laidOut.erase(it);
        const auto order = std::find(_laidOutOrder.begin(), _laidOutOrder.end(), old);
        if (order != _laidOutOrder.end()) {
          _laidOutOrder.erase(order);
        }
      }
    }
  }
  if (!evicted.empty()) {
    // Deallocating a TextKit stack is not cheap, and a draw on main is on the frame's critical path.
    auto released = std::make_shared<std::vector<LoomLaidOutText>>(std::move(evicted));
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      released->clear();
    });
  }
}

- (void)_keepLaidOut:(NSTextStorage *)storage
                 key:(size_t)key
                text:(const AttributedString &)text
           paragraph:(const ParagraphAttributes &)paragraph
                size:(CGSize)size
      containerWidth:(CGFloat)containerWidth
         fromMeasure:(bool)fromMeasure
            leftEdge:(bool)leftEdge
       overflowInset:(CGFloat)overflowInset
{
  std::lock_guard<std::mutex> lock(_laidOutMutex);
  if (_laidOut.find(key) == _laidOut.end()) {
    _laidOutOrder.push_back(key);
  }
  _laidOut[key] = {storage, size, containerWidth, fromMeasure, leftEdge, text, paragraph, false, overflowInset};
  while (_laidOutOrder.size() > 1024) {
    _laidOut.erase(_laidOutOrder.front());
    _laidOutOrder.pop_front();
  }
  _laidOutTouched = true;
  if (!_laidOutTrimScheduled && _laidOutOrder.size() > kLoomLaidOutIdleEntries) {
    [self _scheduleLaidOutTrim];
  }
}

// Each entry is a laid-out TextKit stack (storage, layout manager, container: several KB).
// 1024 of them stay alive for as long as the app runs, long after the screen that drew them is gone.
// One timer at a time, only while the cache is over the idle size: if the cache was written in the last
// interval it re-arms, otherwise it evicts down to the newest kLoomLaidOutIdleEntries and stops.
// Called with _laidOutMutex held.
- (void)_scheduleLaidOutTrim
{
  _laidOutTrimScheduled = true;
  __weak RCTTextLayoutManager *weakSelf = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    RCTTextLayoutManager *strongSelf = weakSelf;
    if (strongSelf == nil) {
      return;
    }
    // Evicted entries are released after the lock is dropped: deallocating a TextKit stack is not cheap.
    std::vector<LoomLaidOutText> evicted;
    {
      std::lock_guard<std::mutex> lock(strongSelf->_laidOutMutex);
      strongSelf->_laidOutTrimScheduled = false;
      if (strongSelf->_laidOutTouched) {
        strongSelf->_laidOutTouched = false;
        [strongSelf _scheduleLaidOutTrim];
        return;
      }
      while (strongSelf->_laidOutOrder.size() > kLoomLaidOutIdleEntries) {
        const auto key = strongSelf->_laidOutOrder.front();
        strongSelf->_laidOutOrder.pop_front();
        auto it = strongSelf->_laidOut.find(key);
        if (it != strongSelf->_laidOut.end()) {
          evicted.push_back(std::move(it->second));
          strongSelf->_laidOut.erase(it);
        }
      }
    }
  });
}

// The inset computed when the paragraph was measured, off the main thread; computed here only when that
// measurement's entry is gone.
- (CGFloat)loomGlyphOverflowInsetForAttributedString:(const AttributedString &)attributedString
                                paragraphAttributes:(const ParagraphAttributes &)paragraphAttributes
{
  if (!LoomHasSmallLineHeight(attributedString)) {
    return 0;
  }
  {
    std::lock_guard<std::mutex> lock(_laidOutMutex);
    const auto it = _laidOut.find(LoomLaidOutKey(attributedString, paragraphAttributes));
    if (it != _laidOut.end() && it->second.overflowInset >= 0 && it->second.paragraph == paragraphAttributes &&
        LoomSameText(it->second.text, attributedString)) {
      return it->second.overflowInset;
    }
  }
  return LoomGlyphOverflowInset([self _nsAttributedStringFromAttributedString:attributedString]);
}

// Whether a paragraph laid out for measuring can also be drawn from: see _laidOutStorageForKey. `leftToRight` is
// set when its glyphs sit where they are in any container at least as wide as the text (left-aligned,
// left-to-right); other text is laid out again in the frame's width before it is drawn.
static bool LoomMeasureLayoutIsDrawable(
    const AttributedString &attributedString,
    const ParagraphAttributes &paragraphAttributes,
    NSAttributedString *string,
    bool *leftToRight)
{
  // Debug switches for A/B runs (launch arguments): `-LoomNoTextHandoff YES` keeps only the draw
  // cache, `-LoomNoTextCache YES` turns both off.
  static const BOOL noHandoff = [[NSUserDefaults standardUserDefaults] boolForKey:@"LoomNoTextHandoff"];
  // A line limit truncates the same way in any width between the used width and the measured one,
  // by the argument in _laidOutStorageForKey; fitting the font to the size does not.
  if (noHandoff || paragraphAttributes.adjustsFontSizeToFit || !LoomCacheableText(attributedString)) {
    return false;
  }
  auto leftAligned = [](const std::optional<TextAlignment> &alignment) {
    return !alignment.has_value() || *alignment == TextAlignment::Natural || *alignment == TextAlignment::Left;
  };
  bool simple = leftAligned(attributedString.getBaseTextAttributes().alignment);
  for (const auto &fragment : attributedString.getFragments()) {
    simple = simple && leftAligned(fragment.textAttributes.alignment);
  }
  NSString *plain = string.string;
  const NSUInteger length = plain.length;
  for (NSUInteger i = 0; simple && i < length; i++) {
    const unichar c = [plain characterAtIndex:i];
    if (c >= 0x0590 && (c <= 0x08FF || (c >= 0xFB1D && c <= 0xFEFF))) {
      simple = false;
    }
  }
  *leftToRight = simple;
  return true;
}
#endif

- (TextMeasurement)measureAttributedString:(AttributedString)attributedString
                       paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                             layoutContext:(TextLayoutContext)layoutContext
                         layoutConstraints:(LayoutConstraints)layoutConstraints
{
  NSAttributedString *string = [self _nsAttributedStringFromAttributedString:attributedString];
#if LOOM_RENDERER
  // Loom: keep the laid-out storage of what was just measured; drawing this paragraph then
  // needs no layout of its own (and no conversion), whichever view shows it.
  bool leftToRight = false;
  if (string.length > 0 && LoomMeasureLayoutIsDrawable(attributedString, paragraphAttributes, string, &leftToRight)) {
    const CGSize maximumSize = CGSize{layoutConstraints.maximumSize.width, CGFLOAT_MAX};
    NSTextStorage *textStorage = nil;
    if (gLoomRecording) {
      NSAttributedString *identity = LoomWarmIdentity(string);
      textStorage = LoomTakeWarmText(identity, maximumSize.width);
      LoomRecordText(identity, maximumSize.width, textStorage != nil);
    }
    if (textStorage == nil) {
      textStorage = [self _textStorageAndLayoutManagerWithAttributesString:string
                                                       paragraphAttributes:paragraphAttributes
                                                                      size:maximumSize];
    }
    TextMeasurement measurement = [self _measureTextStorage:textStorage
                                        paragraphAttributes:paragraphAttributes
                                              layoutContext:layoutContext];
    [self _keepLaidOut:textStorage
                   key:LoomLaidOutKey(attributedString, paragraphAttributes)
                  text:attributedString
             paragraph:paragraphAttributes
                  size:CGSize{measurement.size.width, measurement.size.height}
        containerWidth:maximumSize.width
           fromMeasure:true
              leftEdge:leftToRight && LoomLinesStartAtLeftEdge(textStorage)
         overflowInset:LoomHasSmallLineHeight(attributedString) ? LoomGlyphOverflowInset(string) : 0];
    return measurement;
  }
#endif
  return [self measureNSAttributedString:string
                     paragraphAttributes:paragraphAttributes
                           layoutContext:layoutContext
                       layoutConstraints:layoutConstraints];
}

- (CGRect)drawingFrameForAttributedString:(AttributedString)attributedString
                      paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                                    frame:(CGRect)frame
                           containerFrame:(CGRect *)containerFrame
{
  if (containerFrame != nullptr) {
    *containerFrame = frame;
  }

  if (!ReactNativeFeatureFlags::enableIOSCompressedTextFrameAdjustment()) {
    return frame;
  }

  NSTextStorage *textStorage = [self
      _textStorageAndLayoutManagerWithAttributesString:[self _nsAttributedStringFromAttributedString:attributedString]
                                   paragraphAttributes:paragraphAttributes
                                                  size:frame.size];
  NSLayoutManager *layoutManager = textStorage.layoutManagers.firstObject;
  NSTextContainer *textContainer = layoutManager.textContainers.firstObject;
  [layoutManager ensureLayoutForTextContainer:textContainer];

  NSRange glyphRange = [layoutManager glyphRangeForTextContainer:textContainer];
  [self processTruncatedAttributedText:textStorage textContainer:textContainer layoutManager:layoutManager];

  __block CGFloat maximumLineHeight = 0;
  [textStorage enumerateAttribute:NSParagraphStyleAttributeName
                          inRange:NSMakeRange(0, textStorage.length)
                          options:NSAttributedStringEnumerationLongestEffectiveRangeNotRequired
                       usingBlock:^(NSParagraphStyle *paragraphStyle, __unused NSRange range, __unused BOOL *stop) {
                         if (paragraphStyle != nil) {
                           maximumLineHeight = MAX(paragraphStyle.maximumLineHeight, maximumLineHeight);
                         }
                       }];
  if (maximumLineHeight == 0 || glyphRange.length == 0) {
    return frame;
  }

  CGRect glyphBounds = [layoutManager boundingRectForGlyphRange:glyphRange inTextContainer:textContainer];
  CGFloat glyphHeight = CGRectGetMaxY(glyphBounds) - MIN(glyphBounds.origin.y, 0);
  CGFloat drawingHeight = MAX(frame.size.height, glyphHeight);
  CGFloat extraHeight = drawingHeight - frame.size.height;

  CGRect localContainerFrame = frame;
  localContainerFrame.origin.y -= extraHeight / 2.0;
  localContainerFrame.size.height = drawingHeight;
  if (containerFrame != nullptr) {
    *containerFrame = localContainerFrame;
  }

  CGRect drawingFrame = frame;
  drawingFrame.size.height = drawingHeight;
  drawingFrame.origin.y = localContainerFrame.origin.y;
  if (glyphBounds.origin.y < 0) {
    drawingFrame.origin.y += (drawingHeight - glyphBounds.size.height) / 2.0 - glyphBounds.origin.y;
  }
  return drawingFrame;
}

- (void)drawAttributedString:(AttributedString)attributedString
         paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                       frame:(CGRect)frame
           drawHighlightPath:(void (^_Nullable)(UIBezierPath *highlightPath))block
{
  NSTextStorage *textStorage = nil;
#if LOOM_RENDERER
  static const BOOL noCache = [[NSUserDefaults standardUserDefaults] boolForKey:@"LoomNoTextCache"];
  const bool reusable = !noCache && !paragraphAttributes.adjustsFontSizeToFit &&
      LoomCacheableText(attributedString);
  const size_t laidOutKey = reusable ? LoomLaidOutKey(attributedString, paragraphAttributes) : 0;
  std::optional<LoomLaidOutText> claimed;
  if (reusable) {
    // A draw takes a cached storage out of the cache for its duration, so a TextKit stack is never used by
    // two threads at once.
    claimed = [self _claimLaidOutForKey:laidOutKey
                                   text:attributedString
                              paragraph:paragraphAttributes
                                   size:frame.size
                            allowResize:NO];
    // A truncated draw removes the colors of the cut-off characters from its storage, so a line-limited
    // storage is reused only at a size that cuts the same characters.
    if (!claimed && paragraphAttributes.maximumNumberOfLines == 0) {
      // The same text laid out at another size (a label whose width changed): keep its storage,
      // glyphs and attributes, and only give its container the new size. TextKit re-flows the
      // existing glyphs, which costs a fraction of building the stack again.
      claimed = [self _claimLaidOutForKey:laidOutKey
                                     text:attributedString
                                paragraph:paragraphAttributes
                                     size:frame.size
                              allowResize:YES];
      if (claimed) {
        NSTextContainer *container = claimed->storage.layoutManagers.firstObject.textContainers.firstObject;
        container.size = frame.size;
        claimed->size = frame.size;
        claimed->containerWidth = frame.size.width;
        claimed->fromMeasure = false;
      }
    }
    if (claimed) {
      textStorage = claimed->storage;
      if (claimed->fromMeasure && !claimed->leftEdge && std::abs(claimed->containerWidth - frame.size.width) >= 0.01) {
        // Centered, right-aligned, right-to-left or justified text: the lines are the measured ones, their glyphs
        // are placed again for the frame's width.
        NSTextContainer *container = claimed->storage.layoutManagers.firstObject.textContainers.firstObject;
        container.size = frame.size;
        claimed->size = frame.size;
        claimed->containerWidth = frame.size.width;
        claimed->fromMeasure = false;
      }
    }
  }
#endif
  if (textStorage == nil) {
    textStorage = [self
        _textStorageAndLayoutManagerWithAttributesString:[self _nsAttributedStringFromAttributedString:attributedString]
                                     paragraphAttributes:paragraphAttributes
                                                    size:frame.size];
  }
  NSLayoutManager *layoutManager = textStorage.layoutManagers.firstObject;
  NSTextContainer *textContainer = layoutManager.textContainers.firstObject;

#if TARGET_OS_MACCATALYST
  CGContextRef context = UIGraphicsGetCurrentContext();
  CGContextSaveGState(context);
  CGContextSetShouldSmoothFonts(context, NO);
#endif

  NSRange glyphRange = [layoutManager glyphRangeForTextContainer:textContainer];

  [self processTruncatedAttributedText:textStorage textContainer:textContainer layoutManager:layoutManager];

  [layoutManager drawBackgroundForGlyphRange:glyphRange atPoint:frame.origin];
  [layoutManager drawGlyphsForGlyphRange:glyphRange atPoint:frame.origin];

#if TARGET_OS_MACCATALYST
  CGContextRestoreGState(context);
#endif

  // Custom decoration pass: enumerate `RCTCustomDecorationAttributeName`
  // ranges and paint each one ourselves. Covers wavy (no UIKit equivalent),
  // dotted, and dashed (UIKit's pattern bits don't match browser geometry).
  {
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    if (ctx != nullptr) {
      NSRange charRange = [layoutManager characterRangeForGlyphRange:glyphRange actualGlyphRange:nullptr];
      [textStorage
          enumerateAttribute:RCTCustomDecorationAttributeName
                     inRange:charRange
                     options:0
                  usingBlock:^(NSDictionary *_Nullable attrs, NSRange attrRange, __unused BOOL *stop) {
                    if (attrs == nil) {
                      return;
                    }
                    NSArray<NSString *> *lines = attrs[@"lines"];
                    UIColor *strokeColor = attrs[@"color"];
                    NSString *style = attrs[@"style"];
                    UIFont *font = [textStorage attribute:NSFontAttributeName
                                                  atIndex:attrRange.location
                                           effectiveRange:nullptr];
                    if (font == nil || strokeColor == nil || style == nil) {
                      return;
                    }

                    CGFloat fontSize = font.pointSize;
                    // Thickness scales with the type size so the decoration
                    // remains visible at small sizes and proportionate at
                    // large ones. ~`fontSize / 12` plus a 1.5pt floor.
                    CGFloat thickness = MAX(fontSize / 12.0f, 1.5f);
                    CGFloat wavyWavelength = 1.0f + 2.0f * round(2.0f * thickness + 0.5f);
                    CGFloat wavyCpDistance = 0.5f + round(3.0f * thickness + 0.5f);

                    NSRange targetGlyphRange = [layoutManager glyphRangeForCharacterRange:attrRange
                                                                     actualCharacterRange:nullptr];

                    CGContextSaveGState(ctx);
                    CGContextSetStrokeColorWithColor(ctx, strokeColor.CGColor);
                    CGContextSetLineWidth(ctx, thickness);
                    CGContextSetShouldAntialias(ctx, YES);

                    if ([style isEqualToString:@"dotted"]) {
                      const std::array<CGFloat, 2> dotIntervals = {0.0f, thickness * 2.0f};
                      CGContextSetLineDash(ctx, 0, dotIntervals.data(), dotIntervals.size());
                      CGContextSetLineCap(ctx, kCGLineCapRound);
                    } else if ([style isEqualToString:@"dashed"]) {
                      const std::array<CGFloat, 2> dashIntervals = {thickness * 2.0f, thickness};
                      CGContextSetLineDash(ctx, 0, dashIntervals.data(), dashIntervals.size());
                      CGContextSetLineCap(ctx, kCGLineCapButt);
                    } else {
                      CGContextSetLineCap(ctx, kCGLineCapRound);
                    }

                    [layoutManager
                        enumerateLineFragmentsForGlyphRange:targetGlyphRange
                                                 usingBlock:^(
                                                     CGRect lineRect,
                                                     __unused CGRect usedRect,
                                                     NSTextContainer *_Nonnull container,
                                                     NSRange lineGlyphRange,
                                                     __unused BOOL *_Nonnull innerStop) {
                                                   NSRange intersection =
                                                       NSIntersectionRange(targetGlyphRange, lineGlyphRange);
                                                   if (intersection.length == 0) {
                                                     return;
                                                   }
                                                   CGRect firstGlyphRect = [layoutManager
                                                       boundingRectForGlyphRange:NSMakeRange(intersection.location, 1)
                                                                 inTextContainer:container];
                                                   CGRect lastGlyphRect = [layoutManager
                                                       boundingRectForGlyphRange:NSMakeRange(
                                                                                     NSMaxRange(intersection) - 1, 1)
                                                                 inTextContainer:container];
                                                   CGFloat x1 = firstGlyphRect.origin.x + frame.origin.x;
                                                   CGFloat x2 = CGRectGetMaxX(lastGlyphRect) + frame.origin.x;
                                                   CGFloat baseline =
                                                       lineRect.origin.y + font.ascender + frame.origin.y;

                                                   // NOLINTNEXTLINE(cppcoreguidelines-init-variables)
                                                   for (NSString *line in lines) {
                                                     CGFloat y = 0.0f;
                                                     if ([line isEqualToString:@"underline"]) {
                                                       if ([style isEqualToString:@"wavy"]) {
                                                         y = baseline + 1.0f;
                                                       } else {
                                                         y = baseline + thickness + 1.0f;
                                                       }
                                                     } else {
                                                       y = baseline - (font.ascender + font.descender) / 2.0f + 1.0f;
                                                     }
                                                     if ([style isEqualToString:@"wavy"]) {
                                                       CGContextSaveGState(ctx);
                                                       CGContextClipToRect(
                                                           ctx,
                                                           CGRectMake(
                                                               x1,
                                                               y - wavyCpDistance - thickness,
                                                               x2 - x1,
                                                               2 * wavyCpDistance + 2 * thickness));
                                                       CGContextBeginPath(ctx);
                                                       CGContextMoveToPoint(ctx, x1, y);
                                                       CGFloat step = wavyWavelength / 2.0f;
                                                       CGFloat wx = x1;
                                                       while (wx < x2) {
                                                         CGFloat midX = wx + step;
                                                         CGContextAddCurveToPoint(
                                                             ctx,
                                                             midX,
                                                             y + wavyCpDistance,
                                                             midX,
                                                             y - wavyCpDistance,
                                                             wx + wavyWavelength,
                                                             y);
                                                         wx += wavyWavelength;
                                                       }
                                                       CGContextStrokePath(ctx);
                                                       CGContextRestoreGState(ctx);
                                                     } else {
                                                       CGContextBeginPath(ctx);
                                                       CGContextMoveToPoint(ctx, x1, y);
                                                       CGContextAddLineToPoint(ctx, x2, y);
                                                       CGContextStrokePath(ctx);
                                                     }
                                                   }
                                                 }];

                    CGContextRestoreGState(ctx);
                  }];
    }
  }

  if (block != nil) {
    __block UIBezierPath *highlightPath = nil;
    NSRange characterRange = [layoutManager characterRangeForGlyphRange:glyphRange actualGlyphRange:NULL];

    [textStorage
        enumerateAttribute:RCTAttributedStringIsHighlightedAttributeName
                   inRange:characterRange
                   options:0
                usingBlock:^(NSNumber *value, NSRange range, __unused BOOL *stop) {
                  if (!value.boolValue) {
                    return;
                  }

                  [layoutManager
                      enumerateEnclosingRectsForGlyphRange:range
                                  withinSelectedGlyphRange:range
                                           inTextContainer:textContainer
                                                usingBlock:^(CGRect enclosingRect, __unused BOOL *anotherStop) {
                                                  UIBezierPath *path = [UIBezierPath
                                                      bezierPathWithRoundedRect:CGRectInset(enclosingRect, -2, -2)
                                                                   cornerRadius:2];
                                                  if (highlightPath != nullptr) {
                                                    [highlightPath appendPath:path];
                                                  } else {
                                                    highlightPath = path;
                                                  }
                                                }];
                }];

    block(highlightPath);
  }
#if LOOM_RENDERER
  if (reusable) {
    // Back into the cache (or into it for the first time) now that the draw is done with it.
    if (claimed) {
      [self _keepLaidOut:claimed->storage
                     key:laidOutKey
                    text:claimed->text
               paragraph:claimed->paragraph
                    size:claimed->size
          containerWidth:claimed->containerWidth
             fromMeasure:claimed->fromMeasure
                leftEdge:claimed->leftEdge
           overflowInset:claimed->overflowInset];
    } else {
      [self _keepLaidOut:textStorage
                     key:laidOutKey
                    text:attributedString
               paragraph:paragraphAttributes
                    size:frame.size
          containerWidth:frame.size.width
             fromMeasure:false
                leftEdge:false
           overflowInset:-1];
    }
    [self _noteLaidOutDrawn:laidOutKey];
  }
#endif
}

- (void)processTruncatedAttributedText:(NSTextStorage *)textStorage
                         textContainer:(NSTextContainer *)textContainer
                         layoutManager:(NSLayoutManager *)layoutManager
{
  if (textContainer.maximumNumberOfLines > 0) {
    [layoutManager ensureLayoutForTextContainer:textContainer];
    NSRange glyphRange = [layoutManager glyphRangeForTextContainer:textContainer];
    __block int line = 0;
    [layoutManager
        enumerateLineFragmentsForGlyphRange:glyphRange
                                 usingBlock:^(
                                     CGRect rect,
                                     CGRect usedRect,
                                     NSTextContainer *_Nonnull _,
                                     NSRange lineGlyphRange,
                                     BOOL *_Nonnull stop) {
                                   if (line == textContainer.maximumNumberOfLines - 1) {
                                     NSRange truncatedRange = [layoutManager
                                         truncatedGlyphRangeInLineFragmentForGlyphAtIndex:lineGlyphRange.location];
                                     if (truncatedRange.location != NSNotFound) {
                                       NSRange characterRange =
                                           [layoutManager characterRangeForGlyphRange:truncatedRange
                                                                     actualGlyphRange:nil];
                                       if (characterRange.location > 0 && characterRange.length > 0) {
                                         // Remove color attributes for truncated range
                                         for (NSAttributedStringKey key in
                                              @[ NSForegroundColorAttributeName, NSBackgroundColorAttributeName ]) {
                                           [textStorage removeAttribute:key range:characterRange];
                                           id attribute = [textStorage attribute:key
                                                                         atIndex:characterRange.location - 1
                                                                  effectiveRange:nil];
                                           if (attribute != nullptr) {
                                             [textStorage addAttribute:key value:attribute range:characterRange];
                                           }
                                         }
                                       }
                                     }
                                   }
                                   line++;
                                 }];
  }
}

- (LinesMeasurements)getLinesForAttributedString:(facebook::react::AttributedString)attributedString
                             paragraphAttributes:(facebook::react::ParagraphAttributes)paragraphAttributes
                                            size:(CGSize)size
{
  NSTextStorage *textStorage = [self
      _textStorageAndLayoutManagerWithAttributesString:[self _nsAttributedStringFromAttributedString:attributedString]
                                   paragraphAttributes:paragraphAttributes
                                                  size:size];
  NSLayoutManager *layoutManager = textStorage.layoutManagers.firstObject;
  NSTextContainer *textContainer = layoutManager.textContainers.firstObject;

  NSRange glyphRange = [layoutManager glyphRangeForTextContainer:textContainer];

  std::vector<LineMeasurement> paragraphLines{};
  auto blockParagraphLines = &paragraphLines;

  [layoutManager
      enumerateLineFragmentsForGlyphRange:glyphRange
                               usingBlock:^(
                                   CGRect overallRect,
                                   CGRect usedRect,
                                   NSTextContainer *_Nonnull usedTextContainer,
                                   NSRange lineGlyphRange,
                                   BOOL *_Nonnull stop) {
                                 NSRange range = [layoutManager characterRangeForGlyphRange:lineGlyphRange
                                                                           actualGlyphRange:nil];
                                 NSString *renderedString = [textStorage.string substringWithRange:range];
                                 UIFont *font =
                                     [[textStorage attributedSubstringFromRange:range] attribute:NSFontAttributeName
                                                                                         atIndex:0
                                                                                  effectiveRange:nil];
                                 auto rect = facebook::react::Rect{
                                     .origin = facebook::react::Point{.x = usedRect.origin.x, .y = usedRect.origin.y},
                                     .size = facebook::react::Size{
                                         .width = usedRect.size.width, .height = usedRect.size.height}};

                                 CGFloat baseline = [layoutManager locationForGlyphAtIndex:range.location].y;
                                 NSData *renderedData = [renderedString dataUsingEncoding:NSUTF8StringEncoding];
                                 auto line = LineMeasurement{
                                     std::string(
                                         renderedData != nil ? static_cast<const char *>(renderedData.bytes) : "",
                                         renderedData != nil ? renderedData.length : 0),
                                     rect,
                                     overallRect.size.height - baseline,
                                     font.capHeight,
                                     baseline,
                                     font.xHeight};
                                 blockParagraphLines->push_back(line);
                               }];
  return paragraphLines;
}

- (NSTextStorage *)_textStorageAndLayoutManagerWithAttributesString:(NSAttributedString *)attributedString
                                                paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                                                               size:(CGSize)size
{
  NSTextContainer *textContainer = [[NSTextContainer alloc] initWithSize:size];

  textContainer.lineFragmentPadding = 0.0; // Note, the default value is 5.
  textContainer.lineBreakMode = paragraphAttributes.maximumNumberOfLines > 0
      ? RCTNSLineBreakModeFromEllipsizeMode(paragraphAttributes.ellipsizeMode)
      : NSLineBreakByClipping;
  textContainer.maximumNumberOfLines = paragraphAttributes.maximumNumberOfLines;

  NSLayoutManager *layoutManager = [RCTTextLayoutManagerWithBorderRadius new];
  layoutManager.usesFontLeading = NO;
  [layoutManager addTextContainer:textContainer];

  NSTextStorage *textStorage = [[NSTextStorage alloc] initWithAttributedString:attributedString];

  RCTApplyBaselineOffset(textStorage);

  [textStorage addLayoutManager:layoutManager];

  if (paragraphAttributes.adjustsFontSizeToFit) {
    CGFloat minimumFontSize = !isnan(paragraphAttributes.minimumFontSize) ? paragraphAttributes.minimumFontSize : 4.0;
    CGFloat maximumFontSize = !isnan(paragraphAttributes.maximumFontSize) ? paragraphAttributes.maximumFontSize : 96.0;
    [textStorage scaleFontSizeToFitSize:size minimumFontSize:minimumFontSize maximumFontSize:maximumFontSize];
  }

  return textStorage;
}

- (std::shared_ptr<const EventEmitter>)getEventEmitterWithAttributeString:(AttributedString)attributedString
                                                      paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                                                                    frame:(CGRect)frame
                                                                  atPoint:(CGPoint)point
{
  NSTextStorage *textStorage = [self
      _textStorageAndLayoutManagerWithAttributesString:[self _nsAttributedStringFromAttributedString:attributedString]
                                   paragraphAttributes:paragraphAttributes
                                                  size:frame.size];
  NSLayoutManager *layoutManager = textStorage.layoutManagers.firstObject;
  NSTextContainer *textContainer = layoutManager.textContainers.firstObject;

  CGFloat fraction;
  NSUInteger characterIndex = [layoutManager characterIndexForPoint:point
                                                    inTextContainer:textContainer
                           fractionOfDistanceBetweenInsertionPoints:&fraction];

  // If the point is not before (fraction == 0.0) the first character and not
  // after (fraction == 1.0) the last character, then the attribute is valid.
  if (textStorage.length > 0 && (fraction > 0 || characterIndex > 0) &&
      (fraction < 1 || characterIndex < textStorage.length - 1)) {
    NSData *eventEmitterWrapper = (NSData *)[textStorage attribute:RCTAttributedStringEventEmitterKey
                                                           atIndex:characterIndex
                                                    effectiveRange:NULL];
    return RCTUnwrapEventEmitter(eventEmitterWrapper);
  }

  return nil;
}

- (Tag)getTagWithAttributeString:(const AttributedString &)attributedString
             paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                           frame:(CGRect)frame
                         atPoint:(CGPoint)point
{
  NSTextStorage *textStorage = [self
      _textStorageAndLayoutManagerWithAttributesString:[self _nsAttributedStringFromAttributedString:attributedString]
                                   paragraphAttributes:paragraphAttributes
                                                  size:frame.size];
  NSLayoutManager *layoutManager = textStorage.layoutManagers.firstObject;
  NSTextContainer *textContainer = layoutManager.textContainers.firstObject;

  CGFloat fraction;
  NSUInteger characterIndex = [layoutManager characterIndexForPoint:point
                                                    inTextContainer:textContainer
                           fractionOfDistanceBetweenInsertionPoints:&fraction];
  if (textStorage.length > 0 && (fraction > 0 || characterIndex > 0) &&
      (fraction < 1 || characterIndex < textStorage.length - 1)) {
    return RCTFragmentTagAtCharacterIndex(attributedString, characterIndex);
  }
  return 0;
}

- (void)getRectWithAttributedString:(AttributedString)attributedString
                paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                 enumerateAttribute:(NSString *)enumerateAttribute
                              frame:(CGRect)frame
                         usingBlock:(RCTTextLayoutFragmentEnumerationBlock)block
{
  NSTextStorage *textStorage = [self
      _textStorageAndLayoutManagerWithAttributesString:[self _nsAttributedStringFromAttributedString:attributedString]
                                   paragraphAttributes:paragraphAttributes
                                                  size:frame.size];

  NSLayoutManager *layoutManager = textStorage.layoutManagers.firstObject;
  NSTextContainer *textContainer = layoutManager.textContainers.firstObject;
  [layoutManager ensureLayoutForTextContainer:textContainer];

  NSRange glyphRange = [layoutManager glyphRangeForTextContainer:textContainer];
  NSRange characterRange = [layoutManager characterRangeForGlyphRange:glyphRange actualGlyphRange:NULL];

  [textStorage enumerateAttribute:enumerateAttribute
                          inRange:characterRange
                          options:0
                       usingBlock:^(NSString *value, NSRange range, BOOL *pause) {
                         if (value == nullptr) {
                           return;
                         }

                         [layoutManager
                             enumerateEnclosingRectsForGlyphRange:range
                                         withinSelectedGlyphRange:range
                                                  inTextContainer:textContainer
                                                       usingBlock:^(CGRect enclosingRect, BOOL *_Nonnull stop) {
                                                         block(
                                                             enclosingRect,
                                                             [textStorage attributedSubstringFromRange:range].string,
                                                             value);
                                                         *stop = YES;
                                                       }];
                       }];
}

#pragma mark - Private

- (NSAttributedString *)_nsAttributedStringFromAttributedString:(AttributedString)attributedString
{
  const size_t key = std::hash<AttributedString>{}(attributedString);
  std::shared_ptr<void> value;
  {
    std::lock_guard<std::mutex> lock(_nsCacheMutex);
    auto it = _nsCache.find(key);
    if (it != _nsCache.end()) {
      if (it->second.key == attributedString) {
        value = it->second.value;
      } else {
        // Hash collision: replace the slot.
        _nsCache.erase(it);
      }
    }
  }
  if (!value) {
    // Built outside the lock: fonts and attributes are the slow part, and the worker and the main thread both come here.
    value = wrapManagedObject(RCTNSAttributedStringFromAttributedString(attributedString));
    std::lock_guard<std::mutex> lock(_nsCacheMutex);
    if (_nsCache.emplace(key, NSAttributedStringSlot{attributedString, value}).second) {
      _nsCacheOrder.push_back(key);
      while (_nsCacheOrder.size() > 256) {
        _nsCache.erase(_nsCacheOrder.front());
        _nsCacheOrder.pop_front();
      }
    }
  }
  return unwrapManagedObject(value);
}

- (TextMeasurement)_measureTextStorage:(NSTextStorage *)textStorage
                   paragraphAttributes:(ParagraphAttributes)paragraphAttributes
                         layoutContext:(TextLayoutContext)layoutContext
{
  NSLayoutManager *layoutManager = textStorage.layoutManagers.firstObject;
  NSTextContainer *textContainer = layoutManager.textContainers.firstObject;
  [layoutManager ensureLayoutForTextContainer:textContainer];

  NSRange glyphRange = [layoutManager glyphRangeForTextContainer:textContainer];
  __block BOOL textDidWrap = NO;
  __block NSUInteger linesEnumerated = 0;
  __block CGFloat enumeratedLinesHeight = 0;
  [layoutManager
      enumerateLineFragmentsForGlyphRange:glyphRange
                               usingBlock:^(
                                   CGRect overallRect,
                                   CGRect usedRect,
                                   NSTextContainer *_Nonnull usedTextContainer,
                                   NSRange lineGlyphRange,
                                   BOOL *_Nonnull stop) {
                                 NSRange range = [layoutManager characterRangeForGlyphRange:lineGlyphRange
                                                                           actualGlyphRange:nil];
                                 NSUInteger lastCharacterIndex = range.location + range.length - 1;
                                 BOOL endsWithNewLine =
                                     [textStorage.string characterAtIndex:lastCharacterIndex] == '\n';
                                 if (!endsWithNewLine && textStorage.string.length > lastCharacterIndex + 1) {
                                   textDidWrap = YES;
                                 }
                                 if (linesEnumerated++ < paragraphAttributes.maximumNumberOfLines) {
                                   enumeratedLinesHeight = usedRect.origin.y + usedRect.size.height;
                                 }
                                 if (textDidWrap &&
                                     (paragraphAttributes.maximumNumberOfLines == 0 ||
                                      linesEnumerated >= paragraphAttributes.maximumNumberOfLines)) {
                                   *stop = YES;
                                 }
                               }];

  CGRect usedBounds = [layoutManager usedRectForTextContainer:textContainer];
  CGSize size = usedBounds.size;

  if (textDidWrap) {
    size.width = textContainer.size.width;
  } else if (!textDidWrap) {
    // Make the line long enough to fit the advance reserved around bordered / inline-code spans, so
    // neither the border nor trailing content (e.g. the "(edited)" suffix) is clipped. usedRect
    // already includes mid-line kerns (RCTAttributedTextUtils), but NOT the firstLineHeadIndent
    // offset (it lives in usedRect.origin, not .size) nor the paragraph-end right border (usedRect is
    // glyph-tight). Reserve exactly those two:
    //   - paragraph-start span: 2x borderWidth (the firstLineHeadIndent that shifts the line right),
    //   - paragraph-end span:   3x borderWidth (right border reaches 2x past the glyph + a margin).
    // Surplus is empty space at the line end (invisible).
    NSString *string = textStorage.string;
    NSUInteger length = string.length;
    __block CGFloat reservation = 0;
    [textStorage enumerateAttribute:RCTTextBorderRadiusAttributeName
                            inRange:NSMakeRange(0, length)
                            options:0
                         usingBlock:^(id value, NSRange range, __unused BOOL *stop) {
      if (![value isKindOfClass:[NSArray class]] || range.length == 0) {
        return;
      }
      NSArray *attrs = (NSArray *)value;
      if (attrs.count < 15) {
        return;
      }
      const CGFloat rightW = [attrs[10] floatValue];
      const CGFloat leftW = [attrs[12] floatValue];
      const CGFloat leftPad = [attrs[13] floatValue];
      const CGFloat rightPad = [attrs[14] floatValue];
      const BOOL atParagraphStart =
          range.location == 0 || [string characterAtIndex:range.location - 1] == '\n';
      const BOOL atParagraphEnd =
          NSMaxRange(range) >= length || [string characterAtIndex:NSMaxRange(range)] == '\n';
      if ((leftW > 0 || leftPad > 0) && atParagraphStart) {
        // firstLineHeadIndent (excluded from usedRect width) = inner padding + border outer.
        reservation += leftPad + leftW;
      }
      if ((rightW > 0 || rightPad > 0) && atParagraphEnd) {
        // Right border outer reaches (padding + border) past the last glyph; +border margin so the
        // glyph-tight usedRect doesn't clip it.
        reservation += rightPad + rightW * 2.0;
      }
    }];
    size.width += reservation;
  }

  if (paragraphAttributes.maximumNumberOfLines != 0) {
    // If maximumNumberOfLines is set, we cannot rely on setting it on the NSTextContainer
    // due to an edge case where it returns wrong height:
    // When maximumNumberOfLines is set to N and the N+1 line is empty, the measured height
    // is N+1 lines (incorrect). Adding any characted to the N+1 line, making it non-empty
    // casuses the measured height to be N lines (correct).
    if (linesEnumerated < paragraphAttributes.maximumNumberOfLines) {
      enumeratedLinesHeight += layoutManager.extraLineFragmentUsedRect.size.height;
    }
    size.height = enumeratedLinesHeight;
  }

  facebook::react::Size roundedSize = facebook::react::internal_roundTextMeasurementToPixelGrid(
      {.width = static_cast<facebook::react::Float>(size.width),
       .height = static_cast<facebook::react::Float>(size.height)},
      layoutContext.pointScaleFactor);
  size = CGSize{roundedSize.width, roundedSize.height};

  NSRange visibleGlyphRange = [layoutManager glyphRangeForTextContainer:textContainer];

  __block auto attachments = TextMeasurement::Attachments{};

  [textStorage
      enumerateAttribute:NSAttachmentAttributeName
                 inRange:NSMakeRange(0, textStorage.length)
                 options:0
              usingBlock:^(NSTextAttachment *attachment, NSRange range, BOOL *stop) {
                if (attachment == nullptr) {
                  return;
                }

                NSRange attachmentGlyphRange = [layoutManager glyphRangeForCharacterRange:range
                                                                     actualCharacterRange:NULL];
                NSRange truncatedRange =
                    [layoutManager truncatedGlyphRangeInLineFragmentForGlyphAtIndex:attachmentGlyphRange.location];

                // Attachment on a line that did not fit (e.g. on the 4th line when the container is limited to 3 lines)
                BOOL isOutsideVisibleRange = !NSLocationInRange(attachmentGlyphRange.location, visibleGlyphRange);
                // Attachment in the ellipsis range of the last visible line (line truncated with "..." and the
                // attachment falls in that portion)
                BOOL isInTruncatedRange =
                    truncatedRange.location != NSNotFound && attachmentGlyphRange.location >= truncatedRange.location;

                if (isOutsideVisibleRange || isInTruncatedRange) {
                  attachments.push_back(TextMeasurement::Attachment{.isClipped = true});
                } else {
                  CGSize attachmentSize = attachment.bounds.size;
                  CGRect glyphRect = [layoutManager boundingRectForGlyphRange:range inTextContainer:textContainer];

                  CGRect frame;
                  UIFont *font = [[textStorage attributedSubstringFromRange:range] attribute:NSFontAttributeName
                                                                                     atIndex:0
                                                                              effectiveRange:nil];
                  frame = {
                      .origin =
                          {glyphRect.origin.x,
                           glyphRect.origin.y + glyphRect.size.height - attachmentSize.height + font.descender},
                      .size = attachmentSize};

                  auto rect = facebook::react::Rect{
                      .origin = facebook::react::Point{.x = frame.origin.x, .y = frame.origin.y},
                      .size = facebook::react::Size{.width = frame.size.width, .height = frame.size.height}};

                  attachments.push_back(TextMeasurement::Attachment{.frame = rect, .isClipped = false});
                }
              }];

  return TextMeasurement{.size = {.width = size.width, .height = size.height}, .attachments = attachments};
}

@end
