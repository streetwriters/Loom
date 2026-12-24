package com.facebook.react.views.view.paint

import android.content.Context
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import com.facebook.react.fabric.LoomPaintHost
import com.facebook.react.shell.LoomAndroidFeature
import com.facebook.react.views.view.LoomViewDecoration

/** What `@react-native-loom/paint` adds on Android (listed by `loom materialize` in `LoomFeatures`). */
internal object LoomPaintFeature : LoomAndroidFeature {
  override val nativeLibrary: String = "loompaint"

  override fun decoration(view: View): LoomViewDecoration = LoomPaintState(view)

  override fun hostResumed(context: Context?) {
    LoomPaintHost.install(context)
    LoomPaintRenderer.assets = context?.applicationContext?.assets ?: LoomPaintRenderer.assets
  }

  override fun rootTouch(root: ViewGroup, event: MotionEvent) {
    LoomPaintHost.rootTouch(root, event)
  }

  override fun scaleChanged(view: View) {
    LoomPaintHost.scaleChanged(view)
  }
}
