/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.text

import android.text.Layout
import com.facebook.proguard.annotations.DoNotStrip

/**
 * Encapsulates an {android.text.Layout} along with any additional state needed to render or measure
 * it.
 */
@DoNotStrip
internal class PreparedLayout(
    val layout: Layout,
    val maximumNumberOfLines: Int,
    val verticalOffset: Float,
    @field:DoNotStrip val reactTags: IntArray,
    val textBreakStrategy: Int,
    val justificationMode: Int,
    val baseTextAttributes: TextAttributeProps,
    // The full, un-ellipsized logical text. Required (no default) because when the layout is
    // ellipsized `layout.text` is an Android `Ellipsizer` whose `toString()` is only the on-screen
    // (truncated) text; every caller must consciously supply the complete string so accessibility
    // and view-hierarchy consumers never fall back to the truncated text.
    val sourceText: CharSequence,
) {
  /** Set only when the preparation was profiled. */
  @DoNotStrip var profile: PreparedLayoutTimings? = null

  /** Set on a single-style plain layout: a later string with the same attributes lays out from it. */
  var plainSource: PlainTextSource? = null
}

@DoNotStrip
internal class PreparedLayoutTimings {
  @DoNotStrip var spannableBuildNanos: Long = 0
  @DoNotStrip var paintSetupNanos: Long = 0
  @DoNotStrip var layoutCreateNanos: Long = 0
  @DoNotStrip var isBoringNanos: Long = 0
  @DoNotStrip var boringMakeNanos: Long = 0
  @DoNotStrip var measurementResultNanos: Long = 0
  @DoNotStrip var layoutKind: Int = 0
  @DoNotStrip var simplePlainTextFastPath: Boolean = false
}

internal class PlainTextSource(
    val paint: android.text.TextPaint,
    val paragraph: ParagraphLayoutParams,
    val spans: Array<Any>,
    val spanFlags: IntArray,
)

/** What a layout reads from the paragraph attributes and the first fragment besides its text, decoded once. */
internal class ParagraphLayoutParams(
    val textBreakStrategy: Int,
    val includeFontPadding: Boolean,
    val hyphenationFrequency: Int,
    val lineBreakStyle: Int,
    val lineBreakWordStyle: Int,
    val adjustFontSizeToFit: Boolean,
    val minimumFontSize: Float,
    val minimumFontScale: Float,
    val maximumNumberOfLines: Int,
    val ellipsizeMode: android.text.TextUtils.TruncateAt?,
    val widthOfLongestLine: Boolean,
    val textAlignVertical: String?,
    val alignmentAttr: String?,
    val isParagraphRTL: Boolean,
    val justificationMode: Int,
)
