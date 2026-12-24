package com.loombenchapp

import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.bridge.ReactContextBaseJavaModule
import com.facebook.react.bridge.ReactMethod
import com.facebook.react.module.annotations.ReactModule
import com.facebook.react.uimanager.ViewManager

/** The JS face of [BenchProbe]; every method runs on the calling thread so timestamps are exact. */
@ReactModule(name = BenchProbeModule.NAME)
class BenchProbeModule(reactContext: ReactApplicationContext) : ReactContextBaseJavaModule(reactContext) {
  override fun getName(): String = NAME

  @ReactMethod(isBlockingSynchronousMethod = true) fun getConfig(): String = BenchProbe.config().toString()

  @ReactMethod(isBlockingSynchronousMethod = true) fun now(): Double = BenchProbe.since().toDouble()

  @ReactMethod(isBlockingSynchronousMethod = true)
  fun mark(name: String, id: String): Boolean {
    BenchProbe.mark(name, id)
    return true
  }

  @ReactMethod(isBlockingSynchronousMethod = true)
  fun arm(id: String): Boolean {
    BenchProbe.arm(id)
    return true
  }

  @ReactMethod(isBlockingSynchronousMethod = true)
  fun windowStart(label: String, onTouch: Boolean): Boolean {
    BenchProbe.windowStart(label, onTouch)
    return true
  }

  @ReactMethod(isBlockingSynchronousMethod = true)
  fun windowStop(label: String): Boolean {
    BenchProbe.windowStop(label)
    return true
  }

  @ReactMethod(isBlockingSynchronousMethod = true)
  fun mem(label: String): Boolean {
    BenchProbe.memory(label)
    return true
  }

  @ReactMethod(isBlockingSynchronousMethod = true)
  fun faults(label: String): Boolean {
    BenchProbe.faults(label)
    return true
  }

  @ReactMethod
  fun log(line: String) {
    BenchProbe.line(line)
  }

  companion object {
    const val NAME = "LoomBenchProbe"
  }
}

class BenchProbePackage : ReactPackage {
  @Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")
  override fun createNativeModules(reactContext: ReactApplicationContext): List<NativeModule> =
      listOf(BenchProbeModule(reactContext))

  override fun createViewManagers(reactContext: ReactApplicationContext): List<ViewManager<*, *>> =
      emptyList()
}
