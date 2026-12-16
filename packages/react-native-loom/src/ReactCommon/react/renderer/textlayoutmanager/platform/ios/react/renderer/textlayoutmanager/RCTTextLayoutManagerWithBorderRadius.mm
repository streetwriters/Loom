/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTTextLayoutManagerWithBorderRadius.h"

#import "RCTAttributedTextUtils.h"

@interface RCTTextLayoutManagerWithBorderRadius () <NSLayoutManagerDelegate>
@end

@implementation RCTTextLayoutManagerWithBorderRadius

- (instancetype)init
{
  if (self = [super init]) {
    self.delegate = self;
  }
  return self;
}

// Indent a visual line that BEGINS with a bordered / inline-code span so its left border has room.
// firstLineHeadIndent (RCTAttributedTextUtils) only covers a paragraph's first line; this covers the
// remaining case the user hit: a span that soft-wraps to the start of a later line. We only act on
// soft-wrapped line starts (index 0 and post-newline paragraph starts are left to firstLineHeadIndent
// so the two mechanisms never double-indent the same line).
- (BOOL)layoutManager:(NSLayoutManager *)layoutManager
    shouldSetLineFragmentRect:(inout CGRect *)lineFragmentRect
         lineFragmentUsedRect:(inout CGRect *)lineFragmentUsedRect
               baselineOffset:(inout CGFloat *)baselineOffset
              inTextContainer:(NSTextContainer *)textContainer
                forGlyphRange:(NSRange)glyphRange
{
  NSTextStorage *textStorage = layoutManager.textStorage;
  if (textStorage.length == 0) {
    return NO;
  }
  NSUInteger charIndex = [layoutManager characterIndexForGlyphAtIndex:glyphRange.location];
  // index 0 / post-newline = paragraph start → handled by firstLineHeadIndent.
  if (charIndex == 0 || charIndex >= textStorage.length ||
      [textStorage.string characterAtIndex:charIndex - 1] == '\n') {
    return NO;
  }
  NSRange effectiveRange;
  id value = [textStorage attribute:RCTTextBorderRadiusAttributeName
                            atIndex:charIndex
                     effectiveRange:&effectiveRange];
  // Only when a bordered span starts exactly at this line's first character.
  if (![value isKindOfClass:[NSArray class]] || effectiveRange.location != charIndex) {
    return NO;
  }
  NSArray *attrs = (NSArray *)value;
  if (attrs.count < 15) {
    return NO;
  }
  const CGFloat leftW = [attrs[12] floatValue];
  const CGFloat leftPad = [attrs[13] floatValue];
  if (leftW <= 0 && leftPad <= 0) {
    return NO;
  }
  // Reserve inner padding + border outer at this soft-wrapped line's start.
  const CGFloat indent = leftPad + leftW;
  CGRect frag = *lineFragmentRect;
  CGRect used = *lineFragmentUsedRect;
  frag.origin.x += indent;
  frag.size.width = MAX(0, frag.size.width - indent);
  used.origin.x += indent;
  *lineFragmentRect = frag;
  *lineFragmentUsedRect = used;
  return YES;
}

- (void)drawBackgroundForGlyphRange:(NSRange)glyphsToShow atPoint:(CGPoint)origin
{
  // Let super handle all spans that use NSBackgroundColorAttributeName (no border radius).
  [super drawBackgroundForGlyphRange:glyphsToShow atPoint:origin];

  NSRange charRange = [self characterRangeForGlyphRange:glyphsToShow actualGlyphRange:nil];

  [self.textStorage enumerateAttribute:RCTTextBorderRadiusAttributeName
                               inRange:charRange
                               options:0
                            usingBlock:^(id value, NSRange attrRange, BOOL *stop) {
    if (!value) {
      return;
    }

    // attrs: @[bgColor, tlR, trR, blR, brR,
    //          topBorderColor, rightBorderColor, bottomBorderColor, leftBorderColor,
    //          topW, rightW, bottomW, leftW, paddingLeft, paddingRight]
    NSArray *attrs = (NSArray *)value;
    UIColor *bgColor = attrs[0];
    CGFloat tl       = [attrs[1] floatValue];
    CGFloat tr       = [attrs[2] floatValue];
    CGFloat bl       = [attrs[3] floatValue];
    CGFloat br       = [attrs[4] floatValue];

    id topColorRaw    = attrs[5];
    id rightColorRaw  = attrs[6];
    id bottomColorRaw = attrs[7];
    id leftColorRaw   = attrs[8];
    UIColor *topBorderColor    = [topColorRaw    isKindOfClass:[UIColor class]] ? topColorRaw    : nil;
    UIColor *rightBorderColor  = [rightColorRaw  isKindOfClass:[UIColor class]] ? rightColorRaw  : nil;
    UIColor *bottomBorderColor = [bottomColorRaw isKindOfClass:[UIColor class]] ? bottomColorRaw : nil;
    UIColor *leftBorderColor   = [leftColorRaw   isKindOfClass:[UIColor class]] ? leftColorRaw   : nil;

    CGFloat topW    = [attrs[9]  floatValue];
    CGFloat rightW  = [attrs[10] floatValue];
    CGFloat bottomW = [attrs[11] floatValue];
    CGFloat leftW   = [attrs[12] floatValue];
    CGFloat leftPad  = attrs.count > 13 ? [attrs[13] floatValue] : 0;
    CGFloat rightPad = attrs.count > 14 ? [attrs[14] floatValue] : 0;

    BOOL hasBorder = (topBorderColor && topW > 0) || (rightBorderColor && rightW > 0) ||
                     (bottomBorderColor && bottomW > 0) || (leftBorderColor && leftW > 0);

    NSRange spanGlyphRange = [self glyphRangeForCharacterRange:attrRange actualCharacterRange:nil];

    NSString *storageString = self.textStorage.string;
    const BOOL spanAtParagraphEnd = NSMaxRange(attrRange) >= storageString.length ||
        [storageString characterAtIndex:NSMaxRange(attrRange)] == '\n';

    __block NSUInteger totalLines = 0;
    [self enumerateLineFragmentsForGlyphRange:spanGlyphRange
                                   usingBlock:^(CGRect r, CGRect u, NSTextContainer *tc, NSRange gr, BOOL *s) {
      totalLines++;
    }];

    UIFont *font = [self.textStorage attribute:NSFontAttributeName
                                       atIndex:attrRange.location
                                effectiveRange:nil];

    CGContextRef context = UIGraphicsGetCurrentContext();
    if (!context) {
      return;
    }

    CGContextSaveGState(context);

    __block NSUInteger lineIdx = 0;
    [self enumerateLineFragmentsForGlyphRange:spanGlyphRange
                                   usingBlock:^(CGRect lineRect, CGRect usedRect, NSTextContainer *tc, NSRange lineGlyphRange, BOOL *s) {
      NSRange intersected = NSIntersectionRange(spanGlyphRange, lineGlyphRange);
      if (intersected.length == 0) {
        lineIdx++;
        return;
      }

      CGPoint startLoc = [self locationForGlyphAtIndex:intersected.location];

      // Horizontal: hug the glyphs via caret positions (mirrors Android's getPrimaryHorizontal).
      // boundingRectForGlyphRange includes trailing-whitespace/inter-glyph advance that scales
      // with font size, which bleeds visibly past large (heading) text.
      NSUInteger endGlyph = NSMaxRange(intersected);
      CGFloat endX = (endGlyph < NSMaxRange(lineGlyphRange))
          ? [self locationForGlyphAtIndex:endGlyph].x          // start of next glyph = tight right edge
          : CGRectGetMaxX(usedRect) - lineRect.origin.x;       // span runs to line end → trailing-ws-trimmed edge

      // Mid-paragraph, RCTAttributedTextUtils kerns the span's last glyph by (padding + rightW) to
      // reserve room for the inner padding + right border; that shifts the *next* glyph and inflates
      // endX. Undo it on the span's last line so the fill still hugs the glyphs (the padding + centered
      // border then sit in the reserved space). Line/paragraph ends don't kern (trailing kern is
      // trimmed there; measure handles them).
      if (endGlyph < NSMaxRange(lineGlyphRange) && endGlyph == NSMaxRange(spanGlyphRange) &&
          (rightW > 0 || rightPad > 0) && !spanAtParagraphEnd) {
        endX -= (rightPad + rightW);
      }

      CGRect spanRect;
      spanRect.origin.x = lineRect.origin.x + startLoc.x + origin.x;
      spanRect.size.width = endX - startLoc.x;

      // Vertical: usedRect fallback for the font==nil case, then font metrics override.
      // font.lineHeight = ascender + |descender|, no leading. This creates a leading-sized gap
      // between adjacent line backgrounds, matching web CSS.
      spanRect.origin.y = usedRect.origin.y + origin.y;
      spanRect.size.height = usedRect.size.height;

      if (font && intersected.length > 0) {
          CGFloat baseline = lineRect.origin.y + origin.y + startLoc.y;
          spanRect.origin.y = baseline - font.ascender;
          spanRect.size.height = font.lineHeight;
      }

      BOOL isFirst = (lineIdx == 0);
      BOOL isLast  = (lineIdx == totalLines - 1);

      // Left/right corners follow the same rule as fill: left on first line, right on last.
      CGFloat effectiveTL = isFirst ? tl : 0;
      CGFloat effectiveBL = isFirst ? bl : 0;
      CGFloat effectiveTR = isLast  ? tr : 0;
      CGFloat effectiveBR = isLast  ? br : 0;

      // Extend the fill box by (padding + half the border) into the reserved advance so the centered
      // stroke leaves a borderWidth gap between the glyphs and the border, with its outer edge at the
      // reserved frame edge instead of being clipped.
      if (isFirst && (leftW > 0 || leftPad > 0)) {
        const CGFloat ext = leftPad + leftW / 2.0;
        spanRect.origin.x -= ext;
        spanRect.size.width += ext;
      }
      if (isLast && (rightW > 0 || rightPad > 0)) {
        spanRect.size.width += rightPad + rightW / 2.0;
      }

      CGFloat x = CGRectGetMinX(spanRect);
      CGFloat y = CGRectGetMinY(spanRect);
      CGFloat w = CGRectGetWidth(spanRect);
      CGFloat h = CGRectGetHeight(spanRect);

      // --- Fill ---
      CGContextSetFillColorWithColor(context, bgColor.CGColor);
      BOOL hasAnyRadius = tl > 0 || tr > 0 || bl > 0 || br > 0;
      CGMutablePathRef fillPath = NULL;
      if (!hasAnyRadius) {
        CGContextFillRect(context, spanRect);
      } else {
        fillPath = CGPathCreateMutable();
        CGPathMoveToPoint(fillPath, NULL, x + effectiveTL, y);
        CGPathAddLineToPoint(fillPath, NULL, x + w - effectiveTR, y);
        CGPathAddArcToPoint(fillPath, NULL, x + w, y, x + w, y + effectiveTR, effectiveTR);
        CGPathAddLineToPoint(fillPath, NULL, x + w, y + h - effectiveBR);
        CGPathAddArcToPoint(fillPath, NULL, x + w, y + h, x + w - effectiveBR, y + h, effectiveBR);
        CGPathAddLineToPoint(fillPath, NULL, x + effectiveBL, y + h);
        CGPathAddArcToPoint(fillPath, NULL, x, y + h, x, y + h - effectiveBL, effectiveBL);
        CGPathAddLineToPoint(fillPath, NULL, x, y + effectiveTL);
        CGPathAddArcToPoint(fillPath, NULL, x, y, x + effectiveTL, y, effectiveTL);
        CGPathCloseSubpath(fillPath);
        CGContextAddPath(context, fillPath);
        CGContextFillPath(context);
        // fillPath kept alive for border clipping below.
      }

      // --- Border ---
      if (hasBorder) {
        // Draw the stroke centered on the span-rect edge, on top of the fill (matching
        // Android's ReactBackgroundDrawSpan). Do NOT clip to outside the fill: a centered
        // stroke straddles the edge, so an outside-only clip would remove the inner half of
        // the border — the part that should sit over the background — making it look clipped.
        CGContextSaveGState(context);

        CGContextSetLineCap(context, kCGLineCapButt);

        BOOL drawLeft  = isFirst;
        BOOL drawRight = isLast;

        // Top border
        if (topBorderColor && topW > 0) {
          CGContextSetStrokeColorWithColor(context, topBorderColor.CGColor);
          CGContextSetLineWidth(context, topW);
          CGFloat fromX = x + (drawLeft  ? effectiveTL : 0);
          CGFloat toX   = x + w - (drawRight ? effectiveTR : 0);
          CGContextMoveToPoint(context, fromX, y);
          CGContextAddLineToPoint(context, toX, y);
          CGContextStrokePath(context);
        }

        // Bottom border
        if (bottomBorderColor && bottomW > 0) {
          CGContextSetStrokeColorWithColor(context, bottomBorderColor.CGColor);
          CGContextSetLineWidth(context, bottomW);
          CGFloat fromX = x + (drawLeft  ? effectiveBL : 0);
          CGFloat toX   = x + w - (drawRight ? effectiveBR : 0);
          CGContextMoveToPoint(context, fromX, y + h);
          CGContextAddLineToPoint(context, toX, y + h);
          CGContextStrokePath(context);
        }

        // Left border (with TL and BL arcs via ArcToPoint), drawn on first line only
        if (drawLeft && leftBorderColor && leftW > 0) {
          CGContextSetStrokeColorWithColor(context, leftBorderColor.CGColor);
          CGContextSetLineWidth(context, leftW);
          CGMutablePathRef path = CGPathCreateMutable();
          CGPathMoveToPoint(path, NULL, x + effectiveTL, y);
          CGPathAddArcToPoint(path, NULL, x, y, x, y + effectiveTL, effectiveTL);
          CGPathAddLineToPoint(path, NULL, x, y + h - effectiveBL);
          CGPathAddArcToPoint(path, NULL, x, y + h, x + effectiveBL, y + h, effectiveBL);
          CGContextAddPath(context, path);
          CGContextStrokePath(context);
          CGPathRelease(path);
        }

        // Right border (with TR and BR arcs via ArcToPoint), drawn on last line only
        if (drawRight && rightBorderColor && rightW > 0) {
          CGContextSetStrokeColorWithColor(context, rightBorderColor.CGColor);
          CGContextSetLineWidth(context, rightW);
          CGMutablePathRef path = CGPathCreateMutable();
          CGPathMoveToPoint(path, NULL, x + w - effectiveTR, y);
          CGPathAddArcToPoint(path, NULL, x + w, y, x + w, y + effectiveTR, effectiveTR);
          CGPathAddLineToPoint(path, NULL, x + w, y + h - effectiveBR);
          CGPathAddArcToPoint(path, NULL, x + w, y + h, x + w - effectiveBR, y + h, effectiveBR);
          CGContextAddPath(context, path);
          CGContextStrokePath(context);
          CGPathRelease(path);
        }

        CGContextRestoreGState(context);
      }

      if (fillPath) {
        CGPathRelease(fillPath);
      }

      lineIdx++;
    }];

    CGContextRestoreGState(context);
  }];
}

@end
