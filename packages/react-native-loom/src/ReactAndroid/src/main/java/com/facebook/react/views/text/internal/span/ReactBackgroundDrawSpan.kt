/* Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.text.internal.span

import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.text.Layout
import android.text.style.UpdateAppearance
import androidx.annotation.ColorInt

/**
 * A [CanvasEffectSpan] that draws a rounded-rectangle background and optional per-side border
 * behind inline text spans.
 *
 * For multiline spans, only the outer corners are rounded: left corners on the first line, right
 * corners on the last line. Border sides follow the same rule: the left border edge is drawn only
 * on the first line and the right border edge only on the last line; top and bottom edges are drawn
 * on every line.
 *
 * Each border side has its own color (null = don't draw that side).
 */
internal class ReactBackgroundDrawSpan(
    @ColorInt private val backgroundColor: Int,
    private val borderTopLeftRadius: Float,
    private val borderTopRightRadius: Float,
    private val borderBottomLeftRadius: Float,
    private val borderBottomRightRadius: Float,
    @ColorInt private val borderTopColor: Int?,
    @ColorInt private val borderRightColor: Int?,
    @ColorInt private val borderBottomColor: Int?,
    @ColorInt private val borderLeftColor: Int?,
    private val borderTopWidth: Float,
    private val borderRightWidth: Float,
    private val borderBottomWidth: Float,
    private val borderLeftWidth: Float,
    // Inner padding between the border and the text, per side (px).
    private val paddingLeft: Float = 0f,
    private val paddingRight: Float = 0f,
) : CanvasEffectSpan(), ReactSpan, UpdateAppearance {

  private val fillPaint =
      Paint().apply {
        color = backgroundColor
        isAntiAlias = true
        style = Paint.Style.FILL
      }

  private val borderPaint =
      Paint().apply {
        isAntiAlias = true
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.BUTT
        strokeJoin = Paint.Join.MITER
      }

  private val rectF = RectF()
  private val fillPath = Path()
  private val borderPath = Path()

  override fun onPreDraw(start: Int, end: Int, canvas: Canvas, layout: Layout) {
    if (start >= end) return

    val startLine = layout.getLineForOffset(start)
    val endLine = layout.getLineForOffset(end - 1)

    for (line in startLine..endLine) {
      val lineStart = layout.getLineStart(line)
      val lineEnd = layout.getLineEnd(line)

      // When the span starts at or before this line, use the line's left edge.
      // Otherwise use the actual character position of the span start.
      val left =
          if (start <= lineStart) {
            layout.getPrimaryHorizontal(lineStart)
          } else {
            layout.getPrimaryHorizontal(start)
          }

      // When the span extends past this line, use the line's right edge.
      // getLineEnd() returns the offset of the first char on the NEXT line for
      // soft-wrapped lines, so getPrimaryHorizontal(lineEnd) would incorrectly
      // give us the left margin of the next line instead of the right edge.
      val right =
          if (end >= lineEnd) {
            layout.getLineRight(line)
          } else {
            layout.getPrimaryHorizontal(end)
          }

      val baseline = layout.getLineBaseline(line).toFloat()
      val fm = layout.paint.fontMetrics
      val top = baseline + fm.ascent
      val bottom = baseline + fm.descent

      rectF.set(minOf(left, right), top, maxOf(left, right), bottom)

      val isFirstLine = line == startLine
      val isLastLine = line == endLine

      // Extend the fill box by (inner padding + half the centered stroke) so the border leaves a
      // `padding`-wide gap between the glyphs and the border, with the stroke's outer edge landing
      // on the reserved spacer advance (inserted in TextLayoutManager).
      if (isFirstLine && (borderLeftWidth > 0f || paddingLeft > 0f)) {
        rectF.left -= paddingLeft + borderLeftWidth * 0.5f
      }
      if (isLastLine && (borderRightWidth > 0f || paddingRight > 0f)) {
        rectF.right += paddingRight + borderRightWidth * 0.5f
      }

      drawFill(canvas, rectF, isFirstLine, isLastLine)
      drawBorder(canvas, rectF, isFirstLine, isLastLine)
    }
  }

  private fun drawFill(
      canvas: Canvas,
      rect: RectF,
      isFirstLine: Boolean,
      isLastLine: Boolean,
  ) {
    val hasAnyRadius = borderTopLeftRadius != 0f || borderTopRightRadius != 0f ||
        borderBottomLeftRadius != 0f || borderBottomRightRadius != 0f
    if (!hasAnyRadius) {
      canvas.drawRect(rect, fillPaint)
      return
    }

    fillPath.reset()
    fillPath.addRoundRect(
        rect,
        floatArrayOf(
            if (isFirstLine) borderTopLeftRadius else 0f,
            if (isFirstLine) borderTopLeftRadius else 0f,
            if (isLastLine) borderTopRightRadius else 0f,
            if (isLastLine) borderTopRightRadius else 0f,
            if (isLastLine) borderBottomRightRadius else 0f,
            if (isLastLine) borderBottomRightRadius else 0f,
            if (isFirstLine) borderBottomLeftRadius else 0f,
            if (isFirstLine) borderBottomLeftRadius else 0f,
        ),
        Path.Direction.CW,
    )
    canvas.drawPath(fillPath, fillPaint)
  }

  private fun drawBorder(
      canvas: Canvas,
      rect: RectF,
      isFirstLine: Boolean,
      isLastLine: Boolean,
  ) {
    val tl = if (isFirstLine) borderTopLeftRadius else 0f
    val bl = if (isFirstLine) borderBottomLeftRadius else 0f
    val tr = if (isLastLine) borderTopRightRadius else 0f
    val br = if (isLastLine) borderBottomRightRadius else 0f

    val x = rect.left
    val y = rect.top
    val w = rect.width()
    val h = rect.height()

    // Top border
    if (borderTopColor != null && borderTopWidth > 0f) {
      borderPaint.color = borderTopColor
      borderPaint.strokeWidth = borderTopWidth
      val fromX = x + (if (isFirstLine) tl else 0f)
      val toX = x + w - (if (isLastLine) tr else 0f)
      canvas.drawLine(fromX, y, toX, y, borderPaint)
    }

    // Bottom border
    if (borderBottomColor != null && borderBottomWidth > 0f) {
      borderPaint.color = borderBottomColor
      borderPaint.strokeWidth = borderBottomWidth
      val fromX = x + (if (isFirstLine) bl else 0f)
      val toX = x + w - (if (isLastLine) br else 0f)
      canvas.drawLine(fromX, y + h, toX, y + h, borderPaint)
    }

    // Left border (with TL and BL corner arcs), drawn on the first line only
    if (isFirstLine && borderLeftColor != null && borderLeftWidth > 0f) {
      borderPaint.color = borderLeftColor
      borderPaint.strokeWidth = borderLeftWidth
      borderPath.reset()
      if (tl > 0f) {
        // TL arc: from (x+tl, y) counterclockwise to (x, y+tl)
        borderPath.moveTo(x + tl, y)
        borderPath.arcTo(RectF(x, y, x + 2f * tl, y + 2f * tl), 270f, -90f)
      } else {
        borderPath.moveTo(x, y)
      }
      borderPath.lineTo(x, y + h - bl)
      if (bl > 0f) {
        // BL arc: from (x, y+h-bl) counterclockwise to (x+bl, y+h)
        borderPath.arcTo(RectF(x, y + h - 2f * bl, x + 2f * bl, y + h), 180f, -90f)
      }
      canvas.drawPath(borderPath, borderPaint)
    }

    // Right border (with TR and BR corner arcs), drawn on the last line only
    if (isLastLine && borderRightColor != null && borderRightWidth > 0f) {
      borderPaint.color = borderRightColor
      borderPaint.strokeWidth = borderRightWidth
      borderPath.reset()
      if (tr > 0f) {
        // TR arc: from (x+w-tr, y) clockwise to (x+w, y+tr)
        borderPath.moveTo(x + w - tr, y)
        borderPath.arcTo(RectF(x + w - 2f * tr, y, x + w, y + 2f * tr), 270f, 90f)
      } else {
        borderPath.moveTo(x + w, y)
      }
      borderPath.lineTo(x + w, y + h - br)
      if (br > 0f) {
        // BR arc: from (x+w, y+h-br) clockwise to (x+w-br, y+h)
        borderPath.arcTo(RectF(x + w - 2f * br, y + h - 2f * br, x + w, y + h), 0f, 90f)
      }
      canvas.drawPath(borderPath, borderPaint)
    }
  }
}
