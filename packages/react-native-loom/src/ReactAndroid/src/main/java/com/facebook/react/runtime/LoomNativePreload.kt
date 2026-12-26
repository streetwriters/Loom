/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.runtime

import android.app.Activity
import android.app.ActivityManager
import android.app.Application
import android.content.ContentProvider
import android.content.ContentValues
import android.content.Context
import android.content.pm.ApplicationInfo
import android.database.Cursor
import android.graphics.Paint
import android.graphics.Typeface
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.ParcelFileDescriptor
import android.system.Os
import android.text.StaticLayout
import android.text.TextPaint
import android.view.Choreographer
import com.facebook.react.R
import com.facebook.react.ReactApplication
import com.facebook.react.fabric.LoomTextWarm
import com.facebook.react.fabric.mounting.LoomPropApplier
import com.facebook.react.fabric.mounting.LoomViewPool
import com.facebook.react.soloader.OpenSourceMergedSoMapping
import com.facebook.react.views.imagehelper.ResourceDrawableIdHelper
import com.facebook.soloader.NativeLoaderToSoLoaderDelegate
import com.facebook.soloader.SoLoader
import com.facebook.soloader.nativeloader.NativeLoader
import java.io.File
import java.io.FileInputStream
import java.io.IOException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * Loom: starts React Native's work from the moment the process starts instead of when the first activity is created.
 *
 * Android creates content providers before `Application.onCreate`. A background thread initializes SoLoader as
 * `loadReactNative` does it (a later or concurrent `SoLoader.init` from the app is safe: see `onCreate`), then loads the
 * libraries in the order `DefaultNewArchitectureEntryPoint.load` asks for them, then Hermes, then
 * warms the text engine and lays out text saved for the current configuration again (`LoomTextWarm`), then loads the
 * other libraries the previous launch of this app version loaded in its first seconds (worklets, image pipeline...),
 * then resolves the local image names it
 * showed (`ResourceDrawableIdHelper`: a resource lookup by name, otherwise on the UI thread when the image's source
 * is set), and hands the view pool the views its first surface created (`LoomViewPool.prewarmLaunch`).
 * SoLoader loads each library once however many threads ask, so a library still loading when another thread needs it
 * is waited for, not loaded twice.
 *
 * In a release build, a process started for an activity starts the app's `ReactHost` right after `Application.onCreate`, ahead of the launch
 * activity (`ReactHost.start`, which preloads the instance on React Native's background executor): the runtime,
 * TurboModules and the bundle are ready when the activity starts its surface, instead of starting then. With
 * JavaScript on the main thread the bundle runs after the activity's first frame (`LoomFirstFrame`).
 */
public class LoomNativePreload : ContentProvider() {
  override fun onCreate(): Boolean {
    val context = context ?: return false
    // SoLoader's init has one unguarded step, NativeLoader's check-then-init: a concurrent init from the app either
    // initializes NativeLoader twice (and throws) or returns before it is set (and a JNI class fails to load for the
    // rest of the process). Setting it here first, with the delegate SoLoader's own init passes, makes both calls skip
    // it; the rest of SoLoader's init is serialized by SoLoader itself.
    NativeLoader.initIfUninitialized(NativeLoaderToSoLoaderDelegate())
    loadsDefaults = true
    val startsHost = startsHostEarly(context)
    Thread { growFileTable() }.start()
    Thread(
            {
              if (startsHost) {
                // A call into the system server: asked ahead, off both this thread and the main one.
                Thread { if (isForeground()) startedForActivity = true }.start()
              }
              LoomPropApplier.attach(context)
              // First: the first surface's view pool prewarm reads these, and may start any moment.
              readLaunchViews(context)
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
    if (startsHost) {
      if (jsOnMain(context)) {
        LoomFirstFrame.arm(context)
      }
      // Runs after `bindApplication` (so after `Application.onCreate`) and before the launch activity's transaction.
      Handler(Looper.getMainLooper()).postAtFrontOfQueue {
        try {
          if (startedForActivity || isForeground()) {
            (context.applicationContext as? ReactApplication)?.reactHost?.start()
          }
        } catch (ignored: Throwable) {}
      }
    }
    return true
  }

  /**
   * The kernel grows a process's file table when a file descriptor does not fit, and the thread that opened it waits for
   * an RCU grace period, 16-58 ms on a low-end phone. In a launch that is the render thread in the first content frame, or
   * the image decoders. Taking a high descriptor once grows the table here instead.
   */
  private fun growFileTable() {
    try {
      // Open already, so the table is large enough; `dup2` below would close it.
      ParcelFileDescriptor.fromFd(FILE_TABLE_SIZE - 1).close()
      return
    } catch (ignored: IOException) {}
    try {
      FileInputStream("/dev/null").use { Os.close(Os.dup2(it.fd, FILE_TABLE_SIZE - 1)) }
    } catch (ignored: Exception) {}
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

  /** A debuggable app loads its bundle from the dev server and shows its loading UI in the activity: it keeps the stock start. */
  private fun startsHostEarly(context: Context): Boolean =
      context.applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE == 0

  @Volatile private var startedForActivity = false

  /** False for a process started for a broadcast, a service or a job: the app decides there whether it needs JavaScript. */
  private fun isForeground(): Boolean {
    val process = ActivityManager.RunningAppProcessInfo()
    ActivityManager.getMyMemoryState(process)
    return process.importance <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND
  }

  private fun jsOnMain(context: Context): Boolean = context.resources.getBoolean(R.bool.loom_js_on_main)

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
  private fun readLaunchViews(context: Context) {
    val version =
        try {
          context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime
        } catch (ignored: Throwable) {
          return
        }
    LoomViewPool.savedLaunchViews =
        readLines(File(context.noBackupFilesDir, "$VIEWS_FILE_PREFIX$version")).mapNotNull { line ->
          val at = line.lastIndexOf('=')
          line.substring(at + 1).toIntOrNull()?.let { line.substring(0, at) to it }
        }.toMap().takeIf { it.isNotEmpty() }
  }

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
    val savedViews = LoomViewPool.savedLaunchViews?.map { (name, count) -> "$name=$count" } ?: emptyList()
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
    private const val FILE_TABLE_SIZE = 512
    private const val TEXT_SAMPLE = "Aa 0123 😂"
    private const val FILE_PREFIX = "loom-launch-libraries-"
    private const val IMAGES_FILE_PREFIX = "loom-launch-images-"
    private const val VIEWS_FILE_PREFIX = "loom-launch-views-"
    private const val RECORD_AFTER_MS = 4000L
  }
}

/**
 * With JavaScript on the main thread, a host started ahead of the launch activity runs its bundle on the main thread:
 * the bundle waits for the activity's first frame, while the runtime, TurboModules and Fabric get ready meanwhile.
 */
internal object LoomFirstFrame {
  private val drawn = CountDownLatch(1)
  @Volatile private var armed = false

  /** Main thread, before the launch activity. */
  fun arm(context: Context) {
    val app = context.applicationContext as? Application ?: return
    armed = true
    app.registerActivityLifecycleCallbacks(
        object : Application.ActivityLifecycleCallbacks {
          override fun onActivityResumed(activity: Activity) {
            app.unregisterActivityLifecycleCallbacks(this)
            // The frame after the resume lays the activity out; its content then renders while the bundle runs.
            Choreographer.getInstance().postFrameCallback { Handler(Looper.getMainLooper()).post { release() } }
          }

          override fun onActivityCreated(activity: Activity, savedInstanceState: Bundle?) {}

          override fun onActivityStarted(activity: Activity) {}

          override fun onActivityPaused(activity: Activity) {}

          override fun onActivityStopped(activity: Activity) {}

          override fun onActivitySaveInstanceState(activity: Activity, outState: Bundle) {}

          override fun onActivityDestroyed(activity: Activity) {}
        })
  }

  private fun release() {
    armed = false
    drawn.countDown()
  }

  /** Off the main thread, before the bundle loads. A start without an activity goes on after [MAX_WAIT_MS]. */
  fun awaitFirstFrame() {
    if (!armed || Looper.myLooper() == Looper.getMainLooper()) {
      return
    }
    try {
      drawn.await(MAX_WAIT_MS, TimeUnit.MILLISECONDS)
    } catch (ignored: InterruptedException) {}
  }

  private const val MAX_WAIT_MS = 1000L
}
