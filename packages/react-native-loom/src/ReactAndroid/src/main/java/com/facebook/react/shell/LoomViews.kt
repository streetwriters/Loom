/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.shell

import android.view.View
import com.facebook.react.fabric.LoomPlatform
import com.facebook.react.fabric.mounting.LoomViewApplier

/** Loom's mounted views, for the libraries that register a [LoomAndroidFeature]. UI thread. */
public object LoomViews {
  /** The mounted view of a node, or null. */
  @JvmStatic public fun viewFor(tag: Int): View? = LoomPlatform.viewFor(tag)

  /** A view that scrolls by itself moved to an offset in pixels: scroll sources and measurements follow it. */
  @JvmStatic public fun scrolled(view: View, x: Int, y: Int): Unit = LoomPlatform.scrolled(view, x, y)

  /** The running cost of creating, patching and attaching a view, in microseconds, after each mounted batch. */
  @JvmStatic
  public fun addApplyCostListener(listener: (create: Float, patch: Float, attach: Float) -> Unit) {
    LoomViewApplier.addApplyCostListener(listener)
  }
}
