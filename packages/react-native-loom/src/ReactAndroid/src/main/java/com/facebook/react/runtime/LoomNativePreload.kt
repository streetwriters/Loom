/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.runtime

import android.content.ContentProvider
import android.content.ContentValues
import android.content.Context
import android.content.pm.ApplicationInfo
import android.database.Cursor
import android.graphics.Paint
import android.graphics.Typeface
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.text.StaticLayout
import android.text.TextPaint
import com.facebook.react.ReactApplication
import com.facebook.react.fabric.LoomTextWarm
import com.facebook.react.fabric.mounting.LoomPropApplier
import com.facebook.react.fabric.mounting.LoomViewPool
import com.facebook.react.soloader.OpenSourceMergedSoMapping
import com.facebook.react.views.imagehelper.ResourceDrawableIdHelper
import com.facebook.soloader.SoLoader
import java.io.File

/**
 * Loom: starts React Native's work from the moment the process starts instead of when the first activity is created.
 *
 * Android creates content providers before `Application.onCreate`. A background thread initializes SoLoader as
 * `loadReactNative` does it (a later `SoLoader.init` call from the app waits for it, or runs it first and this one
 * returns), then loads the libraries in the order `DefaultNewArchitectureEntryPoint.load` asks for them, then Hermes, then
 * warms the text engine and lays out text saved for the current configuration again (`LoomTextWarm`), then loads the
 * other libraries the previous launch of this app version loaded in its first seconds (worklets, image pipeline...),
 * then resolves the local image names it
 * showed (`ResourceDrawableIdHelper`: a resource lookup by name, otherwise on the UI thread when the image's source
 * is set), and hands the view pool the views its first surface created (`LoomViewPool.prewarmLaunch`).
 * SoLoader loads each library once however many threads ask, so a library still loading when another thread needs it
 * is waited for, not loaded twice.
 *
 * In a release build with JavaScript on its own thread, the app's `ReactHost` is started right after
 * `Application.onCreate`, ahead of the launch activity (`ReactHost.start`, which preloads the instance on React
 * Native's background executor): the runtime, TurboModules and the bundle are ready when the activity starts its
 * surface, instead of starting then.
 */
public class LoomNativePreload : ContentProvider() {
  override fun onCreate(): Boolean {
    val context = context ?: return false
    loadsDefaults = true
    LoomPropApplier.attach(context)
    Thread(
            {
              try {
                SoLoader.init(context, OpenSourceMergedSoMapping)
              } catch (ignored: Throwable) {
                return@Thread
              }
              for (library in LIBRARIES) {
                load(library)
              }
              LoomPropApplier.load()
              try {
                warmText()
                LoomTextWarm.onNativeReady(context)
              } catch (ignored: Throwable) {}
              replayLaunchLibraries(context)
            },
            "LoomNativePreload",
        )
        .start()
    if (startsHostEarly(context)) {
      // Runs after `bindApplication` (so after `Application.onCreate`) and before the launch activity's transaction.
      Handler(Looper.getMainLooper()).postAtFrontOfQueue {
        try {
          (context.applicationContext as? ReactApplication)?.reactHost?.start()
        } catch (ignored: Throwable) {}
      }
    }
    return true
  }

  override fun query(
      uri: Uri,
      projection: Array<String>?,
      selection: String?,
      selectionArgs: Array<String>?,
      sortOrder: String?,
  ): Cursor? = null

  override fun getType(uri: Uri): String? = null

  override fun insert(uri: Uri, values: ContentValues?): Uri? = null

  override fun delete(uri: Uri, selection: String?, selectionArgs: Array<String>?): Int = 0

  override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<String>?): Int = 0

  /**
   * A debuggable app loads its bundle from the dev server and shows its loading UI in the activity; JavaScript on
   * the main thread would run the bundle ahead of the activity's first frame. Both keep the stock start.
   */
  private fun startsHostEarly(context: Context): Boolean {
    if (context.applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0) {
      return false
    }
    val id = context.resources.getIdentifier("loom_js_on_main", "bool", context.packageName)
    return id == 0 || !context.resources.getBoolean(id)
  }

  /**
   * The first text laid out in a weight, or with emoji, sets up that font in the platform's text
   * engine, a few milliseconds each on low-end phones. Those caches are process-wide, so building one
   * layout per weight here takes that setup off the first render's text measurement.
   */
  private fun warmText() {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.P) {
      return
    }
    for (weight in 100..900 step 100) {
      val paint = TextPaint(Paint.ANTI_ALIAS_FLAG)
      paint.typeface = Typeface.create(Typeface.DEFAULT, weight, false)
      StaticLayout.Builder.obtain(TEXT_SAMPLE, 0, TEXT_SAMPLE.length, paint, Int.MAX_VALUE).build()
    }
  }

  /**
   * Loads the libraries the previous launch of this app version loaded through SoLoader in its first seconds and
   * prepares the prop appliers of the view managers it mounted and resolves the local image names it showed, then,
   * [RECORD_AFTER_MS] after the process started, saves this launch's sets for the next one.
   */
  private fun replayLaunchLibraries(context: Context) {
    val version =
        try {
          context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime
        } catch (ignored: Throwable) {
          return
        }
    val librariesFile = File(context.noBackupFilesDir, "$FILE_PREFIX$version")
    val imagesFile = File(context.noBackupFilesDir, "$IMAGES_FILE_PREFIX$version")
    val viewsFile = File(context.noBackupFilesDir, "$VIEWS_FILE_PREFIX$version")
    val savedViews = readLines(viewsFile)
    LoomViewPool.savedLaunchViews =
        savedViews.mapNotNull { line ->
          val at = line.lastIndexOf('=')
          line.substring(at + 1).toIntOrNull()?.let { line.substring(0, at) to it }
        }.toMap().takeIf { it.isNotEmpty() }
    val savedLibraries = readLines(librariesFile)
    val savedImages = readLines(imagesFile)
    for (library in savedLibraries) {
      if (library !in LIBRARIES) {
        load(library)
      }
    }
    for (name in savedImages) {
      try {
        ResourceDrawableIdHelper.getResourceDrawableId(context, name)
      } catch (ignored: Throwable) {}
    }
    val wait = RECORD_AFTER_MS - (android.os.SystemClock.uptimeMillis() - android.os.Process.getStartUptimeMillis())
    if (wait > 0) {
      try {
        Thread.sleep(wait)
      } catch (ignored: InterruptedException) {
        return
      }
    }
    loadedLibraries()?.let { loaded ->
      save(librariesFile, FILE_PREFIX, savedLibraries, loaded.filter { it !in LIBRARIES })
    }
    save(imagesFile, IMAGES_FILE_PREFIX, savedImages, ResourceDrawableIdHelper.names())
    save(viewsFile, VIEWS_FILE_PREFIX, savedViews, LoomViewPool.launchRecord())
  }

  private fun readLines(file: File): List<String> =
      try {
        if (file.exists()) file.readLines().filter { it.isNotBlank() } else emptyList()
      } catch (ignored: Throwable) {
        emptyList()
      }

  /** Writes [current] when it differs from [saved], deleting other versions' files. */
  private fun save(file: File, prefix: String, saved: List<String>, current: List<String>) {
    val sorted = current.sorted()
    if (sorted == saved.sorted()) {
      return
    }
    try {
      file.parentFile?.listFiles()?.forEach { if (it.name.startsWith(prefix) && it != file) it.delete() }
      file.writeText(sorted.joinToString("\n"))
    } catch (ignored: Throwable) {}
  }

  /** The names this process passed to `SoLoader.loadLibrary` (SoLoader 0.12 keeps them in a private set). */
  private fun loadedLibraries(): List<String>? =
      try {
        val field = SoLoader::class.java.getDeclaredField("sLoadedAndJniInvoked")
        field.isAccessible = true
        (field.get(null) as? Set<*>)?.mapNotNull { it as? String }?.toList()
      } catch (ignored: Throwable) {
        null
      }

  private fun load(library: String) {
    try {
      SoLoader.loadLibrary(library)
    } catch (ignored: Throwable) {}
  }

  internal companion object {
    /** Set once this provider's thread loads the libraries `DefaultNewArchitectureEntryPoint.load` asks for. */
    @Volatile
    @JvmStatic
    internal var loadsDefaults: Boolean = false
      private set

    private val LIBRARIES =
        arrayOf("react_featureflagsjni", "react_newarchdefaults", "appmodules", "hermesinstancejni")
    private const val TEXT_SAMPLE = "Aa 0123 😂"
    private const val FILE_PREFIX = "loom-launch-libraries-"
    private const val IMAGES_FILE_PREFIX = "loom-launch-images-"
    private const val VIEWS_FILE_PREFIX = "loom-launch-views-"
    private const val RECORD_AFTER_MS = 4000L
  }
}
