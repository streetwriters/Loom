/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric

import android.content.ComponentCallbacks
import android.content.Context
import android.content.res.Configuration
import android.graphics.fonts.SystemFonts
import android.os.Build
import android.os.LocaleList
import com.facebook.proguard.annotations.DoNotStrip
import com.facebook.react.common.annotations.UnstableReactNativeAPI
import com.facebook.react.common.mapbuffer.ReadableMapBuffer
import com.facebook.react.uimanager.DisplayMetricsHolder
import com.facebook.react.views.text.PreparedLayout
import com.facebook.react.views.text.ReactTypefaceUtils
import java.io.File
import java.lang.ref.WeakReference
import java.security.MessageDigest
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicLong

/**
 * Loom: the text laid out in the first second under a configuration (screen and window size, display metrics,
 * fonts, locale, app and OS) is saved in a file for that configuration. When the app runs under it again (the next
 * launch, or folding, rotating or resizing back to it), that text is laid out again on a background thread, and text
 * measurement finds the layouts ready instead of building them on the layout thread. Only the active
 * configuration's layouts are kept in memory.
 *
 * A replayed layout is built by the same `FabricUIManager.prepareTextLayout` call as a live one, and used only for
 * byte-identical text inputs (see LoomTextWarm.h) under the exact configuration its set was saved in. A display
 * metrics or configuration change drops every replayed layout before the new metrics are visible, and text with a
 * font family is not used after the app registers or replaces a font family. Anything else is measured as usual.
 */
@DoNotStrip
@OptIn(UnstableReactNativeAPI::class)
internal object LoomTextWarm {
  private const val DIR_NAME = "loom-text-warm"
  private const val MAX_FILES = 8
  private const val RECORD_WINDOW_MS = 1_000L
  private const val READY_WAIT_MS = 10_000L

  private val generation = AtomicLong(0)
  private var activated = -1L
  // Configurations whose set was replayed in this process: React Native's prepared-text cache keeps what they laid
  // out, so their set is not replayed again.
  private val replayed = HashSet<String>()
  private val executor =
      Executors.newSingleThreadScheduledExecutor { runnable ->
        Thread(runnable, "loom-text-warm").apply { isDaemon = true }
      }
  private val nativeReady = CountDownLatch(1)
  private val uiManagerReady = CountDownLatch(1)
  @Volatile private var uiManager: WeakReference<FabricUIManager>? = null
  @Volatile private var app: Context? = null
  @Volatile private var enabled = true

  /** Background thread, after React Native's native libraries are loaded. */
  fun onNativeReady(context: Context) {
    val application = context.applicationContext
    // The `launchText` setting: off, nothing is saved and what an earlier version saved is deleted.
    if (LoomStartup.metaDataIntFor(application, "loom.launchText", 1) == 0) {
      clear(application)
      return
    }
    app = application
    application.registerComponentCallbacks(
        object : ComponentCallbacks {
          override fun onConfigurationChanged(newConfig: Configuration) {
            onDisplayMetricsChanging()
            onDisplayMetricsChanged()
          }

          @Deprecated("Deprecated in Java") override fun onLowMemory() = Unit
        }
    )
    nativeReady.countDown()
  }

  @JvmStatic
  fun attachUIManager(manager: FabricUIManager) {
    uiManager = WeakReference(manager)
    uiManagerReady.countDown()
  }

  /** A font family was registered or replaced: text laid out with font families before it is laid out again. */
  @JvmStatic
  fun onFontsChanged() {
    try {
      nativeFontsChanged()
    } catch (notLoaded: UnsatisfiedLinkError) {
      // Nothing is replayed before React Native's libraries load.
    }
  }

  /** Before React Native's display metrics change: no layout replayed under the old ones is used from here on. */
  @JvmStatic
  fun onDisplayMetricsChanging() {
    val next = generation.incrementAndGet()
    try {
      nativeInvalidate(next)
    } catch (notLoaded: UnsatisfiedLinkError) {
      // No text has been laid out before React Native's libraries load.
    }
  }

  /** After they changed: the set of the configuration now in effect is replayed and recorded. */
  @JvmStatic
  fun onDisplayMetricsChanged() {
    if (!enabled) {
      return
    }
    val current = generation.get()
    executor.execute { activate(current) }
  }

  /** Deletes the saved text and saves nothing more in this process. Any thread, also before the native libraries load. */
  @JvmStatic
  fun clear(context: Context) {
    enabled = false
    try {
      nativeClear()
    } catch (notLoaded: UnsatisfiedLinkError) {
      // Nothing was laid out yet.
    }
    File(context.noBackupFilesDir, DIR_NAME).deleteRecursively()
  }

  private fun activate(expected: Long) {
    try {
      if (!nativeReady.await(READY_WAIT_MS, TimeUnit.MILLISECONDS) ||
          !uiManagerReady.await(READY_WAIT_MS, TimeUnit.MILLISECONDS)) {
        return
      }
      val context = app ?: return
      if (!enabled) {
        return
      }
      if (generation.get() != expected || activated == expected) {
        return
      }
      activated = expected
      val config = config(context)
      val dir = File(context.noBackupFilesDir, DIR_NAME).apply { mkdirs() }
      val file = File(dir, sha256(config).take(32) + ".bin")
      if (!nativeActivate(file.path, config, expected, replayed.add(file.name))) {
        return
      }
      file.setLastModified(System.currentTimeMillis())
      evict(dir)
      executor.schedule({ nativeFinishWindow(expected) }, RECORD_WINDOW_MS, TimeUnit.MILLISECONDS)
    } catch (ignored: Throwable) {}
  }

  private fun evict(dir: File) {
    val files = dir.listFiles { file -> file.name.endsWith(".bin") } ?: return
    files.sortedByDescending { it.lastModified() }.drop(MAX_FILES).forEach { it.delete() }
  }

  private fun config(context: Context): String {
    val metrics = DisplayMetricsHolder.getScreenDisplayMetrics()
    val configuration = context.resources.configuration
    val installed = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime
    return listOf(
            metrics.widthPixels,
            metrics.heightPixels,
            metrics.density,
            metrics.densityDpi,
            configuration.screenWidthDp,
            configuration.screenHeightDp,
            configuration.orientation,
            configuration.fontScale,
            ReactTypefaceUtils.getFontWeightAdjustment(context),
            LocaleList.getDefault().toLanguageTags(),
            installed,
            Build.FINGERPRINT,
            systemFonts,
        )
        .joinToString("|")
  }

  // Fonts can be updated without an OS update (Android 12+), and an updated font file has a new path. Before that the
  // OS version is enough, and listing the fonts would read every font file into memory. A process keeps the fonts it
  // started with.
  private val systemFonts: String by lazy {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
      ""
    } else {
      sha256(
          SystemFonts.getAvailableFonts()
              .map { font ->
                val axes = font.axes?.joinToString(",") { "${it.tag}=${it.styleValue}" }
                "${font.file?.path}:${font.ttcIndex}:${font.style.weight}:${font.style.slant}:$axes"
              }
              .sorted()
              .joinToString("\n")
      )
    }
  }

  private fun sha256(text: String): String =
      MessageDigest.getInstance("SHA-256").digest(text.toByteArray()).joinToString("") { "%02x".format(it) }

  /** Called by the replay: the layout the live path would build for these inputs, or null. */
  @DoNotStrip
  @JvmStatic
  fun prepare(
      attributedString: ReadableMapBuffer,
      paragraphAttributes: ReadableMapBuffer,
      minWidth: Float,
      maxWidth: Float,
      minHeight: Float,
      maxHeight: Float,
  ): PreparedLayout? =
      try {
        uiManager
            ?.get()
            ?.prepareTextLayout(
                attributedString, paragraphAttributes, minWidth, maxWidth, minHeight, maxHeight, false)
      } catch (ignored: Throwable) {
        null
      }

  /** Called by the replay: the size text measurement will ask for, from the same call. */
  @DoNotStrip
  @JvmStatic
  fun measure(layout: PreparedLayout, minWidth: Float, maxWidth: Float, minHeight: Float, maxHeight: Float): Long =
      checkNotNull(uiManager?.get()).measurePreparedLayoutSize(layout, minWidth, maxWidth, minHeight, maxHeight)

  @JvmStatic private external fun nativeClear()

  @JvmStatic private external fun nativeFontsChanged()

  @JvmStatic private external fun nativeInvalidate(generation: Long)

  @JvmStatic
  private external fun nativeActivate(path: String, config: String, generation: Long, replay: Boolean): Boolean

  @JvmStatic private external fun nativeFinishWindow(generation: Long)
}
