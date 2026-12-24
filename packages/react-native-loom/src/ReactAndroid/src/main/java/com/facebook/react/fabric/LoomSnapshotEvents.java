/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric;

import androidx.annotation.UiThread;
import com.facebook.proguard.annotations.DoNotStrip;

/**
 * Loom: "the first replayed frame is on screen". A native splash screen (of any library) can hide
 * itself here instead of waiting for JavaScript, because the replayed tree is already drawn.
 *
 * <p>Fires at most once per process, on the UI thread, and only when a snapshot replay actually
 * produced a commit. Registering after it fired calls the listener immediately, so a late adapter
 * still hides its splash. Nothing is allocated when the listener list is empty.
 */
@DoNotStrip
public final class LoomSnapshotEvents {
  private LoomSnapshotEvents() {}

  public interface FirstFrameListener {
    @UiThread
    void onFirstReplayedFrame();
  }

  private static FirstFrameListener sListener;
  private static boolean sFired;
  private static volatile String sLaunchKey;
  private static volatile String sVariant;
  private static volatile android.content.res.AssetManager sAssets;

  /**
   * Names this launch for first-screen snapshots (for example the route a deep link opens), so each
   * launch screen keeps its own snapshot. Call it before the first surface starts, for instance in
   * the Activity before {@code super.onCreate}. Without it the launch key is the Intent's data URI,
   * else "default".
   */
  public static void setLaunchKey(String launchKey) {
    sLaunchKey = launchKey;
  }

  /** The key set by {@link #setLaunchKey}, or null. */
  public static String getLaunchKey() {
    return sLaunchKey;
  }

  /**
   * Names the app's variant (a theme, a plan): snapshots are kept per variant. Called before the first
   * surface it applies to this launch; called later it is saved for the next launch's replay and a
   * capture records it. It wins over {@code LoomSnapshot.setVariant} from JavaScript. Keep the number
   * of distinct keys small.
   */
  public static void setVariant(String variant) {
    sVariant = variant == null ? "" : variant;
    LoomStartup.setVariant(sVariant);
  }

  /** The key set by {@link #setVariant}, or null. */
  public static String getVariant() {
    return sVariant;
  }

  static void setAssets(android.content.res.AssetManager assets) {
    sAssets = assets;
  }

  /**
   * One file of the snapshots the build ships ({@code assets/loom-snapshots/<file>}), or null when
   * it is not there. Called from the snapshot store.
   */
  @DoNotStrip
  public static String readBundledSnapshot(String file) {
    android.content.res.AssetManager assets = sAssets;
    if (assets == null || file == null) {
      return null;
    }
    try (java.io.InputStream in = assets.open("loom-snapshots/" + file)) {
      java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
      byte[] buffer = new byte[16 * 1024];
      int read;
      while ((read = in.read(buffer)) > 0) {
        out.write(buffer, 0, read);
      }
      return out.toString("UTF-8");
    } catch (java.io.IOException | RuntimeException e) {
      return null;
    }
  }

  /** Deletes every stored snapshot and the saved launch text (a logout, or content the app knows changed). */
  public static void clearAll(android.content.Context context) {
    LoomTextWarm.clear(context);
    java.io.File[] files =
        new java.io.File(context.getFilesDir(), "loom-snapshots").listFiles();
    if (files != null) {
      for (java.io.File file : files) {
        file.delete();
      }
    }
    LoomStartup.clearAll();
  }

  /** Registers the listener; if the first replayed frame already happened, it is called at once. */
  @UiThread
  public static void addFirstFrameListener(FirstFrameListener listener) {
    if (listener == null) {
      return;
    }
    synchronized (LoomSnapshotEvents.class) {
      sListener = listener;
      if (!sFired) {
        return;
      }
    }
    listener.onFirstReplayedFrame();
  }

  /** Called by the mounting layer once a replayed batch has been applied. */
  @UiThread
  public static void fireFirstReplayedFrame() {
    FirstFrameListener listener;
    synchronized (LoomSnapshotEvents.class) {
      if (sFired) {
        return;
      }
      sFired = true;
      listener = sListener;
    }
    if (listener != null) {
      listener.onFirstReplayedFrame();
    }
  }
}
