package com.reactnativeloom.transitions

import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.fabric.LoomTransitionsFeature
import com.facebook.react.shell.LoomAndroidFeatures
import com.facebook.react.uimanager.ViewManager

/** `@react-native-loom/transitions` for autolinking. */
public class LoomTransitionsPackage : ReactPackage {
  init {
    LoomAndroidFeatures.register(LoomTransitionsFeature)
  }

  @Deprecated("Deprecated in ReactPackage")
  override fun createNativeModules(reactContext: ReactApplicationContext): List<NativeModule> = emptyList()

  override fun createViewManagers(reactContext: ReactApplicationContext): List<ViewManager<*, *>> =
      emptyList()
}
