/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric.mounting

import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import androidx.annotation.UiThread
import com.facebook.common.logging.FLog
import com.facebook.react.BuildConfig
import com.facebook.react.bridge.JavaOnlyMap
import com.facebook.react.bridge.ReadableMap
import com.facebook.react.bridge.ReadableArray
import com.facebook.react.bridge.UiThreadUtil
import com.facebook.react.bridge.ReadableNativeMap
import com.facebook.react.bridge.WritableMap
import com.facebook.react.common.annotations.UnstableReactNativeAPI
import com.facebook.react.common.mapbuffer.ReadableMapBuffer
import com.facebook.react.uimanager.StateWrapper
import com.facebook.react.uimanager.ReferenceStateWrapper
import com.facebook.react.uimanager.PixelUtil
import com.facebook.react.views.text.PreparedLayout
import java.util.LinkedHashMap
import java.util.concurrent.ConcurrentHashMap
import com.facebook.react.bridge.UIManager
import com.facebook.react.bridge.UIManagerListener
import java.util.function.BiConsumer
import kotlin.math.floor
import kotlin.math.round

/**
 * Direct UI-thread view applier for the standalone LOOM_RENDERER.
 *
 * It applies the phased operation batch produced by `LoomRenderer` against
 * [SurfaceMountingManager], so the same view manager, view state and view
 * recycling semantics apply as on the mount-item path, without going through
 * `MountItem` translation or the mount queue.
 *
 * The batch is flat: phase offsets delimit create/props, removals, insertions,
 * padding, layout, and delete instructions. Operation codes and integer operands live in
 * `instructions`, while the non-numeric operands (component names and prop
 * maps) are passed out of band in `objects`, in the order the operations
 * reference them. The operation layout is documented in
 * `LoomRenderer::DirectOperation` and mirrored in
 * `FabricMountingManager::directApplyBatch`.
 */
@UiThread
@OptIn(UnstableReactNativeAPI::class)
internal class LoomViewApplier(
    private val mountingManager: MountingManager,
    private val onFailure: BiConsumer<Int, String> = BiConsumer { _, _ -> },
    /** Notified around every batch actually applied, immediate or drained, as Fabric notifies them around its mount items. */
    private val listeners: List<UIManagerListener> = emptyList(),
    private val uiManager: UIManager? = null,
) {

  internal class BatchProfile {
    var totalNanos = 0L
    var propsCalls = 0
    var stateCalls = 0
    var layoutCalls = 0
    var otherCalls = 0
    var propsPreprocessNanos = 0L
    var propsManagerNanos = 0L
    var propsTotalNanos = 0L
    var stateNanos = 0L
    var layoutNanos = 0L
    var otherNanos = 0L
  }

  /** Matches FabricMountingManager::writeUpdateLayoutMountItem's round(scale()). */
  private fun dipToPixel(value: Float): Int = round(PixelUtil.toPixelFromDIP(value)).toInt()

  /** Matches FabricMountingManager: padding is floored, overflow insets are rounded. */
  private fun insetToPixel(op: Int, value: Float): Int =
      if (op == OP_PADDING) floor(PixelUtil.toPixelFromDIP(value)).toInt() else dipToPixel(value)

  /** Surfaces with a direct batch; which of their tags are direct is a flag of each view state. */
  private val directBatchSurfaces = HashSet<Int>()
  /** Direct ownership is a surface property; tags below track Java view state. */
  private val directSurfaces = HashSet<Int>()
  private val pendingBatches = HashMap<Int, ArrayDeque<PendingBatch>>()
  private val pendingImperative = HashMap<Int, ArrayDeque<PendingImperative>>()
  // Generations are read once per instruction to detect a surface that was
  // invalidated mid-batch, so the map is concurrent: writers still hold
  // `ownershipLock` for their read-modify-write and for the companion removals,
  // while the hot validity check needs no lock.
  private val surfaceGeneration = ConcurrentHashMap<Int, Long>()
  private val drainScheduled = HashSet<Int>()
  /** Prevents a ViewManager callback from interleaving a nested mount batch. */
  private val dispatchingSurfaces = HashSet<Int>()
  /** Cross-thread event ingress may inspect ownership while UI commits mutate it. */
  private val ownershipLock = Any()

  private data class PendingBatch(
      val instructions: IntArray,
      val objects: Array<Any?>,
      val stateMapBuffer: ReadableMapBuffer?,
      val stateTags: IntArray,
      val stateWrappers: Array<Any?>,
      val preparedTextTags: IntArray,
      val preparedTextLayouts: Array<Any?>,
      val phaseOffsets: IntArray?,
      val requiresTagReplacement: Boolean,
      val propsTable: LoomPropsTable?,
  )

  private class DirectMapBufferStateWrapper(
      override val stateDataMapBuffer: ReadableMapBuffer,
  ) : StateWrapper {
    override val stateData: ReadableNativeMap? = null

    override fun updateState(map: WritableMap) = Unit

    override fun destroyState() = Unit
  }

  private class DirectPreparedTextStateWrapper(
      override val stateDataReference: Any,
  ) : ReferenceStateWrapper {
    override val stateDataMapBuffer: ReadableMapBuffer? = null
    override val stateData: ReadableNativeMap? = null
    override fun updateState(map: WritableMap) = Unit
    override fun destroyState() = Unit
  }

  private sealed class PendingImperative(open val reactTag: Int) {
    data class Command(
        override val reactTag: Int,
        val commandName: String,
        val args: ReadableArray,
    ) : PendingImperative(reactTag)

    data class Accessibility(
        override val reactTag: Int,
        val eventType: String,
    ) : PendingImperative(reactTag)

    data class Responder(
        override val reactTag: Int,
        val isJSResponder: Boolean,
        val blockNativeResponder: Boolean,
    ) : PendingImperative(reactTag)
  }

  private fun surface(surfaceId: Int): SurfaceMountingManager {
    check(UiThreadUtil.isOnUiThread()) { "Direct Fabric view operations must run on the UI thread" }
    return mountingManager.getSurfaceManagerEnforced(surfaceId, "LoomViewApplier")
  }

  /**
   * True for tags this renderer created. Event dispatch for a direct surface is
   * routed to the JSI event manager instead of the Fabric event emitter, and
   * this is how that boundary is recognized.
   */
  fun isDirectTag(surfaceId: Int, reactTag: Int): Boolean =
      synchronized(ownershipLock) { directBatchSurfaces.contains(surfaceId) } &&
          mountingManager.getSurfaceManager(surfaceId)?.isDirect(reactTag) == true

  /**
   * Typed props for mounted views, applied now (an animation frame's paint, a native props write):
   * slot `i` of [table] belongs to `tags[i]`. A tag whose view is gone is skipped.
   */
  fun updateViewProps(tags: IntArray, table: LoomPropsTable) {
    com.facebook.react.views.view.LoomInvalidationBatch.begin()
    try {
      // One surface lookup and one registry read per surface, not per view.
      // Reused across frames; a nested frame (a setter driving another) gets its own.
      val handled =
          if (frameDepth++ > 0) BooleanArray(tags.size)
          else {
            if (frameHandled.size < tags.size) frameHandled = BooleanArray(tags.size)
            java.util.Arrays.fill(frameHandled, 0, tags.size, false)
            frameHandled
          }
      for (index in tags.indices) {
        if (handled[index] || !table.has(index)) continue
        mountingManager.getSurfaceManagerForView(tags[index])?.updatePropsTypedFrame(tags, table, handled)
        handled[index] = true // not found, or its surface is stopped
      }
    } finally {
      frameDepth--
      com.facebook.react.views.view.LoomInvalidationBatch.end()
    }
  }

  private var frameHandled = BooleanArray(0)
  private var frameDepth = 0

  fun isDirectSurface(surfaceId: Int): Boolean = synchronized(ownershipLock) {
    directSurfaces.contains(surfaceId)
  }

  fun getScrollOffsetPacked(surfaceId: Int, reactTag: Int): Long {
    check(UiThreadUtil.isOnUiThread()) { "Direct Fabric measurement must run on the UI thread" }
    return surface(surfaceId).getLiveScrollOffset(reactTag)
  }

  /**
   * The live scroll position of each of [scrollTags] and, when [locationTag] is not zero, that
   * view's location, packed as [getScrollOffsetPacked] packs them; the last element is the
   * location (zero when none was asked for).
   *
   * Scroll positions are plain reads of the views' scroll fields, so they may be read from any
   * thread: a JavaScript thread that measures a view then does not wait for the UI thread. A
   * location walks the view hierarchy and must run on the UI thread.
   */
  fun getLiveReadsPacked(surfaceId: Int, scrollTags: IntArray, locationTag: Int): LongArray {
    val surface = mountingManager.getSurfaceManagerEnforced(surfaceId, "LoomViewApplier")
    val reads = LongArray(scrollTags.size + 1)
    for (index in scrollTags.indices) {
      reads[index] = surface.getLiveScrollOffset(scrollTags[index])
    }
    if (locationTag != 0) {
      check(UiThreadUtil.isOnUiThread()) { "A live view location must be read on the UI thread" }
      reads[scrollTags.size] = surface.getLiveViewLocationInSurfacePacked(locationTag)
    }
    return reads
  }

  fun getViewLocationInSurfacePacked(surfaceId: Int, reactTag: Int): Long {
    check(UiThreadUtil.isOnUiThread()) { "Direct Fabric measurement must run on the UI thread" }
    return surface(surfaceId).getLiveViewLocationInSurfacePacked(reactTag)
  }

  /** Resolves legacy event calls that do not carry a surface id. */
  fun surfaceIdForDirectTag(reactTag: Int): Int? {
    val surfaceId = mountingManager.getSurfaceManagerForView(reactTag)?.surfaceId ?: return null
    return surfaceId.takeIf { isDirectTag(it, reactTag) }
  }

  fun clearSurface(surfaceId: Int) {
    synchronized(ownershipLock) {
      surfaceGeneration[surfaceId] = (surfaceGeneration[surfaceId] ?: 0L) + 1L
      directSurfaces.remove(surfaceId)
      directBatchSurfaces.remove(surfaceId)
      pendingBatches.remove(surfaceId)
      pendingImperative.remove(surfaceId)
      drainScheduled.remove(surfaceId)
      dispatchingSurfaces.remove(surfaceId)
    }
  }

  fun applyBatch(
      surfaceId: Int,
      instructions: IntArray,
      objects: Array<Any?>,
      stateMapBuffer: ReadableMapBuffer? = null,
      stateTags: IntArray = intArrayOf(),
      stateWrappers: Array<Any?> = emptyArray(),
      preparedTextTags: IntArray = intArrayOf(),
      preparedTextLayouts: Array<Any?> = emptyArray(),
      phaseOffsets: IntArray? = null,
      requiresTagReplacement: Boolean = false,
      propsTable: LoomPropsTable? = null,
  ) {
    val manager = surface(surfaceId)
    var deferred = false
    var shouldScheduleDrain = false
    var applyImmediately = false
    var scheduleGeneration = 0L
    synchronized(ownershipLock) {
      directSurfaces.add(surfaceId)
      if (!manager.isRootViewAttached || dispatchingSurfaces.contains(surfaceId) || LoomDrawGuard.drawing) {
        pendingBatches.getOrPut(surfaceId) { ArrayDeque() }
            .addLast(
                PendingBatch(
                    // The native encoder allocates these arrays per JNI call and
                    // never touches them afterwards, so holding the references is
                    // enough; copying them per deferred batch is wasted work.
                    instructions,
                    objects,
                    stateMapBuffer,
                    stateTags,
                    stateWrappers,
                    preparedTextTags,
                    preparedTextLayouts,
                    phaseOffsets,
                    requiresTagReplacement,
                    propsTable,
                ),
            )
        deferred = true
        if (!manager.isRootViewAttached && drainScheduled.add(surfaceId)) {
          shouldScheduleDrain = true
          scheduleGeneration = surfaceGeneration[surfaceId] ?: 0L
        }
      } else {
        dispatchingSurfaces.add(surfaceId)
        applyImmediately = true
      }
    }
    if (deferred) {
      // A batch deferred because a frame is drawing is drained right after the frame (drainPendingBatches).
      if (shouldScheduleDrain) {
        manager.scheduleDirectBatchOnViewAttach {
          synchronized(ownershipLock) {
            if ((surfaceGeneration[surfaceId] ?: 0L) != scheduleGeneration) {
              return@scheduleDirectBatchOnViewAttach
            }
            drainScheduled.remove(surfaceId)
          }
          drainPendingBatches(surfaceId)
        }
      }
      if (manager.isRootViewAttached) drainPendingBatches(surfaceId)
      return
    }
    if (applyImmediately) {
      try {
        applyBatchNow(
            surfaceId,
            manager,
            instructions,
            objects,
            stateMapBuffer,
            stateTags,
            stateWrappers,
            preparedTextTags,
            preparedTextLayouts,
            phaseOffsets,
            requiresTagReplacement,
            propsTable)
      } finally {
        synchronized(ownershipLock) { dispatchingSurfaces.remove(surfaceId) }
      }
      drainPendingBatches(surfaceId)
    }
  }

  /**
   * Imperative work is ordered after any direct batch that is waiting for the
   * root attachment. C++ state is published before Java ViewState exists, so
   * checking only the C++ tag would allow commands/responders/accessibility to
   * run against a missing Java view.
   */
  fun dispatchCommand(
      surfaceId: Int,
      reactTag: Int,
      commandName: String,
      args: ReadableArray,
  ) {
    enqueueImperative(
        surfaceId,
        PendingImperative.Command(reactTag, commandName, args),
    )
  }

  fun sendAccessibilityEvent(surfaceId: Int, reactTag: Int, eventType: String) {
    if (eventType !in ACCESSIBILITY_EVENT_TYPES) {
      throw IllegalArgumentException(
          "sendAccessibilityEventFromJS: invalid eventType $eventType",
      )
    }
    enqueueImperative(
        surfaceId,
        PendingImperative.Accessibility(reactTag, eventType),
    )
  }

  fun setJSResponder(
      surfaceId: Int,
      reactTag: Int,
      isJSResponder: Boolean,
      blockNativeResponder: Boolean,
  ) {
    enqueueImperative(
        surfaceId,
        PendingImperative.Responder(reactTag, isJSResponder, blockNativeResponder),
    )
  }

  private fun enqueueImperative(surfaceId: Int, operation: PendingImperative) {
    val manager = surface(surfaceId)
    var runNow = false
    var shouldScheduleDrain = false
    var scheduleGeneration = 0L
    synchronized(ownershipLock) {
      val canRunNow =
          manager.isRootViewAttached &&
              pendingBatches[surfaceId].isNullOrEmpty() &&
              (!requiresMountedTarget(operation) ||
                  isDirectTag(surfaceId, operation.reactTag))
      if (canRunNow) {
        runNow = true
      } else {
        pendingImperative.getOrPut(surfaceId) { ArrayDeque() }.addLast(operation)
        if (!manager.isRootViewAttached && drainScheduled.add(surfaceId)) {
          shouldScheduleDrain = true
          scheduleGeneration = surfaceGeneration[surfaceId] ?: 0L
        }
      }
    }
    if (runNow) {
      applyImperative(manager, surfaceId, operation)
    }
    if (shouldScheduleDrain) {
      manager.scheduleDirectBatchOnViewAttach {
          synchronized(ownershipLock) {
            if ((surfaceGeneration[surfaceId] ?: 0L) != scheduleGeneration) {
              return@scheduleDirectBatchOnViewAttach
            }
            drainScheduled.remove(surfaceId)
          }
          drainPendingBatches(surfaceId)
      }
    }
  }

  private fun drainPendingBatches(surfaceId: Int) {
    if (LoomDrawGuard.drawing) {
      LoomDrawGuard.afterDraw(surfaceId) { drainPendingBatches(surfaceId) }
      return
    }
    // A drain queued behind a draw can outlive its surface: a stopped surface has nothing left to apply.
    val manager = mountingManager.getSurfaceManager(surfaceId) ?: return
    while (true) {
      val batches = synchronized(ownershipLock) {
        if (!manager.isRootViewAttached || dispatchingSurfaces.contains(surfaceId)) {
          return
        }
        val selectedBatches = pendingBatches.remove(surfaceId)
        if (selectedBatches != null && selectedBatches.isNotEmpty()) {
          dispatchingSurfaces.add(surfaceId)
        }
        selectedBatches
      }
      if (batches.isNullOrEmpty()) break
      try {
        while (batches.isNotEmpty()) {
          val batch = batches.removeFirst()
          applyBatchNow(
              surfaceId,
              manager,
              batch.instructions,
              batch.objects,
              batch.stateMapBuffer,
              batch.stateTags,
              batch.stateWrappers,
              batch.preparedTextTags,
              batch.preparedTextLayouts,
              batch.phaseOffsets,
              batch.requiresTagReplacement,
              batch.propsTable,
          )
        }
      } finally {
        synchronized(ownershipLock) { dispatchingSurfaces.remove(surfaceId) }
      }
    }
    drainPendingImperative(surfaceId, manager)
  }

  // Profiling builds only: how often the typed RCTView create path applies, and which keys stop it.
  // `any` charges a missed view to every key that stops it; `only` counts the views with one such key.
  private var typedHits = 0
  private var typedMisses = 0
  private val typedAnyKeys = HashMap<String, Int>()
  private val typedOnlyKeys = HashMap<String, Int>()
  private var typedLogged = 0
  private var equivDumpScheduled = false

  private fun recordTypedAttempt(hit: Boolean, noTable: String?) {
    if (hit) {
      typedHits++
      return
    }
    typedMisses++
    val keys = if (noTable != null) listOf(noTable) else typedViewProps.missKeys.distinct()
    for (key in keys) typedAnyKeys[key] = (typedAnyKeys[key] ?: 0) + 1
    if (keys.size == 1) typedOnlyKeys[keys[0]] = (typedOnlyKeys[keys[0]] ?: 0) + 1
  }

  /** Logged once per batch that created RCTViews; the last line of a run is the total. */
  private fun logTypedStats() {
    if (typedHits + typedMisses == typedLogged) return
    typedLogged = typedHits + typedMisses
    val top = { m: HashMap<String, Int> -> m.entries.sortedByDescending { it.value }.take(10).joinToString(",") { "${it.key}:${it.value}" } }
    Log.i("LoomTypedStats", "hits=$typedHits misses=$typedMisses any=${top(typedAnyKeys)} only=${top(typedOnlyKeys)}")
  }

  /** Scratch for the typed RCTView create path; the applier runs on the UI thread only. */
  private val typedViewProps = LoomTypedViewProps()

  private fun drainPendingImperative(
      surfaceId: Int,
      manager: SurfaceMountingManager,
  ) {
    while (true) {
      val next = synchronized(ownershipLock) {
        if (!manager.isRootViewAttached ||
            pendingBatches[surfaceId]?.isNotEmpty() == true) {
          return
        }
        val operations = pendingImperative[surfaceId] ?: return
        if (operations.isEmpty()) {
          pendingImperative.remove(surfaceId)
          return
        }
        val operation = operations.removeFirst()
        val shouldDrop = requiresMountedTarget(operation) &&
            !isDirectTag(surfaceId, operation.reactTag)
        if (operations.isEmpty()) pendingImperative.remove(surfaceId)
        operation to shouldDrop
      }
      val operation = next.first
      if (next.second) {
        val message = "Dropping imperative operation for unmounted direct tag ${operation.reactTag} on surface $surfaceId"
        if (!com.facebook.react.fabric.LoomPlatform.reportViewProblem(operation.reactTag, message, false)) {
          FLog.e("LoomViewApplier", message)
        }
        continue
      }
      applyImperative(manager, surfaceId, operation)
    }
  }

  private fun applyImperative(
      manager: SurfaceMountingManager,
      surfaceId: Int,
      operation: PendingImperative,
  ) {
    when (operation) {
      is PendingImperative.Command -> {
        // A legacy view manager's command arrives as its number in a string ("1"), as Fabric's interop receives it.
        val commandId = operation.commandName.toIntOrNull()
        if (commandId != null) {
          mountingManager.receiveCommand(surfaceId, operation.reactTag, commandId, operation.args)
        } else {
          mountingManager.receiveCommand(surfaceId, operation.reactTag, operation.commandName, operation.args)
        }
      }
      is PendingImperative.Accessibility -> {
        val eventType =
            when (operation.eventType) {
              "focus" -> android.view.accessibility.AccessibilityEvent.TYPE_VIEW_FOCUSED
              "windowStateChange" ->
                  android.view.accessibility.AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED
              "click" -> android.view.accessibility.AccessibilityEvent.TYPE_VIEW_CLICKED
              "viewHoverEnter" -> android.view.accessibility.AccessibilityEvent.TYPE_VIEW_HOVER_ENTER
              else -> error("validated accessibility event type")
            }
        mountingManager.sendAccessibilityEvent(surfaceId, operation.reactTag, eventType)
      }
      is PendingImperative.Responder ->
          if (operation.isJSResponder) {
            mountingManager.getSurfaceManagerEnforced(surfaceId, "setJSResponder")
                .setJSResponder(
                    operation.reactTag,
                    operation.reactTag,
                    operation.blockNativeResponder,
                )
          } else {
            mountingManager.clearJSResponder()
          }
    }
  }

  private fun requiresMountedTarget(operation: PendingImperative): Boolean =
      operation !is PendingImperative.Responder || operation.isJSResponder

  /** Set while applying a batch that creates replay-range tags (the snapshot replay's own mount). */
  private var replayBatchApplied = false

  private fun applyBatchNow(
      surfaceId: Int,
      manager: SurfaceMountingManager,
      instructions: IntArray,
      objects: Array<Any?>,
      stateMapBuffer: ReadableMapBuffer?,
      stateTags: IntArray,
      stateWrappers: Array<Any?>,
      preparedTextTags: IntArray,
      preparedTextLayouts: Array<Any?>,
      phaseOffsets: IntArray?,
      requiresTagReplacement: Boolean,
      propsTable: LoomPropsTable?,
  ) {
    // Loom (debug builds only): the jank reporter times the apply (JankReporter.cpp, shared with iOS).
    if (BuildConfig.DEBUG) com.facebook.react.fabric.LoomPlatform.nativeJankApplyBegin()
    // One invalidation walk per container for the whole batch (ReactViewGroup.onDescendantInvalidated).
    com.facebook.react.views.view.LoomInvalidationBatch.begin()
    val notify = uiManager != null && listeners.isNotEmpty()
    if (notify) for (listener in listeners) listener.willMountItems(uiManager!!)
    try {
      applyBatchNowInternal(
          surfaceId,
          manager,
          instructions,
          objects,
          stateMapBuffer,
          stateTags,
          stateWrappers,
          preparedTextTags,
          preparedTextLayouts,
          phaseOffsets,
          requiresTagReplacement,
          propsTable,
      )
    } finally {
      if (notify) {
        for (listener in listeners) listener.didMountItems(uiManager!!)
        for (listener in listeners) listener.didDispatchMountItems(uiManager!!)
      }
      com.facebook.react.views.view.LoomInvalidationBatch.end()
      if (BuildConfig.DEBUG) com.facebook.react.fabric.LoomPlatform.nativeJankApplyEnd()
    }
    if (replayBatchApplied) {
      // The replayed tree has been placed: its first frame is drawn at the next vsync, so a native
      // splash may hide there instead of waiting for JavaScript (LoomSnapshotEvents).
      replayBatchApplied = false
      android.view.Choreographer.getInstance().postFrameCallback {
        com.facebook.react.fabric.LoomStartup.firstReplayedFrame(if (manager.getViewExists(surfaceId)) manager.getView(surfaceId) else null)
      }
    }
  }

  private fun applyBatchNowInternal(
      surfaceId: Int,
      manager: SurfaceMountingManager,
      instructions: IntArray,
      objects: Array<Any?>,
      stateMapBuffer: ReadableMapBuffer?,
      stateTags: IntArray,
      stateWrappers: Array<Any?>,
      preparedTextTags: IntArray,
      preparedTextLayouts: Array<Any?>,
      phaseOffsets: IntArray?,
      // Deprecated, always false: the batch retires a replaced view itself (see OP_DELETE below).
      @Suppress("UNUSED_PARAMETER") requiresTagReplacement: Boolean,
      propsTable: LoomPropsTable?,
  ) {
    // A big batch creates many plain and text views: build them off the UI thread meanwhile.
    var plainViews = 0
    var textViews = 0
    if (viewPoolEnabled) {
      var imageViews = 0
      var textInputs = 0
      var switches = 0
      if (phaseOffsets != null) {
        // Creates and props updates come first (a create is 3 ints and 2 objects, an update 2 ints and 1),
        // with the removes (4 ints) and delete (2 ints) that retire a view replaced under the same tag.
        var at = 0
        var slot = 0
        while (at < phaseOffsets[1]) {
          when (instructions[at]) {
            OP_CREATE -> {
              if (instructions[at + 2] != 0) {
                when (objects[slot]) {
                  "RCTView" -> plainViews++
                  "RCTText" -> textViews++
                  "RCTImageView" -> imageViews++
                  "AndroidTextInput" -> textInputs++
                  "AndroidSwitch" -> switches++
                }
              }
              at += 3
              slot += 2
            }
            OP_UPDATE_PROPS -> {
              at += 2
              slot += 1
            }
            OP_REMOVE -> at += 4
            else -> at += 2 // OP_DELETE
          }
        }
      }
      if (plainViews + textViews + imageViews >= VIEW_POOL_MINIMUM) {
        val others = HashMap<String, Pair<LoomPrebuiltViews, Int>>()
        for ((name, count) in arrayOf("RCTImageView" to imageViews, "AndroidTextInput" to textInputs, "AndroidSwitch" to switches)) {
          if (count > 0) manager.prebuiltViews(name)?.let { others[name] = it to count }
        }
        manager.context?.let { LoomViewPool.prewarm(surfaceId, it, plainViews, textViews, others) }
      }
    }
    val profile = if (BuildConfig.LOOM_PROFILE) BatchProfile() else null
    val batchStartNanos = profile?.let { SystemClock.elapsedRealtimeNanos() } ?: 0L
    val surfaceManager = profile?.let { mountingManager.getSurfaceManager(surfaceId) }
    if (profile != null) surfaceManager?.beginDirectBatchProfile(profile)
    val batchGeneration = surfaceGeneration[surfaceId] ?: 0L
    var failingOpcode = "DECODE"
    // Not nullable, to box nothing for each operation; the main loop's is read from the instructions on failure.
    var failingTag = NO_FAILING_TAG
    var failingOffset = -1
    fun surfaceGenerationIsCurrent(): Boolean =
        (surfaceGeneration[surfaceId] ?: 0L) == batchGeneration

    try {
    if (phaseOffsets != null) {
      var validOffsets = phaseOffsets.size == 7 &&
          phaseOffsets.first() == 0 && phaseOffsets.last() == instructions.size
      for (offsetIndex in 1 until phaseOffsets.size) {
        validOffsets = validOffsets &&
            phaseOffsets[offsetIndex - 1] <= phaseOffsets[offsetIndex]
      }
      check(validOffsets) {
        "Invalid direct mount phase offsets"
      }
    }
    synchronized(ownershipLock) {
      directBatchSurfaces.add(surfaceId)
    }
    val statesByTag = LinkedHashMap<Int, StateWrapper>(stateTags.size)
    if (stateMapBuffer != null) {
      val tags = stateMapBuffer.getIntBuffer(0)
      val states = stateMapBuffer.getMapBufferList(1)
      for (stateIndex in tags.indices) {
        statesByTag[tags[stateIndex]] = DirectMapBufferStateWrapper(states[stateIndex])
      }
    }
    for (stateIndex in stateTags.indices) {
      val stateWrapper = stateWrappers.getOrNull(stateIndex) as? StateWrapper ?: continue
      statesByTag[stateTags[stateIndex]] = stateWrapper
    }
    check(preparedTextTags.size == preparedTextLayouts.size) {
      "Prepared text state tags and layouts must have matching lengths"
    }
    for (stateIndex in preparedTextTags.indices) {
      val prepared = preparedTextLayouts[stateIndex] as? PreparedLayout
          ?: error("Prepared text state ${preparedTextTags[stateIndex]} is not a PreparedLayout")
      statesByTag[preparedTextTags[stateIndex]] = DirectPreparedTextStateWrapper(prepared)
    }
    var index = 0
    var objectIndex = 0
    val deletedTags = HashSet<Int>()
    if (phaseOffsets != null) {
      var deleteIndex = phaseOffsets[5]
      while (deleteIndex < phaseOffsets[6]) {
        check(instructions[deleteIndex] == OP_DELETE) { "Expected delete in delete phase" }
        val deletedTag = instructions[deleteIndex + 1]
        deletedTags.add(deletedTag)
        deleteIndex += 2
      }
    }
    // Padding waits for state, as on Fabric: a view's first state may reset it (TextInput clears the theme's).
    val primaryEnd = phaseOffsets?.get(3) ?: instructions.size
    val sampleCost = applyCostListeners.isNotEmpty()
    var createdTags = IntArray(64)
    var createdCount = 0
    try {
    while (index < primaryEnd) {
      if (!surfaceGenerationIsCurrent()) return
      failingOffset = index
      val op = instructions[index++]
      failingOpcode = opcodeName(op)
      failingTag = NO_FAILING_TAG
      when (op) {
        OP_CREATE -> {
          val tag = instructions[index++]
          val isLayoutable = instructions[index++] != 0
          val componentName = objects[objectIndex++] as String
          LoomViewPool.noteCreate(surfaceId, componentName)
          val propsSlot = objectIndex++
          // A plain RCTView with only the typed keys skips the props map (see createViewTyped).
          val typedCandidate = isLayoutable && componentName == "RCTView"
          typedViewProps.missKey = null
          val typed = typedCandidate && objects[propsSlot] == null &&
              propsTable != null && manager.rctViewNativeKeys?.let { propsTable.typedViewProps(propsSlot, it, typedViewProps) } == true
          if (BuildConfig.LOOM_PROFILE && typedCandidate) {
            recordTypedAttempt(typed, if (objects[propsSlot] != null) "javaObjectSlot" else if (typedViewProps.missKey == null) "replacedManager" else null)
          }
          val javaProps = objects[propsSlot] as ReadableMap?
          // State travels in the same JNI batch as its create/update operations.
          // Pass it through the normal ViewManager creation contract for newly
          // created nodes, then apply any remaining states after the batch.
          val initialState = statesByTag.remove(tag)
          if (createdCount == createdTags.size) createdTags = createdTags.copyOf(createdCount * 2)
          createdTags[createdCount++] = tag
          // Creating a tag whose ViewState is still registered would silently bind
          // the new generation to the previous view, because
          // `SurfaceMountingManager.createView` returns early when a view exists.
          // Retire the old state first and fail loudly when it cannot be removed
          // (the batch normally retires it itself, before this create).
          if (manager.getViewExists(tag)) {
            manager.deleteView(tag)
            check(!manager.getViewExists(tag)) {
              "Cannot create Loom renderer tag $tag while its previous view is retained " +
                  "for an active touch"
            }
          }
          // `isLayoutable == false` still registers a view state: the tag keeps
          // its props, event routing, commands and accessibility, it just does
          // not get a view. Such tags are never inserted into a parent.
          val createStart = if (sampleCost) System.nanoTime() else 0L
          traced({ "loom.create:$componentName" }) {
            profileTimed(profile, "createView") {
              // A plain RCTView with only the typed keys: one composite background, no setters by
              // name. Any other view whose manager allows it: typed props, no map. Else the map.
              try {
                val created =
                    (typed && manager.createViewTyped(tag, typedViewProps, initialState)) ||
                        (javaProps == null && propsTable != null && isLayoutable &&
                            propsTable.has(propsSlot) &&
                            manager.createViewFromTable(componentName, tag, propsTable, propsSlot, initialState))
                if (!created) {
                  manager.createView(
                      componentName,
                      tag,
                      javaProps ?: propsTable?.mapAt(propsSlot) ?: error("Direct create $tag has no props"),
                      initialState,
                      null,
                      isLayoutable)
                }
              } catch (failure: Throwable) {
                // A replayed view is created before the app's JavaScript runs, so a library view whose props need state
                // JavaScript sets up (a registry, a module) can throw. It must not stop the surface: the view is created
                // without props and they are applied again once JavaScript is running.
                if (!isReplayTag(tag)) {
                  throw failure
                }
                FLog.w("LoomViewApplier", "Replayed $componentName $tag: its props are applied later", failure)
                if (manager.getViewExists(tag)) {
                  manager.deleteView(tag)
                }
                val props = javaProps ?: propsTable?.mapAt(propsSlot) ?: throw failure
                manager.createView(componentName, tag, JavaOnlyMap(), initialState, null, isLayoutable)
                pendingReplayProps.add(tag)
                retryReplayProps(manager, tag, props, 8)
              }
            }
          }
          if (sampleCost) {
            costCreateUs = noteCost(costCreateUs, createStart)
            costSamples++
          }
        }
        OP_UPDATE_PROPS -> {
          val tag = instructions[index++]
          pendingReplayProps.remove(tag)
          val propsSlot = objectIndex++
          val patchStart = if (sampleCost) System.nanoTime() else 0L
          traced({ "loom.updateProps" }) {
            val javaProps = objects[propsSlot] as ReadableMap?
            if (javaProps == null && propsTable != null && propsTable.has(propsSlot)) {
              manager.updatePropsTyped(tag, propsTable, propsSlot)
            } else {
              manager.updateProps(
                  tag, javaProps ?: error("Direct props update $tag has no props"))
            }
          }
          if (sampleCost) {
            costPatchUs = noteCost(costPatchUs, patchStart)
            costSamples++
          }
        }
        OP_INSERT -> {
          val parentTag = instructions[index++]
          val tag = instructions[index++]
          val position = instructions[index++]
          // A replayed view placed in the tree: this batch shows the replay. Creating one is not enough, a big
          // commit sends its creates ahead in a batch of their own (emitEarlyCreates) while it lays out.
          if (tag >= 1_000_000_000) replayBatchApplied = true
          val attachStart = if (sampleCost) System.nanoTime() else 0L
          // A view created ahead of this batch gets its state here, before it is attached, as one created in it does: a
          // field that takes focus when attached must already hold its text.
          if (statesByTag.isNotEmpty()) {
            statesByTag.remove(tag)?.let { state ->
              profileTimed(profile, "state") { manager.updateState(tag, state) }
            }
          }
          profileTimed(profile, "insert") { manager.addViewAt(parentTag, tag, position) }
          if (sampleCost) {
            costAttachUs = noteCost(costAttachUs, attachStart)
            costSamples++
          }
        }
        OP_INSERT_LAYOUT -> {
          val parentTag = instructions[index++]
          val tag = instructions[index++]
          val position = instructions[index++]
          if (tag >= 1_000_000_000) replayBatchApplied = true
          val attachStart = if (sampleCost) System.nanoTime() else 0L
          // A view created ahead of this batch gets its state here, before it is attached, as one created in it does: a
          // field that takes focus when attached must already hold its text.
          if (statesByTag.isNotEmpty()) {
            statesByTag.remove(tag)?.let { state ->
              profileTimed(profile, "state") { manager.updateState(tag, state) }
            }
          }
          profileTimed(profile, "insert") { manager.addViewAt(parentTag, tag, position) }
          if (sampleCost) {
            costAttachUs = noteCost(costAttachUs, attachStart)
            costSamples++
          }
          val displayType = instructions[index++]
          val layoutDirection = instructions[index++]
          val x = dipToPixel(Float.fromBits(instructions[index]))
          val y = dipToPixel(Float.fromBits(instructions[index + 1]))
          val width = dipToPixel(Float.fromBits(instructions[index + 2]))
          val height = dipToPixel(Float.fromBits(instructions[index + 3]))
          index += 4
          profileTimed(profile, "layout") {
            manager.updateLayout(tag, parentTag, x, y, width, height, displayType, layoutDirection)
          }
          profile?.layoutCalls = (profile?.layoutCalls ?: 0) + 1
        }
        OP_REMOVE -> {
          val parentTag = instructions[index++]
          val tag = instructions[index++]
          val position = instructions[index++]
          profileTimed(profile, "remove") { manager.removeViewAt(tag, parentTag, position) }
        }
        OP_LAYOUT -> {
          index += 8
        }
        OP_PADDING, OP_OVERFLOW_INSET -> {
          val tag = instructions[index++]
          val left = insetToPixel(op, Float.fromBits(instructions[index++]))
          val top = insetToPixel(op, Float.fromBits(instructions[index++]))
          val right = insetToPixel(op, Float.fromBits(instructions[index++]))
          val bottom = insetToPixel(op, Float.fromBits(instructions[index++]))
          if (op == OP_PADDING) {
            profileTimed(profile, "padding") { manager.updatePadding(tag, left, top, right, bottom) }
          } else {
            profileTimed(profile, "padding") { manager.updateOverflowInset(tag, left, top, right, bottom) }
          }
        }
        OP_DELETE -> {
          val tag = instructions[index++]
          if (phaseOffsets != null) {
            // Only a retire reaches this loop: the core puts the delete of a view replaced under
            // the same tag before the create that reuses the tag. It is applied here, in order.
            manager.setDirect(tag, false)
            if (manager.getViewExists(tag)) {
              profileTimed(profile, "delete") { manager.deleteView(tag) }
              check(!manager.getViewExists(tag)) {
                "Cannot reuse Loom renderer tag $tag while its previous view is retained " +
                    "for an active touch"
              }
            }
          } else {
            deletedTags.add(tag)
          }
        }
        else -> throw IllegalStateException("Unknown direct operation in UI-thread batch")
      }
    }
    } finally {
      if (createdCount > 0) {
        for (i in 0 until createdCount) manager.setDirect(createdTags[i], true)
      }
    }
    for ((reactTag, stateWrapper) in statesByTag) {
      if (!surfaceGenerationIsCurrent()) return
      failingOpcode = "STATE"
      failingTag = reactTag
      val shouldApply = reactTag !in deletedTags && isDirectTag(surfaceId, reactTag)
      if (shouldApply) {
        profileTimed(profile, "state") { manager.updateState(reactTag, stateWrapper) }
        profile?.stateCalls = (profile?.stateCalls ?: 0) + 1
      }
    }
    // Padding, layout and deletes are explicit trailing phases, after props and state.
    // This avoids rescanning and decoding operations that are already applied.
    if (phaseOffsets != null) {
      index = phaseOffsets[3]
      while (index < phaseOffsets[4]) {
        if (!surfaceGenerationIsCurrent()) return
        failingOffset = index
        val op = instructions[index++]
        failingOpcode = opcodeName(op)
        val tag = instructions[index++]
        failingTag = tag
        check(op == OP_PADDING || op == OP_OVERFLOW_INSET) { "Expected padding in padding phase" }
        val left = insetToPixel(op, Float.fromBits(instructions[index++]))
        val top = insetToPixel(op, Float.fromBits(instructions[index++]))
        val right = insetToPixel(op, Float.fromBits(instructions[index++]))
        val bottom = insetToPixel(op, Float.fromBits(instructions[index++]))
        if (op == OP_PADDING) {
          profileTimed(profile, "padding") { manager.updatePadding(tag, left, top, right, bottom) }
        } else {
          profileTimed(profile, "padding") { manager.updateOverflowInset(tag, left, top, right, bottom) }
        }
      }
      index = phaseOffsets[4]
      while (index < phaseOffsets[5]) {
        if (!surfaceGenerationIsCurrent()) return
        failingOffset = index
        failingOpcode = opcodeName(instructions[index])
        failingTag = instructions.getOrNull(index + 1) ?: NO_FAILING_TAG
        check(instructions[index++] == OP_LAYOUT) { "Expected layout in layout phase" }
        val tag = instructions[index++]
        val parentTag = instructions[index++]
        val displayType = instructions[index++]
        val layoutDirection = instructions[index++]
        val x = dipToPixel(Float.fromBits(instructions[index]))
        val y = dipToPixel(Float.fromBits(instructions[index + 1]))
        val width = dipToPixel(Float.fromBits(instructions[index + 2]))
        val height = dipToPixel(Float.fromBits(instructions[index + 3]))
        index += 4
        profileTimed(profile, "layout") {
          manager.updateLayout(tag, parentTag, x, y, width, height, displayType, layoutDirection)
        }
        profile?.layoutCalls = (profile?.layoutCalls ?: 0) + 1
      }
      index = phaseOffsets[5]
      while (index < phaseOffsets[6]) {
        if (!surfaceGenerationIsCurrent()) return
        failingOffset = index
        failingOpcode = opcodeName(instructions[index])
        val tag = instructions[index + 1]
        failingTag = tag
        check(instructions[index++] == OP_DELETE) { "Expected delete in delete phase" }
        index++
        manager.setDirect(tag, false)
        if (manager.getViewExists(tag)) {
          profileTimed(profile, "delete") { manager.deleteView(tag) }
        }
      }
      // A scrolling list mounts batches of similar size: build the next one's views now, off the UI thread.
      if (viewPoolEnabled && plainViews + textViews >= VIEW_RESERVE_MINIMUM) {
        manager.context?.let {
          // Recycled views serve the next creates first.
          LoomViewPool.prewarm(
              surfaceId,
              it,
              maxOf(0, minOf(plainViews, VIEW_RESERVE_MAXIMUM) - manager.recycledCount("RCTView")),
              maxOf(0, minOf(textViews, VIEW_RESERVE_MAXIMUM) - manager.recycledCount("RCTText")))
        }
      }
    } else {
    // Legacy unit-test batches retain the old decoder path; production batches
    // always carry the phase table from the native encoder.
    index = 0
    while (index < instructions.size) {
      if (!surfaceGenerationIsCurrent()) return
      failingOffset = index
      failingOpcode = opcodeName(instructions[index])
      failingTag = instructions.getOrNull(index + 1) ?: NO_FAILING_TAG
      when (val op = instructions[index++]) {
        OP_CREATE -> index += 2
        OP_UPDATE_PROPS -> index += 1
        OP_INSERT, OP_REMOVE -> index += 3
        OP_INSERT_LAYOUT -> {
          val parentTag = instructions[index++]
          val tag = instructions[index++]
          val position = instructions[index++]
          manager.addViewAt(parentTag, tag, position)
          val displayType = instructions[index++]
          val layoutDirection = instructions[index++]
          manager.updateLayout(
              tag,
              parentTag,
              dipToPixel(Float.fromBits(instructions[index])),
              dipToPixel(Float.fromBits(instructions[index + 1])),
              dipToPixel(Float.fromBits(instructions[index + 2])),
              dipToPixel(Float.fromBits(instructions[index + 3])),
              displayType,
              layoutDirection,
          )
          index += 4
        }
        OP_LAYOUT -> {
          val tag = instructions[index++]
          val parentTag = instructions[index++]
          val displayType = instructions[index++]
          val layoutDirection = instructions[index++]
          val x = dipToPixel(Float.fromBits(instructions[index]))
          val y = dipToPixel(Float.fromBits(instructions[index + 1]))
          val width = dipToPixel(Float.fromBits(instructions[index + 2]))
          val height = dipToPixel(Float.fromBits(instructions[index + 3]))
          index += 4
          manager.updateLayout(
              tag,
              parentTag,
              x,
              y,
              width,
              height,
              displayType,
              layoutDirection,
          )
        }
        OP_DELETE -> {
          val tag = instructions[index++]
          manager.setDirect(tag, false)
          if (manager.getViewExists(tag)) {
            manager.deleteView(tag)
          }
        }
        OP_PADDING, OP_OVERFLOW_INSET -> index += 5
        else -> throw IllegalStateException("Unknown direct operation in UI-thread batch")
      }
    }
    }
    } catch (failure: Throwable) {
      if (failingTag == NO_FAILING_TAG && failingOffset >= 0 && failingOffset < instructions.size) {
        val tagAt =
            when (instructions[failingOffset]) {
              OP_INSERT, OP_REMOVE, OP_INSERT_LAYOUT -> failingOffset + 2
              else -> failingOffset + 1
            }
        failingTag = instructions.getOrNull(tagAt) ?: NO_FAILING_TAG
      }
      val diagnostic = buildString {
        append("Loom renderer batch failed at ")
        append(failingOpcode)
        if (failingTag != NO_FAILING_TAG) append(" tag ").append(failingTag)
        append(" offset ").append(failingOffset)
        append(": ").append(failure.message ?: failure.javaClass.simpleName)
      }
      synchronized(ownershipLock) {
        surfaceGeneration[surfaceId] = (surfaceGeneration[surfaceId] ?: 0L) + 1L
        directSurfaces.remove(surfaceId)
        directBatchSurfaces.remove(surfaceId)
        pendingBatches.remove(surfaceId)
        pendingImperative.remove(surfaceId)
        drainScheduled.remove(surfaceId)
      }
      FLog.e("LoomViewApplier", diagnostic, failure)
      if (failingTag != NO_FAILING_TAG) {
        com.facebook.react.fabric.LoomPlatform.reportViewProblem(
            failingTag, diagnostic.removePrefix("Loom renderer "), true)
      }
      try {
        onFailure.accept(surfaceId, diagnostic)
      } catch (stopFailure: Throwable) {
        FLog.e(
            "LoomViewApplier",
            "Unable to stop failed Loom renderer surface $surfaceId",
            stopFailure,
        )
      }
      // The surface is stopped and this applier's generation is already invalidated above, so the
      // failure is consumed here. Rethrowing would escape the native batch application (a Java
      // exception crossing JNI into the renderer's effect loop) and take the process down.
    } finally {
      publishApplyCosts()
      if (profile != null) {
        profile.totalNanos = SystemClock.elapsedRealtimeNanos() - batchStartNanos
        logTypedStats()
        if (!equivDumpScheduled && typedHits + typedMisses > 0) {
          // One dump per process, after the screen has settled; compare runs with the typed path on/off.
          equivDumpScheduled = true
          android.os.Handler(android.os.Looper.getMainLooper()).postDelayed({ surfaceManager?.dumpViewsForEquivalence() }, 7000)
        }
        surfaceManager?.endDirectBatchProfile(profile)
        val toMs: (Long) -> String = { nanos -> "%.3f".format(nanos / 1_000_000.0) }
        Log.i(
            "LoomDirectMountProfile",
            "surface=$surfaceId totalMs=${toMs(profile.totalNanos)} " +
                "props=${profile.propsCalls}/${toMs(profile.propsTotalNanos)} " +
                "propsPreprocessMs=${toMs(profile.propsPreprocessNanos)} " +
                "viewManagerUpdatePropertiesMs=${toMs(profile.propsManagerNanos)} " +
                "state=${profile.stateCalls}/${toMs(profile.stateNanos)} " +
                "layout=${profile.layoutCalls}/${toMs(profile.layoutNanos)} " +
                "other=${profile.otherCalls}/${toMs(profile.otherNanos)}",
        )
      }
    }
  }

  /**
   * Trace section (android.os.Trace, shown in Perfetto) around `block`, only in builds with
   * loom.trace. `name` is built only when tracing is on, so a normal build pays one flag read.
   */
  private inline fun traced(name: () -> String, block: () -> Unit) {
    if (!BuildConfig.LOOM_TRACE_SECTIONS) {
      block()
      return
    }
    android.os.Trace.beginSection(name())
    try {
      block()
    } finally {
      android.os.Trace.endSection()
    }
  }

  private inline fun profileTimed(profile: BatchProfile?, category: String, block: () -> Unit) {
    traced({ "loom.$category" }) { profileTimedCounted(profile, category, block) }
  }

  private inline fun profileTimedCounted(profile: BatchProfile?, category: String, block: () -> Unit) {
    if (profile == null) {
      block()
      return
    }
    val start = SystemClock.elapsedRealtimeNanos()
    try {
      block()
    } finally {
      val elapsed = SystemClock.elapsedRealtimeNanos() - start
      when (category) {
        "state" -> profile.stateNanos += elapsed
        "layout" -> profile.layoutNanos += elapsed
        else -> {
          profile.otherNanos += elapsed
          profile.otherCalls++
        }
      }
    }
  }

  private fun opcodeName(opcode: Int): String =
      when (opcode) {
        OP_CREATE -> "CREATE"
        OP_UPDATE_PROPS -> "UPDATE_PROPS"
        OP_INSERT -> "INSERT"
        OP_INSERT_LAYOUT -> "INSERT_LAYOUT"
        OP_REMOVE -> "REMOVE"
        OP_LAYOUT -> "LAYOUT"
        OP_DELETE -> "DELETE"
        OP_PADDING -> "PADDING"
        OP_OVERFLOW_INSET -> "OVERFLOW_INSET"
        else -> "UNKNOWN($opcode)"
      }

  // Profiling builds: `setprop debug.loom.view_pool 0` turns the background view builder off, for A/B runs.
  private val viewPoolEnabled =
      !BuildConfig.LOOM_PROFILE ||
          try {
            Class.forName("android.os.SystemProperties").getMethod("get", String::class.java, String::class.java)
                .invoke(null, "debug.loom.view_pool", "1") != "0"
          } catch (e: Exception) {
            true
          }

  companion object {
    private const val NO_FAILING_TAG = -1
    /** Below this many plain views a batch is too small for the hand-over to pay. */
    private const val VIEW_POOL_MINIMUM = 32
    /** Batches from this size on leave as many views built for the next one, up to the maximum per kind. */
    private const val VIEW_RESERVE_MINIMUM = 8
    private const val VIEW_RESERVE_MAXIMUM = 64

    // Running (EWMA) UI-thread apply costs, microseconds: the core sizes each batch to the budget with these.
    // Measured around the three ops that dominate a batch; published to every live list after a batch.
    private var costCreateUs = 80f
    private var costPatchUs = 20f
    private var costAttachUs = 20f
    private var costSamples = 0

    private fun noteCost(current: Float, startNanos: Long): Float {
      val us = (System.nanoTime() - startNanos) / 1000f
      return current * 0.9f + us * 0.1f
    }

    // Snapshot replay tags start here (LoomRenderer::kReplayTagOffset).
    private const val REPLAY_TAG_OFFSET = 1_000_000_000

    private fun isReplayTag(tag: Int) = tag >= REPLAY_TAG_OFFSET

    // Replayed views created bare whose props JavaScript has not written itself yet.
    private val pendingReplayProps = ConcurrentHashMap.newKeySet<Int>()

    private val replayRetryHandler by lazy { Handler(Looper.getMainLooper()) }

    /** Applies the props of a replayed view that was created bare; each failure waits for the next try. */
    private fun retryReplayProps(manager: SurfaceMountingManager, tag: Int, props: ReadableMap, tries: Int) {
      replayRetryHandler.postDelayed(
          {
            if (manager.isStopped || !manager.getViewExists(tag) || !pendingReplayProps.contains(tag)) {
              pendingReplayProps.remove(tag)
              return@postDelayed
            }
            try {
              manager.updateProps(tag, props)
              pendingReplayProps.remove(tag)
            } catch (failure: Throwable) {
              if (tries > 1) {
                retryReplayProps(manager, tag, props, tries - 1)
              } else {
                FLog.w("LoomViewApplier", "Replayed view $tag keeps its props unapplied", failure)
              }
            }
          },
          250)
    }

    private val applyCostListeners = java.util.concurrent.CopyOnWriteArrayList<(Float, Float, Float) -> Unit>()

    /** Called after each batch with the running apply costs (create, patch, attach), in microseconds. */
    @JvmStatic
    fun addApplyCostListener(listener: (Float, Float, Float) -> Unit) {
      applyCostListeners.add(listener)
    }

    internal fun publishApplyCosts() {
      if (costSamples == 0 || applyCostListeners.isEmpty()) {
        return
      }
      for (listener in applyCostListeners) {
        listener(costCreateUs, costPatchUs, costAttachUs)
      }
    }

    const val OP_CREATE = 0
    const val OP_UPDATE_PROPS = 1
    const val OP_INSERT = 2
    const val OP_REMOVE = 3
    const val OP_LAYOUT = 4
    const val OP_DELETE = 5
    const val OP_PADDING = 6
    const val OP_OVERFLOW_INSET = 7
    const val OP_INSERT_LAYOUT = 8
    val ACCESSIBILITY_EVENT_TYPES =
        setOf("focus", "windowStateChange", "click", "viewHoverEnter")
  }
}

/**
 * Whether a window holding a Loom surface is drawing its frame. A batch must not change the view tree then: the
 * framework walks each view group's children with the count it read at the start, and a child removed meanwhile is
 * read as null (`ViewGroup.dispatchGetDisplayList`, a crash). Code that runs inside the draw can still hand a batch
 * over: react-native-screens animates a screen with a legacy `Animation`, whose `applyTransformation` (called while
 * the screen is drawn) dispatches the transition progress event, and Reanimated handles it at once and flushes the
 * pending Loom commit to the UI thread. Such a batch waits in the surface's queue and is applied right after this
 * frame's traversal, before the next frame (Fabric's mount items are likewise dispatched outside the draw).
 *
 * The flag is set by the window's draw listener, which runs just before the window draws, and cleared by a message
 * at the front of the main queue, which runs as soon as the frame's traversal returns. Each window that holds a
 * surface's views is watched: the root view's, and each Modal's dialog window. UI thread only.
 */
internal object LoomDrawGuard {
  @JvmField var drawing = false
  private val main = android.os.Handler(android.os.Looper.getMainLooper())
  private val waiting = LinkedHashMap<Int, Runnable>()
  private val endOfDraw = Runnable {
    drawing = false
    if (waiting.isNotEmpty()) {
      val drains = ArrayList(waiting.values)
      waiting.clear()
      for (drain in drains) drain.run()
    }
  }
  private val listener = android.view.ViewTreeObserver.OnDrawListener {
    if (!drawing) {
      drawing = true
      main.postAtFrontOfQueue(endOfDraw)
    }
  }

  private val watched = java.util.WeakHashMap<android.view.ViewTreeObserver, Boolean>()

  /**
   * Watches the window `view` is drawn in: a surface's root view, or a Modal's dialog (its own window).
   * Registers on the UI thread: a surface starts on React's background executor, and a listener added from
   * there while the UI thread draws throws ("Cannot call addOnDrawListener inside of onDraw").
   */
  fun watch(view: android.view.View) {
    if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper()) {
      main.post { watch(view) }
      return
    }
    val observer = view.viewTreeObserver
    if (watched.put(observer, true) == null) observer.addOnDrawListener(listener)
  }

  /** Runs `drain` once the current frame has been drawn (one pending drain per surface). */
  fun afterDraw(surfaceId: Int, drain: Runnable) {
    if (!waiting.containsKey(surfaceId)) waiting[surfaceId] = drain
  }
}
