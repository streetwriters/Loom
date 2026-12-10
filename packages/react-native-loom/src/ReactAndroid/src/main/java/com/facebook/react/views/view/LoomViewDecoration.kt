/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.view

import android.graphics.Canvas
import android.view.View

/**
 * What a feature package adds to how a view draws (`paint` and `warp` are one): drawn behind and above the view's
 * content, or in place of it, and told when the view is sized, attached and detached. Without a package that
 * decorates, every view holds [LoomNoDecoration] and each call is a no-op.
 */
public interface LoomViewDecoration {
  /** True when the view has something to draw behind or above its content. */
  public val decorating: Boolean

  /** Draws something behind the view's content; false when it has nothing to draw. `scrolls`: pinned to a scrolled view's box. */
  public fun drawBelow(canvas: Canvas, scrolls: Boolean = false): Boolean

  /** Draws above the view's content. */
  public fun drawAbove(canvas: Canvas, scrolls: Boolean = false)

  /** True when the decoration draws the view itself: [drawReplacing] draws the view's content through it. */
  public val replacesDraw: Boolean

  /** Draws the view's own content (`content`) the way the decoration wants it drawn. */
  public fun drawReplacing(canvas: Canvas, content: (Canvas) -> Unit)

  /** The view's content changed, which invalidates what the decoration cached of it. */
  public fun contentChanged()

  /** The view's props changed natively: the decoration re-reads what it draws from. */
  public fun propsChanged()

  /** A display frame passed: the decoration updates what moves. */
  public fun frame()

  /** True when only the decoration moves between frames (the view's own picture is unchanged). */
  public val movesAlone: Boolean

  /** A scale transform on this view or an ancestor changed. */
  public fun scaleChanged()

  public fun sized()

  public fun attached()

  public fun detached()

  /** The view is recycled. */
  public fun reset()
}

public object LoomNoDecoration : LoomViewDecoration {
  override val decorating: Boolean = false

  override fun drawBelow(canvas: Canvas, scrolls: Boolean): Boolean = false

  override fun drawAbove(canvas: Canvas, scrolls: Boolean) {}

  override val replacesDraw: Boolean = false

  override fun drawReplacing(canvas: Canvas, content: (Canvas) -> Unit) {
    content(canvas)
  }

  override fun contentChanged() {}

  override fun propsChanged() {}

  override fun frame() {}

  override val movesAlone: Boolean = false

  override fun scaleChanged() {}

  override fun sized() {}

  override fun attached() {}

  override fun detached() {}

  override fun reset() {}
}

/** A view that can be decorated: the feature that decorates reaches its decoration through this. */
public interface LoomDecoratedView {
  public val decoration: LoomViewDecoration
}

internal fun decorationFor(view: View): LoomViewDecoration =
    com.facebook.react.shell.LoomFeatureHooks.decoration(view) ?: LoomNoDecoration
