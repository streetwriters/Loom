/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.view.paint

import android.graphics.Canvas
import android.graphics.RenderNode
import android.os.Build
import android.view.View
import android.view.ViewGroup
import com.facebook.react.fabric.LoomPaintHost

/**
 * The `paint` state of one view: the frame pulled from C++ for the current draw and the renderer that draws its two
 * sections around the view's children. A view without a program has none of this.
 */
internal class LoomPaintLayer {
  @JvmField var frame = FloatArray(512)
  @JvmField var wantsTouch = false

  /** Whether some of the last frame's shapes change from frame to frame (they are not all in the recorded runs). */
  @JvmField var moves = true

  private val renderer = LoomPaintRenderer.shared
  private var total = 0
  private var above = 0
  private var unclipped = false
  private var belowRunStart = 0
  private var belowRunEnd = 0
  private var aboveRunStart = 0
  private var aboveRunEnd = 0
  private val belowCache = StaticSection()
  private val aboveCache = StaticSection()

  fun attached() {
    unclipped = false
  }

  /** Pulls the frame and draws the section behind the children. */
  fun drawBelow(view: View, canvas: Canvas) {
    total = LoomPaintRenderer.total(frame, LoomPaintHost.frame(view, this))
    if (total == 0) {
      return
    }
    above = LoomPaintRenderer.aboveStart(frame, total)
    belowRunStart = clampTo(frame[7], LoomPaintRenderer.HEADER, above)
    belowRunEnd = maxOf(belowRunStart, clampTo(frame[8], LoomPaintRenderer.HEADER, above))
    aboveRunStart = clampTo(frame[9], above, total)
    aboveRunEnd = maxOf(aboveRunStart, clampTo(frame[10], above, total))
    moves = (belowRunEnd - belowRunStart) + (aboveRunEnd - aboveRunStart) < total - LoomPaintRenderer.HEADER
    if (!unclipped) {
      allowBleed(view)
    }
    drawSection(view, canvas, LoomPaintRenderer.HEADER, above, belowRunStart, belowRunEnd, belowCache)
  }

  /** Draws the section in front of the children from the frame `drawBelow` pulled. */
  fun drawAbove(view: View, canvas: Canvas) {
    if (above < total) {
      drawSection(view, canvas, above, total, aboveRunStart, aboveRunEnd, aboveCache)
    }
  }

  private fun clampTo(at: Float, from: Int, to: Int): Int = if (at >= from && at <= to) at.toInt() else from

  /**
   * Draws `frame[from, to)` clipped to the view's box grown by the header's bleed. The ops of `[runStart, runEnd)`
   * never change while the program does, so they are recorded once into a render node and replayed in their place,
   * which leaves only the moving ops to turn into draw calls each frame.
   */
  private fun drawSection(view: View, canvas: Canvas, from: Int, to: Int, runStart: Int, runEnd: Int, cache: StaticSection) {
    val density = view.resources.displayMetrics.density
    val left = LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_L) * density
    val top = LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_T) * density
    val right = LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_R) * density
    val bottom = LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_B) * density
    val token = canvas.save()
    canvas.clipRect(-left, -top, view.width + right, view.height + bottom)
    if (runEnd > runStart && canvas.isHardwareAccelerated && Build.VERSION.SDK_INT >= 29) {
      val w = Math.ceil((view.width + left + right).toDouble()).toInt()
      val h = Math.ceil((view.height + top + bottom).toDouble()).toInt()
      if (w > 0 && h > 0) {
        val program = frame[11]
        val scale = textureScale(view, cache)
        if (!cache.matches(program, runStart, runEnd, w, h, density, left, top, scale)) {
          val node = SharedRuns.get(program, runStart, runEnd, w, h, density, left, top, scale) {
            val tw = Math.ceil(w * scale.toDouble()).toInt()
            val th = Math.ceil(h * scale.toDouble()).toInt()
            RenderNode("loom-paint-static").also { node ->
              node.setPosition(0, 0, tw, th)
              // Rasterized once into a texture and composited, not re-issued as draw commands every frame.
              node.setUseCompositingLayer(tw.toLong() * th <= MAX_LAYER_PIXELS, null)
              val rec = node.beginRecording(tw, th)
              rec.scale(scale, scale)
              rec.translate(left, top)
              renderer.draw(rec, frame, total, runStart, runEnd, density)
              node.endRecording()
            }
          }
          cache.node = node
          cache.remember(program, runStart, runEnd, w, h, density, left, top, scale)
        }
        renderer.draw(canvas, frame, total, from, runStart, density)
        canvas.save()
        canvas.translate(-left, -top)
        canvas.scale(1f / scale, 1f / scale)
        canvas.drawRenderNode(cache.node!!)
        canvas.restore()
        renderer.draw(canvas, frame, total, runEnd, to, density)
        canvas.restoreToCount(token)
        return
      }
    }
    renderer.draw(canvas, frame, total, from, to, density)
    canvas.restoreToCount(token)
  }

  /**
   * The resolution of the static texture: the view's on-screen scale (its own and its ancestors' scale transforms),
   * so a pinched or zoomed view stays sharp. A texture is kept while the scale stays between 1x and 2x of it, so a
   * gesture rebuilds it a few times, not every frame.
   */
  private fun textureScale(view: View, cache: StaticSection): Float {
    var s = 1f
    var v: View? = view
    while (v != null) {
      s *= Math.max(Math.abs(v.scaleX), Math.abs(v.scaleY))
      v = v.parent as? View
    }
    val need = s.coerceIn(1f, MAX_TEXTURE_SCALE)
    val have = cache.scale
    return if (have >= need && have <= need * 2f) have else Math.ceil(need * 2.0).toFloat() / 2f
  }

  /** What a recorded static run was drawn for; it is drawn again when any of it differs. */
  private class StaticSection {
    var node: RenderNode? = null
    private var program = -1f
    private var from = -1
    private var end = -1
    private var w = 0
    private var h = 0
    private var density = 0f
    private var left = 0f
    private var top = 0f
    var scale = 1f
      private set

    fun matches(program: Float, from: Int, end: Int, w: Int, h: Int, density: Float, left: Float, top: Float, scale: Float) =
        node?.hasDisplayList() == true && this.scale == scale && this.program == program && this.from == from && this.end == end && this.w == w && this.h == h &&
            this.density == density && this.left == left && this.top == top

    fun remember(program: Float, from: Int, end: Int, w: Int, h: Int, density: Float, left: Float, top: Float, scale: Float) {
      this.scale = scale
      this.program = program
      this.from = from
      this.end = end
      this.w = w
      this.h = h
      this.density = density
      this.left = left
      this.top = top
    }
  }

  /** The paint draws past the view's box: the view and its ancestors must not clip their children to theirs. */
  private fun allowBleed(view: View) {
    val bleeds =
        LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_T) > 0f ||
            LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_R) > 0f ||
            LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_B) > 0f ||
            LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_L) > 0f
    if (!bleeds) {
      return
    }
    unclipped = true
    (view as? ViewGroup)?.clipToPadding = false
    var parent = view.parent
    while (parent is ViewGroup) {
      if (parent.clipChildren) {
        parent.clipChildren = false
      }
      parent = parent.parent
    }
    view.postInvalidate()
  }
}

private const val MAX_LAYER_PIXELS = 2_000_000L

private const val MAX_TEXTURE_SCALE = 4f

/** Layer texture memory kept across views, in pixels (4 bytes each); the least recently used runs give theirs back. */
private const val LAYER_BUDGET_PIXELS = 8_000_000L

/** Recorded static runs shared by every view that draws the same program at the same size. */
private object SharedRuns {
  private data class Key(
      val program: Float, val from: Int, val end: Int, val w: Int, val h: Int,
      val density: Float, val left: Float, val top: Float, val scale: Float,
  )

  private class Entry(val node: RenderNode, val pixels: Long)

  private val nodes = LinkedHashMap<Key, Entry>(64, 0.75f, true)
  private var pixels = 0L

  fun get(program: Float, from: Int, end: Int, w: Int, h: Int, density: Float, left: Float, top: Float, scale: Float, make: () -> RenderNode): RenderNode {
    val key = Key(program, from, end, w, h, density, left, top, scale)
    nodes[key]?.let {
      // A node nothing drew for a while can have been emptied; record it again.
      if (it.node.hasDisplayList()) {
        return it.node
      }
      nodes.remove(key)
      pixels -= it.pixels
    }
    val node = make()
    val pixelsOf = Math.ceil(w * scale.toDouble()).toLong() * Math.ceil(h * scale.toDouble()).toLong()
    val cost = if (pixelsOf <= MAX_LAYER_PIXELS) pixelsOf else 0L
    nodes[key] = Entry(node, cost)
    pixels += cost
    val it = nodes.entries.iterator()
    while ((pixels > LAYER_BUDGET_PIXELS || nodes.size > 128) && it.hasNext()) {
      val eldest = it.next()
      if (eldest.value.node === node) {
        break
      }
      it.remove()
      pixels -= eldest.value.pixels
      // A view still drawing it falls back to replaying its commands.
      eldest.value.node.setUseCompositingLayer(false, null)
    }
    return node
  }
}
