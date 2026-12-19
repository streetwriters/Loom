/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.text

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.os.Build
import android.text.Layout
import android.text.Spanned
import android.text.TextUtils
import android.text.style.ClickableSpan
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.ViewParent
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityManager
import android.view.accessibility.AccessibilityNodeInfo
import androidx.annotation.ColorInt
import androidx.annotation.DoNotInline
import androidx.annotation.RequiresApi
import androidx.core.view.ViewCompat
import androidx.customview.widget.ExploreByTouchHelper
import com.facebook.proguard.annotations.DoNotStrip
import com.facebook.react.common.annotations.UnstableReactNativeAPI
import com.facebook.react.uimanager.BackgroundStyleApplicator
import com.facebook.react.uimanager.ReactCompoundView
import com.facebook.react.uimanager.RootView
import com.facebook.react.uimanager.style.Overflow
import com.facebook.react.views.text.internal.span.AnimatedEffectSpan
import com.facebook.react.views.text.internal.span.CanvasEffectSpan
import com.facebook.react.views.text.internal.span.ReactFragmentIndexSpan
import com.facebook.react.views.text.internal.span.ReactLinkSpan
import com.facebook.react.views.text.internal.span.TouchableSpan
import com.facebook.react.shell.LoomFeatureHooks
import com.facebook.react.views.view.LoomDecoratedView
import com.facebook.react.views.view.LoomViewDecoration
import com.facebook.react.views.view.decorationFor
import kotlin.collections.ArrayList
import kotlin.math.roundToInt

/**
 * A custom version of Android's TextView, providing React Native with lower-level hooks for text
 * drawing, such as fine-grained control over clipping. PreparedLayoutTextView directly draws an
 * existing layout, previously generated for measurement by Fabric, to ensure consistency of
 * measurements, and avoid duplicate work.
 */
@DoNotStrip
internal class PreparedLayoutTextView(context: Context) : ViewGroup(context), ReactCompoundView, LoomDecoratedView {

  override val decoration: LoomViewDecoration = decorationFor(this)

  private var clickableSpans: List<ClickableSpan> = emptyList()
  private var selection: TextSelection? = null
  private var lastFrameTimeNanos: Long = 0L

  var preparedLayout: PreparedLayout? = null
    set(value) {
      if (field != value) {
        val effectiveValue = value?.maybeProxyStatefulSpans()
        val lastSelection = selection
        if (lastSelection != null) {
          if (
              effectiveValue != null &&
                  field?.layout?.text.toString() == effectiveValue.layout.text.toString()
          ) {
            effectiveValue.layout.getSelectionPath(
                lastSelection.start,
                lastSelection.end,
                lastSelection.path,
            )
          } else {
            clearSelection()
          }
        }

        clickableSpans =
            effectiveValue?.layout?.text?.let { filterClickableSpans(it) } ?: emptyList()

        val previousText = field?.sourceText
        field = effectiveValue
        scheduleAsyncText(effectiveValue)
        invalidate()
        notifyTextChanged(previousText, effectiveValue?.sourceText)
      }
    }

  /** What `TextView.setText` tells accessibility services; nothing is done while they are off. */
  private fun notifyTextChanged(previous: CharSequence?, current: CharSequence?) {
    val parent = parent ?: return
    val manager = context.getSystemService(Context.ACCESSIBILITY_SERVICE) as? AccessibilityManager
    if (manager == null || !manager.isEnabled || TextUtils.equals(previous, current)) return
    if (ViewCompat.getAccessibilityLiveRegion(this) != ViewCompat.ACCESSIBILITY_LIVE_REGION_NONE) {
      val event = AccessibilityEvent.obtain(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED)
      event.contentChangeTypes = AccessibilityEvent.CONTENT_CHANGE_TYPE_TEXT
      onInitializeAccessibilityEvent(event)
      if (current != null) event.text.add(current)
      parent.requestSendAccessibilityEvent(this, event)
    } else {
      parent.notifySubtreeAccessibilityStateChanged(this, this, AccessibilityEvent.CONTENT_CHANGE_TYPE_TEXT)
    }
  }

  /** The latest background recording asked for, and the last one finished. */
  private var asyncPending: LoomAsyncText? = null
  private var asyncDrawn: LoomAsyncText? = null

  @OptIn(UnstableReactNativeAPI::class)
  private fun scheduleAsyncText(value: PreparedLayout?) {
    asyncPending?.cancel()
    asyncPending = null
    if (!LoomAsyncText.enabled || value == null || Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
      asyncDrawn = null
      return
    }
    val layout = value.layout
    val spanned = layout.text as? Spanned
    // Main-thread cases, as on iOS: selectable or pressable text and spans that draw on the canvas themselves.
    if (selection != null || clickableSpans.isNotEmpty() ||
        (spanned != null &&
            (spanned.getSpans(0, spanned.length, CanvasEffectSpan::class.java).isNotEmpty() ||
                spanned.getSpans(0, spanned.length, AnimatedEffectSpan::class.java).isNotEmpty()))) {
      asyncDrawn = null
      return
    }
    asyncPending =
        LoomAsyncText.record(layout) { done ->
          if (asyncPending === done) {
            asyncPending = null
            if (done.recorded) {
              asyncDrawn = done
              invalidate()
            } else {
              asyncDrawn = null
            }
          }
        }
  }

  /**
   * Draws `layout` from its background recording when there is one, waiting for a recording in progress: a frame never
   * shows the previous text or colors beside views that have already changed, the text is never missing from a frame,
   * and a layout is never drawn on two threads. False: draw synchronously.
   */
  private fun drawAsyncText(canvas: Canvas, layout: Layout): Boolean {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q || !canvas.isHardwareAccelerated) {
      asyncPending?.let { if (it.layout === layout) it.await() }
      return false
    }
    val pending = asyncPending
    if (pending != null && pending.layout === layout) {
      pending.await()
      asyncPending = null
      if (!pending.recorded) {
        asyncDrawn = null
        return false
      }
      asyncDrawn = pending
      canvas.drawRenderNode(pending.node)
      return true
    }
    val drawn = asyncDrawn
    // The renderer frees a node's display list once nothing draws it (a view hidden or pooled for a frame): draw this
    // frame synchronously and record again.
    if (drawn != null && !drawn.node.hasDisplayList()) {
      asyncDrawn = null
      if (pending == null) {
        preparedLayout?.let { scheduleAsyncText(it) }
      }
      return false
    }
    if (drawn != null && drawn.layout === layout) {
      canvas.drawRenderNode(drawn.node)
      return true
    }
    return false
  }

  var overflow: Overflow = Overflow.VISIBLE
    set(value) {
      if (field != value) {
        field = value
        invalidate()
      }
    }

  @ColorInt var selectionColor: Int? = null

  val text: CharSequence?
    // Avoid mangling the getter name, to allow black box E2E tests to read text content via
    // reflection. Returns the full logical text, not `layout.text`, which can be an ellipsized
    // `Ellipsizer` exposing only the on-screen (truncated) string to accessibility and the view
    // hierarchy; internal rendering/hit-testing continues to use `layout.text` directly.
    @DoNotStrip get() = preparedLayout?.sourceText

  init {
    // ViewGroup by default says only its children will draw
    setWillNotDraw(false)
  }

  fun recycleView() {
    decoration.reset()
    BackgroundStyleApplicator.reset(this)
    overflow = Overflow.VISIBLE
    clickableSpans = emptyList()
    selection = null
    selectionColor = null
    lastFrameTimeNanos = 0L
    preparedLayout = null
    asyncPending?.cancel()
    asyncPending = null
    asyncDrawn = null
  }

  override fun onVisibilityChanged(changedView: View, visibility: Int) {
    super.onVisibilityChanged(changedView, visibility)
    if (visibility != VISIBLE) {
      lastFrameTimeNanos = 0L
    }
  }

  override fun draw(canvas: Canvas) {
    if (decoration.replacesDraw) {
      decoration.drawReplacing(canvas, ::drawFlat)
    } else {
      super.draw(canvas)
    }
  }

  private fun drawFlat(canvas: Canvas) {
    super.draw(canvas)
  }

  override fun invalidate() {
    // Called by the base constructor, before the property exists.
    decoration.contentChanged()
    super.invalidate()
  }

  override fun onDescendantInvalidated(child: View, target: View) {
    decoration.contentChanged()
    super.onDescendantInvalidated(child, target)
  }

  @OptIn(UnstableReactNativeAPI::class)
  override fun onDraw(canvas: Canvas) {
    decoration.drawBelow(canvas)
    val paintToken = canvas.save()
    if (overflow != Overflow.VISIBLE) {
      BackgroundStyleApplicator.clipToPaddingBox(this, canvas)
    }

    super.onDraw(canvas)
    canvas.translate(
        paddingLeft.toFloat(),
        paddingTop.toFloat() + (preparedLayout?.verticalOffset ?: 0f),
    )

    val layout = preparedLayout?.layout
    if (layout != null) {
      if (selection != null) {
        selectionPaint.color =
            selectionColor ?: DefaultStyleValuesUtil.getDefaultTextColorHighlight(context)
      }

      val spanned = layout.text as? Spanned
      val canvasEffectSpans =
          spanned?.getSpans(0, spanned.length, CanvasEffectSpan::class.java) ?: emptyArray()

      if (spanned != null) {
        for (span in canvasEffectSpans) {
          span.onPreDraw(
              spanned.getSpanStart(span),
              spanned.getSpanEnd(span),
              canvas,
              layout,
          )
        }
      }

      if (drawAsyncText(canvas, layout)) {
        // drawn from the background recording
      } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
        Api34Utils.draw(layout, canvas, selection?.path, selectionPaint)
      } else {
        layout.draw(canvas, selection?.path, selectionPaint, 0)
      }

      if (spanned != null) {
        for (span in canvasEffectSpans) {
          span.onDraw(
              spanned.getSpanStart(span),
              spanned.getSpanEnd(span),
              canvas,
              layout,
          )
        }
      }

      if (spanned != null) {
        val animatedEffectSpans =
            spanned.getSpans(0, spanned.length, AnimatedEffectSpan::class.java)

        if (animatedEffectSpans.isNotEmpty()) {
          val now = System.nanoTime()
          val deltaNanos = if (lastFrameTimeNanos == 0L) 0L else now - lastFrameTimeNanos
          lastFrameTimeNanos = now

          var needsNextFrame = false
          for (span in animatedEffectSpans) {
            if (
                span.onDraw(
                    spanned.getSpanStart(span),
                    spanned.getSpanEnd(span),
                    canvas,
                    layout,
                    deltaNanos,
                )
            ) {
              needsNextFrame = true
            }
          }

          if (needsNextFrame) {
            postInvalidateOnAnimation()
          } else {
            lastFrameTimeNanos = 0L
          }
        }
      }
    }
    canvas.restoreToCount(paintToken)
    decoration.drawAbove(canvas)
  }

  override fun setScaleX(scaleX: Float) {
    val changed = getScaleX() != scaleX
    super.setScaleX(scaleX)
    if (changed) {
      LoomFeatureHooks.scaleChanged(this)
    }
  }

  override fun setScaleY(scaleY: Float) {
    val changed = getScaleY() != scaleY
    super.setScaleY(scaleY)
    if (changed) {
      LoomFeatureHooks.scaleChanged(this)
    }
  }

  override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
    super.onSizeChanged(w, h, oldw, oldh)
    decoration.sized()
  }

  override fun onAttachedToWindow() {
    super.onAttachedToWindow()
    decoration.attached()
  }

  override fun onDetachedFromWindow() {
    super.onDetachedFromWindow()
    decoration.detached()
  }

  override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
    // No-op
  }

  override fun onInitializeAccessibilityNodeInfo(info: AccessibilityNodeInfo) {
    super.onInitializeAccessibilityNodeInfo(info)
    // TextView exposes its whole text, not the ellipsized part this view draws.
    info.text = text
  }

  fun setSelection(start: Int, end: Int) {
    val layout = checkNotNull(preparedLayout).layout
    if (start < 0 || end > layout.text.length || start >= end) {
      throw IllegalArgumentException(
          "setSelection start and end are not in valid range. start: $start, end: $end, text length: ${layout.text.length}",
      )
    }

    val textSelection = selection
    if (textSelection == null) {
      val selectionPath = Path()
      layout.getSelectionPath(start, end, selectionPath)
      selection = TextSelection(start, end, selectionPath)
    } else {
      textSelection.start = start
      textSelection.end = end
      layout.getSelectionPath(start, end, textSelection.path)
    }

    invalidate()
  }

  fun clearSelection() {
    selection = null
    invalidate()
  }

  @OptIn(UnstableReactNativeAPI::class)
  override fun onTouchEvent(event: MotionEvent): Boolean {
    if (!isEnabled) {
      return super.onTouchEvent(event)
    }

    val action = event.actionMasked
    if (action == MotionEvent.ACTION_CANCEL) {
      // Forward ACTION_CANCEL to all TouchableSpans so they can reset pressed/animation state
      val spanned = preparedLayout?.layout?.text as? Spanned
      for (span in spanned?.getSpans(0, spanned.length, TouchableSpan::class.java).orEmpty()) {
        span.onTouchEvent(action, 0f, 0f)
      }
      clearSelection()
      return false
    }

    val x = event.x.toInt()
    val y = event.y.toInt()

    // Handle TouchableSpan (e.g., spoiler text) — independent of ClickableSpan.
    // Only consume the event if the span actually handled it (e.g., spoiler not yet
    // dismissed). If it returns false, fall through to ClickableSpan handling so that
    // links under dismissed spoiler text remain tappable.
    val touchableSpan = getSpanInCoords(x, y, TouchableSpan::class.java)
    if (touchableSpan != null) {
      val layoutX = event.x - paddingLeft
      val layoutY = event.y - paddingTop - (preparedLayout?.verticalOffset ?: 0f)
      if (touchableSpan.onTouchEvent(action, layoutX, layoutY)) {
        if (action == MotionEvent.ACTION_DOWN) {
          // Returning true from onTouchEvent stops Android's onClickListener path on parents,
          // but RN's gesture responder runs at the JS layer and would still let an ancestor
          // <Pressable> fire onPress on this gesture. Tell the React root we're taking over so
          // it cancels in-flight JS responder tracking — same hook ScrollView uses on intercept.
          findRootView()?.onChildStartedNativeGesture(this, event)
        }
        invalidate()
        return true
      }
    }

    // Existing ClickableSpan handling
    if (clickableSpans.isEmpty()) {
      return super.onTouchEvent(event)
    }

    val clickableSpan = getSpanInCoords(x, y, ClickableSpan::class.java)

    if (clickableSpan == null) {
      clearSelection()
      return super.onTouchEvent(event)
    }

    if (action == MotionEvent.ACTION_UP) {
      clearSelection()

      // This will already get triggered by reactTagForTouch() based hit testing if it is React
      // managed clickable text. We still want to click any native ClickableSpan (e.g. for URIs).
      if (clickableSpan !is ReactLinkSpan) {
        clickableSpan.onClick(this)
      }
    }

    return true
  }

  private fun findRootView(): RootView? {
    var p: ViewParent? = parent
    while (p != null) {
      if (p is RootView) return p
      p = p.parent
    }
    return null
  }

  private fun <T> getSpanInCoords(x: Int, y: Int, clazz: Class<T>): T? {
    val offset = getTextOffsetAt(x, y)
    if (offset < 0) {
      return null
    }

    val spanned = preparedLayout?.layout?.text as? Spanned ?: return null

    val spans = spanned.getSpans(offset, offset, clazz)
    if (spans.isEmpty()) {
      return null
    }

    // When we have multiple spans marked with SPAN_EXCLUSIVE_INCLUSIVE next to each other, both
    // spans are returned by getSpans
    check(spans.size <= 2)
    for (span in spans) {
      val spanFlags = spanned.getSpanFlags(span)
      val inclusiveStart =
          if (
              (spanFlags and Spanned.SPAN_INCLUSIVE_INCLUSIVE) != 0 ||
                  (spanFlags and Spanned.SPAN_INCLUSIVE_EXCLUSIVE) != 0
          ) {
            spanned.getSpanStart(span)
          } else {
            spanned.getSpanStart(span) + 1
          }
      val inclusiveEnd =
          if (
              (spanFlags and Spanned.SPAN_INCLUSIVE_INCLUSIVE) != 0 ||
                  (spanFlags and Spanned.SPAN_EXCLUSIVE_INCLUSIVE) != 0
          ) {
            spanned.getSpanEnd(span)
          } else {
            spanned.getSpanEnd(span) - 1
          }

      if (offset >= inclusiveStart && offset <= inclusiveEnd) {
        return span
      }
    }

    return null
  }

  private fun getTextOffsetAt(x: Int, y: Int): Int {
    val layoutX = x - paddingLeft
    val layoutY = y - (paddingTop + (preparedLayout?.verticalOffset?.roundToInt() ?: 0))

    val layout = preparedLayout?.layout ?: return -1
    val line = layout.getLineForVertical(layoutY)

    val left: Float
    val right: Float

    if (layout.alignment == Layout.Alignment.ALIGN_CENTER) {
      /**
       * [Layout#getLineLeft] and [Layout#getLineRight] properly account for paragraph margins on
       * centered text.
       */
      left = layout.getLineLeft(line)
      right = layout.getLineRight(line)
    } else {
      /**
       * [Layout#getLineLeft] and [Layout#getLineRight] do NOT properly account for paragraph
       * margins on non-centered text, so we need an alternative.
       *
       * To determine the actual bounds of the line, we need the line's direction, leading margin,
       * and extent, but only the first is available directly. The margin is given by either
       * [Layout#getParagraphLeft] or [Layout#getParagraphRight] depending on line direction, and
       * [Layout#getLineMax] gives the extent *plus* the leading margin, so we can figure out the
       * rest from there.
       */
      val rtl = layout.getParagraphDirection(line) == Layout.DIR_RIGHT_TO_LEFT
      left =
          if (rtl) (layout.width - layout.getLineMax(line))
          else layout.getParagraphLeft(line).toFloat()
      right = if (rtl) layout.getParagraphRight(line).toFloat() else layout.getLineMax(line)
    }

    if (layoutX < left || layoutX > right) {
      return -1
    }

    return try {
      layout.getOffsetForHorizontal(line, layoutX.toFloat())
    } catch (e: ArrayIndexOutOfBoundsException) {
      // This happens for bidi text on Android 7-8.
      // See
      // https://android.googlesource.com/platform/frameworks/base/+/821e9bd5cc2be4b3210cb0226e40ba0f42b51aed
      -1
    }
  }

  override fun shouldDelayChildPressedState(): Boolean = false

  public override fun dispatchHoverEvent(event: MotionEvent): Boolean =
      (ViewCompat.getAccessibilityDelegate(this) as? ExploreByTouchHelper)?.dispatchHoverEvent(event) == true ||
          super.dispatchHoverEvent(event)

  public override fun onFocusChanged(
      gainFocus: Boolean,
      direction: Int,
      previouslyFocusedRect: Rect?,
  ) {
    if (clickableSpans.isNotEmpty() && !gainFocus) {
      clearSelection()
    }
    super.onFocusChanged(gainFocus, direction, previouslyFocusedRect)
    val accessibilityDelegateCompat = ViewCompat.getAccessibilityDelegate(this)
    if (
        accessibilityDelegateCompat != null &&
            accessibilityDelegateCompat is ReactTextViewAccessibilityDelegate
    ) {
      accessibilityDelegateCompat.onFocusChanged(gainFocus, direction, previouslyFocusedRect)
    }
  }

  override fun dispatchKeyEvent(event: KeyEvent): Boolean {
    val accessibilityDelegateCompat = ViewCompat.getAccessibilityDelegate(this)
    val delegateHandled =
        accessibilityDelegateCompat is ReactTextViewAccessibilityDelegate &&
            accessibilityDelegateCompat.dispatchKeyEvent(event)

    return delegateHandled || super.dispatchKeyEvent(event)
  }

  // This potentially a lie, to avoid clipping outside of layout bounds when we are translucent, at
  // the cost of incorrect alpha blending.
  // TODO T225199534: Add support for "needsOffscreenAlphaCompositing" to Text
  override fun hasOverlappingRendering(): Boolean = false

  override fun reactTagForTouch(touchX: Float, touchY: Float): Int =
      getSpanInCoords(touchX.roundToInt(), touchY.roundToInt(), ReactFragmentIndexSpan::class.java)
          ?.fragmentIndex
          ?.let { preparedLayout?.reactTags[it] } ?: id

  @RequiresApi(api = Build.VERSION_CODES.UPSIDE_DOWN_CAKE)
  private object Api34Utils {
    private var highlightPaths: List<Path>? = null
    private var highlightPaints: List<Paint>? = null

    @DoNotInline
    fun draw(layout: Layout, canvas: Canvas, selectionPath: Path?, selectionPaint: Paint?) {
      if (selectionPath != null) {
        // Layout#drawHighlights noops when highlightPaths and highlightPaints are nulls
        // Passing empty lists to fix that
        if (highlightPaths == null) {
          highlightPaths = ArrayList()
        }
        if (highlightPaints == null) {
          highlightPaints = ArrayList()
        }
      }
      layout.draw(canvas, highlightPaths, highlightPaints, selectionPath, selectionPaint, 0)
    }
  }

  private class TextSelection(
      var start: Int,
      var end: Int,
      var path: Path,
  )

  private companion object {
    private val selectionPaint = Paint()

    private fun filterClickableSpans(text: CharSequence): List<ClickableSpan> {
      if (text !is Spanned) {
        return emptyList()
      }

      val spans = ArrayList<ClickableSpan>()
      var i = 0
      while (i < text.length) {
        val next = text.nextSpanTransition(i, text.length, ClickableSpan::class.java)
        spans.addAll(text.getSpans(i, next, ClickableSpan::class.java))
        i = next
      }

      return spans
    }

    /**
     * If the layout contains [StatefulSpan]s, returns a new [PreparedLayout] whose spannable has
     * independent clones of those spans. Otherwise returns the receiver unchanged.
     */
    private fun PreparedLayout.maybeProxyStatefulSpans(): PreparedLayout {
      val proxyLayout = MutableSpannableLayout.createIfNeeded(layout) ?: return this
      return PreparedLayout(
          proxyLayout,
          maximumNumberOfLines,
          verticalOffset,
          reactTags,
          textBreakStrategy,
          justificationMode,
          baseTextAttributes,
          sourceText,
      )
    }
  }
}
