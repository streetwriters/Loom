/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.view.paint

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.net.Uri
import java.io.File

/** Renders a `paint` frame offscreen into an image file. */
internal object LoomPaintExport {
  private const val MAX_PIXELS = 64L * 1024 * 1024

  /** Both sections of `frame` at `scale` into a PNG or JPEG in the cache directory, bleed included; a file uri. */
  fun render(context: Context, frame: FloatArray, width: Int, height: Int, scale: Double, format: String, quality: Double): String {
    val total = LoomPaintRenderer.total(frame, frame.size)
    if (total == 0) {
      throw IllegalArgumentException("invalid frame")
    }
    val s = if (scale > 0 && scale.isFinite()) scale else 1.0
    val left = LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_L)
    val top = LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_T)
    val w = Math.round((width + left + LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_R)) * s).toInt()
    val h = Math.round((height + top + LoomPaintRenderer.bleed(frame, LoomPaintRenderer.BLEED_B)) * s).toInt()
    if (w <= 0 || h <= 0 || w.toLong() * h > MAX_PIXELS) {
      throw IllegalArgumentException("invalid image size ${w}x$h")
    }
    val jpeg = format == "jpeg"
    val bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
    try {
      val canvas = Canvas(bitmap)
      if (jpeg) {
        canvas.drawColor(Color.WHITE)
      }
      canvas.translate((left * s).toFloat(), (top * s).toFloat())
      LoomPaintRenderer().draw(canvas, frame, total, LoomPaintRenderer.HEADER, total, s.toFloat())
      val file = File(context.cacheDir, "loom-paint-${System.nanoTime()}.${if (jpeg) "jpg" else "png"}")
      file.outputStream().use {
        val q = (quality.coerceIn(0.0, 1.0) * 100).toInt()
        if (!bitmap.compress(if (jpeg) Bitmap.CompressFormat.JPEG else Bitmap.CompressFormat.PNG, q, it)) {
          throw java.io.IOException("image encoding failed")
        }
      }
      return Uri.fromFile(file).toString()
    } finally {
      bitmap.recycle()
    }
  }
}
