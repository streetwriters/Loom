/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.view.paint

import android.graphics.RenderEffect
import android.graphics.RuntimeShader
import android.view.View
import androidx.annotation.RequiresApi

/**
 * The `warp` prop of a view: a shader over what the view and its children drew, fed each frame with the numbers C++
 * evaluated (`LoomPaint::warpFor`). Android 13+.
 */
@RequiresApi(33)
internal class LoomWarpEffect {
  private val shader = RuntimeShader(AGSL)

  fun update(view: View, values: FloatArray) {
    shader.setFloatUniform("kind", values[0])
    shader.setFloatUniform("a", values[1], values[2], values[3], values[4])
    shader.setFloatUniform("b", values[5], values[6], values[7], values[8])
    shader.setFloatUniform("scale", view.resources.displayMetrics.density)
    view.setRenderEffect(RenderEffect.createRuntimeShaderEffect(shader, "content"))
  }

  private companion object {
    // Coordinates are in pixels; the numbers are points, so they go through `scale`.
    const val AGSL =
        """
        uniform shader content;
        uniform float kind;
        uniform float4 a;
        uniform float4 b;
        uniform float scale;

        half4 main(float2 fc) {
          float2 q = fc / scale;
          float2 src = q;
          int k = int(kind + 0.5);
          if (k == 1) {
            float2 d = q - a.xy;
            float r = length(d);
            float fall = b.y > 0.0 ? clamp(1.0 - r / b.y, 0.0, 1.0) : 1.0;
            float2 dir = r > 0.001 ? d / r : float2(0.0);
            src = q + dir * sin(r * 6.2831853 / max(a.w, 1.0) - b.x) * a.z * fall;
          } else if (k == 2) {
            float ang = radians(a.w);
            float2 dir = float2(cos(ang), sin(ang));
            float2 perp = float2(-dir.y, dir.x);
            src = q + perp * sin(dot(q, dir) * 6.2831853 / max(a.y, 1.0) - a.z) * a.x;
          } else if (k == 3) {
            float2 d = q - a.xy;
            float r = length(d);
            if (r < a.z) {
              float t = r / a.z;
              src = a.xy + d * (1.0 - a.w * (1.0 - t) * (1.0 - t));
            }
          } else if (k == 4) {
            float2 d = q - a.xy;
            float r = length(d);
            if (r < a.z) {
              float f = 1.0 - r / a.z;
              float t = radians(a.w) * f * f;
              float c = cos(t);
              float s = sin(t);
              src = a.xy + float2(c * d.x - s * d.y, s * d.x + c * d.y);
            }
          } else if (k == 5) {
            float2 o = a.xy * scale;
            half4 r = content.eval(fc + o);
            half4 g = content.eval(fc);
            half4 bl = content.eval(fc - o);
            return half4(r.r, g.g, bl.b, max(r.a, max(g.a, bl.a)));
          } else if (k == 6) {
            float s = max(a.x, 1.0);
            src = (floor(q / s) + 0.5) * s;
          }
          return content.eval(src * scale);
        }
        """
  }
}
