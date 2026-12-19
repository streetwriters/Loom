/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.view.paint

import android.graphics.Bitmap
import android.graphics.Canvas
import java.util.Random
import org.assertj.core.api.Assertions.assertThat
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class LoomPaintRendererTest {
  /** A v1 frame: a gradient round rect with a shadow and a stroke, a clipped group and a path. */
  private fun frame(): FloatArray {
    val body =
        floatArrayOf(
            1f, 0f, 0f, 100f, 50f, 8f, 8f, 8f, 8f, // rrect
            1f, 0f, // opacity, blend
            2f, 0f, 0f, 100f, 50f, 2f, 0f, 1f, 0f, 0f, 1f, 1f, 0f, 0f, 1f, 1f, // linear fill
            2f, 1f, 1f, 1f, 3f, 0.3f, 0.7f, 0.2f, 1f, 1f, 5f, 0f, 0f, 1f, 1f, // stroke
            6f, 0f, 0f, 1f, 1f, 1f, 5f, 10f, 10f, 4f, 11f, 0f, 0f, 1f, 1f, 1f, // pop-ish padding
        )
    val header = floatArrayOf(1f, 0f, 0f, 0f, 0f, 0f, 0f)
    val all = header + body
    all[5] = all.size.toFloat()
    all[6] = all.size.toFloat()
    return all
  }

  @Test
  fun readsHeaders() {
    val f = frame()
    assertThat(LoomPaintRenderer.total(f, f.size)).isEqualTo(f.size)
    assertThat(LoomPaintRenderer.total(f, f.size - 1)).isEqualTo(0)
    assertThat(LoomPaintRenderer.total(f, 3)).isEqualTo(0)
    f[0] = 2f
    assertThat(LoomPaintRenderer.total(f, f.size)).isEqualTo(0)
    f[0] = 1f
    f[5] = 9999f
    assertThat(LoomPaintRenderer.aboveStart(f, f.size)).isEqualTo(f.size)
  }

  @Test
  fun neverReadsPastTheFrame() {
    val canvas = Canvas(Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888))
    val renderer = LoomPaintRenderer()
    val f = frame()
    val saves = canvas.saveCount
    for (count in 0..f.size) {
      renderer.draw(canvas, f, count, LoomPaintRenderer.HEADER, count, 2f)
      assertThat(canvas.saveCount).isEqualTo(saves)
    }
    val random = Random(7)
    val garbage = FloatArray(400)
    for (round in 0 until 200) {
      for (i in garbage.indices) {
        garbage[i] =
            when (random.nextInt(6)) {
              0 -> Float.NaN
              1 -> Float.POSITIVE_INFINITY
              2 -> random.nextInt(14).toFloat()
              3 -> -random.nextFloat() * 1e9f
              else -> random.nextFloat() * 100f
            }
      }
      renderer.draw(canvas, garbage, garbage.size, 0, garbage.size, 1f)
      assertThat(canvas.saveCount).isEqualTo(saves)
    }
  }
}
