/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.view.paint

import android.content.res.AssetManager
import android.graphics.BlendMode
import android.graphics.BlurMaskFilter
import android.graphics.Canvas
import android.graphics.LinearGradient
import android.graphics.MaskFilter
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PorterDuff
import android.graphics.PorterDuffXfermode
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.SweepGradient
import android.graphics.Typeface
import android.os.Build
import com.facebook.react.common.assets.ReactFontManager

/**
 * Rasterizes a `paint` frame (the float stream `LoomPaint::frameFor` produces) with the platform canvas. Points are
 * scaled to pixels by `density`. A malformed or truncated frame stops the replay at the bad op: nothing is read past
 * the frame and the canvas is restored.
 *
 * Soft shadows use `BlurMaskFilter` (Gaussian, sigma = blur / 2 points), which hwui rasterizes on the GPU and a bitmap
 * canvas in software, so one path serves the view and the export. Shapes are drawn with reused paints and paths and
 * gradient shaders are cached by value, so a steady frame allocates nothing. One instance draws one canvas at a time.
 */
internal class LoomPaintRenderer {
  private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
  private val layerPaint = Paint()
  private val rect = RectF()
  private val bounds = RectF()
  private val path = Path()
  private val matrix = Matrix()
  private val values = FloatArray(9)
  private val radii = FloatArray(8)
  private val xfermodes = arrayOfNulls<PorterDuffXfermode>(4)

  /** A line of text as an outline at its origin, and its width, kept by the hash of what made it. */
  private class TextShape(val path: Path, val width: Float)

  private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG)
  private val textShapes =
      object : LinkedHashMap<Long, TextShape>(32, 0.75f, true) {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<Long, TextShape>?) = size > TEXT_CACHE
      }

  private var colors = IntArray(16)
  private var positions = FloatArray(16)

  private class ShaderEntry {
    var key = FloatArray(0)
    var length = 0
    var hash = 0
    var shader: Shader? = null
  }

  private val shaders = Array(SHADER_CACHE) { ShaderEntry() }
  private var shaderNext = 0

  private val blurKeys = IntArray(BLUR_CACHE)
  private val blurs = arrayOfNulls<MaskFilter>(BLUR_CACHE)
  private var blurNext = 0

  private var f = FloatArray(0)
  private var limit = 0
  private var p = 0

  // Geometry of the shape being drawn.
  private var op = 0
  private var g0 = 0f
  private var g1 = 0f
  private var g2 = 0f
  private var g3 = 0f
  private var g4 = 0f
  private var g5 = 0f
  private var uniformRadius = true

  // Its style block: offsets into the frame, so nothing is copied.
  private var opacity = 1f
  private var blend = 0
  private var fillAt = -1
  private var strokeWidth = 0f
  private var strokeCap = 0
  private var strokeJoin = 0
  private var strokeAt = -1
  private var shadowBlur = 0f
  private var shadowDx = 0f
  private var shadowDy = 0f
  private var shadowColor = 0
  private var paintLength = 0

  /** Draws the ops in `frame[from, to)` (clamped to `count`) in view-local points, scaled by `density`. */
  fun draw(canvas: Canvas, frame: FloatArray, count: Int, from: Int, to: Int, density: Float) {
    f = frame
    limit = minOf(count, to, frame.size)
    p = maxOf(from, 0)
    if (p >= limit) {
      return
    }
    val token = canvas.save()
    canvas.scale(density, density)
    var depth = 0
    try {
      while (p < limit) {
        val code = f[p].toInt()
        p++
        when (code) {
          OP_RRECT -> if (!rrect(canvas)) break
          OP_CIRCLE -> if (!circle(canvas)) break
          OP_OVAL -> if (!oval(canvas)) break
          OP_LINE -> if (!line(canvas)) break
          OP_ARC -> if (!arc(canvas)) break
          OP_PATH -> if (!pathOp(canvas)) break
          OP_TEXT -> if (!textOp(canvas)) break
          OP_PUSH -> {
            if (!has(7)) break
            push(canvas)
            depth++
          }
          OP_POP -> if (depth > 0) {
            canvas.restore()
            depth--
          }
          OP_CLIP -> {
            if (!has(8)) break
            clip(canvas, depth > 0)
          }
          else -> break
        }
      }
    } catch (ignored: RuntimeException) {
      // A value the canvas rejects (a negative radius, say) ends the replay; the frame is already resolved in C++.
    } finally {
      canvas.restoreToCount(token)
      f = EMPTY
    }
  }

  private fun has(n: Int) = p + n <= limit

  private fun push(canvas: Canvas) {
    val alpha = clamp01(f[p])
    if (alpha < 1f) {
      canvas.saveLayerAlpha(null, (alpha * 255f + 0.5f).toInt())
    } else {
      canvas.save()
    }
    values[0] = f[p + 1] // a
    values[1] = f[p + 3] // c
    values[2] = f[p + 5] // tx
    values[3] = f[p + 2] // b
    values[4] = f[p + 4] // d
    values[5] = f[p + 6] // ty
    values[6] = 0f
    values[7] = 0f
    values[8] = 1f
    matrix.setValues(values)
    canvas.concat(matrix)
    p += 7
  }

  private fun clip(canvas: Canvas, inGroup: Boolean) {
    val x = f[p]
    val y = f[p + 1]
    val w = f[p + 2]
    val h = f[p + 3]
    val tl = f[p + 4]
    val tr = f[p + 5]
    val br = f[p + 6]
    val bl = f[p + 7]
    p += 8
    if (!inGroup) {
      return
    }
    rect.set(x, y, x + w, y + h)
    if (tl <= 0f && tr <= 0f && br <= 0f && bl <= 0f) {
      canvas.clipRect(rect)
    } else {
      path.rewind()
      setRadii(tl, tr, br, bl)
      path.addRoundRect(rect, radii, Path.Direction.CW)
      canvas.clipPath(path)
    }
  }

  private fun setRadii(tl: Float, tr: Float, br: Float, bl: Float) {
    radii[0] = tl
    radii[1] = tl
    radii[2] = tr
    radii[3] = tr
    radii[4] = br
    radii[5] = br
    radii[6] = bl
    radii[7] = bl
  }

  private fun rrect(canvas: Canvas): Boolean {
    if (!has(8)) return false
    op = OP_RRECT
    g0 = f[p]
    g1 = f[p + 1]
    g2 = f[p + 2]
    g3 = f[p + 3]
    val tl = f[p + 4]
    val tr = f[p + 5]
    val br = f[p + 6]
    val bl = f[p + 7]
    p += 8
    uniformRadius = tl == tr && tr == br && br == bl
    g4 = tl
    if (!uniformRadius) {
      setRadii(tl, tr, br, bl)
    }
    return shape(canvas)
  }

  private fun circle(canvas: Canvas): Boolean {
    if (!has(3)) return false
    op = OP_CIRCLE
    g0 = f[p]
    g1 = f[p + 1]
    g2 = f[p + 2]
    p += 3
    return shape(canvas)
  }

  private fun oval(canvas: Canvas): Boolean {
    if (!has(4)) return false
    op = OP_OVAL
    g0 = f[p]
    g1 = f[p + 1]
    g2 = f[p + 2]
    g3 = f[p + 3]
    p += 4
    return shape(canvas)
  }

  private fun line(canvas: Canvas): Boolean {
    if (!has(4)) return false
    op = OP_LINE
    g0 = f[p]
    g1 = f[p + 1]
    g2 = f[p + 2]
    g3 = f[p + 3]
    p += 4
    return shape(canvas)
  }

  private fun arc(canvas: Canvas): Boolean {
    if (!has(6)) return false
    op = OP_ARC
    g0 = f[p]
    g1 = f[p + 1]
    g2 = f[p + 2]
    g3 = f[p + 3]
    g4 = f[p + 4]
    g5 = f[p + 5]
    p += 6
    return shape(canvas)
  }

  private fun pathOp(canvas: Canvas): Boolean {
    if (!has(2)) return false
    op = OP_PATH
    val evenOdd = f[p] != 0f
    val n = f[p + 1].toInt()
    p += 2
    if (n < 0) return false
    path.rewind()
    path.fillType = if (evenOdd) Path.FillType.EVEN_ODD else Path.FillType.WINDING
    for (k in 0 until n) {
      if (!has(1)) return false
      val seg = f[p].toInt()
      p++
      when (seg) {
        0 -> {
          if (!has(2)) return false
          path.moveTo(f[p], f[p + 1])
          p += 2
        }
        1 -> {
          if (!has(2)) return false
          path.lineTo(f[p], f[p + 1])
          p += 2
        }
        2 -> {
          if (!has(4)) return false
          path.quadTo(f[p], f[p + 1], f[p + 2], f[p + 3])
          p += 4
        }
        3 -> {
          if (!has(6)) return false
          path.cubicTo(f[p], f[p + 1], f[p + 2], f[p + 3], f[p + 4], f[p + 5])
          p += 6
        }
        4 -> path.close()
        else -> return false
      }
    }
    return shape(canvas)
  }

  private fun textOp(canvas: Canvas): Boolean {
    if (!has(6)) return false
    val x = f[p]
    val y = f[p + 1]
    val size = f[p + 2]
    val weight = f[p + 3]
    val align = f[p + 4].toInt()
    val familyLength = f[p + 5].toInt()
    p += 6
    if (familyLength < 0 || !has(familyLength + 1)) return false
    val familyAt = p
    p += familyLength
    val textLength = f[p].toInt()
    p++
    if (textLength < 0 || !has(textLength)) return false
    val textAt = p
    p += textLength
    var key = 1469598103934665603L
    key = (key xor size.toRawBits().toLong()) * 1099511628211L
    key = (key xor weight.toRawBits().toLong()) * 1099511628211L
    for (i in familyAt until familyAt + familyLength) key = (key xor f[i].toRawBits().toLong()) * 1099511628211L
    key = (key xor 0x7fL) * 1099511628211L
    for (i in textAt until textAt + textLength) key = (key xor f[i].toRawBits().toLong()) * 1099511628211L
    var shape = textShapes[key]
    if (shape == null) {
      val family = StringBuilder()
      for (i in familyAt until familyAt + familyLength) family.appendCodePoint(f[i].toInt())
      val text = StringBuilder()
      for (i in textAt until textAt + textLength) text.appendCodePoint(f[i].toInt())
      val fonts = assets
      val base =
          if (family.isEmpty()) Typeface.DEFAULT
          else if (fonts == null) Typeface.create(family.toString(), Typeface.NORMAL)
          else ReactFontManager.getInstance().getTypeface(family.toString(), weight.toInt().coerceIn(1, 1000), false, fonts)
      textPaint.typeface =
          if (Build.VERSION.SDK_INT >= 28) Typeface.create(base, weight.toInt().coerceIn(1, 1000), false)
          else if (weight >= 600f) Typeface.create(base, Typeface.BOLD) else base
      textPaint.textSize = size
      val outline = Path()
      textPaint.getTextPath(text.toString(), 0, text.length, 0f, 0f, outline)
      shape = TextShape(outline, textPaint.measureText(text.toString()))
      textShapes[key] = shape
    }
    op = OP_PATH
    path.rewind()
    path.fillType = Path.FillType.WINDING
    path.addPath(shape.path, x - (if (align == 1) shape.width / 2f else if (align == 2) shape.width else 0f), y)
    return shape(canvas)
  }

  /** Reads the style block after the geometry, then draws the shadow, the fill and the stroke. */
  private fun shape(canvas: Canvas): Boolean {
    if (!has(2)) return false
    opacity = clamp01(f[p])
    blend = f[p + 1].toInt()
    p += 2
    fillAt = p
    if (!skipPaint()) return false
    if (op == OP_LINE || f[fillAt].toInt() == 0) {
      fillAt = -1
    }
    if (!has(1)) return false
    strokeWidth = f[p]
    p++
    strokeAt = -1
    if (strokeWidth > 0f) {
      if (!has(3)) return false
      strokeCap = f[p].toInt()
      strokeJoin = f[p + 1].toInt()
      p += 2
      strokeAt = p
      if (!skipPaint()) return false
      if (f[strokeAt].toInt() == 0) {
        strokeAt = -1
      }
    }
    if (!has(1)) return false
    shadowBlur = f[p]
    p++
    if (shadowBlur > 0f) {
      if (!has(6)) return false
      shadowDx = f[p]
      shadowDy = f[p + 1]
      shadowColor = argb(f[p + 2], f[p + 3], f[p + 4], f[p + 5])
      p += 6
    }
    drawShape(canvas)
    return true
  }

  private fun drawShape(canvas: Canvas) {
    val castFill = fillAt >= 0
    val castStroke = !castFill && strokeAt >= 0
    val shadow = shadowBlur > 0f && (castFill || castStroke) && (shadowColor ushr 24) != 0
    val pieces = (if (shadow) 1 else 0) + (if (castFill) 1 else 0) + (if (strokeAt >= 0) 1 else 0)
    if (pieces == 0 || opacity <= 0f) {
      return
    }
    val grouped = pieces > 1 && (opacity < 1f || blend != 0)
    var layer = -1
    var alpha = opacity
    var mode = blend
    if (grouped) {
      shapeBounds()
      layerPaint.reset()
      layerPaint.alpha = (opacity * 255f + 0.5f).toInt()
      setBlend(layerPaint, blend)
      layer = canvas.saveLayer(bounds, layerPaint)
      alpha = 1f
      mode = 0
    }
    if (shadow) {
      val sigma = minOf(shadowBlur * 0.5f, MAX_SIGMA)
      prepare(paint)
      paint.color = withAlpha(shadowColor, alpha)
      paint.maskFilter = blurFilter(sigma)
      setBlend(paint, mode)
      if (castFill) {
        paint.style = Paint.Style.FILL
      } else {
        strokeStyle(paint)
      }
      val offset = shadowDx != 0f || shadowDy != 0f
      if (offset) {
        canvas.save()
        canvas.translate(shadowDx, shadowDy)
      }
      drawGeometry(canvas, paint)
      if (offset) {
        canvas.restore()
      }
    }
    if (castFill) {
      prepare(paint)
      paint.style = Paint.Style.FILL
      if (applyPaint(paint, fillAt, alpha)) {
        setBlend(paint, mode)
        drawGeometry(canvas, paint)
      }
    }
    if (strokeAt >= 0) {
      prepare(paint)
      strokeStyle(paint)
      if (applyPaint(paint, strokeAt, alpha)) {
        setBlend(paint, mode)
        drawGeometry(canvas, paint)
      }
    }
    if (layer >= 0) {
      canvas.restoreToCount(layer)
    }
  }

  private fun strokeStyle(paint: Paint) {
    paint.style = Paint.Style.STROKE
    paint.strokeWidth = strokeWidth
    paint.strokeCap =
        when (strokeCap) {
          1 -> Paint.Cap.ROUND
          2 -> Paint.Cap.SQUARE
          else -> Paint.Cap.BUTT
        }
    paint.strokeJoin =
        when (strokeJoin) {
          1 -> Paint.Join.ROUND
          2 -> Paint.Join.BEVEL
          else -> Paint.Join.MITER
        }
  }

  private fun drawGeometry(canvas: Canvas, paint: Paint) {
    when (op) {
      OP_RRECT -> {
        rect.set(g0, g1, g0 + g2, g1 + g3)
        if (uniformRadius) {
          if (!(g4 > 0f)) {
            canvas.drawRect(rect, paint)
          } else {
            canvas.drawRoundRect(rect, g4, g4, paint)
          }
        } else {
          path.rewind()
          path.addRoundRect(rect, radii, Path.Direction.CW)
          canvas.drawPath(path, paint)
        }
      }
      OP_CIRCLE -> if (g2 > 0f) canvas.drawCircle(g0, g1, g2, paint)
      OP_OVAL -> {
        rect.set(g0, g1, g0 + g2, g1 + g3)
        canvas.drawOval(rect, paint)
      }
      OP_LINE -> canvas.drawLine(g0, g1, g2, g3, paint)
      OP_ARC -> {
        rect.set(g0 - g2, g1 - g2, g0 + g2, g1 + g2)
        canvas.drawArc(rect, g3, g4, g5 != 0f, paint)
      }
      OP_PATH -> canvas.drawPath(path, paint)
    }
  }

  /** Conservative bounds of everything the shape draws, for its layer. */
  private fun shapeBounds() {
    when (op) {
      OP_RRECT,
      OP_OVAL -> bounds.set(g0, g1, g0 + g2, g1 + g3)
      OP_CIRCLE,
      OP_ARC -> bounds.set(g0 - g2, g1 - g2, g0 + g2, g1 + g2)
      OP_LINE -> bounds.set(minOf(g0, g2), minOf(g1, g3), maxOf(g0, g2), maxOf(g1, g3))
      else -> path.computeBounds(bounds, true)
    }
    var grow = if (strokeAt >= 0) strokeWidth * 2f else 0f
    if (shadowBlur > 0f) {
      val shadowGrow = shadowBlur * 1.5f + maxOf(Math.abs(shadowDx), Math.abs(shadowDy)) + grow
      grow = maxOf(grow, shadowGrow)
    }
    bounds.inset(-grow - 1f, -grow - 1f)
  }

  private fun prepare(paint: Paint) {
    paint.reset()
    paint.isAntiAlias = true
  }

  private fun blurFilter(sigma: Float): MaskFilter {
    val key = sigma.toRawBits()
    for (k in 0 until BLUR_CACHE) {
      val cached = blurs[k]
      if (cached != null && blurKeys[k] == key) {
        return cached
      }
    }
    // BlurMaskFilter maps a radius to sigma = 0.57735 * radius + 0.5.
    val radius = maxOf((sigma - 0.5f) / 0.57735f, 0.01f)
    val filter = BlurMaskFilter(radius, BlurMaskFilter.Blur.NORMAL)
    blurs[blurNext] = filter
    blurKeys[blurNext] = key
    blurNext = (blurNext + 1) % BLUR_CACHE
    return filter
  }

  private fun setBlend(paint: Paint, mode: Int) {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
      Api29.setBlend(paint, mode)
      return
    }
    if (mode == 0) {
      paint.xfermode = null
      return
    }
    var xfer = xfermodes[mode]
    if (xfer == null) {
      xfer =
          PorterDuffXfermode(
              when (mode) {
                1 -> PorterDuff.Mode.ADD
                2 -> PorterDuff.Mode.SCREEN
                else -> PorterDuff.Mode.MULTIPLY
              })
      xfermodes[mode] = xfer
    }
    paint.xfermode = xfer
  }

  private object Api29 {
    fun setBlend(paint: Paint, mode: Int) {
      paint.blendMode =
          when (mode) {
            1 -> BlendMode.PLUS
            2 -> BlendMode.SCREEN
            3 -> BlendMode.MULTIPLY
            else -> null
          }
    }
  }

  /** Moves `p` past the paint block at `p` (kind, then its payload) and leaves its length in `paintLength`. */
  private fun skipPaint(): Boolean {
    if (!has(1)) return false
    val at = p
    val total =
        when (f[p].toInt()) {
          0 -> 1
          1 -> 5
          2 -> {
            if (!has(6)) return false
            val n = f[p + 5].toInt()
            if (n < 0 || n > MAX_STOPS) return false
            6 + 5 * n
          }
          3,
          4 -> {
            if (!has(5)) return false
            val n = f[p + 4].toInt()
            if (n < 0 || n > MAX_STOPS) return false
            5 + 5 * n
          }
          else -> return false
        }
    if (!has(total)) return false
    p = at + total
    paintLength = total
    return true
  }

  /** Configures `paint` with the paint block at `at`; false when it draws nothing. */
  private fun applyPaint(paint: Paint, at: Int, alpha: Float): Boolean {
    val kind = f[at].toInt()
    if (kind == 1) {
      paint.color = withAlpha(argb(f[at + 1], f[at + 2], f[at + 3], f[at + 4]), alpha)
      return true
    }
    val stopsAt: Int
    val n: Int
    when (kind) {
      2 -> {
        n = f[at + 5].toInt()
        stopsAt = at + 6
      }
      3,
      4 -> {
        n = f[at + 4].toInt()
        stopsAt = at + 5
      }
      else -> return false
    }
    if (n <= 0) return false
    if (n == 1) {
      paint.color = withAlpha(stopColor(stopsAt), alpha)
      return true
    }
    val length = (if (kind == 2) 6 else 5) + 5 * n
    val shader = shaderAt(at, length, kind, stopsAt, n) ?: return false
    paint.shader = shader
    paint.alpha = (alpha * 255f + 0.5f).toInt()
    return true
  }

  private fun stopColor(stop: Int) = argb(f[stop + 1], f[stop + 2], f[stop + 3], f[stop + 4])

  private fun shaderAt(at: Int, length: Int, kind: Int, stopsAt: Int, n: Int): Shader? {
    var hash = kind
    for (k in 0 until length) {
      hash = hash * 31 + f[at + k].toRawBits()
    }
    for (entry in shaders) {
      if (entry.hash == hash && entry.length == length && entry.shader != null && sameKey(entry, at, length)) {
        return entry.shader
      }
    }
    if (colors.size < n) {
      colors = IntArray(n * 2)
      positions = FloatArray(n * 2)
    }
    var last = 0f
    for (k in 0 until n) {
      val stop = stopsAt + 5 * k
      last = maxOf(last, clamp01(f[stop]))
      positions[k] = last
      colors[k] = stopColor(stop)
    }
    val shader: Shader? =
        when (kind) {
          2 ->
              LinearGradient(
                  f[at + 1], f[at + 2], f[at + 3], f[at + 4], colors.copyOf(n), positions.copyOf(n), Shader.TileMode.CLAMP)
          3 -> {
            val radius = f[at + 3]
            if (radius > 0f) {
              RadialGradient(f[at + 1], f[at + 2], radius, colors.copyOf(n), positions.copyOf(n), Shader.TileMode.CLAMP)
            } else {
              null
            }
          }
          else -> {
            val gradient = SweepGradient(f[at + 1], f[at + 2], colors.copyOf(n), positions.copyOf(n))
            matrix.setRotate(f[at + 3], f[at + 1], f[at + 2])
            gradient.setLocalMatrix(matrix)
            gradient
          }
        }
    val entry = shaders[shaderNext]
    shaderNext = (shaderNext + 1) % SHADER_CACHE
    if (entry.key.size < length) {
      entry.key = FloatArray(length)
    }
    System.arraycopy(f, at, entry.key, 0, length)
    entry.length = length
    entry.hash = hash
    entry.shader = shader
    return shader
  }

  private fun sameKey(entry: ShaderEntry, at: Int, length: Int): Boolean {
    val key = entry.key
    for (k in 0 until length) {
      if (key[k].toRawBits() != f[at + k].toRawBits()) return false
    }
    return true
  }

  internal companion object {
    /** The renderer of every view's draw: it keeps nothing between draws except caches, and draws run one at a time on the UI thread. */
    @JvmField val shared = LoomPaintRenderer()

    /** The app's assets, for the fonts it bundles. */
    @Volatile @JvmField var assets: AssetManager? = null

    const val HEADER = 12
    const val BLEED_T = 1
    const val BLEED_R = 2
    const val BLEED_B = 3
    const val BLEED_L = 4
    const val MAX_BLEED = 1024f

    /** The usable float count of `frame[0, count)`: its header's total, or 0 when the header is not a v1 frame. */
    fun total(frame: FloatArray, count: Int): Int {
      val n = minOf(count, frame.size)
      if (n < HEADER || frame[0] != 1f) return 0
      val total = frame[6]
      return if (total >= HEADER && total <= n) total.toInt() else 0
    }

    /** The index where the section drawn after the children starts, within `[HEADER, total]`. */
    fun aboveStart(frame: FloatArray, total: Int): Int {
      val at = frame[5]
      return if (at >= HEADER && at <= total) at.toInt() else total
    }

    /** One side of the header's bleed in points, clamped to `[0, MAX_BLEED]`. */
    fun bleed(frame: FloatArray, side: Int): Float {
      val v = frame[side]
      return if (v > 0f) minOf(v, MAX_BLEED) else 0f
    }

    const val OP_RRECT = 1
    const val OP_CIRCLE = 2
    const val OP_OVAL = 3
    const val OP_LINE = 4
    const val OP_ARC = 5
    const val OP_PATH = 6
    const val OP_TEXT = 7
    const val TEXT_CACHE = 48
    const val OP_PUSH = 10
    const val OP_POP = 11
    const val OP_CLIP = 12

    private const val SHADER_CACHE = 24
    private const val BLUR_CACHE = 8
    private const val MAX_STOPS = 256
    private const val MAX_SIGMA = 500f
    private val EMPTY = FloatArray(0)

    fun clamp01(v: Float): Float = if (v > 0f) (if (v < 1f) v else 1f) else 0f

    fun argb(r: Float, g: Float, b: Float, a: Float): Int =
        ((a.chan() shl 24) or (r.chan() shl 16) or (g.chan() shl 8) or b.chan())

    private fun Float.chan(): Int = (clamp01(this) * 255f + 0.5f).toInt()

    fun withAlpha(color: Int, alpha: Float): Int {
      val a = ((color ushr 24) * alpha + 0.5f).toInt()
      return (a shl 24) or (color and 0xFFFFFF)
    }
  }
}
