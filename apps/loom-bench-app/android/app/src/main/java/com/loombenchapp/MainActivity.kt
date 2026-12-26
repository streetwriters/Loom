package com.loombenchapp

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.Build
import android.os.Bundle
import android.util.Log
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import com.facebook.react.ReactActivity
import com.facebook.react.ReactActivityDelegate
import com.facebook.react.defaults.DefaultReactActivityDelegate

class MainActivity : ReactActivity() {


  // Debug tooling (B3): dump every mounted view with the props React created it with.
  private val dumpReceiver = object : BroadcastReceiver() {
    override fun onReceive(context: Context?, intent: Intent?) {
      runOnUiThread { dumpViews(window.decorView, 0) }
    }
  }

  // Hides the native splash when the replayed tree's first frame is on screen (Loom's
  // LoomSnapshotEvents). Registered through reflection: stock React Native has no such class and the
  // same bench source must compile for the stock and the Loom builds; stock simply never fires.
  private fun registerFirstFrame() {
    try {
      val events = Class.forName("com.facebook.react.fabric.LoomSnapshotEvents")
      val listenerType = Class.forName("com.facebook.react.fabric.LoomSnapshotEvents\$FirstFrameListener")
      val listener = java.lang.reflect.Proxy.newProxyInstance(listenerType.classLoader, arrayOf(listenerType)) { proxy, method, args ->
        when (method.name) {
          "onFirstReplayedFrame" -> onFirstReplayedFrame()
          "hashCode" -> return@newProxyInstance System.identityHashCode(proxy)
          "equals" -> return@newProxyInstance proxy === args?.firstOrNull()
          "toString" -> return@newProxyInstance "FirstFrameListener"
        }
        null
      }
      events.getMethod("addFirstFrameListener", listenerType).invoke(null, listener)
    } catch (_: Throwable) {
      // Stock React Native: no snapshot events.
    }
  }

  private fun onFirstReplayedFrame() {
    android.os.Trace.beginSection("lb.firstReplayedFrame")
    android.os.Trace.endSection()
    android.util.Log.i("LoomBench", "first_replayed_frame t=${System.currentTimeMillis()}")
    BenchProbe.mark("splash_hidden", "")
    // Hide the native splash HERE, at the replayed frame, without a fade: the replay is already
    // on screen, so waiting for JS would cover it. Reflection + try/catch: Loom must not depend on
    // a splash library or version; if the call is unavailable the JS hide still runs.
    try {
      val implClass = Class.forName("com.zoontek.rnbootsplash.RNBootSplashModuleImpl")
      val instance = implClass.getDeclaredField("INSTANCE").get(null)
      val context = reactHost.currentReactContext ?: return
      val hide = implClass.getDeclaredMethod(
          "hide",
          com.facebook.react.bridge.ReactApplicationContext::class.java,
          Boolean::class.javaPrimitiveType,
          com.facebook.react.bridge.Promise::class.java,
      )
      val noop = com.facebook.react.bridge.Callback { _ -> }
      hide.invoke(instance, context, false, com.facebook.react.bridge.PromiseImpl(noop, noop))
    } catch (throwable: Throwable) {
      android.util.Log.i("LoomBench", "native splash hide unavailable: ${throwable.javaClass.simpleName}")
    }
  }

  private fun registerDumpReceiver() {
    val filter = IntentFilter("com.loombenchapp.DUMP_VIEWS")
    if (Build.VERSION.SDK_INT >= 33) {
      registerReceiver(dumpReceiver, filter, Context.RECEIVER_EXPORTED)
    } else {
      registerReceiver(dumpReceiver, filter)
    }
  }

  override fun onDestroy() {
    try { unregisterReceiver(dumpReceiver) } catch (_: Exception) {}
    super.onDestroy()
  }

  private fun propsForTag(tag: Int): String {
    return try {
      val app = application as MainApplication
      val ctx = app.reactHost?.currentReactContext ?: return "?"
      val fui = ctx.getFabricUIManager() ?: return "?"
      val mmField = fui.javaClass.declaredFields.firstOrNull {
        it.name == "mMountingManager" || it.name == "mountingManager"
      } ?: return "?"
      mmField.isAccessible = true
      val mountingManager = mmField.get(fui) ?: return "?"
      val surfaceMethod = mountingManager.javaClass.declaredMethods.firstOrNull {
        it.name == "getSurfaceManagerForView" && it.parameterTypes.size == 1
      } ?: return "?"
      surfaceMethod.isAccessible = true
      val surface = surfaceMethod.invoke(mountingManager, tag) ?: return "?"
      val field = surface.javaClass.declaredFields.firstOrNull { it.name == "tagToViewState" }
        ?: return "?"
      field.isAccessible = true
      val map = field.get(surface) ?: return "?"
      val get = map.javaClass.getMethod("get", Int::class.javaPrimitiveType)
      get.isAccessible = true
      val state = get.invoke(map, tag) ?: return "?"
      val propsField = state.javaClass.declaredFields.firstOrNull { it.name == "currentProps" }
        ?: return "?"
      propsField.isAccessible = true
      propsField.get(state)?.toString() ?: "?"
    } catch (e: Throwable) {
      "?(${e.javaClass.simpleName}: ${e.message})"
    }
  }

  private fun dumpViews(view: View, depth: Int) {
    val loc = IntArray(2)
    view.getLocationOnScreen(loc)
    val childCount = (view as? ViewGroup)?.childCount ?: 0
    Log.i(
      "LoomViewDump",
      "d=$depth ${view.javaClass.simpleName} id=${view.id} " +
        "b=[${loc[0]},${loc[1]}][${loc[0] + view.width},${loc[1] + view.height}] " +
        "children=$childCount props=${propsForTag(view.id)}",
    )
    if (view is ViewGroup) {
      for (i in 0 until view.childCount) dumpViews(view.getChildAt(i), depth + 1)
    }
  }

  override fun getMainComponentName(): String = "LoomBenchApp"

  override fun createReactActivityDelegate(): ReactActivityDelegate =
      DefaultReactActivityDelegate(this, mainComponentName)

  override fun onCreate(savedInstanceState: Bundle?) {
    android.os.Trace.beginSection("lb.activity.onCreate")
    // Keep the native splash up until JS hides it (BootSplash.hide in the store's hideSplash, which
    // runs at the same moment for a replayed screen and for a normal one).
    if (BuildConfig.BENCH_MATCH) setTheme(R.style.AppTheme) else com.zoontek.rnbootsplash.RNBootSplash.init(this, R.style.BootTheme)
    // The launch request (deep link or extras) must be known before JS reads its config.
    BenchProbe.intent = intent
    BenchProbe.variant = BuildConfig.BENCH_VARIANT
    BenchProbe.loom = BuildConfig.BENCH_LOOM
    BenchProbe.jsOnMain = BuildConfig.BENCH_JS_ON_MAIN
    // One snapshot per bench screen: the runner passes `--es snapshotRoute <screen>`. Reflection, as
    // stock React Native has no LoomSnapshotEvents.
    intent?.getStringExtra("snapshotRoute")?.let { route ->
      try {
        Class.forName("com.facebook.react.fabric.LoomSnapshotEvents")
            .getMethod("setLaunchKey", String::class.java)
            .invoke(null, route)
      } catch (_: Throwable) {
      }
    }
    android.os.Trace.beginSection("lb.activity.super.onCreate")
    super.onCreate(savedInstanceState)
    android.os.Trace.endSection()
    registerDumpReceiver()
    registerFirstFrame()
    BenchProbe.attach(this)
    val hz = if (Build.VERSION.SDK_INT >= 30) display?.refreshRate else null
    BenchProbe.setRefreshRate(hz ?: 60f)
    android.os.Trace.endSection()
  }

  override fun dispatchTouchEvent(event: MotionEvent): Boolean {
    BenchProbe.onTouch(event)
    return super.dispatchTouchEvent(event)
  }
}
