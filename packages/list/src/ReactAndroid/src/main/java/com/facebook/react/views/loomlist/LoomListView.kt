/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.loomlist

import android.animation.ValueAnimator
import android.animation.Animator
import android.animation.AnimatorListenerAdapter
import android.content.Context
import android.os.Build
import android.view.MotionEvent
import android.view.VelocityTracker
import android.view.View
import android.view.ViewGroup
import android.view.ViewConfiguration
import android.view.accessibility.AccessibilityNodeInfo
import android.view.animation.DecelerateInterpolator
import android.view.inputmethod.InputMethodManager
import android.widget.EdgeEffect
import android.widget.OverScroller
import androidx.core.view.NestedScrollingChild3
import androidx.core.view.NestedScrollingChildHelper
import androidx.core.view.NestedScrollingParent3
import androidx.core.view.ViewCompat
import com.facebook.react.bridge.ReactContext
import com.facebook.react.bridge.ReadableArray
import com.facebook.react.internal.featureflags.ReactNativeFeatureFlags
import com.facebook.react.shell.LoomViews
import com.facebook.react.uimanager.PixelUtil
import com.facebook.react.uimanager.UIManagerHelper
import com.facebook.react.uimanager.events.NativeGestureUtil
import com.facebook.react.views.scroll.ScrollEvent
import com.facebook.react.views.scroll.ScrollEventType
import com.facebook.react.views.view.ReactViewGroup
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min
import kotlin.math.round
import kotlin.math.roundToInt

/**
 * LoomList's scroll host. It is dumb on purpose: it turns touches and flings into a scroll position, publishes
 * that to the list core on the worker, and applies what the core sends in a mount batch (the rows, laid out by the
 * applier at their content positions, and the host props below).
 *
 * Scrolling is `View.scrollTo` on this view, so children are drawn translated and a frame costs O(1) here. A fling is
 * applied by delta, as RecyclerView's ViewFlinger does, so an edge correction (`loomShift`) never disturbs it.
 */
internal class LoomListView(context: Context) : ReactViewGroup(context), NestedScrollingChild3, NestedScrollingParent3 {
  var horizontal = false
  var scrollEnabled = true
  var showsIndicator = true
  var bounces = true
  var snapToInterval = 0f
  var snapToItems = false
  var scrollEventThrottle = 0
  /** Snap offsets in reported (app-facing) dip; null or empty disables them. */
  private var snapToOffsets: FloatArray? = null
  /** -1 disabled, 0 start, 1 centre, 2 end (RN's values). */
  private var snapToAlignment = -1
  private var pagingEnabled = false
  private var decelerationRate = 0.998f
  var keyboardDismissMode: String? = null
  var keyboardShouldPersistTaps: String? = null

  /** Content size on the main axis, dip (the core's estimate, exact once an edge is placed). */
  private var contentDip = 0f
  /** The content size changed in this batch: the position is clamped once the batch's offset or shift is applied. */
  private var boundsChanged = false
  /** The map from the native offset to the reported one: `x0` and `bias`, dip. */
  private var mapX0 = 0.0
  private var mapBias = 0.0
  private var offsetSeq = -1
  private var shiftSeq = -1
  private var animateSeq = -1
  /** The list's content is held (attached, not shown) until the core's first complete frame. */
  private var hold = true
  fun setItemCount(value: Int) {
    itemCount = value
  }

  fun setRefreshEnabled(value: Boolean) {
    refreshEnabled = value
    if (!value) {
      refreshing = false
      refreshPull = 0f
    }
    invalidate()
  }

  fun setRefreshing(value: Boolean) {
    if (refreshing == value) {
      return
    }
    refreshing = value
    if (value) {
      refreshAnimator?.cancel()
      refreshPull = refreshThreshold
      refreshSpinner.start()
      invalidate()
    } else {
      refreshSpinner.stop()
      animateRefreshTo(0f)
    }
  }

  fun setRefreshTint(value: String?) {
    refreshTint = value
    applyRefreshColors()
  }

  fun setRefreshColors(value: IntArray?) {
    refreshColors = value
    applyRefreshColors()
  }

  fun setRefreshBackground(value: Int?) {
    refreshBackground.color = value ?: android.graphics.Color.WHITE
    invalidate()
  }

  /** `progressViewOffset`: where the indicator's travel starts, below an overlaid header. */
  fun setRefreshOffset(valueDip: Float) {
    refreshOffset = valueDip * density
    invalidate()
  }

  private fun applyRefreshColors() {
    val colors = refreshColors?.takeIf { it.isNotEmpty() }
        ?: refreshTint?.let { tint ->
          try {
            intArrayOf(android.graphics.Color.parseColor(tint))
          } catch (error: IllegalArgumentException) {
            null
          }
        }
        ?: intArrayOf(android.graphics.Color.BLACK)
    refreshSpinner.setColorSchemeColors(*colors)
    invalidate()
  }

  /** A downward drag at the top is a pull, not an overscroll glow. */
  private fun pullRefresh(amount: Float) {
    if (horizontal) {
      return
    }
    refreshPull = min(refreshMax, refreshPull + amount)
    invalidate()
  }

  private fun animateRefreshTo(target: Float) {
    refreshAnimator?.cancel()
    refreshAnimator = ValueAnimator.ofFloat(refreshPull, target).apply {
      duration = 180
      interpolator = DecelerateInterpolator()
      addUpdateListener {
        refreshPull = it.animatedValue as Float
        invalidate()
      }
      start()
    }
  }

  /** Release of a pull: past the threshold the refresh starts; otherwise the indicator falls back. */
  private fun endRefreshPull() {
    if (!refreshEnabled || refreshPull <= 0f || horizontal) {
      return
    }
    if (!refreshing && refreshPull >= refreshThreshold) {
      refreshing = true
      refreshSpinner.arrowEnabled = false
      refreshSpinner.start()
      LoomListNative.publishRefresh(id)
      animateRefreshTo(refreshThreshold)
    } else if (!refreshing) {
      animateRefreshTo(0f)
    }
  }

  /** The core has set this view's scroll position at least once; before that its own position means nothing. */
  private var coreOffsetApplied = false
  // Pull-to-refresh: enabled by the JS component when it has a refreshControl; the pull is a visual offset on
  // top of the content, consumed only at the top and only for a drag (a fling, a nested scroll or a row drag never pull).
  private var refreshEnabled = false
  private var refreshing = false
  private var refreshTint: String? = null
  private var refreshColors: IntArray? = null
  private var refreshOffset = 0f
  private val refreshSpinner =
      androidx.swiperefreshlayout.widget.CircularProgressDrawable(context).apply {
        setStyle(androidx.swiperefreshlayout.widget.CircularProgressDrawable.DEFAULT)
        setColorSchemeColors(android.graphics.Color.BLACK)
      }
  private val refreshBackground = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
    color = android.graphics.Color.WHITE
  }
  private var refreshPull = 0f
  private var refreshAnimator: ValueAnimator? = null
  private val refreshThreshold: Float
  private val refreshMax: Float

  private val density = PixelUtil.getDisplayMetricDensity()
  private val touchSlop = ViewConfiguration.get(context).scaledTouchSlop
  private val minFling = ViewConfiguration.get(context).scaledMinimumFlingVelocity.toFloat()
  private val maxFling = ViewConfiguration.get(context).scaledMaximumFlingVelocity.toFloat()
  private val scroller = OverScroller(context)
  private var velocityTracker: VelocityTracker? = null
  private var lastTouch = 0f
  private var lastCross = 0f
  private var startTouch = 0f
  private var startCross = 0f
  private var downTime = 0L
  private var dragging = false
  private var flinging = false
  private var lastFlingPos = 0
  private var lastVelocity = 0f
  // The finger's real speed while dragging, px/s, not clamped to the platform fling maximum: a swipe that crosses a
  // viewport in 60 ms is faster than that, and the prepare zone ahead of it has to be sized for what the finger does.
  private var dragVelocity = 0f
  private var lastDispatch = 0L
  private var animator: ValueAnimator? = null
  private val startGlow = EdgeEffect(context)
  private val endGlow = EdgeEffect(context)
  private val nested = NestedScrollingChildHelper(this)
  private val nestedOffset = IntArray(2)
  private val nestedConsumed = IntArray(2)

  // Bench-only stale-frame check (LoomList `loomTestHooks`): the core publishes each bound row's placement and content
  // version in the same batch as its edits; at draw time every child must sit at that placement and no visible row's
  // content may change while it stays on screen. Inert unless the prop is set.
  private var rowChecks: HashMap<Int, Triple<Float, Int, Int>>? = null
  private var lastVersions: HashMap<Int, Int> = HashMap()
  private var lastScreen: HashMap<Int, Float> = HashMap()
  private var checkFrames = 0
  private var posMismatch = 0
  private var staleContent = 0
  /** Blank area of the last batch, dip: visible rows still waiting for a size. */
  private var blankDip = 0f
  /** Total rows (chrome and sections included): the list's CollectionInfo row count for screen readers. */
  private var itemCount = 0
  private var blankPxFrames = 0.0

  // Sticky row: translated here every frame, no worker round trip.
  private var stickyTag = 0
  private var stickyFlow = 0f
  private var stickySize = 0f
  private var stickyNext = -1f
  /** The view currently pinned; it draws above its siblings (which may have been created after it). */
  private var stickyView: View? = null

  // Drag to reorder.
  var reorderable = false
  private var dragView: View? = null
  private var dragStartTranslation = 0f
  private var dragTouchStart = 0f
  // The lifted row's main-axis start when it was lifted and the finger's content coordinate now. The core moves the
  // row's slot while it is dragged, so the row's visual position comes from these, not from its current layout.
  private var dragOrigin = 0f
  private var dragFinger = 0f
  private var dragTouchStartCross = 0f
  private var dragOriginCross = 0f
  private var dragFingerCross = 0f
  private var freeDrag = false

  // Cross-list drag: the row's list group, the list the finger is over (never this one), and the picture that follows it.
  private var dragGroup = 0
  private var hover: LoomListView? = null
  private var grabX = 0f
  private var grabY = 0f
  private var proxy: android.graphics.drawable.BitmapDrawable? = null
  private var proxyRoot: ViewGroup? = null
  // The row's picture, taken once per drag: after the first hover the row is hidden and would draw blank.
  private var proxyBitmap: android.graphics.Bitmap? = null
  private var touchHeld = false
  private var liftPending = false
  private var longPressSent = false
  private val longPress = Runnable {
    if (reorderable) {
      dragging = false
      beginReorder()
    } else if (!dragging) {
      // A held touch is not a tap: it does not dismiss the keyboard. The row's Pressable handles the long press.
      longPressSent = true
    }
  }
  private var pressX = 0f
  private var pressY = 0f
  private var autoScroll = 0f

  init {
    alpha = 0f // held until the core releases it with loomHold = false
    isHorizontalScrollBarEnabled = false
    isVerticalScrollBarEnabled = false
    nested.isNestedScrollingEnabled = true
    clipChildren = true
    refreshThreshold = 80f * density
    refreshMax = 140f * density
    refreshSpinner.callback = this
    refreshBackground.setShadowLayer(2f * density, 0f, 1f * density, 0x40000000)
  }

  // ---- Offsets

  // Right-to-left (the list's resolved direction): the core places a horizontal list's rows from the right edge. The
  // list works in logical positions (0 = the first row's edge); the view scrolls in physical ones.
  private val rtl: Boolean
    get() = horizontal && layoutDirection == View.LAYOUT_DIRECTION_RTL

  private fun scrollPos(): Int = if (horizontal) (if (rtl) maxScroll() - scrollX else scrollX) else scrollY

  /** A touch's main-axis position in the viewport, logical. */
  private fun mainOf(event: MotionEvent): Float = if (horizontal) (if (rtl) width - event.x else event.x) else event.y

  /** A row's logical start in the content. */
  private fun startOf(view: View): Int = if (horizontal) (if (rtl) contentPx() - view.right else view.left) else view.top

  private var appliedRtl = false

  override fun onRtlPropertiesChanged(layoutDirection: Int) {
    super.onRtlPropertiesChanged(layoutDirection)
    if (horizontal && rtl != appliedRtl) {
      // The same logical position, now counted from the other edge.
      scrollTo(maxScroll() - scrollX, 0)
    }
    appliedRtl = rtl
  }

  private fun setMainTranslation(view: View, value: Float) {
    if (horizontal) view.translationX = if (rtl) -value else value else view.translationY = value
  }

  private fun viewportPx(): Int = if (horizontal) width else height

  private fun contentPx(): Int = (contentDip * density).roundToInt()

  private fun minScroll(): Int = 0

  private fun maxScroll(): Int = max(0, contentPx() - viewportPx())

  private fun setScroll(pos: Int) {
    if (horizontal) scrollTo(if (rtl) maxScroll() - pos else pos, 0) else scrollTo(0, pos)
  }

  /** Moves by `delta` px, within the bounds. Returns the part that was not applied. */
  private fun scrollByInternal(delta: Int): Int {
    if (delta == 0) {
      return 0
    }
    if (refreshEnabled && !horizontal && dragging && dragView == null && delta < 0 && scrollPos() <= minScroll()) {
      pullRefresh(-delta.toFloat())
      return 0
    }
    val current = scrollPos()
    val target = (current + delta).coerceIn(minScroll(), maxScroll())
    if (target != current) {
      setScroll(target)
      onScrolled()
    }
    return delta - (target - current)
  }

  override fun onScrollChanged(x: Int, y: Int, oldX: Int, oldY: Int) {
    super.onScrollChanged(x, y, oldX, oldY)
    val offsetPx = appOffsetPx().toInt()
    LoomViews.scrolled(this, if (horizontal) offsetPx else 0, if (horizontal) 0 else offsetPx)
  }

  private fun onScrolled() {
    publishScroll((if (dragging) dragVelocity else lastVelocity) / density.toDouble())
    applySticky()
    emitScroll(ScrollEventType.SCROLL)
  }

  /**
   * Publishes the position to the list core. Before the core has placed the first frame there is nothing to publish:
   * the view's own position (0, or a restored one) is not where the list is, and publishing it would make the core
   * abandon the staged initial jump. The first offset arrives in the batch that completes the first frame.
   */
  private fun publishScroll(velocity: Double) {
    if (!coreOffsetApplied) return
    LoomListNative.publish(id, scrollPos() / density.toDouble(), velocity, dragging, maxOf(offsetSeq, shiftSeq, animateSeq))
  }

  private fun reported(): Double {
    val x = scrollPos() / density.toDouble()
    return if (x >= mapX0 || mapX0 <= 0.0) x + mapBias else x * (mapX0 + mapBias) / mapX0
  }

  /** The offset an app sees, as a ScrollView reports it (right-to-left: from the content's left edge). */
  private fun appOffsetPx(): Float = (reported() * density).toFloat().let { if (rtl) max(0f, contentPx() - width - it) else it }

  private fun emitScroll(type: ScrollEventType) {
    val now = System.currentTimeMillis()
    if (type == ScrollEventType.SCROLL && scrollEventThrottle >= max(17, now - lastDispatch)) {
      return
    }
    val reactContext = context as? ReactContext ?: return
    val dispatcher = UIManagerHelper.getEventDispatcher(reactContext) ?: return
    val surfaceId = UIManagerHelper.getSurfaceId(reactContext)
    val offsetPx = appOffsetPx()
    val v = lastVelocity / 1000f // pixels a millisecond, as ScrollView reports
    dispatcher.dispatchEvent(
        ScrollEvent.obtain(
            surfaceId,
            id,
            type,
            if (horizontal) offsetPx else 0f,
            if (horizontal) 0f else offsetPx,
            if (horizontal) v else 0f,
            if (horizontal) 0f else v,
            if (horizontal) contentPx() else width,
            if (horizontal) height else contentPx(),
            width,
            height))
    if (type == ScrollEventType.SCROLL) {
      lastDispatch = now
    }
  }

  // ---- Host props (set in a mount batch, before the rows are laid out; both are drawn together)

  fun setContentDip(value: Float) {
    val keep = if (rtl) scrollPos() else -1
    contentDip = value
    if (keep >= 0) setScroll(keep.coerceIn(0, maxScroll()))
    boundsChanged = true
    invalidate()
  }

  fun setMap(x0: Double, bias: Double) {
    mapX0 = x0
    mapBias = bias
  }

  // ---- Snapping: computed here from the placed rows, as RN's own ScrollView does, so scrolling never runs
  // JS and the fling lands on its target in one deceleration.

  fun setSnapToOffsets(values: FloatArray?) {
    snapToOffsets = values
  }

  fun setSnapToAlignment(value: String?) {
    snapToAlignment =
        when (value) {
          "center" -> 1
          "end" -> 2
          "start" -> 0
          else -> -1
        }
  }

  fun setPagingEnabled(value: Boolean) {
    pagingEnabled = value
  }

  fun setDecelerationRate(value: Float) {
    decelerationRate = value
    scroller.setFriction((1.0f - value).coerceIn(0.001f, 1.0f))
  }

  private fun nativeToReported(native: Double): Double =
      if (native >= mapX0 || mapX0 <= 0.0) native + mapBias else native * (mapX0 + mapBias) / mapX0

  private fun nativeForReported(reported: Double): Double {
    val scale = if (mapX0 > 0) (mapX0 + mapBias) / mapX0 else 1.0
    return if (mapX0 <= 0.0 || reported >= mapX0 + mapBias) reported - mapBias
    else if (scale > 0) reported / scale else reported
  }

  /** Where a fling would land without snapping, px. The same friction as the real fling (RN predicts this way too). */
  private fun projectFling(velocity: Int): Int {
    val scratch = OverScroller(context)
    scratch.setFriction((1.0f - decelerationRate).coerceIn(0.001f, 1.0f))
    if (horizontal) {
      scratch.fling(scrollPos(), 0, velocity, 0, 0, maxScroll(), 0, 0, viewportPx() / 2, 0)
    } else {
      scratch.fling(0, scrollPos(), 0, velocity, 0, 0, 0, maxScroll(), 0, viewportPx() / 2)
    }
    return if (horizontal) scratch.finalX else scratch.finalY
  }

  /**
   * The target for a fling that ends at `projectedPx`, or null when no snapping applies. `snapToOffsets` and
   * `snapToInterval` are app-facing reported dip; item snapping uses the placed rows' frames in px, exactly like RN's
   * `flingAndSnap` (a `snapToAlignment` without an interval or offsets snaps to items, as it does in RN).
   */
  private fun snapTargetPx(projectedPx: Int, velocity: Int): Int? {
    val vpPx = viewportPx()
    val max = maxScroll()
    val hasOffsets = snapToOffsets != null && snapToOffsets!!.isNotEmpty()
    val itemsMode =
        snapToItems || (snapToAlignment >= 0 && !hasOffsets && snapToInterval <= 0f && !pagingEnabled)
    if (itemsMode) {
      var smaller = 0
      var larger = max
      var smallerChild = max
      var largerChild = 0
      var sawChild = false
      for (i in 0 until childCount) {
        val child = getChildAt(i)
        if (child.visibility != View.VISIBLE) continue
        val start = startOf(child)
        val size = if (horizontal) child.width else child.height
        val aligned =
            when (snapToAlignment) {
              1 -> start - (vpPx - size) / 2
              2 -> start - (vpPx - size)
              else -> start
            }
        val item = aligned.coerceIn(0, max)
        sawChild = true
        if (item <= projectedPx && projectedPx - item < projectedPx - smaller) smaller = item
        if (item >= projectedPx && item - projectedPx < larger - projectedPx) larger = item
        smallerChild = minOf(smallerChild, item)
        largerChild = maxOf(largerChild, item)
      }
      if (!sawChild) return null
      smaller = maxOf(smaller, smallerChild)
      larger = minOf(larger, largerChild)
      val nearest = if (projectedPx - smaller < larger - projectedPx) smaller else larger
      return when {
        velocity > 0 -> larger
        velocity < 0 -> smaller
        else -> nearest
      }.coerceIn(0, max)
    }

    val projectedReported = nativeToReported(projectedPx.toDouble() / density)
    val minReported = nativeToReported(0.0)
    val maxReported = nativeToReported(max.toDouble() / density)
    fun toPx(reported: Double): Int = (nativeForReported(reported) * density).roundToInt().coerceIn(0, max)
    val offsets = snapToOffsets
    if (offsets != null && offsets.isNotEmpty()) {
      var smaller = minReported
      var larger = maxReported
      for (offset in offsets) {
        val value = offset.toDouble().coerceIn(minReported, maxReported)
        if (value <= projectedReported && projectedReported - value < projectedReported - smaller) smaller = value
        if (value >= projectedReported && value - projectedReported < larger - projectedReported) larger = value
      }
      val nearest = if (projectedReported - smaller < larger - projectedReported) smaller else larger
      val chosen =
          when {
            velocity > 0 -> larger
            velocity < 0 -> smaller
            else -> nearest
          }
      return toPx(chosen)
    }
    val vp = vpPx.toDouble() / density
    val interval =
        when {
          snapToInterval > 0f -> snapToInterval.toDouble()
          pagingEnabled -> vp
          else -> 0.0
        }
    if (interval <= 0) return null
    // RN's interval+alignment formula: the interval's cell is aligned to the viewport's start, centre or end.
    val alignmentOffset =
        when (snapToAlignment) {
          1 -> vp * 0.5 + interval * 0.5
          2 -> vp
          else -> 0.0
        }
    val fractional = (projectedReported + alignmentOffset) / interval
    val snapIndex =
        when {
          velocity > 0 -> ceil(fractional)
          velocity < 0 -> floor(fractional)
          else -> round(fractional)
        }
    return toPx(snapIndex * interval - alignmentOffset)
  }

  private fun dismissKeyboard() {
    val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager ?: return
    imm.hideSoftInputFromWindow(windowToken, 0)
  }

  private fun dismissKeyboardForDrag() {
    if (keyboardDismissMode == "on-drag" || keyboardDismissMode == "interactive") dismissKeyboard()
  }

  private fun dismissKeyboardForTap() {
    val persist = keyboardShouldPersistTaps
    if (persist == "always" || persist == "handled") return
    dismissKeyboard()
  }

  /** A small drag that ends without a fling: settle onto the snap target with the host's own animation. */
  private fun snapAfterDrag() {
    val target = snapTargetPx(scrollPos(), 0) ?: return
    if (abs(target - scrollPos()) < 1) return
    animateTo(target)
  }

  /** A jump, or an edge correction that sets the offset (the core's `setOffset`). */
  fun setOffsetCommand(offsetDip: Double, seq: Int) {
    if (seq == offsetSeq) return
    offsetSeq = seq
    coreOffsetApplied = true
    stopFling()
    setScroll((offsetDip * density).roundToInt())
    applySticky()
    emitScroll(ScrollEventType.SCROLL)
  }

  /** An edge correction: the rows moved by the same delta in this batch, so this keeps them where they were. */
  fun shiftCommand(deltaDip: Double, seq: Int) {
    if (seq == shiftSeq) return
    shiftSeq = seq
    coreOffsetApplied = true
    // Not clamped, not published: the core already knows. A fling in progress is unaffected (it runs by delta).
    setScroll(scrollPos() + (deltaDip * density).roundToInt())
    applySticky()
  }

  fun animateCommand(offsetDip: Double, seq: Int) {
    if (seq == animateSeq) return
    animateSeq = seq
    animateTo((offsetDip * density).roundToInt())
  }

  fun setHold(value: Boolean) {
    hold = value
    // The list's content is held (attached, not shown) until the first frame is complete.
    alpha = if (value) 0f else 1f
  }

  fun setBlankDip(value: Float) {
    blankDip = value
  }

  fun setRowChecks(values: ReadableArray?) {
    android.util.Log.i("LoomListCheck", "setRowChecks ${values?.size() ?: "null"}")
    if (values == null) {
      rowChecks = null
      return
    }
    val next = HashMap<Int, Triple<Float, Int, Int>>(values.size())
    for (i in 0 until values.size()) {
      val entry = values.getArray(i) ?: continue
      if (entry.size() < 5) continue
      next[entry.getInt(0)] = Triple((entry.getDouble(2) * density).toFloat(), entry.getInt(4), entry.getInt(1))
    }
    rowChecks = next
  }

  private fun logCheck() {
    android.util.Log.i(
        "LoomListCheck",
        "frames=$checkFrames posMismatch=$posMismatch staleContent=$staleContent blankPxFrames=${blankPxFrames.toLong()}")
  }

  private fun checkRows() {
    val checks = rowChecks ?: return
    checkFrames++
    blankPxFrames += blankDip * density
    val viewport = viewportPx()
    val pos = scrollPos()
    val visibleNow = HashMap<Int, Int>()
    val screenNow = HashMap<Int, Float>()
    for (i in 0 until childCount) {
      val child = getChildAt(i)
      val check = checks[child.id] ?: continue
      if (child.top + child.height > pos && child.top < pos + viewport) {
        // Position and content are checked for visible rows only: the apply budget deliberately leaves a
        // prepare-zone row at its previous placement until it is needed, which is not a stale frame.
        if (kotlin.math.abs(child.top - check.first) > 2f) {
          posMismatch++
        }
        visibleNow[child.id] = check.second
        val screenTop = (child.top - pos).toFloat()
        screenNow[child.id] = screenTop
        val before = lastVersions[child.id]
        val beforeScreen = lastScreen[child.id]
        // Stale content: the row is still at the same place on screen, but its binding changed. A jump that moves
        // every row at once (the tag reused somewhere else) is not a stale frame; the screen changed atomically.
        if (before != null && before != check.second && beforeScreen != null &&
            kotlin.math.abs(screenTop - beforeScreen) <= 2f) {
          staleContent++
        }
      }
    }
    lastVersions = visibleNow
    lastScreen = screenNow
    if (checkFrames % 30 == 0) {
      logCheck()
    }
  }

  fun setSticky(values: DoubleArray?) {
    if (values == null || values.size < 5 || values[0] == 0.0) {
      resetSticky()
      stickyTag = 0
      return
    }
    if (stickyTag != values[1].toInt()) {
      resetSticky()
    }
    stickyTag = values[1].toInt()
    stickyFlow = (values[2] * density).toFloat()
    stickySize = (values[3] * density).toFloat()
    stickyNext = if (values[4] < 0) -1f else (values[4] * density).toFloat()
    applySticky()
  }

  private fun resetSticky() {
    stickyView?.let {
      it.translationX = 0f
      it.translationY = 0f
      it.translationZ = 0f
    }
    stickyView = null
  }

  private fun applySticky() {
    if (stickyTag == 0) return
    val view = findViewById<View>(stickyTag) ?: return
    if (stickyView !== view) {
      resetSticky()
      stickyView = view
      // A pinned row sits at the viewport edge, over rows that were created after it (child order would hide it).
      view.translationZ = 1f
    }
    val pos = scrollPos().toFloat()
    var y = max(pos, stickyFlow)
    if (stickyNext >= 0) {
      y = min(y, stickyNext - stickySize)
    }
    val shift = y - stickyFlow
    setMainTranslation(view, shift)
  }

  // ---- Touch

  override fun dispatchTouchEvent(event: MotionEvent): Boolean {
    when (event.actionMasked) {
      MotionEvent.ACTION_DOWN -> {
            touchHeld = true
        downTime = event.eventTime
        pressX = event.x + scrollX
        pressY = event.y + scrollY
        longPressSent = false
        removeCallbacks(longPress)
        postDelayed(longPress, if (reorderable) min(ViewConfiguration.getLongPressTimeout(), 350).toLong() else ViewConfiguration.getLongPressTimeout().toLong())
        startTouch = mainOf(event)
        startCross = if (horizontal) event.y else event.x
      }
      MotionEvent.ACTION_MOVE -> {
        // A held finger drifts: a long press survives twice the slop, on either axis.
        val moved = max(abs(mainOf(event) - startTouch), abs((if (horizontal) event.y else event.x) - startCross))
        if (moved > (if (reorderable) 2 * touchSlop else touchSlop)) removeCallbacks(longPress)
      }
      MotionEvent.ACTION_UP -> {
        touchHeld = false
        removeCallbacks(longPress)
        val moved = abs(mainOf(event) - startTouch)
        if (!dragging && !longPressSent && moved <= touchSlop && dragView == null) {
          // A tap: the row's Pressable handles it through React Native's touch dispatch; the list only dismisses the
          // keyboard (keyboardShouldPersistTaps).
          dismissKeyboardForTap()
        }
      }
      MotionEvent.ACTION_CANCEL -> {
        touchHeld = false
        removeCallbacks(longPress)
      }
    }
    return super.dispatchTouchEvent(event)
  }

  /** Whether this list told the root view it took the touch (it then sends JS a cancel and no more moves). */
  private var inNativeGesture = false

  /**
   * The drag is the list's from here, as React Native's ScrollView does it (`handleInterceptedTouchEvent`): the root
   * view cancels the touch in JS (a row's Pressable lets go) and stops dispatching its moves to JS.
   */
  private fun nativeGestureStarted(event: MotionEvent) {
    if (!ReactNativeFeatureFlags.shouldTriggerResponderTransferOnScrollAndroid()) {
      NativeGestureUtil.notifyNativeGestureStarted(this, event)
      inNativeGesture = true
    }
  }

  private fun nativeGestureEnded(event: MotionEvent) {
    if (inNativeGesture) {
      inNativeGesture = false
      NativeGestureUtil.notifyNativeGestureEnded(this, event)
    }
  }

  override fun onInterceptTouchEvent(event: MotionEvent): Boolean {
    // A lifted row owns the touch whichever way the finger goes (a grid drag is often mostly sideways).
    if (dragView != null || liftPending) return true
    if (!scrollEnabled) return false
    when (event.actionMasked) {
      MotionEvent.ACTION_DOWN -> {
        lastTouch = mainOf(event)
        lastCross = if (horizontal) event.y else event.x
        if (flinging) {
          stopFling()
          dragging = true
          parent?.requestDisallowInterceptTouchEvent(true)
          nativeGestureStarted(event)
          return true
        }
        startNestedScroll(if (horizontal) ViewCompat.SCROLL_AXIS_HORIZONTAL else ViewCompat.SCROLL_AXIS_VERTICAL)
      }
      MotionEvent.ACTION_MOVE -> {
        val main = abs(mainOf(event) - lastTouch)
        val cross = abs((if (horizontal) event.y else event.x) - lastCross)
        if (main > (if (reorderable) 2 * touchSlop else touchSlop) && main > cross) {
          // Direction lock: mostly along the list's axis is ours.
          dragging = true
          // The drag starts here, before onTouchEvent sees a move: keyboardDismissMode has to fire from this path.
          dismissKeyboardForDrag()
          lastTouch = mainOf(event)
          parent?.requestDisallowInterceptTouchEvent(true)
          nativeGestureStarted(event)
          emitScroll(ScrollEventType.BEGIN_DRAG)
          return true
        }
      }
    }
    return dragging
  }

  override fun onTouchEvent(event: MotionEvent): Boolean {
    if (!scrollEnabled && dragView == null) return false
    val tracker = velocityTracker ?: VelocityTracker.obtain().also { velocityTracker = it }
    tracker.addMovement(event)
    when (event.actionMasked) {
      MotionEvent.ACTION_DOWN -> {
        lastTouch = mainOf(event)
        return true
      }
      MotionEvent.ACTION_MOVE -> {
        val position = mainOf(event)
        if (liftPending) {
          lastTouch = position
          return true
        }
        if (dragView != null) {
          moveReorder(position, if (horizontal) event.y else event.x, event.rawX, event.rawY)
          return true
        }
        var delta = (lastTouch - position).roundToInt()
        lastTouch = position
        if (!dragging && abs(delta) > 0) {
          dragging = true
          dismissKeyboardForDrag()
          emitScroll(ScrollEventType.BEGIN_DRAG)
        }
        if (dispatchNestedPreScroll(
            if (horizontal) (if (rtl) -delta else delta) else 0, if (horizontal) 0 else delta, nestedConsumed, nestedOffset)) {
          delta -= if (horizontal) (if (rtl) -nestedConsumed[0] else nestedConsumed[0]) else nestedConsumed[1]
        }
        tracker.computeCurrentVelocity(1000)
        dragVelocity = (if (horizontal) (if (rtl) tracker.xVelocity else -tracker.xVelocity) else -tracker.yVelocity)
        lastVelocity = dragVelocity.coerceIn(-maxFling, maxFling)
        val unapplied = scrollByInternal(delta)
        if (unapplied != 0 && bounces) {
          pullEdge(unapplied, event)
        }
        return true
      }
      MotionEvent.ACTION_UP,
      MotionEvent.ACTION_CANCEL -> {
        if (dragView != null) {
          dragging = false
          endReorder(event.actionMasked == MotionEvent.ACTION_CANCEL)
          recycleTracker()
          return true
        }
        tracker.computeCurrentVelocity(1000, maxFling)
        val velocity = (if (horizontal) (if (rtl) tracker.xVelocity else -tracker.xVelocity) else -tracker.yVelocity)
        val wasDragging = dragging
        dragging = false
        recycleTracker()
        startGlow.onRelease()
        endGlow.onRelease()
        stopNestedScroll()
        val wasPulling = refreshPull > 0f
        endRefreshPull()
        if (wasDragging) {
          emitScroll(ScrollEventType.END_DRAG)
          nativeGestureEnded(event)
          if (wasPulling || event.actionMasked == MotionEvent.ACTION_CANCEL) {
            lastVelocity = 0f
            publishScroll(0.0)
          } else if (abs(velocity) > minFling) {
            flingAndSnap(velocity.roundToInt())
          } else {
            lastVelocity = 0f
            publishScroll(0.0)
            snapAfterDrag()
          }
        }
        return true
      }
    }
    return true
  }

  private fun recycleTracker() {
    velocityTracker?.recycle()
    velocityTracker = null
  }

  private fun pullEdge(unapplied: Int, event: MotionEvent) {
    val fraction = abs(unapplied).toFloat() / max(1, viewportPx())
    val atStart = scrollPos() <= minScroll() && unapplied < 0
    val atEnd = scrollPos() >= maxScroll() && unapplied > 0
    val cross = (if (horizontal) event.y else event.x) / max(1, if (horizontal) height else width)
    if (atStart) startGlow.onPull(fraction, 1f - cross) else if (atEnd) endGlow.onPull(fraction, cross)
    invalidate()
  }

  // ---- Fling by delta

  /** A fling whose snapping lands on `target` in one deceleration; without a target it runs to its natural end. */
  private fun flingAndSnap(velocity: Int) {
    val projected = projectFling(velocity)
    val target = snapTargetPx(projected, velocity)
    if (target == null) {
      fling(velocity)
      return
    }
    // RN nudges the velocity toward the chosen target so the deceleration reaches it instead of the free-fling end.
    val start = scrollPos()
    val adjusted =
        when {
          target > start -> velocity + ((target - projected) * 10)
          target < start -> velocity - ((projected - target) * 10)
          else -> velocity
        }
    flingTo(if (adjusted != 0) adjusted else target - start, target)
  }

  private fun fling(velocity: Int) = flingTo(velocity, null)

  private fun flingTo(velocity: Int, target: Int?) {
    flinging = true
    lastFlingPos = scrollPos()
    lastVelocity = velocity.toFloat()
    emitScroll(ScrollEventType.MOMENTUM_BEGIN)
    val minMain = target ?: (Int.MIN_VALUE / 2)
    val maxMain = target ?: (Int.MAX_VALUE / 2)
    val over = if (target != null && (target == 0 || target == maxScroll())) viewportPx() / 2 else 0
    if (horizontal) {
      scroller.fling(lastFlingPos, 0, velocity, 0, minMain, maxMain, 0, 0, over, 0)
    } else {
      scroller.fling(0, lastFlingPos, 0, velocity, 0, 0, minMain, maxMain, 0, over)
    }
    postOnAnimation(flingStep)
  }

  private val flingStep = object : Runnable {
    override fun run() {
      if (!flinging) return
      val more = scroller.computeScrollOffset()
      val current = if (horizontal) scroller.currX else scroller.currY
      val delta = current - lastFlingPos
      lastFlingPos = current
      lastVelocity = scroller.currVelocity * (if (delta < 0) -1 else 1)
      val unapplied = scrollByInternal(delta)
      if (unapplied != 0) {
        if (unapplied < 0) startGlow.onAbsorb(abs(lastVelocity).roundToInt()) else endGlow.onAbsorb(abs(lastVelocity).roundToInt())
        invalidate()
        finishFling()
        return
      }
      if (more) {
        postOnAnimation(this)
      } else {
        finishFling()
      }
    }
  }

  private fun finishFling() {
    if (!flinging) return
    flinging = false
    scroller.abortAnimation()
    lastVelocity = 0f
    publishScroll(0.0)
    emitScroll(ScrollEventType.MOMENTUM_END)
  }

  private fun stopFling() {
    animator?.cancel()
    if (flinging) {
      flinging = false
      scroller.abortAnimation()
      lastVelocity = 0f
    }
  }

  fun animateTo(targetPx: Int) {
    stopFling()
    val clamped = targetPx.coerceIn(minScroll(), maxScroll())
    val from = scrollPos()
    animator = ValueAnimator.ofInt(from, clamped).apply {
      duration = 260
      interpolator = DecelerateInterpolator()
      addListener(
          object : AnimatorListenerAdapter() {
            private var cancelled = false

            override fun onAnimationCancel(animation: Animator) {
              cancelled = true
            }

            override fun onAnimationEnd(animation: Animator) {
              if (!cancelled) {
                publishScroll(0.0)
                emitScroll(ScrollEventType.MOMENTUM_END)
              }
            }
          }
      )
      var last = from
      addUpdateListener {
        val value = it.animatedValue as Int
        scrollByInternal(value - last)
        last = value
      }
      start()
    }
  }

  // ---- Reorder: the lifted row follows the finger on this thread; the core is told the centre

  private fun rowAt(x: Float, y: Float): View? {
    val px = x + scrollX
    val py = y + scrollY
    for (i in childCount - 1 downTo 0) {
      val child = getChildAt(i)
      if (child.visibility == View.VISIBLE && px >= child.left && px <= child.right && py >= child.top && py <= child.bottom) {
        return child
      }
    }
    return null
  }

  private fun beginReorder() {
    val view = rowAt(pressX - scrollX, pressY - scrollY) ?: return
    liftPending = true
    LoomListNative.publishDrag(id, 1, view.id, 0.0, 0.0)
    awaitLift(view, 0)
  }

  // The core decides whether the row can be lifted (a locked row cannot); the row is lifted once it says so.
  private fun awaitLift(view: View, frames: Int) {
    if (!touchHeld) {
      liftPending = false
      LoomListNative.publishDrag(id, 4, view.id, 0.0, 0.0)
      return
    }
    when (LoomListNative.dragStatus(id)) {
      1 -> lift(view, false)
      3 -> lift(view, true)
      2 -> liftPending = false
      else -> if (frames < 120) postOnAnimation { awaitLift(view, frames + 1) } else liftPending = false
    }
  }

  private fun lift(view: View, free: Boolean) {
    liftPending = false
    dragView = view
    dragGroup = LoomListNative.dragGroup(id)
    grabX = pressX - view.left
    grabY = pressY - view.top
    freeDrag = free
    dragTouchStartCross = if (horizontal) pressY else pressX
    dragOriginCross = (if (horizontal) view.top else view.left).toFloat()
    dragFingerCross = dragTouchStartCross
    dragStartTranslation = if (horizontal) (if (rtl) -view.translationX else view.translationX) else view.translationY
    dragTouchStart = if (horizontal) (if (rtl) contentPx() - pressX else pressX) else pressY
    dragOrigin = startOf(view).toFloat()
    dragFinger = dragTouchStart
    postOnAnimation(dragFrameStep)
    view.addOnLayoutChangeListener(dragLayoutListener)
    view.animate().scaleX(1.04f).scaleY(1.04f).setDuration(120).start()
    view.elevation = 12f * density
    parent?.requestDisallowInterceptTouchEvent(true)
  }

  /** Keeps the lifted row under the finger whatever slot the core has given it. */
  private fun applyDragTranslation() {
    val view = dragView ?: return
    if (hover != null) return
    val start = startOf(view).toFloat()
    val translation = dragOrigin + (dragFinger - dragTouchStart) - start
    setMainTranslation(view, translation)
    if (freeDrag) {
      val crossStart = (if (horizontal) view.top else view.left).toFloat()
      val cross = dragOriginCross + (dragFingerCross - dragTouchStartCross) - crossStart
      if (horizontal) view.translationY = cross else view.translationX = cross
    }
    // Props applied to the row while it is lifted (its new slot, a transition) must not take it below its neighbours.
    view.elevation = 12f * density
    view.translationZ = 12f * density
  }

  private fun dragCrossCenter(view: View): Float {
    val size = if (horizontal) view.height else view.width
    return dragOriginCross + (if (freeDrag) dragFingerCross - dragTouchStartCross else 0f) + size / 2f
  }

  private fun moveReorder(position: Float, crossPosition: Float, rawX: Float, rawY: Float) {
    val view = dragView ?: return
    dragFinger = position + scrollPos()
    dragFingerCross = crossPosition
    applyDragTranslation()
    val size = if (horizontal) view.width else view.height
    val center = dragOrigin + (dragFinger - dragTouchStart) + size / 2f
    if (dragGroup != 0) routeToList(view, rawX, rawY)
    if (hover == null) {
      // With a group, the core takes the row back into this list first if it had closed its slot.
      LoomListNative.publishDrag(id, if (dragGroup != 0) 6 else 2, view.id, center / density.toDouble(), dragCrossCenter(view) / density.toDouble())
    }
    // Autoscroll near the edges, faster the closer the finger is to them.
    val edge = viewportPx() * 0.15f
    val local = position
    autoScroll = when {
      local < edge -> -(edge - local) / edge * 18f * density
      local > viewportPx() - edge -> (local - (viewportPx() - edge)) / edge * 18f * density
      else -> 0f
    }
    if (autoScroll != 0f) {
      // Each step posts the next: a second chain per move event would multiply the speed.
      removeCallbacks(autoScrollStep)
      postOnAnimation(autoScrollStep)
    }
  }

  private val dragFrameStep = object : Runnable {
    override fun run() {
      if (dragView == null) return
      applyDragTranslation()
      postOnAnimation(this)
    }
  }

  private val autoScrollStep = object : Runnable {
    override fun run() {
      val view = dragView ?: return
      if (autoScroll == 0f) return
      val applied = autoScroll.roundToInt()
      scrollByInternal(applied)
      dragFinger += applied
      applyDragTranslation()
      val size = if (horizontal) view.width else view.height
      if (hover == null) LoomListNative.publishDrag(id, if (dragGroup != 0) 6 else 2, view.id, (dragOrigin + (dragFinger - dragTouchStart) + size / 2f) / density.toDouble(), dragCrossCenter(view) / density.toDouble())
      postOnAnimation(this)
    }
  }

  // A new slot arrives as a layout; the translation follows it in the same pass so the row never shows a frame off the finger.
  private val dragLayoutListener = View.OnLayoutChangeListener { v, _, _, _, _, _, _, _, _ ->
    if (v === dragView) applyDragTranslation()
  }

  private fun clearLifted(view: View) {
    view.animate().setListener(null)
    view.alpha = 1f
    view.scaleX = 1f
    view.scaleY = 1f
    view.translationX = 0f
    view.translationY = 0f
    view.elevation = 0f
    view.translationZ = 0f
  }

  private fun endReorder(cancelled: Boolean) {
    val view = dragView ?: return
    dragView = null
    view.removeOnLayoutChangeListener(dragLayoutListener)
    autoScroll = 0f
    val target = hover
    hover = null
    if (target != null) {
      // Over another list: it takes the row, this list closes the slot and both wait for the app's data.
      if (cancelled) {
        target.foreignLeft(id)
      } else {
        target.foreignDrop(id)
      }
      dropProxy(!cancelled)
    }
    proxyBitmap = null
    // The row's cell can be given another item while it settles, so the lifted look is cleared when the animation
    // ends or is cancelled, not left to the animation's end action alone.
    view.animate().scaleX(1f).scaleY(1f).translationX(0f).translationY(0f).setDuration(160)
      .setListener(object : AnimatorListenerAdapter() {
        override fun onAnimationEnd(animation: Animator) = clearLifted(view)
        override fun onAnimationCancel(animation: Animator) = clearLifted(view)
      }).start()
    LoomListNative.publishDrag(id, if (cancelled) 4 else if (target != null) 8 else 3, view.id, 0.0, 0.0)
  }

  // ---- Cross-list drag

  /** The list of this row's group under the finger (the innermost one), or null. */
  private fun listUnder(rawX: Float, rawY: Float): LoomListView? {
    val root = rootView
    val rootAt = IntArray(2)
    root.getLocationOnScreen(rootAt)
    val rect = android.graphics.Rect()
    var best: LoomListView? = null
    var bestArea = Long.MAX_VALUE
    for (candidate in liveViews()) {
      if (!candidate.isShown || LoomListNative.dragGroup(candidate.id) != dragGroup) continue
      if (!candidate.getGlobalVisibleRect(rect)) continue
      rect.offset(rootAt[0], rootAt[1])
      if (!rect.contains(rawX.toInt(), rawY.toInt())) continue
      val area = rect.width().toLong() * rect.height()
      if (area < bestArea) {
        best = candidate
        bestArea = area
      }
    }
    return best
  }

  private fun routeToList(view: View, rawX: Float, rawY: Float) {
    val over = listUnder(rawX, rawY)
    val target = if (over === this) null else over
    if (target !== hover) {
      leaveForeign(view)
      if (target != null) enterForeign(view, target)
    }
    val list = hover ?: return
    movePicture(rawX, rawY)
    list.foreignHover(id, rawX, rawY, grabX, grabY, view.width, view.height)
  }

  private fun enterForeign(view: View, target: LoomListView) {
    hover = target
    LoomListNative.publishDrag(id, 5, view.id, 0.0, 0.0)
    val bitmap = proxyBitmap ?: android.graphics.Bitmap.createBitmap(max(1, view.width), max(1, view.height), android.graphics.Bitmap.Config.ARGB_8888).also {
      view.draw(android.graphics.Canvas(it))
      proxyBitmap = it
    }
    val picture = android.graphics.drawable.BitmapDrawable(resources, bitmap)
    val root = rootView as? ViewGroup
    if (root != null) {
      root.overlay.add(picture)
      proxyRoot = root
      proxy = picture
    }
    // The core closes the row's slot and its cell goes hidden; the picture stands in for it.
    view.animate().cancel()
    view.alpha = 0f
    view.scaleX = 1f
    view.scaleY = 1f
    view.translationX = 0f
    view.translationY = 0f
    view.elevation = 0f
    view.translationZ = 0f
  }

  private fun leaveForeign(view: View) {
    val target = hover ?: return
    hover = null
    target.foreignLeft(id)
    dropProxy(false)
    view.alpha = 1f
    view.elevation = 12f * density
    view.translationZ = 12f * density
    view.animate().scaleX(1.04f).scaleY(1.04f).setDuration(120).start()
  }

  private fun movePicture(rawX: Float, rawY: Float) {
    val picture = proxy ?: return
    val rootAt = IntArray(2)
    proxyRoot?.getLocationOnScreen(rootAt)
    val left = (rawX - rootAt[0] - grabX).toInt()
    val top = (rawY - rootAt[1] - grabY).toInt()
    val bitmap = picture.bitmap
    picture.setBounds(left, top, left + bitmap.width, top + bitmap.height)
  }

  private fun dropProxy(fade: Boolean) {
    val picture = proxy ?: return
    val root = proxyRoot
    proxy = null
    proxyRoot = null
    if (!fade || root == null) {
      root?.overlay?.remove(picture)
      return
    }
    android.animation.ValueAnimator.ofInt(255, 0).apply {
      duration = 160
      addUpdateListener { picture.alpha = it.animatedValue as Int }
      addListener(object : AnimatorListenerAdapter() {
        override fun onAnimationEnd(animation: Animator) {
          root.overlay.remove(picture)
        }
      })
      start()
    }
  }

  // The target list's side: a row of another list is over it.
  private var foreignSource = 0
  private var foreignRawX = 0f
  private var foreignRawY = 0f
  private var foreignGrabX = 0f
  private var foreignGrabY = 0f
  private var foreignWidth = 0
  private var foreignHeight = 0
  private var foreignScroll = 0f

  private fun foreignHover(source: Int, rawX: Float, rawY: Float, grabX: Float, grabY: Float, width: Int, height: Int) {
    foreignSource = source
    foreignRawX = rawX
    foreignRawY = rawY
    foreignGrabX = grabX
    foreignGrabY = grabY
    foreignWidth = width
    foreignHeight = height
    publishForeign(1)
    val at = IntArray(2)
    getLocationOnScreen(at)
    val local = if (horizontal) (if (rtl) width - (rawX - at[0]) else rawX - at[0]) else rawY - at[1]
    val edge = viewportPx() * 0.15f
    foreignScroll = when {
      local < edge -> -(edge - local) / edge * 18f * density
      local > viewportPx() - edge -> (local - (viewportPx() - edge)) / edge * 18f * density
      else -> 0f
    }
    if (foreignScroll != 0f) {
      removeCallbacks(foreignScrollStep)
      postOnAnimation(foreignScrollStep)
    }
  }

  private val foreignScrollStep = object : Runnable {
    override fun run() {
      if (foreignSource == 0 || foreignScroll == 0f) return
      scrollByInternal(foreignScroll.roundToInt())
      publishForeign(1)
      postOnAnimation(this)
    }
  }

  private fun publishForeign(op: Int) {
    val at = IntArray(2)
    getLocationOnScreen(at)
    val rowLeft = foreignRawX - at[0] - foreignGrabX
    val rowTop = foreignRawY - at[1] - foreignGrabY
    val main = if (horizontal) foreignWidth else foreignHeight
    val cross = if (horizontal) foreignHeight else foreignWidth
    val center = (if (horizontal) (if (rtl) width - rowLeft - main else rowLeft) else rowTop) + scrollPos() + main / 2f
    val crossCenter = (if (horizontal) rowTop else rowLeft) + cross / 2f
    LoomListNative.publishForeign(id, op, foreignSource, main / density.toDouble(), center / density.toDouble(), crossCenter / density.toDouble())
  }

  private fun foreignLeft(source: Int) {
    foreignScroll = 0f
    LoomListNative.publishForeign(id, 2, source, 0.0, 0.0, 0.0)
    foreignSource = 0
  }

  private fun foreignDrop(source: Int) {
    foreignScroll = 0f
    publishForeign(3)
    foreignSource = 0
  }

  // ---- Edge glow

  override fun computeScroll() {
    super.computeScroll()
    if (boundsChanged) {
      boundsChanged = false
      if (scrollPos() > maxScroll()) {
        setScroll(maxScroll())
        onScrolled()
      }
    }
  }

  override fun verifyDrawable(who: android.graphics.drawable.Drawable): Boolean =
      who === refreshSpinner || super.verifyDrawable(who)

  // The platform's pull-to-refresh disc: it travels down from under `progressViewOffset` to rest 64dp below it,
  // an arrow while pulled and a spinner while refreshing. It stays fixed in the viewport over the rows.
  private fun drawRefresh(canvas: android.graphics.Canvas) {
    val diameter = 40f * density
    val pulled = refreshPull / refreshThreshold
    val progress = pulled.coerceIn(0f, 1f)
    // Past the threshold the disc resists the finger, as the platform's does.
    val top = refreshOffset - diameter + (progress + 0.25f * max(0f, pulled - 1f)) * (64f * density + diameter)
    if (!refreshing) {
      refreshSpinner.arrowEnabled = true
      refreshSpinner.setArrowScale(progress)
      refreshSpinner.setStartEndTrim(0f, 0.8f * progress)
      refreshSpinner.progressRotation = (-0.25f + 0.4f * progress + 2f * max(0f, pulled - 1f)) * 0.5f
      refreshSpinner.alpha = (76 + 179 * progress).toInt()
    } else {
      refreshSpinner.alpha = 255
    }
    val save = canvas.save()
    canvas.translate(scrollX + (width - diameter) / 2f, scrollY + top)
    val r = diameter / 2f
    canvas.drawCircle(r, r, r, refreshBackground)
    refreshSpinner.setBounds(0, 0, diameter.toInt(), diameter.toInt())
    refreshSpinner.draw(canvas)
    canvas.restoreToCount(save)
  }

  // Hardware-accelerated rendering records the view through dispatchDraw, not draw(Canvas): the edge glow and the
  // bench check have to live here or they never run.
  override fun dispatchDraw(canvas: android.graphics.Canvas) {
    super.dispatchDraw(canvas)
    if (refreshEnabled && !horizontal && refreshPull > 0f) {
      drawRefresh(canvas)
    }
    if (rowChecks != null) checkRows()
    if (!bounces) return
    var invalidate = false
    if (!startGlow.isFinished) {
      val save = canvas.save()
      startGlow.setSize(width, height)
      canvas.translate(scrollX.toFloat(), scrollY.toFloat())
      if (horizontal) {
        canvas.rotate(-90f)
        canvas.translate(-height.toFloat(), 0f)
      }
      invalidate = startGlow.draw(canvas) or invalidate
      canvas.restoreToCount(save)
    }
    if (!endGlow.isFinished) {
      val save = canvas.save()
      endGlow.setSize(width, height)
      canvas.translate(scrollX.toFloat(), scrollY.toFloat())
      if (horizontal) {
        canvas.translate(width.toFloat(), 0f)
        canvas.rotate(90f)
      } else {
        canvas.translate(-width.toFloat(), height.toFloat())
        canvas.rotate(180f, width.toFloat(), 0f)
      }
      invalidate = endGlow.draw(canvas) or invalidate
      canvas.restoreToCount(save)
    }
    if (invalidate) postInvalidateOnAnimation()
  }

  // ---- Size and lifecycle

  /** The per-frame apply budget: 4 ms at 60 Hz, scaled to this display. */
  private fun publishBudget() {
    val hz = display?.refreshRate?.takeIf { it > 1f } ?: 60f
    val budget = (4000f * 60f / hz).roundToInt().coerceIn(2000, 8000)
    LoomListNative.publishBudget(id, budget)
  }

  override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
    super.onSizeChanged(w, h, oldw, oldh)
    if (rtl && w != oldw) {
      val logical = max(0, contentPx() - oldw) - scrollX
      setScroll(logical.coerceIn(0, maxScroll()))
    }
    // The viewport changed: the core plans again around the same anchor (once it owns the position).
    publishScroll(0.0)
    publishBudget()
  }

  override fun onAttachedToWindow() {
    super.onAttachedToWindow()
    liveTags.add(id)
    synchronized(views) { views.add(java.lang.ref.WeakReference(this)) }
    if (refreshing) {
      refreshPull = refreshThreshold
      refreshSpinner.start()
    }
    publishBudget()
    publishScroll(0.0)
  }

  override fun onDetachedFromWindow() {
    stopFling()
    removeCallbacks(longPress)
    // A list that leaves the window mid-gesture must not keep a drag overlay, a frame loop or a spinner running.
    endReorder(true)
    removeCallbacks(dragFrameStep)
    removeCallbacks(autoScrollStep)
    removeCallbacks(foreignScrollStep)
    foreignScroll = 0f
    refreshAnimator?.cancel()
    refreshSpinner.stop()
    if (!refreshing) refreshPull = 0f
    liveTags.remove(id)
    synchronized(views) { views.removeAll { it.get() == null || it.get() === this } }
    if (rowChecks != null) logCheck()
    super.onDetachedFromWindow()
  }

  // ---- Accessibility: scroll actions move by a viewport (the rows are prepared by the core as it moves)

  override fun onInitializeAccessibilityNodeInfo(info: AccessibilityNodeInfo) {
    super.onInitializeAccessibilityNodeInfo(info)
    info.className = "android.widget.ScrollView"
    info.isScrollable = scrollEnabled
    if (scrollPos() > minScroll()) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD)
    if (scrollPos() < maxScroll()) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD)
  }

  override fun performAccessibilityAction(action: Int, arguments: android.os.Bundle?): Boolean {
    when (action) {
      AccessibilityNodeInfo.ACTION_SCROLL_FORWARD -> {
        animateTo(scrollPos() + viewportPx() * 3 / 4)
        return true
      }
      AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD -> {
        animateTo(scrollPos() - viewportPx() * 3 / 4)
        return true
      }
    }
    return super.performAccessibilityAction(action, arguments)
  }

  override fun canScrollVertically(direction: Int): Boolean {
    if (horizontal) return false
    return if (direction < 0) scrollPos() > minScroll() else scrollPos() < maxScroll()
  }

  override fun canScrollHorizontally(direction: Int): Boolean {
    if (!horizontal) return false
    return if (direction < 0) scrollPos() > minScroll() else scrollPos() < maxScroll()
  }

  override fun computeVerticalScrollRange(): Int = if (showsIndicator) contentPx() else 0
  override fun computeVerticalScrollOffset(): Int = reported().times(density).toInt()
  override fun computeVerticalScrollExtent(): Int = height

  // ---- NestedScrollingChild3

  override fun setNestedScrollingEnabled(enabled: Boolean) = nested.setNestedScrollingEnabled(enabled)
  override fun isNestedScrollingEnabled(): Boolean = nested.isNestedScrollingEnabled
  override fun startNestedScroll(axes: Int): Boolean = nested.startNestedScroll(axes)
  override fun stopNestedScroll() = nested.stopNestedScroll()
  override fun hasNestedScrollingParent(): Boolean = nested.hasNestedScrollingParent()
  override fun dispatchNestedScroll(dxConsumed: Int, dyConsumed: Int, dxUnconsumed: Int, dyUnconsumed: Int, offsetInWindow: IntArray?): Boolean =
      nested.dispatchNestedScroll(dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, offsetInWindow)
  override fun dispatchNestedPreScroll(dx: Int, dy: Int, consumed: IntArray?, offsetInWindow: IntArray?): Boolean =
      nested.dispatchNestedPreScroll(dx, dy, consumed, offsetInWindow)
  override fun dispatchNestedFling(velocityX: Float, velocityY: Float, consumed: Boolean): Boolean =
      nested.dispatchNestedFling(velocityX, velocityY, consumed)
  override fun dispatchNestedPreFling(velocityX: Float, velocityY: Float): Boolean = nested.dispatchNestedPreFling(velocityX, velocityY)
  override fun startNestedScroll(axes: Int, type: Int): Boolean = nested.startNestedScroll(axes, type)
  override fun stopNestedScroll(type: Int) = nested.stopNestedScroll(type)
  override fun hasNestedScrollingParent(type: Int): Boolean = nested.hasNestedScrollingParent(type)
  override fun dispatchNestedScroll(dxConsumed: Int, dyConsumed: Int, dxUnconsumed: Int, dyUnconsumed: Int, offsetInWindow: IntArray?, type: Int): Boolean =
      nested.dispatchNestedScroll(dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, offsetInWindow, type)
  override fun dispatchNestedScroll(dxConsumed: Int, dyConsumed: Int, dxUnconsumed: Int, dyUnconsumed: Int, offsetInWindow: IntArray?, type: Int, consumed: IntArray) =
      nested.dispatchNestedScroll(dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, offsetInWindow, type, consumed)
  override fun dispatchNestedPreScroll(dx: Int, dy: Int, consumed: IntArray?, offsetInWindow: IntArray?, type: Int): Boolean =
      nested.dispatchNestedPreScroll(dx, dy, consumed, offsetInWindow, type)

  // ---- NestedScrollingParent3: a list inside a row scrolls the row's list only along the parent's axis
  //. An inner list's horizontal drag starts a horizontal nested scroll, which a vertical parent
  // refuses; a vertical drag never starts one, so the outer list's normal interception takes it. This is the
  // direction lock, expressed by the axes contract rather than by a gesture heuristic.

  private val parentMainAxis: Int
    get() = if (horizontal) ViewCompat.SCROLL_AXIS_HORIZONTAL else ViewCompat.SCROLL_AXIS_VERTICAL

  override fun onStartNestedScroll(child: View, target: View, axes: Int, type: Int): Boolean =
      (axes and parentMainAxis) != 0

  override fun onNestedScrollAccepted(child: View, target: View, axes: Int, type: Int) {}

  override fun onStopNestedScroll(target: View, type: Int) {}

  private fun consumeNested(delta: Int, consumed: IntArray) {
    if (delta == 0) {
      return
    }
    val before = scrollPos()
    scrollByInternal(delta)
    consumed[if (horizontal) 0 else 1] += if (rtl) before - scrollPos() else scrollPos() - before
  }

  override fun onNestedPreScroll(target: View, dx: Int, dy: Int, consumed: IntArray, type: Int) {
    consumeNested(if (horizontal) (if (rtl) -dx else dx) else dy, consumed)
  }

  override fun onNestedScroll(
      target: View,
      dxConsumed: Int,
      dyConsumed: Int,
      dxUnconsumed: Int,
      dyUnconsumed: Int,
      type: Int,
      consumed: IntArray,
  ) {
    consumeNested(if (horizontal) (if (rtl) -dxUnconsumed else dxUnconsumed) else dyUnconsumed, consumed)
  }

  override fun onNestedScroll(
      target: View,
      dxConsumed: Int,
      dyConsumed: Int,
      dxUnconsumed: Int,
      dyUnconsumed: Int,
      type: Int,
  ) {
    onNestedScroll(target, dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, type, IntArray(2))
  }

  override fun onNestedFling(target: View, velocityX: Float, velocityY: Float, consumed: Boolean): Boolean = false

  override fun onNestedPreFling(target: View, velocityX: Float, velocityY: Float): Boolean = false

  // Un-typed variants (NestedScrollingParent).
  override fun onStartNestedScroll(child: View, target: View, axes: Int): Boolean =
      onStartNestedScroll(child, target, axes, ViewCompat.TYPE_TOUCH)

  override fun onNestedScrollAccepted(child: View, target: View, axes: Int) {
    onNestedScrollAccepted(child, target, axes, ViewCompat.TYPE_TOUCH)
  }

  override fun onStopNestedScroll(target: View) {
    onStopNestedScroll(target, ViewCompat.TYPE_TOUCH)
  }

  override fun onNestedScroll(
      target: View,
      dxConsumed: Int,
      dyConsumed: Int,
      dxUnconsumed: Int,
      dyUnconsumed: Int,
  ) {
    onNestedScroll(target, dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, ViewCompat.TYPE_TOUCH, IntArray(2))
  }

  override fun onNestedPreScroll(target: View, dx: Int, dy: Int, consumed: IntArray) {
    onNestedPreScroll(target, dx, dy, consumed, ViewCompat.TYPE_TOUCH)
  }

  companion object {
    /** The lists mounted on this process: apply costs are published to each after a batch. */
    internal val liveTags: MutableSet<Int> = java.util.Collections.synchronizedSet(java.util.HashSet())
    private val views = java.util.ArrayList<java.lang.ref.WeakReference<LoomListView>>()

    internal fun liveViews(): List<LoomListView> =
        synchronized(views) { views.mapNotNull { it.get() } }
  }
}
