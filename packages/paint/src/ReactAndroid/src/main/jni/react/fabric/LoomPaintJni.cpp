/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// The JNI entry points of com.facebook.react.fabric.LoomPaintHost: the `paint` prop's frames, touches and clock, and
// the hooks LoomPaint calls back (invalidate a view, run the frame loop, export an image).

#include <jni.h>

#if LOOM_RENDERER
#include <react/renderer/loom/paint/LoomPaint.h>
#include <react/renderer/loom/core/LoomSources.h>
#include <algorithm>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <string>
#include <vector>

using namespace facebook::react;

namespace {
JavaVM* gVm = nullptr;
jclass gHost = nullptr;
jmethodID gInvalidate = nullptr;
jmethodID gClockDriver = nullptr;
jmethodID gExport = nullptr;
jmethodID gMotion = nullptr;

std::mutex gExportMutex;
std::unordered_map<jlong, std::function<void(bool, std::string)>> gExports;
jlong gExportId = 0;

JNIEnv* currentEnv() {
  JNIEnv* env = nullptr;
  if (gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    gVm->AttachCurrentThread(&env, nullptr);
  }
  return env;
}

std::vector<float>& frameScratch() {
  thread_local std::vector<float> scratch;
  return scratch;
}
} // namespace

extern "C" {

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeInstall(JNIEnv* env, jclass cls) {
  if (gHost != nullptr) {
    return;
  }
  env->GetJavaVM(&gVm);
  gHost = static_cast<jclass>(env->NewGlobalRef(cls));
  gInvalidate = env->GetStaticMethodID(gHost, "onInvalidate", "(I)V");
  gClockDriver = env->GetStaticMethodID(gHost, "onClockDriver", "()V");
  gExport = env->GetStaticMethodID(gHost, "onExport", "(J[FIIDLjava/lang/String;D)V");
  gMotion = env->GetStaticMethodID(gHost, "onMotion", "(Z)V");
  LoomPaint::setMotionHandler([](bool on) { currentEnv()->CallStaticVoidMethod(gHost, gMotion, static_cast<jboolean>(on)); });
  LoomPaint::setInvalidator(
      [](Tag tag) { currentEnv()->CallStaticVoidMethod(gHost, gInvalidate, static_cast<jint>(tag)); });
  LoomPaint::setClockDriver([] { currentEnv()->CallStaticVoidMethod(gHost, gClockDriver); });
  LoomPaint::setExportHandler([](std::vector<float> frame,
                                 int width,
                                 int height,
                                 double scale,
                                 std::string format,
                                 double quality,
                                 std::function<void(bool, std::string)> done) {
    JNIEnv* env = currentEnv();
    jlong id;
    {
      std::lock_guard<std::mutex> lock(gExportMutex);
      id = ++gExportId;
      gExports[id] = std::move(done);
    }
    const auto count = static_cast<jsize>(frame.size());
    jfloatArray array = env->NewFloatArray(count);
    env->SetFloatArrayRegion(array, 0, count, frame.data());
    jstring text = env->NewStringUTF(format.c_str());
    env->CallStaticVoidMethod(gHost, gExport, id, array, static_cast<jint>(width), static_cast<jint>(height), scale, text, quality);
    env->DeleteLocalRef(array);
    env->DeleteLocalRef(text);
  });
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeFrameDue(JNIEnv*, jclass, jint tag, jdouble now) {
  return LoomPaint::shared().frameDue(static_cast<Tag>(tag), now) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeHasWarp(JNIEnv*, jclass, jint tag) {
  return LoomPaint::shared().hasWarp(static_cast<Tag>(tag)) ? JNI_TRUE : JNI_FALSE;
}

/** The view's warp as `[kind, args..., width, height]` in `out` (`LoomPaint::kWarpFloats` floats); false when it has none. */
JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeWarp(
    JNIEnv* env,
    jclass,
    jint tag,
    jdouble now,
    jdouble width,
    jdouble height,
    jfloatArray out) {
  float values[LoomPaint::kWarpFloats];
  try {
    if (!LoomPaint::shared().warpFor(static_cast<Tag>(tag), now, width, height, values)) {
      return JNI_FALSE;
    }
  } catch (...) {
    return JNI_FALSE;
  }
  env->SetFloatArrayRegion(out, 0, LoomPaint::kWarpFloats, values);
  return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeHas(JNIEnv*, jclass, jint tag) {
  return LoomPaint::shared().has(static_cast<Tag>(tag)) ? JNI_TRUE : JNI_FALSE;
}

/** The frame's float count (0 for none), copied into `out`; the negated count when `out` is too small. */
JNIEXPORT jint JNICALL
Java_com_facebook_react_fabric_LoomPaintHost_nativeFrame(
    JNIEnv* env,
    jclass,
    jint tag,
    jdouble now,
    jdouble width,
    jdouble height,
    jfloatArray out) {
  auto& frame = frameScratch();
  frame.clear();
  try {
    if (!LoomPaint::shared().frameFor(static_cast<Tag>(tag), now, frame, width, height) || frame.empty()) {
      return 0;
    }
  } catch (...) {
    return 0;
  }
  const auto count = static_cast<jint>(frame.size());
  if (count > env->GetArrayLength(out)) {
    return -count;
  }
  env->SetFloatArrayRegion(out, 0, count, frame.data());
  return count;
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeFrameRest(JNIEnv* env, jclass, jfloatArray out) {
  const auto& frame = frameScratch();
  const auto count = std::min(static_cast<jsize>(frame.size()), env->GetArrayLength(out));
  env->SetFloatArrayRegion(out, 0, count, frame.data());
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeWantsTouch(JNIEnv*, jclass, jint tag) {
  return LoomPaint::shared().wantsTouch(static_cast<Tag>(tag)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeTouched(
    JNIEnv*,
    jclass,
    jint tag,
    jint phase,
    jdouble x,
    jdouble y,
    jdouble now) {
  LoomPaint::shared().touched(static_cast<Tag>(tag), static_cast<LoomPaint::TouchPhase>(phase), x, y, now);
}

/** The tags drawing every frame: the total count, the first `out.length` of them copied. */
JNIEXPORT jint JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeAnimating(JNIEnv* env, jclass, jintArray out) {
  std::vector<Tag> tags;
  LoomPaint::shared().animatingTags(tags);
  const auto count = std::min(static_cast<jsize>(tags.size()), env->GetArrayLength(out));
  std::vector<jint> copy(tags.begin(), tags.begin() + count);
  env->SetIntArrayRegion(out, 0, count, copy.data());
  return static_cast<jint>(tags.size());
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeMotion(
    JNIEnv*,
    jclass,
    jint channel,
    jdouble value) {
  LoomSources::shared().signalSet(LoomPaint::kMotionSignal + static_cast<uint32_t>(channel), value);
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPaintHost_nativeExportDone(
    JNIEnv* env,
    jclass,
    jlong id,
    jboolean ok,
    jstring text) {
  std::function<void(bool, std::string)> done;
  {
    std::lock_guard<std::mutex> lock(gExportMutex);
    auto it = gExports.find(id);
    if (it == gExports.end()) {
      return;
    }
    done = std::move(it->second);
    gExports.erase(it);
  }
  const char* chars = env->GetStringUTFChars(text, nullptr);
  std::string value(chars != nullptr ? chars : "");
  if (chars != nullptr) {
    env->ReleaseStringUTFChars(text, chars);
  }
  done(ok != JNI_FALSE, std::move(value));
}

} // extern "C"
#endif // LOOM_RENDERER
