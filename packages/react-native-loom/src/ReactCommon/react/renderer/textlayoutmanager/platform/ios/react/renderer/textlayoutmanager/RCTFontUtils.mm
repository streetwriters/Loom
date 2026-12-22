/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTFontUtils.h"

#import <CoreText/CoreText.h>
#import <React/RCTFont+Private.h>
#import <React/RCTFont.h>
#import <React/RCTLog.h>

#import <algorithm>
#import <cmath>
#import <limits>
#import <functional>
#import <map>
#import <memory>
#import <mutex>
#import <string>
#import <unordered_map>
#import <vector>

static RCTFontProperties RCTDefaultFontProperties()
{
  static RCTFontProperties defaultFontProperties;
  static dispatch_once_t onceToken;

  dispatch_once(&onceToken, ^{
    defaultFontProperties.family = [UIFont systemFontOfSize:defaultFontProperties.size].familyName;
    defaultFontProperties.size = 14;
    defaultFontProperties.weight = UIFontWeightRegular;
    defaultFontProperties.style = RCTFontStyleNormal;
    defaultFontProperties.variant = RCTFontVariantDefault;
    defaultFontProperties.sizeMultiplier = 1.0;
  });

  return defaultFontProperties;
}

static RCTFontProperties RCTResolveFontProperties(
    RCTFontProperties fontProperties,
    RCTFontProperties baseFontProperties)
{
  fontProperties.family = (fontProperties.family.length != 0u) ? fontProperties.family : baseFontProperties.family;
  fontProperties.size = !isnan(fontProperties.size) ? fontProperties.size : baseFontProperties.size;
  fontProperties.variant =
      fontProperties.variant != RCTFontVariantUndefined ? fontProperties.variant : baseFontProperties.variant;
  return fontProperties;
}

static RCTFontStyle RCTGetFontStyle(UIFont *font)
{
  NSDictionary *traits = [font.fontDescriptor objectForKey:UIFontDescriptorTraitsAttribute];
  UIFontDescriptorSymbolicTraits symbolicTraits = [traits[UIFontSymbolicTrait] unsignedIntValue];
  if ((symbolicTraits & UIFontDescriptorTraitItalic) != 0u) {
    return RCTFontStyleItalic;
  }

  return RCTFontStyleNormal;
}

static NSArray *RCTFontFeatures(RCTFontVariant fontVariant)
{
  NSMutableArray *fontFeatures = [NSMutableArray array];
  static std::map<RCTFontVariant, NSDictionary *> mapping;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    mapping = {
        {RCTFontVariantSmallCaps, @{
           UIFontFeatureTypeIdentifierKey : @(kLowerCaseType),
           UIFontFeatureSelectorIdentifierKey : @(kLowerCaseSmallCapsSelector),
         }},
        {RCTFontVariantOldstyleNums, @{
           UIFontFeatureTypeIdentifierKey : @(kNumberCaseType),
           UIFontFeatureSelectorIdentifierKey : @(kLowerCaseNumbersSelector),
         }},
        {RCTFontVariantLiningNums, @{
           UIFontFeatureTypeIdentifierKey : @(kNumberCaseType),
           UIFontFeatureSelectorIdentifierKey : @(kUpperCaseNumbersSelector),
         }},
        {RCTFontVariantTabularNums, @{
           UIFontFeatureTypeIdentifierKey : @(kNumberSpacingType),
           UIFontFeatureSelectorIdentifierKey : @(kMonospacedNumbersSelector),
         }},
        {RCTFontVariantProportionalNums, @{
           UIFontFeatureTypeIdentifierKey : @(kNumberSpacingType),
           UIFontFeatureSelectorIdentifierKey : @(kProportionalNumbersSelector),
         }},
        {RCTFontVariantStylisticOne, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltOneOnSelector),
         }},
        {RCTFontVariantStylisticTwo, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltTwoOnSelector),
         }},
        {RCTFontVariantStylisticThree, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltThreeOnSelector),
         }},
        {RCTFontVariantStylisticFour, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltFourOnSelector),
         }},
        {RCTFontVariantStylisticFive, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltFiveOnSelector),
         }},
        {RCTFontVariantStylisticSix, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltSixOnSelector),
         }},
        {RCTFontVariantStylisticSeven, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltSevenOnSelector),
         }},
        {RCTFontVariantStylisticEight, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltEightOnSelector),
         }},
        {RCTFontVariantStylisticNine, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltNineOnSelector),
         }},
        {RCTFontVariantStylisticTen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltTenOnSelector),
         }},
        {RCTFontVariantStylisticEleven, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltElevenOnSelector),
         }},
        {RCTFontVariantStylisticTwelve, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltTwelveOnSelector),
         }},
        {RCTFontVariantStylisticThirteen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltThirteenOnSelector),
         }},
        {RCTFontVariantStylisticFourteen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltFourteenOnSelector),
         }},
        {RCTFontVariantStylisticFifteen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltFifteenOnSelector),
         }},
        {RCTFontVariantStylisticSixteen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltSixteenOnSelector),
         }},
        {RCTFontVariantStylisticSeventeen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltSeventeenOnSelector),
         }},
        {RCTFontVariantStylisticEighteen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltEighteenOnSelector),
         }},
        {RCTFontVariantStylisticNineteen, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltNineteenOnSelector),
         }},
        {RCTFontVariantStylisticTwenty, @{
           UIFontFeatureTypeIdentifierKey : @(kStylisticAlternativesType),
           UIFontFeatureSelectorIdentifierKey : @(kStylisticAltTwentyOnSelector),
         }},
    };
  });

  if ((fontVariant & RCTFontVariantSmallCaps) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantSmallCaps]];
  }
  if ((fontVariant & RCTFontVariantOldstyleNums) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantOldstyleNums]];
  }
  if ((fontVariant & RCTFontVariantLiningNums) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantLiningNums]];
  }
  if ((fontVariant & RCTFontVariantTabularNums) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantTabularNums]];
  }
  if ((fontVariant & RCTFontVariantProportionalNums) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantProportionalNums]];
  }
  if ((fontVariant & RCTFontVariantStylisticOne) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticOne]];
  }
  if ((fontVariant & RCTFontVariantStylisticTwo) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticTwo]];
  }
  if ((fontVariant & RCTFontVariantStylisticThree) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticThree]];
  }
  if ((fontVariant & RCTFontVariantStylisticFour) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticFour]];
  }
  if ((fontVariant & RCTFontVariantStylisticFive) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticFive]];
  }
  if ((fontVariant & RCTFontVariantStylisticSix) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticSix]];
  }
  if ((fontVariant & RCTFontVariantStylisticSeven) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticSeven]];
  }
  if ((fontVariant & RCTFontVariantStylisticEight) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticEight]];
  }
  if ((fontVariant & RCTFontVariantStylisticNine) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticNine]];
  }
  if ((fontVariant & RCTFontVariantStylisticTen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticTen]];
  }
  if ((fontVariant & RCTFontVariantStylisticEleven) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticEleven]];
  }
  if ((fontVariant & RCTFontVariantStylisticTwelve) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticTwelve]];
  }
  if ((fontVariant & RCTFontVariantStylisticThirteen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticThirteen]];
  }
  if ((fontVariant & RCTFontVariantStylisticFourteen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticFourteen]];
  }
  if ((fontVariant & RCTFontVariantStylisticFifteen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticFifteen]];
  }
  if ((fontVariant & RCTFontVariantStylisticSixteen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticSixteen]];
  }
  if ((fontVariant & RCTFontVariantStylisticSeventeen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticSeventeen]];
  }
  if ((fontVariant & RCTFontVariantStylisticEighteen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticEighteen]];
  }
  if ((fontVariant & RCTFontVariantStylisticNineteen) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticNineteen]];
  }
  if ((fontVariant & RCTFontVariantStylisticTwenty) != 0) {
    [fontFeatures addObject:mapping[RCTFontVariantStylisticTwenty]];
  }

  return fontFeatures;
}

NSDictionary<NSNumber *, NSNumber *> *RCTParseFontVariationSettings(NSString *variationSettings)
{
  NSString *trimmedSettings =
      [variationSettings stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (trimmedSettings.length == 0 || [trimmedSettings isEqualToString:@"normal"]) {
    return @{};
  }

  static NSRegularExpression *variationExpression;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    variationExpression =
        [NSRegularExpression regularExpressionWithPattern:
                                 @R"(\s*(['"])([ -~]{4})\1\s+([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)\s*(,|$))"
                                                  options:0
                                                    error:nil];
  });

  NSMutableDictionary<NSNumber *, NSNumber *> *variations = [NSMutableDictionary dictionary];
  NSUInteger location = 0;
  while (location < variationSettings.length) {
    NSTextCheckingResult *match =
        [variationExpression firstMatchInString:variationSettings
                                        options:NSMatchingAnchored
                                          range:NSMakeRange(location, variationSettings.length - location)];
    if (match == nil || match.range.location != location) {
      RCTLogWarn(@"Invalid fontVariationSettings value: %@", variationSettings);
      return @{};
    }

    NSString *axis = [variationSettings substringWithRange:[match rangeAtIndex:2]];
    uint32_t axisIdentifier = (uint32_t)[axis characterAtIndex:0] << 24 | (uint32_t)[axis characterAtIndex:1] << 16 |
        (uint32_t)[axis characterAtIndex:2] << 8 | (uint32_t)[axis characterAtIndex:3];
    NSString *valueString = [variationSettings substringWithRange:[match rangeAtIndex:3]];
    double value = valueString.doubleValue;
    if (!std::isfinite(value)) {
      RCTLogWarn(@"Invalid fontVariationSettings value: %@", variationSettings);
      return @{};
    }
    variations[@(axisIdentifier)] = @(value);

    NSString *separator = [variationSettings substringWithRange:[match rangeAtIndex:4]];
    location = NSMaxRange(match.range);
    if ([separator isEqualToString:@","] && location == variationSettings.length) {
      RCTLogWarn(@"Invalid fontVariationSettings value: %@", variationSettings);
      return @{};
    }
  }

  return variations;
}

static RCTDefaultFontResolver defaultFontResolver;

void RCTSetDefaultFontResolver(RCTDefaultFontResolver handler)
{
  defaultFontResolver = handler;
}

namespace {

// Resolved fonts by family, size (0.1 pt), weight (0.01) and style.
struct RCTFontCacheKey {
  std::string family;
  long size;
  long weight;
  long style;
  bool operator==(const RCTFontCacheKey &other) const
  {
    return size == other.size && weight == other.weight && style == other.style && family == other.family;
  }
};

struct RCTFontCacheKeyHash {
  size_t operator()(const RCTFontCacheKey &key) const
  {
    size_t seed = std::hash<std::string>{}(key.family);
    for (const long value : {key.size, key.weight, key.style}) {
      seed ^= std::hash<long>{}(value) + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
    }
    return seed;
  }
};

RCTFontCacheKey RCTMakeFontCacheKey(const RCTFontProperties &fontProperties, CGFloat effectiveFontSize)
{
  const CGFloat weight = fontProperties.weight;
  return {
      fontProperties.family.UTF8String ?: "",
      std::lround(effectiveFontSize * 10),
      std::isnan(weight) ? std::numeric_limits<long>::min() : std::lround(weight * 100),
      (long)fontProperties.style};
}

class RCTFontCache {
 public:
  UIFont *get(const RCTFontCacheKey &key)
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fonts_.find(key);
    return it == fonts_.end() ? nil : it->second;
  }
  void set(RCTFontCacheKey key, UIFont *font)
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (fonts_.size() >= 512) {
      fonts_.clear();
    }
    fonts_[std::move(key)] = font;
  }
  void clear()
  {
    std::lock_guard<std::mutex> lock(mutex_);
    fonts_.clear();
  }

 private:
  std::mutex mutex_;
  std::unordered_map<RCTFontCacheKey, UIFont *, RCTFontCacheKeyHash> fonts_;
};

} // namespace

static UIFont *RCTDefaultFontWithFontProperties(RCTFontProperties fontProperties)
{
  static auto *fontCache = new RCTFontCache();

  // An unset weight or style is the default's: UIKit takes a NaN weight for the lightest one.
  const RCTFontProperties defaults = RCTDefaultFontProperties();
  fontProperties.weight = !isnan(fontProperties.weight) ? fontProperties.weight : defaults.weight;
  fontProperties.style = fontProperties.style != RCTFontStyleUndefined ? fontProperties.style : defaults.style;

  CGFloat effectiveFontSize = fontProperties.sizeMultiplier * fontProperties.size;
  RCTFontCacheKey cacheKey = RCTMakeFontCacheKey(fontProperties, effectiveFontSize);
  UIFont *font = fontCache->get(cacheKey);

  if (font == nil) {
    if (defaultFontResolver != nil) {
      RCTFontProperties baseFontProperties = fontProperties;
      baseFontProperties.variations = nil;
      font = defaultFontResolver(baseFontProperties);
    }

    if (font == nil) {
      font = RCTGetLegacyDefaultFont(effectiveFontSize, fontProperties.weight);
    }

    if (font == nil) {
      font = [UIFont systemFontOfSize:effectiveFontSize weight:fontProperties.weight];
    }

    BOOL isItalicFont = fontProperties.style == RCTFontStyleItalic;
    BOOL isCondensedFont = [fontProperties.family isEqualToString:@"SystemCondensed"];

    if (isItalicFont || isCondensedFont) {
      UIFontDescriptor *fontDescriptor = [font fontDescriptor];
      UIFontDescriptorSymbolicTraits symbolicTraits = fontDescriptor.symbolicTraits;

      if (isItalicFont) {
        symbolicTraits |= UIFontDescriptorTraitItalic;
      }

      if (isCondensedFont) {
        symbolicTraits |= UIFontDescriptorTraitCondensed;
      }

      fontDescriptor = [fontDescriptor fontDescriptorWithSymbolicTraits:symbolicTraits];
      font = [UIFont fontWithDescriptor:fontDescriptor size:effectiveFontSize];
    }

    fontCache->set(std::move(cacheKey), font);
  }

  return font;
}

static UIFontDescriptorSystemDesign RCTGetFontDescriptorSystemDesign(NSString *family)
{
  static NSDictionary<NSString *, NSString *> *systemDesigns = @{
    @"system-ui" : UIFontDescriptorSystemDesignDefault,
    @"ui-sans-serif" : UIFontDescriptorSystemDesignDefault,
    @"ui-serif" : UIFontDescriptorSystemDesignSerif,
    @"ui-rounded" : UIFontDescriptorSystemDesignRounded,
    @"ui-monospace" : UIFontDescriptorSystemDesignMonospaced
  };

  return systemDesigns[family];
}

namespace {

struct RCTFontFace {
  NSString *name;
  CGFloat weight;
  RCTFontStyle style;
};

using RCTFontFaces = std::shared_ptr<const std::vector<RCTFontFace>>;

std::mutex fontFacesMutex;
std::unordered_map<std::string, RCTFontFaces> fontFaces;
RCTFontCache *familyFontCache;

// Fonts registered while the app runs can add faces to a family or make a family resolvable.
void RCTFontFacesInvalidate(CFNotificationCenterRef, void *, CFNotificationName, const void *, CFDictionaryRef)
{
  {
    std::lock_guard<std::mutex> lock(fontFacesMutex);
    fontFaces.clear();
  }
  familyFontCache->clear();
}

RCTFontCache *RCTFamilyFontCache()
{
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    familyFontCache = new RCTFontCache();
    CFNotificationCenterAddObserver(
        CFNotificationCenterGetLocalCenter(),
        nullptr,
        RCTFontFacesInvalidate,
        kCTFontManagerRegisteredFontsChangedNotification,
        nullptr,
        CFNotificationSuspensionBehaviorDeliverImmediately);
  });
  return familyFontCache;
}

// The family's faces with their weight and style, which do not depend on the size.
RCTFontFaces RCTFontFacesForFamily(NSString *family)
{
  RCTFamilyFontCache();
  const std::string key = family.UTF8String ?: "";
  {
    std::lock_guard<std::mutex> lock(fontFacesMutex);
    auto it = fontFaces.find(key);
    if (it != fontFaces.end()) {
      return it->second;
    }
  }
  auto faces = std::make_shared<std::vector<RCTFontFace>>();
  for (NSString *name in [UIFont fontNamesForFamilyName:family]) {
    UIFont *face = [UIFont fontWithName:name size:12];
    if (face != nil) {
      faces->push_back({name, RCTGetFontWeight(face), RCTGetFontStyle(face)});
    }
  }
  std::lock_guard<std::mutex> lock(fontFacesMutex);
  return fontFaces.emplace(key, std::move(faces)).first->second;
}

UIFont *RCTFamilyFontWithFontProperties(const RCTFontProperties &fontProperties, CGFloat effectiveFontSize)
{
  UIFont *font = nil;
  RCTFontFaces faces = RCTFontFacesForFamily(fontProperties.family);
  UIFontWeight fontWeight = fontProperties.weight;
  RCTFontStyle fontStyle = fontProperties.style;

  if (faces->empty()) {
    // Gracefully handle being given a font name rather than font family, for
    // example: "Helvetica Light Oblique" rather than just "Helvetica".
    font = [UIFont fontWithName:fontProperties.family size:effectiveFontSize];
    if (font != nullptr) {
      fontWeight = (fontWeight != 0.0) ? fontWeight : RCTGetFontWeight(font);
      faces = RCTFontFacesForFamily(font.familyName);
      fontWeight = isnan(fontWeight) ? RCTGetFontWeight(font) : fontWeight;
      fontStyle = fontStyle == RCTFontStyleUndefined ? RCTGetFontStyle(font) : fontStyle;
    } else {
      // Failback to system font. It is kept as made: its family's faces would drop what is not a face
      // (`SystemCondensed`).
      font = RCTDefaultFontWithFontProperties(fontProperties);
    }
  } else {
    // A family: what the props leave unset is the default's, as in React Native.
    const RCTFontProperties defaults = RCTDefaultFontProperties();
    fontWeight = isnan(fontWeight) ? defaults.weight : fontWeight;
    fontStyle = fontStyle == RCTFontStyleUndefined ? defaults.style : fontStyle;
  }

  if (!faces->empty()) {
    // Get the closest font that matches the given weight for the fontFamily
    CGFloat closestWeight = INFINITY;
    NSString *closest = nil;
    for (const auto &face : *faces) {
      if (face.style != fontStyle) {
        continue;
      }
      if (ABS(face.weight - fontWeight) < ABS(closestWeight - fontWeight)) {
        closest = face.name;
        closestWeight = face.weight;
      }
    }
    if (closest != nil) {
      font = [UIFont fontWithName:closest size:effectiveFontSize];
    }

    if (font == nil) {
      // If we still don't have a match at least return the first font in the
      // fontFamily This is to support built-in font Zapfino and other custom
      // single font families like Impact
      font = [UIFont fontWithName:faces->front().name size:effectiveFontSize];
    }
  }
  return font;
}

} // namespace

UIFont *RCTFontWithFontProperties(RCTFontProperties fontProperties)
{
  RCTFontProperties defaultFontProperties = RCTDefaultFontProperties();
  fontProperties = RCTResolveFontProperties(fontProperties, defaultFontProperties);

  assert(!isnan(fontProperties.sizeMultiplier));
  CGFloat effectiveFontSize = fontProperties.sizeMultiplier * fontProperties.size;
  UIFont *font;
  UIFontDescriptorSystemDesign design = RCTGetFontDescriptorSystemDesign([fontProperties.family lowercaseString]);
  if (design != nullptr) {
    // Create a system font which `-fontDescriptorWithDesign:` asks for
    // (see:
    // https://developer.apple.com/documentation/uikit/uifontdescriptor/3151797-fontdescriptorwithdesign?language=objc)
    // It's OK to use `RCTDefaultFontWithFontProperties` which creates a system font
    font = RCTDefaultFontWithFontProperties(fontProperties);
    UIFontDescriptor *descriptor = [font.fontDescriptor fontDescriptorWithDesign:design];
    font = [UIFont fontWithDescriptor:descriptor size:effectiveFontSize];
  } else if ([fontProperties.family isEqualToString:defaultFontProperties.family]) {
    // Handle system font as special case. This ensures that we preserve
    // the specific metrics of the standard system font as closely as possible.
    font = RCTDefaultFontWithFontProperties(fontProperties);
  } else {
    RCTFontCache *cache = RCTFamilyFontCache();
    RCTFontCacheKey cacheKey = RCTMakeFontCacheKey(fontProperties, effectiveFontSize);
    font = cache->get(cacheKey);
    if (font == nil) {
      font = RCTFamilyFontWithFontProperties(fontProperties, effectiveFontSize);
      if (font != nil) {
        cache->set(std::move(cacheKey), font);
      }
    }
  }

  // Apply font variants to font object.
  if (fontProperties.variant != RCTFontVariantDefault) {
    NSArray *fontFeatures = RCTFontFeatures(fontProperties.variant);
    UIFontDescriptor *fontDescriptor = [font.fontDescriptor
        fontDescriptorByAddingAttributes:@{UIFontDescriptorFeatureSettingsAttribute : fontFeatures}];
    font = [UIFont fontWithDescriptor:fontDescriptor size:effectiveFontSize];
  }

  NSDictionary<NSNumber *, NSNumber *> *variations = fontProperties.variations;
  if (variations != nil) {
    UIFontDescriptor *fontDescriptor = [font.fontDescriptor fontDescriptorByAddingAttributes:@{
      (UIFontDescriptorAttributeName)kCTFontVariationAttribute : variations,
    }];
    font = [UIFont fontWithDescriptor:fontDescriptor size:effectiveFontSize];
  }

  return font;
}
