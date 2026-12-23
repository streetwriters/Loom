package com.reactnativeloom.paint

import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.shell.LoomAndroidFeatures
import com.facebook.react.uimanager.ViewManager
import com.facebook.react.views.view.paint.LoomPaintFeature

/** `@react-native-loom/paint` for autolinking. */
public class LoomPaintPackage : ReactPackage {
  init {
    LoomAndroidFeatures.register(LoomPaintFeature)
  }

  @Deprecated("Deprecated in ReactPackage")
  override fun createNativeModules(reactContext: ReactApplicationContext): List<NativeModule> = emptyList()

  override fun createViewManagers(reactContext: ReactApplicationContext): List<ViewManager<*, *>> =
      emptyList()
}
