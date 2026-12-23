package com.reactnativeloom.motion

import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.shell.LoomAndroidFeature
import com.facebook.react.shell.LoomAndroidFeatures
import com.facebook.react.uimanager.ViewManager

private object LoomMotionFeature : LoomAndroidFeature {
  override val nativeLibrary: String = "loommotion"
}

/** `@react-native-loom/motion` for autolinking. */
public class LoomMotionPackage : ReactPackage {
  init {
    LoomAndroidFeatures.register(LoomMotionFeature)
  }

  @Deprecated("Deprecated in ReactPackage")
  override fun createNativeModules(reactContext: ReactApplicationContext): List<NativeModule> {
    LoomMotionSensors.context = reactContext.applicationContext
    return emptyList()
  }

  override fun createViewManagers(reactContext: ReactApplicationContext): List<ViewManager<*, *>> =
      emptyList()
}
