/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric.mounting

import android.os.Handler
import android.os.Looper
import android.view.View
import com.facebook.react.uimanager.ThemedReactContext
import com.facebook.react.views.text.PreparedLayoutTextView
import com.facebook.react.views.view.ReactViewGroup
import java.lang.ref.WeakReference
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/**
 * Loom: bare `ReactViewGroup`s, `PreparedLayoutTextView`s (`RCTText` under Loom) and other managers' views
 * (`LoomPrebuiltViews`, images) built on a background thread while the UI thread
 * applies a big batch. The constructor is a large share of a create (about 95 µs for a text view on
 * a low-end phone) and touches no window or hierarchy, so it can run off the UI thread; the
 * managers' `createViewInstance` take a built view when one is ready and construct their own
 * otherwise. Ids, props and state still go on the UI thread, exactly as for a view the manager
 * constructed itself.
 *
 * A batch asks for its views when it starts applying. The process's first surface also asks, when it starts, for
 * the views the previous launch of this app version created in its first seconds (`LoomNativePreload` saves and
 * restores the counts), so they are built while the first render runs in JavaScript.
 */
/**
 * A view manager whose views can be built on the pool's thread: the constructor touches no window, hierarchy or
 * Looper, and `createViewInstance` takes a built view (`LoomViewPool.takeBuilt`) when one is ready.
 */
public interface LoomPrebuiltViews {
  public fun buildView(context: ThemedReactContext): View
}

internal object LoomViewPool {
  private class Pool(val context: ThemedReactContext) {
    val ready = ConcurrentLinkedQueue<ReactViewGroup>()
    val readyText = ConcurrentLinkedQueue<PreparedLayoutTextView>()
    /** Creates the UI thread has not reached yet; the builder stops when the ready views cover it. */
    val wanted = AtomicInteger()
    val wantedText = AtomicInteger()
    /** Sizes of the two queues: `ConcurrentLinkedQueue.size` walks the whole queue. */
    val readyCount = AtomicInteger()
    val readyTextCount = AtomicInteger()
    /** Other managers' views (`LoomPrebuiltViews`), per component name. */
    val built = ConcurrentHashMap<String, Built>()
    @Volatile var released = false
    @Volatile var trim: ScheduledFuture<*>? = null
  }

  private class Built(val manager: LoomPrebuiltViews) {
    val ready = ConcurrentLinkedQueue<View>()
    val wanted = AtomicInteger()
    val readyCount = AtomicInteger()
    @Volatile var failed = false
  }

  private val pools = ConcurrentHashMap<Int, Pool>()
  private val builder =
      Executors.newSingleThreadScheduledExecutor { r -> Thread(r, "loom-view-pool").also { it.isDaemon = true } }
  /** Views built ahead that no batch has asked for in this long are dropped, as the iOS pool drops them. */
  private const val IDLE_TRIM_MS = 4_000L

  /** On the builder's thread, so nothing is being built meanwhile. */
  private fun trim(pool: Pool) {
    pool.wanted.set(0)
    pool.wantedText.set(0)
    while (pool.ready.poll() != null) pool.readyCount.decrementAndGet()
    while (pool.readyText.poll() != null) pool.readyTextCount.decrementAndGet()
    pool.built.clear()
  }

  /** UI thread: `views` plain views and `texts` text views are about to be created for the surface. */
  fun prewarm(
      surfaceId: Int,
      context: ThemedReactContext,
      views: Int,
      texts: Int,
      others: Map<String, Pair<LoomPrebuiltViews, Int>> = emptyMap(),
  ) {
    val pool = pools.getOrPut(surfaceId) { Pool(context) }
    if (pool.released) return
    // At least this many: a launch's prewarm already asked for the views its first batches create.
    pool.wanted.updateAndGet { maxOf(it, views) }
    pool.wantedText.updateAndGet { maxOf(it, texts) }
    for ((name, entry) in others) {
      pool.built.getOrPut(name) { Built(entry.first) }.wanted.updateAndGet { maxOf(it, entry.second) }
    }
    pool.trim?.cancel(false)
    pool.trim = builder.schedule({ trim(pool) }, IDLE_TRIM_MS, TimeUnit.MILLISECONDS)
    builder.execute {
      // Alternate the two kinds: a batch interleaves them (a row and its labels), so the UI thread
      // finds both kinds ready from its first creates on.
      while (!pool.released) {
        val needView = pool.wanted.get() > pool.readyCount.get()
        val needText = pool.wantedText.get() > pool.readyTextCount.get()
        var needOther = false
        for (kind in pool.built.values) {
          if (!kind.failed && kind.wanted.get() > kind.readyCount.get()) {
            needOther = true
            try {
              kind.ready.add(kind.manager.buildView(pool.context))
              kind.readyCount.incrementAndGet()
            } catch (ignored: Throwable) {
              // The UI thread constructs this kind itself (a constructor that needs its thread's Looper).
              kind.failed = true
            }
          }
        }
        if (!needView && !needText && !needOther) break
        if (needView) {
          pool.ready.add(ReactViewGroup(pool.context))
          pool.readyCount.incrementAndGet()
        }
        if (needText) {
          pool.readyText.add(PreparedLayoutTextView(pool.context))
          pool.readyTextCount.incrementAndGet()
        }
      }
    }
  }

  /** Any thread: views are about to be created for a surface whose pool exists (a surface's first batches ask on the UI thread). */
  fun hint(surfaceId: Int, views: Int, texts: Int) {
    val pool = pools[surfaceId] ?: return
    prewarm(surfaceId, pool.context, views, texts)
  }

  /** UI thread, where the manager would construct a view. */
  fun take(surfaceId: Int): ReactViewGroup? {
    val pool = pools[surfaceId] ?: return null
    if (pool.wanted.get() > 0) pool.wanted.decrementAndGet()
    return pool.ready.poll()?.also { pool.readyCount.decrementAndGet() }
  }

  /** UI thread, where the text manager would construct a view. */
  fun takeText(surfaceId: Int): PreparedLayoutTextView? {
    val pool = pools[surfaceId] ?: return null
    if (pool.wantedText.get() > 0) pool.wantedText.decrementAndGet()
    return pool.readyText.poll()?.also { pool.readyTextCount.decrementAndGet() }
  }

  /** UI thread, where a `LoomPrebuiltViews` manager would construct a view. */
  fun takeBuilt(surfaceId: Int, name: String): View? {
    val kind = pools[surfaceId]?.built?.get(name) ?: return null
    if (kind.wanted.get() > 0) kind.wanted.decrementAndGet()
    return kind.ready.poll()?.also { kind.readyCount.decrementAndGet() }
  }

  /**
   * The previous launch's counts (`LoomNativePreload`), by component name; null when none were saved. Set off the UI
   * thread, possibly after the first surface started: that surface then prewarms when they arrive.
   */
  var savedLaunchViews: Map<String, Int>? = null
    set(value) {
      val waiting =
          synchronized(this) {
            field = value
            pendingLaunch.also { pendingLaunch = null }
          }
      if (value != null && waiting != null) {
        Handler(Looper.getMainLooper()).post {
          waiting.second.get()?.takeIf { !it.isStopped }?.let { prewarmSaved(waiting.first, it, value) }
        }
      }
    }
  private var pendingLaunch: Pair<Int, WeakReference<SurfaceMountingManager>>? = null
  private val launchSurface = AtomicInteger(-1)
  private val launchViews = ConcurrentHashMap<String, AtomicInteger>()
  @Volatile private var recordingLaunch = true

  /**
   * UI thread, when a surface starts: its pool exists from then on, and the process's first surface asks for the views
   * the previous launch created.
   */
  fun prewarmLaunch(surfaceId: Int, manager: SurfaceMountingManager) {
    // The worker's `hint` for the surface's first batches may come before any batch reaches the UI thread.
    manager.context?.let { pools.putIfAbsent(surfaceId, Pool(it)) }
    if (!launchSurface.compareAndSet(-1, surfaceId)) return
    val saved =
        synchronized(this) {
          savedLaunchViews.also { if (it == null) pendingLaunch = surfaceId to WeakReference(manager) }
        } ?: return
    prewarmSaved(surfaceId, manager, saved)
  }

  private fun prewarmSaved(surfaceId: Int, manager: SurfaceMountingManager, saved: Map<String, Int>) {
    val context = manager.context ?: return
    // On the builder's thread: looking up a manager creates its package's view managers, and JavaScript cannot render
    // until the surface has started.
    builder.execute {
      if (!pools.containsKey(surfaceId)) return@execute
      val others = HashMap<String, Pair<LoomPrebuiltViews, Int>>()
      for ((name, count) in saved) {
        if (name != PLAIN && name != TEXT && count > 0) {
          manager.prebuiltViews(name)?.let { others[name] = it to count }
        }
      }
      prewarm(surfaceId, context, saved[PLAIN] ?: 0, saved[TEXT] ?: 0, others)
    }
  }

  /** UI thread, per view the batch creates: the launch surface's counts, until `launchRecord` is taken. */
  fun noteCreate(surfaceId: Int, name: String) {
    if (recordingLaunch && surfaceId == launchSurface.get()) {
      launchViews.getOrPut(name) { AtomicInteger() }.incrementAndGet()
    }
  }

  /** The launch surface's counts so far (`name=count`), and the end of the recording. */
  fun launchRecord(): List<String> {
    recordingLaunch = false
    return launchViews.map { (name, count) -> "$name=${count.get()}" }
  }

  private const val PLAIN = "RCTView"
  private const val TEXT = "RCTText"

  fun release(surfaceId: Int) {
    pools.remove(surfaceId)?.let {
      it.released = true
      it.ready.clear()
      it.readyText.clear()
      it.built.clear()
    }
  }
}
