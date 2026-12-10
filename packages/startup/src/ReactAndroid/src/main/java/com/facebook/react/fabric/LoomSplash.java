/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.drawable.BitmapDrawable;
import android.view.Choreographer;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import androidx.annotation.Nullable;
import androidx.annotation.UiThread;
import com.facebook.proguard.annotations.DoNotStrip;
import com.facebook.react.R;
import com.facebook.react.bridge.UiThreadUtil;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.ref.WeakReference;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * {@code <LoomSnapshotSplash>} on Android. A normal launch draws the splash once: one bitmap per
 * animated part (the root and each view the animation names by {@code nativeID}, each drawn without
 * the parts inside it) and their frames, saved with the sampled animation for this environment. A
 * replayed launch decodes those bitmaps on a background thread and, on the replay's first frame,
 * shows them over the window and plays the animation.
 */
@DoNotStrip
public final class LoomSplash {
  private LoomSplash() {}

  private static final String[] TRACKS = {"opacity", "scale", "translateX", "translateY", "rotate"};

  private static volatile @Nullable File sFolder;
  private static volatile WeakReference<FabricUIManager> sManager = new WeakReference<>(null);
  private static @Nullable Thread sLoading;
  private static @Nullable File sLoadingFolder;
  private static volatile @Nullable JSONObject sStored;
  private static volatile @Nullable Bitmap[] sBitmaps;
  private static boolean sPresented;

  /** The store directory and this launch's environment key; starts decoding a stored splash. */
  static void setManager(FabricUIManager manager) {
    sManager = new WeakReference<>(manager);
  }

  static synchronized void configure(String directory, String environment) {
    final File folder = new File(new File(directory, "splash"), environment.replaceAll("[^A-Za-z0-9]", "_"));
    sFolder = folder;
    final File manifest = new File(folder, "splash.json");
    // The early prefetch can see a different window than the surface; the last environment wins.
    if (folder.equals(sLoadingFolder) || !manifest.exists()) {
      return;
    }
    sLoadingFolder = folder;
    sStored = null;
    sBitmaps = null;
    sLoading =
        new Thread(
            () -> {
              try {
                JSONObject stored = new JSONObject(readText(manifest));
                JSONArray targets = stored.getJSONArray("targets");
                Bitmap[] bitmaps = new Bitmap[targets.length()];
                for (int index = 0; index < bitmaps.length; index++) {
                  Bitmap bitmap =
                      BitmapFactory.decodeFile(
                          new File(folder, targets.getJSONObject(index).getString("image")).getPath());
                  if (bitmap == null) {
                    return;
                  }
                  bitmap.prepareToDraw();
                  bitmaps[index] = bitmap;
                }
                if (folder.equals(sLoadingFolder)) {
                  sBitmaps = bitmaps;
                  sStored = stored;
                }
              } catch (Exception ignored) {
                // No splash: the replay shows as it does without one.
              }
            },
            "LoomSplash");
    sLoading.start();
  }

  /** Called from the snapshot store (the JS thread): draws the splash view {@code tag}. */
  @DoNotStrip
  public static void capture(final int tag, final String animationJson) {
    UiThreadUtil.runOnUiThread(
        () -> {
          FabricUIManager manager = sManager.get();
          View root = manager != null ? manager.resolveView(tag) : null;
          if (root != null) {
            try {
              captureView(root, new JSONObject(animationJson));
            } catch (Exception ignored) {
              // Not stored: the next normal launch draws it again.
            }
          }
        });
  }

  private static @Nullable View find(View root, String nativeId) {
    if (!(root instanceof ViewGroup)) {
      return null;
    }
    ViewGroup group = (ViewGroup) root;
    for (int index = 0; index < group.getChildCount(); index++) {
      View child = group.getChildAt(index);
      if (nativeId.equals(child.getTag(R.id.view_tag_native_id))) {
        return child;
      }
      View found = find(child, nativeId);
      if (found != null) {
        return found;
      }
    }
    return null;
  }

  private static boolean isInside(View view, View ancestor) {
    for (android.view.ViewParent parent = view.getParent(); parent instanceof View; parent = parent.getParent()) {
      if (parent == ancestor) {
        return true;
      }
    }
    return false;
  }

  @UiThread
  private static void captureView(View root, JSONObject animation) throws Exception {
    final File folder = sFolder;
    JSONArray specs = animation.optJSONArray("targets");
    if (folder == null || specs == null || root.getWidth() <= 0 || root.getHeight() <= 0) {
      return;
    }
    final int samples = animation.optInt("samples");
    // Targets: the root first (drawn even when it does not move: it is the splash's background), then each named view.
    List<View> views = new ArrayList<>();
    List<JSONObject> entries = new ArrayList<>();
    views.add(root);
    entries.add(new JSONObject().put("id", "root"));
    for (int index = 0; index < specs.length(); index++) {
      JSONObject spec = specs.getJSONObject(index);
      String id = spec.optString("id");
      if ("root".equals(id)) {
        entries.set(0, spec);
        continue;
      }
      View view = find(root, id);
      if (view != null) {
        views.add(view);
        entries.add(spec);
      }
    }
    final JSONArray targets = new JSONArray();
    final List<Bitmap> bitmaps = new ArrayList<>();
    int[] location = new int[2];
    int[] parentLocation = new int[2];
    for (int index = 0; index < views.size(); index++) {
      View view = views.get(index);
      // The nearest target that holds this one: its view is the parent of this one's.
      int parent = -1;
      for (int other = 0; other < views.size(); other++) {
        if (other != index
            && isInside(view, views.get(other))
            && (parent < 0 || isInside(views.get(other), views.get(parent)))) {
          parent = other;
        }
      }
      // Drawn without the targets inside it: they are views of their own.
      List<View> hidden = new ArrayList<>();
      for (View other : views) {
        if (other != view && isInside(other, view) && other.getVisibility() == View.VISIBLE) {
          other.setVisibility(View.INVISIBLE);
          hidden.add(other);
        }
      }
      Bitmap bitmap = Bitmap.createBitmap(Math.max(1, view.getWidth()), Math.max(1, view.getHeight()), Bitmap.Config.ARGB_8888);
      view.draw(new Canvas(bitmap));
      for (View other : hidden) {
        other.setVisibility(View.VISIBLE);
      }
      view.getLocationInWindow(location);
      float x = location[0] - view.getTranslationX();
      float y = location[1] - view.getTranslationY();
      if (parent >= 0) {
        View space = views.get(parent);
        space.getLocationInWindow(parentLocation);
        x -= parentLocation[0] - space.getTranslationX();
        y -= parentLocation[1] - space.getTranslationY();
      }
      JSONObject target = new JSONObject();
      target.put("id", entries.get(index).optString("id"));
      target.put("parent", parent);
      target.put("x", x);
      target.put("y", y);
      target.put("width", view.getWidth());
      target.put("height", view.getHeight());
      target.put("image", index + ".png");
      for (String track : TRACKS) {
        JSONArray values = entries.get(index).optJSONArray(track);
        if (values != null && values.length() == samples) {
          target.put(track, values);
        }
      }
      targets.put(target);
      bitmaps.add(bitmap);
    }
    final JSONObject stored = new JSONObject();
    stored.put("duration", animation.optDouble("duration"));
    stored.put("samples", samples);
    stored.put("density", root.getResources().getDisplayMetrics().density);
    stored.put("targets", targets);
    new Thread(
            () -> {
              // Written next to the folder and swapped in, so a launch never reads a half-written splash.
              File staging = new File(folder.getPath() + ".new");
              deleteTree(staging);
              if (!staging.mkdirs()) {
                return;
              }
              try {
                for (int index = 0; index < bitmaps.size(); index++) {
                  try (FileOutputStream out = new FileOutputStream(new File(staging, index + ".png"))) {
                    bitmaps.get(index).compress(Bitmap.CompressFormat.PNG, 100, out);
                  }
                }
                try (FileOutputStream out = new FileOutputStream(new File(staging, "splash.json"))) {
                  out.write(stored.toString().getBytes(StandardCharsets.UTF_8));
                }
              } catch (Exception ignored) {
                return;
              }
              deleteTree(folder);
              staging.renameTo(folder);
            },
            "LoomSplashWrite")
        .start();
  }

  private static final float MAX_STEP_MS = 2 * 1000f / 60;

  /** Shows the stored splash over {@code anyView}'s window and plays it, once. On the replay's first frame. */
  @UiThread
  public static synchronized void present(@Nullable View anyView) {
    if (sPresented || sLoading == null || anyView == null) {
      return;
    }
    sPresented = true;
    try {
      // Decoding started with the surface, long before its first frame; the wait is a bound, not a cost.
      sLoading.join(100);
    } catch (InterruptedException ignored) {
      return;
    }
    final JSONObject stored = sStored;
    final Bitmap[] bitmaps = sBitmaps;
    View top = anyView.getRootView();
    if (stored == null || bitmaps == null || !(top instanceof ViewGroup)) {
      return;
    }
    final ViewGroup window = (ViewGroup) top;
    try {
      final JSONArray targets = stored.getJSONArray("targets");
      final int samples = stored.getInt("samples");
      final float density = anyView.getResources().getDisplayMetrics().density;
      final FrameLayout overlay = new FrameLayout(anyView.getContext());
      overlay.setClipChildren(false);
      final FrameLayout[] layers = new FrameLayout[targets.length()];
      for (int index = 0; index < layers.length; index++) {
        JSONObject target = targets.getJSONObject(index);
        FrameLayout layer = new FrameLayout(anyView.getContext());
        layer.setClipChildren(false);
        layer.setBackground(new BitmapDrawable(anyView.getResources(), bitmaps[index]));
        // Placed by margins: the animation owns the translation.
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(target.getInt("width"), target.getInt("height"));
        params.leftMargin = Math.round((float) target.getDouble("x"));
        params.topMargin = Math.round((float) target.getDouble("y"));
        layer.setLayoutParams(params);
        layers[index] = layer;
      }
      for (int index = 0; index < layers.length; index++) {
        int parent = targets.getJSONObject(index).getInt("parent");
        (parent >= 0 && parent < layers.length ? layers[parent] : overlay).addView(layers[index]);
      }
      final float[][][] tracks = new float[layers.length][TRACKS.length][];
      for (int index = 0; index < layers.length; index++) {
        JSONObject target = targets.getJSONObject(index);
        for (int track = 0; track < TRACKS.length; track++) {
          JSONArray values = target.optJSONArray(TRACKS[track]);
          if (values != null && values.length() == samples && samples > 1) {
            float[] read = new float[samples];
            for (int sample = 0; sample < samples; sample++) {
              read[sample] = (float) values.getDouble(sample);
            }
            tracks[index][track] = read;
          }
        }
      }
      final float duration = Math.max(1f, (float) stored.getDouble("duration"));
      apply(layers, tracks, samples, density, 0f); // the first sample, before the first frame draws
      window.addView(overlay, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
      // Driven by frames, not an animator: it plays whatever the animator duration scale, and its clock starts at
      // the first drawn frame and advances at most two frames per frame, so a busy main thread pauses it rather
      // than skipping it.
      Choreographer.getInstance()
          .postFrameCallback(
              new Choreographer.FrameCallback() {
                private long mLast = -1;
                private float mElapsed = 0f;

                @Override
                public void doFrame(long frameTimeNanos) {
                  if (mLast >= 0) {
                    mElapsed += Math.min((frameTimeNanos - mLast) / 1e6f, MAX_STEP_MS);
                  }
                  mLast = frameTimeNanos;
                  float fraction = Math.min(1f, mElapsed / duration);
                  apply(layers, tracks, samples, density, fraction);
                  if (fraction < 1f) {
                    Choreographer.getInstance().postFrameCallback(this);
                  } else {
                    window.removeView(overlay);
                  }
                }
              });
    } catch (Exception ignored) {
      // A corrupt file: the replay shows without the splash.
    }
  }

  private static void apply(FrameLayout[] layers, float[][][] tracks, int samples, float density, float fraction) {
    float position = fraction * (samples - 1);
    int at = Math.max(0, Math.min(samples - 2, (int) position));
    float within = position - at;
    for (int index = 0; index < layers.length; index++) {
      FrameLayout layer = layers[index];
      for (int track = 0; track < TRACKS.length; track++) {
        float[] values = tracks[index][track];
        if (values == null) {
          continue;
        }
        float value = values[at] + (values[at + 1] - values[at]) * within;
        switch (track) {
          case 0:
            layer.setAlpha(value);
            break;
          case 1:
            layer.setScaleX(value);
            layer.setScaleY(value);
            break;
          case 2:
            layer.setTranslationX(value * density);
            break;
          case 3:
            layer.setTranslationY(value * density);
            break;
          default:
            layer.setRotation((float) Math.toDegrees(value));
            break;
        }
      }
    }
  }

  private static String readText(File file) throws java.io.IOException {
    try (java.io.FileInputStream in = new java.io.FileInputStream(file)) {
      byte[] bytes = new byte[(int) file.length()];
      int read = 0;
      while (read < bytes.length) {
        int count = in.read(bytes, read, bytes.length - read);
        if (count < 0) {
          break;
        }
        read += count;
      }
      return new String(bytes, 0, read, StandardCharsets.UTF_8);
    }
  }

  private static void deleteTree(File file) {
    File[] children = file.listFiles();
    if (children != null) {
      for (File child : children) {
        deleteTree(child);
      }
    }
    file.delete();
  }
}
