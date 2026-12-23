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
import com.facebook.react.views.view.LoomViewDecoration
import com.facebook.soloader.SoLoader

/**
 * What a library adds to Loom's views and host on Android. Its [com.facebook.react.ReactPackage] passes one to
 * [LoomAndroidFeatures.register] when it is created. Everything is optional.
 */
public interface LoomAndroidFeature {
  /** The native library that defines the C++ part (`loom::define`, in `JNI_OnLoad`): loaded before the first renderer. */
  public val nativeLibrary: String?
    get() = null

  /** The decoration of a new view, or null when the feature does not decorate it. */
  public fun decoration(view: View): LoomViewDecoration? = null

  /** The React host resumed, with the native libraries loaded. */
  public fun hostResumed(context: Context?) {}

  /** A touch reached the root view, before it is dispatched. */
  public fun rootTouch(root: ViewGroup, event: MotionEvent) {}

  /** A scale transform on `view` or an ancestor changed. */
  public fun scaleChanged(view: View) {}
}

/** The registered features. */
public object LoomAndroidFeatures {
  @Volatile
  internal var all: Array<LoomAndroidFeature> = emptyArray()
    private set

  private var librariesLoaded = false

  /** Adds a feature; one registered already is kept once (a reload creates the packages again). */
  @JvmStatic
  @Synchronized
  public fun register(feature: LoomAndroidFeature) {
    if (feature in all) {
      return
    }
    all = all + feature
    if (librariesLoaded) {
      feature.nativeLibrary?.let(SoLoader::loadLibrary)
    }
  }

  /** Before the first renderer is made: what a library defines later is refused. */
  @JvmStatic
  @Synchronized
  internal fun loadLibraries() {
    if (!librariesLoaded) {
      librariesLoaded = true
      all.forEach { feature -> feature.nativeLibrary?.let(SoLoader::loadLibrary) }
    }
  }
}

/** The registered features, called by the core's views and host. */
internal object LoomFeatureHooks {
  fun decoration(view: View): LoomViewDecoration? {
    for (feature in LoomAndroidFeatures.all) {
      feature.decoration(view)?.let {
        return it
      }
    }
    return null
  }

  fun hostResumed(context: Context?) {
    for (feature in LoomAndroidFeatures.all) {
      feature.hostResumed(context)
    }
  }

  fun rootTouch(root: ViewGroup, event: MotionEvent) {
    for (feature in LoomAndroidFeatures.all) {
      feature.rootTouch(root, event)
    }
  }

  fun scaleChanged(view: View) {
    for (feature in LoomAndroidFeatures.all) {
      feature.scaleChanged(view)
    }
  }
}
