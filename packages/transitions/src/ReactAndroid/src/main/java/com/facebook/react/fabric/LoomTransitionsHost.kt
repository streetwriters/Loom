/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric

import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.view.View
import com.facebook.proguard.annotations.DoNotStripAny
import com.facebook.react.shell.LoomViews
import java.lang.ref.WeakReference

/** The platform side of `<ViewTransition>`: pictures of the old views before a batch mounts, animation after it. */
@DoNotStripAny
internal object LoomTransitionsHost {
  @JvmStatic private external fun nativeInstall()

  private val main = Handler(Looper.getMainLooper())
  private var installed = false

  fun install() {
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

  /** A class's timing: entry `i` of the six-per-entry `timings` (seconds, then a cubic-bezier). */
  private class VtTiming(timings: DoubleArray, i: Int) {
    val durationMs = (timings[i * 6] * 1000).toLong()
    val delayMs = (timings[i * 6 + 1] * 1000).toLong()
    val interpolator =
        android.view.animation.PathInterpolator(
            timings[i * 6 + 2].toFloat(), timings[i * 6 + 3].toFloat(), timings[i * 6 + 4].toFloat(), timings[i * 6 + 5].toFloat())
  }

  private class VtOld(
      val name: String,
      val tag: Int,
      val rect: android.graphics.Rect,
      val bitmap: android.graphics.Bitmap?,
      val timing: VtTiming,
  )

  /** `host` is null when the batch only adds views. */
  private class VtCaptured(val olds: List<VtOld>, val host: WeakReference<View>?)

  private fun windowRect(view: View): android.graphics.Rect {
    val at = IntArray(2)
    view.getLocationInWindow(at)
    return android.graphics.Rect(at[0], at[1], at[0] + view.width, at[1] + view.height)
  }

  private fun reduceMotion(view: View): Boolean =
      try {
        Settings.Global.getFloat(view.context.contentResolver, Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f
      } catch (ignored: Throwable) {
        false
      }

  /** Native, UI thread, before the batch mounts: each old view's place in the window and a picture of it. */
  @JvmStatic
  fun onViewTransitionCapture(tags: IntArray, names: Array<String>, classes: Array<String>, timings: DoubleArray): Any? {
    val olds = ArrayList<VtOld>()
    var host: View? = null
    for (i in tags.indices) {
      if (classes[i] == "none") {
        continue
      }
      val view = LoomViews.viewFor(tags[i]) ?: continue
      if (!view.isAttachedToWindow || view.width <= 0 || view.height <= 0) {
        continue
      }
      if (host == null) {
        if (reduceMotion(view)) {
          return null
        }
        host = view.rootView
      }
      val bitmap =
          try {
            android.graphics.Bitmap.createBitmap(view.width, view.height, android.graphics.Bitmap.Config.ARGB_8888).also {
              view.draw(android.graphics.Canvas(it))
            }
          } catch (ignored: Throwable) {
            null
          }
      olds.add(VtOld(names[i], tags[i], windowRect(view), bitmap, VtTiming(timings, i)))
    }
    return VtCaptured(olds, host?.let { WeakReference(it) })
  }

  /** Native, after the batch mounted: moves, cross-fades, enters and exits (any thread). */
  @JvmStatic
  fun onViewTransitionAnimate(
      captured: Any?,
      tags: IntArray,
      names: Array<String>,
      classes: Array<String>,
      timings: DoubleArray,
  ) {
    val state = captured as? VtCaptured ?: return
    if (Looper.myLooper() == Looper.getMainLooper()) {
      // Right after the batch mounted, before the next frame draws the new layout.
      animateViewTransition(state, tags, names, classes, timings)
    } else {
      main.post { animateViewTransition(state, tags, names, classes, timings) }
    }
  }

  private fun overlayPicture(host: View, old: VtOld, to: android.graphics.Rect, timing: VtTiming) {
    val bitmap = old.bitmap ?: return
    val drawable = android.graphics.drawable.BitmapDrawable(host.resources, bitmap)
    drawable.bounds = old.rect
    host.overlay.add(drawable)
    val from = android.graphics.Rect(old.rect)
    val animator = android.animation.ValueAnimator.ofFloat(0f, 1f)
    animator.duration = timing.durationMs
    animator.startDelay = timing.delayMs
    animator.interpolator = timing.interpolator
    animator.addUpdateListener {
      val t = it.animatedValue as Float
      drawable.setBounds(
          (from.left + (to.left - from.left) * t).toInt(),
          (from.top + (to.top - from.top) * t).toInt(),
          (from.right + (to.right - from.right) * t).toInt(),
          (from.bottom + (to.bottom - from.bottom) * t).toInt(),
      )
      drawable.alpha = ((1 - t) * 255).toInt()
    }
    animator.addListener(
        object : android.animation.AnimatorListenerAdapter() {
          override fun onAnimationEnd(animation: android.animation.Animator) {
            host.overlay.remove(drawable)
          }
        })
    animator.start()
  }

  private fun animateViewTransition(
      state: VtCaptured,
      tags: IntArray,
      names: Array<String>,
      classes: Array<String>,
      timings: DoubleArray,
  ) {
    val host =
        if (state.host != null) {
          state.host.get() ?: return
        } else {
          val first = tags.asSequence().mapNotNull { LoomViews.viewFor(it) }.firstOrNull { it.isAttachedToWindow } ?: return
          if (reduceMotion(first)) {
            return
          }
          first.rootView
        }
    val byName = HashMap<String, VtOld>()
    for (old in state.olds) {
      byName[old.name] = old
    }
    for (i in tags.indices) {
      if (classes[i] == "none") {
        continue
      }
      val view = LoomViews.viewFor(tags[i]) ?: continue
      if (!view.isAttachedToWindow) {
        continue
      }
      val timing = VtTiming(timings, i)
      val old = byName.remove(names[i])
      if (old == null) {
        // Enter.
        val alpha = view.alpha
        view.alpha = 0f
        view.animate().alpha(alpha).setDuration(timing.durationMs).setStartDelay(timing.delayMs)
            .setInterpolator(timing.interpolator).start()
        continue
      }
      val next = windowRect(view)
      if (next == old.rect && old.tag == tags[i]) {
        continue
      }
      if (next.width() <= 0 || next.height() <= 0) {
        continue
      }
      // Update or share: the live view starts where the old one was (scaled around its center).
      val tx = view.translationX
      val ty = view.translationY
      val sx = view.scaleX
      val sy = view.scaleY
      view.translationX = tx + (old.rect.exactCenterX() - next.exactCenterX())
      view.translationY = ty + (old.rect.exactCenterY() - next.exactCenterY())
      view.scaleX = sx * old.rect.width() / next.width()
      view.scaleY = sy * old.rect.height() / next.height()
      view.animate().translationX(tx).translationY(ty).scaleX(sx).scaleY(sy)
          .setDuration(timing.durationMs).setStartDelay(timing.delayMs).setInterpolator(timing.interpolator).start()
      if (old.tag != tags[i] || old.rect.width() != next.width() || old.rect.height() != next.height()) {
        // A shared element (or a resized view): the old picture fades out along the same path over the new one.
        val alpha = view.alpha
        view.alpha = 0f
        view.animate().alpha(alpha)
        overlayPicture(host, old, next, timing)
      }
    }
    // Exits: names only on the old side.
    for (old in byName.values) {
      overlayPicture(host, old, old.rect, old.timing)
    }
  }
}
