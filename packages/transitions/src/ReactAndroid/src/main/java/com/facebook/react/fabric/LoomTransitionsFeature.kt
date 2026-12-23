package com.facebook.react.fabric

import android.content.Context
import com.facebook.react.shell.LoomAndroidFeature

/** What `@react-native-loom/transitions` adds on Android (listed by `loom materialize` in `LoomFeatures`). */
internal object LoomTransitionsFeature : LoomAndroidFeature {
  override val nativeLibrary: String = "loomtransitions"

  override fun hostResumed(context: Context?) {
    LoomTransitionsHost.install()
  }
}
