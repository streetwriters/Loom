package com.reactnativeloom.list

import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.shell.LoomAndroidFeatures
import com.facebook.react.uimanager.ViewManager
import com.facebook.react.views.loomlist.LoomListViewManager
import com.facebook.react.views.loomlist.LoomListsFeature

/** `@react-native-loom/list` for autolinking. */
public class LoomListPackage : ReactPackage {
  init {
    LoomAndroidFeatures.register(LoomListsFeature)
  }

  @Deprecated("Deprecated in ReactPackage")
  override fun createNativeModules(reactContext: ReactApplicationContext): List<NativeModule> = emptyList()

  override fun createViewManagers(reactContext: ReactApplicationContext): List<ViewManager<*, *>> =
      listOf(LoomListViewManager())
}
