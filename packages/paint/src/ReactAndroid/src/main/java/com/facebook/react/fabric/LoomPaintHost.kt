/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric

import android.content.Context
import android.graphics.Matrix
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Choreographer
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import com.facebook.proguard.annotations.DoNotStripAny
import com.facebook.react.shell.LoomViews
import com.facebook.react.views.view.paint.LoomPaintLayer
import com.facebook.react.views.view.paint.LoomPaintExport
import com.facebook.react.views.view.LoomDecoratedView
import java.lang.ref.WeakReference
import java.util.concurrent.Executors

/**
 * The platform side of `LoomPaint`: views with a `paint` prop pull their frames from C++, C++ invalidates them, a
 * frame loop runs while some paint animates, root touches are reported to the views that read touch values, and
 * images are exported off the UI thread. Nothing here runs until a program is first set.
 */
@DoNotStripAny
internal object LoomPaintHost {
  @JvmStatic private external fun nativeInstall()

  @JvmStatic private external fun nativeHas(tag: Int): Boolean

  @JvmStatic private external fun nativeHasWarp(tag: Int): Boolean

  @JvmStatic private external fun nativeFrameDue(tag: Int, now: Double): Boolean

  @JvmStatic private external fun nativeWarp(tag: Int, now: Double, width: Double, height: Double, out: FloatArray): Boolean

  @JvmStatic private external fun nativeFrame(tag: Int, now: Double, width: Double, height: Double, out: FloatArray): Int

  @JvmStatic private external fun nativeFrameRest(out: FloatArray)

  @JvmStatic private external fun nativeWantsTouch(tag: Int): Boolean

  @JvmStatic private external fun nativeTouched(tag: Int, phase: Int, x: Double, y: Double, now: Double)

  @JvmStatic private external fun nativeAnimating(out: IntArray): Int

  @JvmStatic private external fun nativeExportDone(id: Long, ok: Boolean, text: String)

  @JvmStatic private external fun nativeMotion(channel: Int, value: Double)

  /** Set when C++ first reports a paint change: views check for a program when they attach only after this. */
  @Volatile @JvmField var seen = false

  private val main = Handler(Looper.getMainLooper())
  private var appContext: Context? = null
  private var installed = false

  /** The one clock for drawing, touches and the frame loop. */
  @JvmStatic fun now(): Double = SystemClock.uptimeMillis() / 1000.0

  /** UI thread, when the React host resumes with the native libraries loaded. */
  @JvmStatic
  fun install(context: Context?) {
    if (context != null) {
      appContext = context.applicationContext
    }
    if (installed) {
      return
    }
    try {
      nativeInstall()
      installed = true
    } catch (ignored: UnsatisfiedLinkError) {
      // a build without the Loom renderer
    }
  }

  @JvmStatic fun has(tag: Int): Boolean = installed && nativeHas(tag)

  @JvmStatic fun wantsTouch(tag: Int): Boolean = nativeWantsTouch(tag)

  @JvmStatic fun hasWarp(tag: Int): Boolean = installed && nativeHasWarp(tag)

  /** Fills `out` with the view's warp (`[kind, args..., width, height]`, sized in points); false when it has none. */
  @JvmStatic
  fun warp(view: View, out: FloatArray): Boolean {
    val density = view.resources.displayMetrics.density.toDouble()
    return nativeWarp(view.id, now(), view.width / density, view.height / density, out)
  }

  const val WARP_FLOATS = 11

  /**
   * Fills `layer.frame` with the view's frame at the size the view is drawn at (which can trail the laid-out size
   * while a mount is pending) and returns its float count (0 for none).
   */
  @JvmStatic
  fun frame(view: View, layer: LoomPaintLayer): Int {
    val density = view.resources.displayMetrics.density.toDouble()
    val n = nativeFrame(view.id, now(), view.width / density, view.height / density, layer.frame)
    if (n < 0) {
      layer.frame = FloatArray(-n + FRAME_SLACK)
      nativeFrameRest(layer.frame)
      return -n
    }
    return n
  }

  private const val FRAME_SLACK = 64

  // Invalidation: any thread, drained once per posted task on the UI thread.
  private val pending = IntArray(256)
  private var pendingOverflow = false
  private var pendingCount = 0
  private val lock = Any()
  private var drainPosted = false
  private val drained = IntArray(pending.size)

  /** Native: a view's paint changed (any thread). */
  @JvmStatic
  private fun onInvalidate(tag: Int) {
    seen = true
    synchronized(lock) {
      if (pendingCount < pending.size) {
        pending[pendingCount++] = tag
      } else {
        pendingOverflow = true
      }
      if (drainPosted) {
        return
      }
      drainPosted = true
    }
    main.post(drain)
  }

  private val drain = Runnable {
    var n: Int
    var overflow: Boolean
    synchronized(lock) {
      n = pendingCount
      overflow = pendingOverflow
      System.arraycopy(pending, 0, drained, 0, n)
      pendingCount = 0
      pendingOverflow = false
      drainPosted = false
    }
    for (i in 0 until n) {
      (LoomViews.viewFor(drained[i]) as? LoomDecoratedView)?.decoration?.propsChanged()
    }
    if (overflow) {
      // More changes than fit: every painted view redraws.
      for (view in painted.keys.toList()) {
        view.invalidate()
      }
    }
  }

  /** The views with a program, to redraw them when the queue overflows. */
  private val painted = java.util.WeakHashMap<View, Boolean>()

  @JvmStatic
  fun track(view: View) {
    painted[view] = true
  }

  @JvmStatic
  fun untrack(view: View) {
    painted.remove(view)
    if (touchViews.isNotEmpty()) {
      touchViews.removeAll { val v = it.get(); v == null || v === view }
    }
    if (activeTouches.isNotEmpty()) {
      activeTouches.removeAll { it.get() === view }
    }
  }

  /** `view`'s scale changed: it and the painted views inside it redraw to make their textures at the new scale. */
  @JvmStatic
  fun scaleChanged(view: View) {
    if (painted.isEmpty()) {
      return
    }
    for (v in painted.keys.toList()) {
      var p: View? = v
      while (p != null && p !== view) {
        p = p.parent as? View
      }
      if (p === view) {
        (v as? LoomDecoratedView)?.decoration?.scaleChanged()
      }
    }
  }

  private val visibleRect = android.graphics.Rect()

  /** Whether any part of the view shows: attached, visible, and inside what its scrolling parents clip to. */
  private fun onScreen(view: View): Boolean = view.isShown && view.getGlobalVisibleRect(visibleRect)

  // The frame loop.
  private var looping = false
  private var animating = IntArray(16)

  /** Native: a tag started animating (any thread). Idempotent. */
  @JvmStatic
  private fun onClockDriver() {
    main.post {
      if (!looping) {
        looping = true
        Choreographer.getInstance().postFrameCallback(frameCallback)
      }
    }
  }

  private val frameCallback =
      object : Choreographer.FrameCallback {
        override fun doFrame(frameTimeNanos: Long) {
          var n = nativeAnimating(animating)
          if (n > animating.size) {
            animating = IntArray(n * 2)
            n = nativeAnimating(animating)
          }
          if (n <= 0) {
            looping = false
            return
          }
          val at = now()
          for (i in 0 until minOf(n, animating.size)) {
            val view = LoomViews.viewFor(animating[i]) ?: continue
            // A view that is off screen, or that asked for fewer frames per second, is left alone this frame.
            if (!onScreen(view) || !nativeFrameDue(animating[i], at)) {
              continue
            }
            val painted = view as? LoomDecoratedView
            painted?.decoration?.frame()
            if (painted == null || !painted.decoration.movesAlone) {
              view.invalidate()
            }
          }
          Choreographer.getInstance().postFrameCallback(this)
        }
      }

  // Touches: observed from the root's touch stream, which a view that does not consume never receives itself.
  private val touchViews = ArrayList<WeakReference<View>>()
  private val activeTouches = ArrayList<WeakReference<View>>()
  private val chain = ArrayList<View>()
  private val inverse = Matrix()
  private val point = FloatArray(2)
  private var lastTime = -1L
  private var lastAction = -1

  @JvmStatic
  fun setWantsTouch(view: View, wants: Boolean) {
    touchViews.removeAll { val v = it.get(); v == null || v === view }
    if (wants) {
      touchViews.add(WeakReference(view))
    }
  }

  /** Root touch stream (UI thread): reports phase and view-local point in dp, never consuming. */
  @JvmStatic
  fun rootTouch(root: ViewGroup, ev: MotionEvent) {
    if (touchViews.isEmpty() && activeTouches.isEmpty()) {
      return
    }
    val action = ev.actionMasked
    if (action == lastAction && ev.eventTime == lastTime) {
      return
    }
    lastAction = action
    lastTime = ev.eventTime
    val phase =
        when (action) {
          MotionEvent.ACTION_DOWN -> 0
          MotionEvent.ACTION_MOVE -> 1
          MotionEvent.ACTION_UP -> 2
          MotionEvent.ACTION_CANCEL -> 3
          else -> return
        }
    val at = now()
    if (phase == 0) {
      activeTouches.clear()
      for (ref in touchViews) {
        val view = ref.get() ?: continue
        if (!view.isShown || !toLocal(root, view, ev.x, ev.y)) {
          continue
        }
        if (point[0] >= 0 && point[1] >= 0 && point[0] <= view.width && point[1] <= view.height) {
          activeTouches.add(ref)
        }
      }
    }
    var i = 0
    while (i < activeTouches.size) {
      val view = activeTouches[i].get()
      if (view != null && toLocal(root, view, ev.x, ev.y)) {
        val d = view.resources.displayMetrics.density
        nativeTouched(view.id, phase, (point[0] / d).toDouble(), (point[1] / d).toDouble(), at)
      }
      i++
    }
    if (phase >= 2) {
      activeTouches.clear()
    }
  }

  /** Maps a point in `root` to `view`'s own pixels into [point], through scroll offsets and view matrices. */
  private fun toLocal(root: ViewGroup, view: View, x: Float, y: Float): Boolean {
    chain.clear()
    var v: View = view
    while (v !== root) {
      chain.add(v)
      v = v.parent as? View ?: return false
    }
    point[0] = x
    point[1] = y
    for (k in chain.indices.reversed()) {
      val child = chain[k]
      val parent = child.parent as View
      point[0] += parent.scrollX - child.left
      point[1] += parent.scrollY - child.top
      if (!child.matrix.isIdentity) {
        child.matrix.invert(inverse)
        inverse.mapPoints(point)
      }
    }
    chain.clear()
    return true
  }

  // Motion sensors: opt in from JavaScript, off again when the last reader goes.
  private var motion: LoomMotion? = null

  /** Native: the first reader of motion values arrived (true) or the last one left (false). */
  @JvmStatic
  private fun onMotion(on: Boolean) {
    main.post {
      if (on) {
        val context = appContext ?: return@post
        if (motion == null) {
          motion = LoomMotion(context) { channel, value -> nativeMotion(channel, value) }
        }
        motion?.start()
      } else {
        motion?.stop()
      }
    }
  }

  // Export.
  private val exporter by lazy { Executors.newSingleThreadExecutor { Thread(it, "LoomPaintExport") } }

  /** Native: render a frame into an image file (any thread). */
  @JvmStatic
  private fun onExport(id: Long, frame: FloatArray, width: Int, height: Int, scale: Double, format: String, quality: Double) {
    val context = appContext
    exporter.execute {
      try {
        if (context == null) {
          throw IllegalStateException("no application context")
        }
        val uri = LoomPaintExport.render(context, frame, width, height, scale, format, quality)
        nativeExportDone(id, true, uri)
      } catch (t: Throwable) {
        nativeExportDone(id, false, t.message ?: t.javaClass.simpleName)
      }
    }
  }
}
