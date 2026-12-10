/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.shell

import android.content.Context
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import com.facebook.react.uimanager.ViewManager
import com.facebook.react.views.view.LoomViewDecoration

/**
 * What a feature package (a `@react-native-loom` package) adds on Android, named by its `package.json` (`loomFeature.android`)
 * and listed in the generated `LoomFeatures`. Everything is optional.
 */
public interface LoomAndroidFeature {
  /** View managers by name, each made on demand. */
  public fun viewManagers(): Map<String, () -> ViewManager<*, *>> = emptyMap()

  /** The decoration of a new view, or null when the feature does not decorate it. */
  public fun decoration(view: View): LoomViewDecoration? = null

  /** The React host resumed, with the native libraries loaded. */
  public fun hostResumed(context: Context?) {}

  /** A touch reached the root view, before it is dispatched. */
  public fun rootTouch(root: ViewGroup, event: MotionEvent) {}

  /** A scale transform on `view` or an ancestor changed. */
  public fun scaleChanged(view: View) {}
}

/** The installed features, called by the core's views and host. */
internal object LoomFeatureHooks {
  fun viewManagers(): Map<String, () -> ViewManager<*, *>> {
    val all = LoomFeatures.all
    if (all.isEmpty()) {
      return emptyMap()
    }
    val managers = LinkedHashMap<String, () -> ViewManager<*, *>>()
    for (feature in all) {
      managers.putAll(feature.viewManagers())
    }
    return managers
  }

  fun decoration(view: View): LoomViewDecoration? {
    for (feature in LoomFeatures.all) {
      feature.decoration(view)?.let {
        return it
      }
    }
    return null
  }

  fun hostResumed(context: Context?) {
    for (feature in LoomFeatures.all) {
      feature.hostResumed(context)
    }
  }

  fun rootTouch(root: ViewGroup, event: MotionEvent) {
    for (feature in LoomFeatures.all) {
      feature.rootTouch(root, event)
    }
  }

  fun scaleChanged(view: View) {
    for (feature in LoomFeatures.all) {
      feature.scaleChanged(view)
    }
  }
}
