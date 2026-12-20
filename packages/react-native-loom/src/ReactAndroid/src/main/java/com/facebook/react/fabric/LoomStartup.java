/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric;

import com.facebook.proguard.annotations.DoNotStrip;

/** First-screen snapshots on Android (@react-native-loom/startup): the launch environment, the store and the first frame. */
@DoNotStrip
public final class LoomStartup {
  private LoomStartup() {}

  /** The snapshot config the native store reads at install (`FabricUIManager.loomSnapshotConfig`). */
  public static String config(FabricUIManager manager, android.content.Context context) {
    LoomSplash.setManager(manager);
    return configFor(context);
  }


  /**
   * Loom: starts the first-screen snapshot's read and parse when the surface starts (the Activity's
   * context carries the launch intent), before the runtime, TurboModules or the Fabric binding exist,
   * so the replay finds it parsed.
   */
  public static void prefetch(android.content.Context context) {
    try {
      sLaunchActivity = new java.lang.ref.WeakReference<>(activityOf(context));
      final String config = configFor(context);
      if (config != null) {
        loomPrefetchSnapshotNative(config, metaDataIntFor(context, "loom.snapshot", Integer.MIN_VALUE));
      }
    } catch (Throwable ignored) {
      // The replay loads the snapshot itself.
    }
  }

  @DoNotStrip
  private static native void loomPrefetchSnapshotNative(String config, int manifestSnapshot);

  @DoNotStrip
  private static native void loomSnapshotClearAllNative();

  @DoNotStrip
  private static native void loomSnapshotSetVariantNative(String variant);

  @DoNotStrip
  private static native void loomSnapshotNoteBundleNative(String identity);

  @DoNotStrip
  private static native void loomMarkFirstFrameNative();

  /** The store forgets its index after `LoomSnapshotEvents.clearAll` deleted the files. */
  public static void clearAll() {
    try {
      loomSnapshotClearAllNative();
    } catch (UnsatisfiedLinkError ignored) {
      // No native library yet: the next launch reads an empty directory.
    }
  }

  /** `LoomSnapshotEvents.setVariant` after the native library loaded: the store persists it. */
  public static void setVariant(String variant) {
    try {
      loomSnapshotSetVariantNative(variant);
    } catch (UnsatisfiedLinkError ignored) {
      // Before the library loads: the config at launch carries it.
    }
  }

  /** The JS bundle about to load: a disabled route recorded under another bundle comes back. */
  public static void noteBundle(String identity) {
    try {
      loomSnapshotNoteBundleNative(identity);
    } catch (UnsatisfiedLinkError ignored) {
    }
  }

  /** The first replayed frame is drawn: the first-frame mark. */
  public static void markFirstFrame() {
    try {
      loomMarkFirstFrameNative();
    } catch (UnsatisfiedLinkError ignored) {
    }
  }

  /** The Activity the surface started in: the React context only has one once it resumed. */
  private static volatile java.lang.ref.WeakReference<android.app.Activity> sLaunchActivity;

  private static android.app.Activity activityOf(android.content.Context context) {
    while (context instanceof android.content.ContextWrapper) {
      if (context instanceof android.app.Activity) {
        return (android.app.Activity) context;
      }
      if (context instanceof com.facebook.react.bridge.ReactApplicationContext) {
        android.app.Activity current = ((com.facebook.react.bridge.ReactApplicationContext) context).getCurrentActivity();
        java.lang.ref.WeakReference<android.app.Activity> launch = sLaunchActivity;
        return current != null || launch == null ? current : launch.get();
      }
      context = ((android.content.ContextWrapper) context).getBaseContext();
    }
    return context instanceof android.app.Activity ? (android.app.Activity) context : null;
  }

  private static String configFor(android.content.Context mReactApplicationContext) {
    try {
      android.content.res.Resources res = mReactApplicationContext.getResources();
      android.content.res.Configuration cfg = res.getConfiguration();
      android.util.DisplayMetrics metrics = res.getDisplayMetrics();
      String scheme =
          (cfg.uiMode & android.content.res.Configuration.UI_MODE_NIGHT_MASK)
                  == android.content.res.Configuration.UI_MODE_NIGHT_YES
              ? "dark"
              : "light";
      String version;
      String buildNumber;
      try {
        android.content.pm.PackageInfo info =
            mReactApplicationContext
                .getPackageManager()
                .getPackageInfo(mReactApplicationContext.getPackageName(), 0);
        version = info.versionName;
        buildNumber =
            String.valueOf(
                android.os.Build.VERSION.SDK_INT >= 28 ? info.getLongVersionCode() : info.versionCode);
      } catch (Exception e) {
        version = "";
        buildNumber = "";
      }
      String launchKey = "default";
      try {
        String explicit = LoomSnapshotEvents.getLaunchKey();
        android.app.Activity activity = activityOf(mReactApplicationContext);
        if (explicit != null && !explicit.isEmpty()) {
          launchKey = explicit;
        } else if (activity != null
            && activity.getIntent() != null
            && activity.getIntent().getData() != null) {
          launchKey = activity.getIntent().getData().toString();
        }
      } catch (Exception e) {
        // "default" stands.
      }
      org.json.JSONObject out = new org.json.JSONObject();
      out.put(
          "directory",
          mReactApplicationContext.getFilesDir().getAbsolutePath() + "/loom-snapshots");
      out.put("appVersion", version == null ? "" : version);
      out.put("buildNumber", buildNumber);
      out.put("scheme", scheme);
      out.put("ignoreSystemScheme", metaDataIntFor(mReactApplicationContext, "loom.snapshotIgnoreSystemScheme", 0) != 0);
      String variant = LoomSnapshotEvents.getVariant();
      if (variant != null && !variant.isEmpty()) {
        out.put("variant", variant);
      }
      LoomSnapshotEvents.setAssets(mReactApplicationContext.getAssets());
      out.put("locale", java.util.Locale.getDefault().toLanguageTag());
      out.put("fontScale", (double) cfg.fontScale);
      // What JS reads as Platform.Version: libraries render differently per API level.
      out.put("osVersion", String.valueOf(android.os.Build.VERSION.SDK_INT));
      // The window, not the screen: split-screen and freeform windows change what the layout sees.
      int widthPx = metrics.widthPixels;
      int heightPx = metrics.heightPixels;
      try {
        android.app.Activity windowActivity = activityOf(mReactApplicationContext);
        if (windowActivity != null) {
          android.graphics.Rect bounds =
              androidx.window.layout.WindowMetricsCalculator.getOrCreate()
                  .computeCurrentWindowMetrics(windowActivity)
                  .getBounds();
          if (bounds.width() > 0 && bounds.height() > 0) {
            widthPx = bounds.width();
            heightPx = bounds.height();
          }
        }
      } catch (Throwable ignored) {
        // The display metrics stand.
      }
      out.put("width", widthPx / (double) metrics.density);
      out.put("height", heightPx / (double) metrics.density);
      out.put("launchKey", launchKey);
      // `<LoomSnapshotSplash>`: one drawn splash per environment (a new build, scheme or window size draws it again).
      LoomSplash.configure(
          mReactApplicationContext.getFilesDir().getAbsolutePath() + "/loom-snapshots",
          version + "-" + buildNumber + "-" + scheme + "-" + Math.round(widthPx / metrics.density) + "x"
              + Math.round(heightPx / metrics.density) + "-" + cfg.fontScale);
      return out.toString();
    } catch (Exception e) {
      return null;
    }
  }

  /** The first replayed frame has been laid out: the splash shows, the mark is taken, listeners fire. */
  public static void firstReplayedFrame(android.view.View rootView) {
    LoomSplash.present(rootView);
    markFirstFrame();
    LoomSnapshotEvents.fireFirstReplayedFrame();
  }

  private static volatile android.os.Bundle sMetaData;

  /** The manifest's `<meta-data>`, read from the package manager once per process. */
  public static android.os.Bundle metaData(android.content.Context context) {
    android.os.Bundle cached = sMetaData;
    if (cached == null) {
      try {
        android.content.pm.ApplicationInfo info =
            context
                .getPackageManager()
                .getApplicationInfo(
                    context.getPackageName(), android.content.pm.PackageManager.GET_META_DATA);
        cached = info.metaData == null ? new android.os.Bundle() : info.metaData;
      } catch (Exception e) {
        cached = new android.os.Bundle();
      }
      sMetaData = cached;
    }
    return cached;
  }

  private static int metaDataIntFor(android.content.Context mReactApplicationContext, String key, int absent) {
    try {
      Object value = metaData(mReactApplicationContext).get(key);
      if (value instanceof Boolean) {
        return ((Boolean) value) ? 1 : 0;
      }
      if (value instanceof Integer) {
        return (Integer) value;
      }
      if (value instanceof String) {
        String text = (String) value;
        return "true".equals(text) ? 1 : "false".equals(text) ? 0 : Integer.parseInt(text);
      }
    } catch (Exception e) {
      // Treated as absent.
    }
    return absent;
  }
}
