package com.facebook.react.views.loomlist

import com.facebook.react.shell.LoomAndroidFeature
import com.facebook.react.uimanager.ViewManager

/** What `@react-native-loom/list` adds on Android (listed by `loom materialize` in `LoomFeatures`). */
internal object LoomListsFeature : LoomAndroidFeature {
  override fun viewManagers(): Map<String, () -> ViewManager<*, *>> =
      mapOf(LoomListViewManager.REACT_CLASS to { LoomListViewManager() })
}
