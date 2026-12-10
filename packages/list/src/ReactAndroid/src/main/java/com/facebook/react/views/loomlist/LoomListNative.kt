/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.loomlist

import com.facebook.proguard.annotations.DoNotStripAny
import com.facebook.react.fabric.mounting.LoomViewApplier

/**
 * The host's way to the list core (jni/react/fabric/LoomListJni.cpp). Every call stores into the list's inbox and queues
 * at most one worker step; none of them blocks or touches JS.
 */
@DoNotStripAny
internal object LoomListNative {
  /**
   * The scroll offset (dip, the native offset in content coordinates), the velocity (dip per second) and whether a
   * finger is dragging the list (it is never at rest then, even when the finger is held still).
   */
  @JvmStatic external fun publish(tag: Int, offset: Double, velocity: Double, touching: Boolean, applied: Int)

  /** Drag: phase 1 begin (with the row's view tag), 2 move (centre in content dip, and the cross-axis centre), 3 end, 4 cancel. */
  @JvmStatic external fun publishDrag(tag: Int, phase: Int, rowTag: Int, center: Double, cross: Double)

  /** The core's answer to the last begin: 0 pending, 1 lifted, 2 refused. */
  @JvmStatic external fun dragStatus(tag: Int): Int

  /** The list's drag group (0: none); rows move between lists of one group. */
  @JvmStatic external fun dragGroup(tag: Int): Int

  /** A row of list `sourceTag` is over `tag`: op 1 hover (centre and cross in content dip), 2 left, 3 dropped. */
  @JvmStatic external fun publishForeign(tag: Int, op: Int, sourceTag: Int, size: Double, center: Double, cross: Double)

  /** A completed pull-to-refresh; the core emits the list's `refresh` event. */
  @JvmStatic external fun publishRefresh(tag: Int)

  /** The measured cost of applying one op of each kind, in microseconds. */
  @JvmStatic external fun publishCosts(tag: Int, create: Float, patch: Float, attach: Float)

  /** The per-frame UI apply budget in microseconds, scaled by the display's refresh rate. */
  @JvmStatic external fun publishBudget(tag: Int, microseconds: Int)

  private var listeningToCosts = false

  /** Publishes the running apply costs of each batch to every live list, once registered. */
  @JvmStatic
  @Synchronized
  fun listenToApplyCosts() {
    if (listeningToCosts) {
      return
    }
    listeningToCosts = true
    LoomViewApplier.addApplyCostListener { create, patch, attach ->
      for (tag in LoomListView.liveTags) {
        publishCosts(tag, create, patch, attach)
      }
    }
  }
}
