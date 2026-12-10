/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric;

import com.facebook.proguard.annotations.DoNotStrip;

/** First-screen snapshots without @react-native-loom/startup: a normal launch. `loom materialize` replaces this file with the package's. */
@DoNotStrip
public final class LoomStartup {
  private LoomStartup() {}

  public static String config(FabricUIManager manager, android.content.Context context) {
    return null;
  }

  public static void prefetch(android.content.Context context) {}

  public static void noteBundle(String identity) {}

  public static void firstReplayedFrame(android.view.View rootView) {}
}
