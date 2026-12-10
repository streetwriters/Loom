/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.view.paint

import android.graphics.Canvas
import android.os.Build
import android.view.View
import android.view.ViewGroup
import com.facebook.react.fabric.LoomPaintHost
import com.facebook.react.views.view.LoomViewDecoration

/** The `paint` and `warp` state of one view, shared by every view class that supports them. */
public class LoomPaintState(private val view: View) : LoomViewDecoration {
  private companion object {
    const val CURL = 7
  }

  private var layer: LoomPaintLayer? = null
  private var warp: LoomWarpEffect? = null
  private var curl: LoomCurl? = null
  private val warpValues = FloatArray(LoomPaintHost.WARP_FLOATS)
  private var warpTouch = false

  override val decorating: Boolean
    get() = layer != null

  /** The view is drawn bent by `warp.curl`. */
  override val replacesDraw: Boolean
    get() = curl != null

  /** Only the curl moves: the picture it bends is unchanged, so it needs no redraw of the view itself. */
  override val movesAlone: Boolean
    get() = curl != null && layer?.moves != true

  override fun contentChanged() {
    curl?.contentChanged()
  }

  /** Draws the view bent; `content` draws it flat. */
  override fun drawReplacing(canvas: Canvas, content: (Canvas) -> Unit) {
    val current = curl
    if (current == null) {
      content(canvas)
    } else {
      current.draw(canvas, content)
    }
  }

  override fun reset() {
    layer = null
  }

  /** C++ changed the view's `paint`: adds or drops its draw state and redraws. */
  override fun propsChanged() {
    frame()
    val id = view.id
    if (!LoomPaintHost.has(id)) {
      if (layer != null) {
        layer = null
        LoomPaintHost.untrack(view)
        view.invalidate()
      }
      // A warp alone has no draw state, but may read the touch.
      val wantsWarpTouch = LoomPaintHost.hasWarp(id) && LoomPaintHost.wantsTouch(id)
      if (wantsWarpTouch != warpTouch) {
        warpTouch = wantsWarpTouch
        LoomPaintHost.setWantsTouch(view, wantsWarpTouch)
      }
      return
    }
    var current = layer
    if (current == null) {
      current = LoomPaintLayer()
      layer = current
      LoomPaintHost.track(view)
      view.setWillNotDraw(false)
    }
    val wants = LoomPaintHost.wantsTouch(id)
    if (wants != current.wantsTouch) {
      current.wantsTouch = wants
      LoomPaintHost.setWantsTouch(view, wants)
    }
    view.invalidate()
  }

  /** Writes this frame's `warp` values into the shader, or drops the effect when the prop is gone. */
  override fun frame() {
    if (!LoomPaintHost.hasWarp(view.id)) {
      dropWarp()
      return
    }
    if (view.width == 0 || view.height == 0 || !LoomPaintHost.warp(view, warpValues)) {
      return
    }
    if (warpValues[0].toInt() == CURL) {
      if (warp != null) {
        warp = null
        view.setRenderEffect(null)
      }
      var current = curl
      if (current == null) {
        current = LoomCurl(view)
        curl = current
        view.setWillNotDraw(false)
        allowBleed()
        view.invalidate()
      }
      if (current.update(warpValues)) {
        view.invalidate()
      }
      return
    }
    if (curl != null) {
      dropCurl()
    }
    if (Build.VERSION.SDK_INT < 33) {
      return
    }
    var effect = warp
    if (effect == null) {
      effect = LoomWarpEffect()
      warp = effect
    }
    effect.update(view, warpValues)
  }

  private fun dropWarp() {
    if (warp != null) {
      warp = null
      view.setRenderEffect(null)
    }
    if (curl != null) {
      dropCurl()
    }
  }

  private fun dropCurl() {
    curl?.release()
    curl = null
    view.invalidate()
  }

  /** The curl draws past the view's box: its ancestors must not clip their children to theirs. */
  private fun allowBleed() {
    var parent = view.parent
    while (parent is ViewGroup) {
      if (parent.clipChildren) {
        parent.clipChildren = false
      }
      parent = parent.parent
    }
  }

  /** A scale transform on this view or an ancestor changed: the static texture may need another resolution. */
  override fun scaleChanged() {
    if (layer != null) {
      view.invalidate()
    }
  }

  override fun sized() {
    if (LoomPaintHost.seen) {
      frame()
    }
  }

  override fun attached() {
    if (!LoomPaintHost.seen) {
      return
    }
    val current = layer
    if (current != null) {
      current.attached()
    } else if (LoomPaintHost.has(view.id) || LoomPaintHost.hasWarp(view.id)) {
      propsChanged()
    }
  }

  override fun detached() {
    curl?.release()
    if (layer != null || warpTouch) {
      layer = null
      warpTouch = false
      LoomPaintHost.untrack(view)
    }
  }

  /** Draws the section behind the view's content; false when it has no paint. `scrolls`: pinned to a scrolled view's box. */
  override fun drawBelow(canvas: Canvas, scrolls: Boolean): Boolean {
    val current = layer ?: return false
    val token = canvas.save()
    if (scrolls) {
      canvas.translate(view.scrollX.toFloat(), view.scrollY.toFloat())
    }
    current.drawBelow(view, canvas)
    canvas.restoreToCount(token)
    return true
  }

  override fun drawAbove(canvas: Canvas, scrolls: Boolean) {
    val current = layer ?: return
    val token = canvas.save()
    if (scrolls) {
      canvas.translate(view.scrollX.toFloat(), view.scrollY.toFloat())
    }
    current.drawAbove(view, canvas)
    canvas.restoreToCount(token)
  }
}
