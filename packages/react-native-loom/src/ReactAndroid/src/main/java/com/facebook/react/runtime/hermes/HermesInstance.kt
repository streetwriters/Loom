/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.runtime.hermes

import android.content.Context
import android.content.pm.PackageManager
import com.facebook.jni.HybridData
import com.facebook.jni.annotations.DoNotStrip
import com.facebook.react.runtime.JSRuntimeFactory
import com.facebook.soloader.SoLoader

public class HermesInstance(allocInOldGenBeforeTTI: Boolean) :
    JSRuntimeFactory(initHybrid(allocInOldGenBeforeTTI)) {

  /**
   * Loom: allocates in the old generation until the first surface commit (Loom's renderer calls
   * `HermesInternal.ttiReached()` then), so startup pays no young-generation collections.
   */
  public constructor() : this(true)

  public companion object {
    @JvmStatic
    @DoNotStrip
    protected external fun initHybrid(allocInOldGenBeforeTTI: Boolean): HybridData

    /**
     * Loom: the initial Hermes heap from the manifest's `loom.initialHermesHeapSize` (MB), read before the
     * runtime is built. Absent or 0 keeps Hermes' default.
     */
    @JvmStatic
    public fun loadInitialHeapSize(context: Context) {
      val configured =
          try {
            context.packageManager
                .getApplicationInfo(context.packageName, PackageManager.GET_META_DATA)
                .metaData
                ?.get("loom.initialHermesHeapSize")
                ?.toString()
                ?.toIntOrNull() ?: 0
          } catch (ignored: Exception) {
            0
          }
      nativeSetInitialHeapSizeMB(configured)
    }

    @JvmStatic @DoNotStrip private external fun nativeSetInitialHeapSizeMB(megabytes: Int)

    init {
      SoLoader.loadLibrary("hermesinstancejni")
    }
  }
}
