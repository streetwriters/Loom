/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// The JNI entry points of com.facebook.react.fabric.LoomPlatform: the window's safe area and keyboard, the device
// conditions `when` reads, scroll offsets and pans for native sources, and the release springs' frame step.

#include <jni.h>

#if LOOM_RENDERER
#include <react/renderer/loom/core/LoomInteraction.h>
#include <react/renderer/loom/core/LoomObserverSignals.h>
#include <react/renderer/loom/core/LoomSources.h>
#include <react/renderer/loom/core/LoomStyleMath.h>
#include <react/renderer/runtimescheduler/JankReporter.h>
#include <react/renderer/runtimescheduler/LoomFrameMonitor.h>
#include <react/renderer/runtimescheduler/LoomSettings.h>
#include <memory>

using namespace facebook::react;

namespace {
JavaVM* gVm = nullptr;
jclass gPlatform = nullptr;
jmethodID gAttachPan = nullptr;
jmethodID gKeyboardWanted = nullptr;
jmethodID gStartSprings = nullptr;
jmethodID gDisplayLink = nullptr;

/** The calling thread's JNIEnv; hooks run on the JavaScript, worker or UI thread, all Java threads. */
JNIEnv* currentEnv() {
  JNIEnv* env = nullptr;
  if (gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    gVm->AttachCurrentThread(&env, nullptr);
  }
  return env;
}
} // namespace

extern "C" {

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeInstall(JNIEnv* env, jclass cls) {
  if (gPlatform != nullptr) {
    return;
  }
  env->GetJavaVM(&gVm);
  gPlatform = static_cast<jclass>(env->NewGlobalRef(cls));
  gAttachPan = env->GetStaticMethodID(gPlatform, "onAttachPan", "(IIZ)V");
  gStartSprings = env->GetStaticMethodID(gPlatform, "onStartSprings", "()V");
  gKeyboardWanted = env->GetStaticMethodID(gPlatform, "onKeyboardWanted", "()V");
  gDisplayLink = env->GetStaticMethodID(gPlatform, "onDisplayLink", "(Z)V");
  LoomFramePhase::markUIThread();
  LoomDisplayLink::setDriver(
      [](bool run) { currentEnv()->CallStaticVoidMethod(gPlatform, gDisplayLink, run ? JNI_TRUE : JNI_FALSE); });
  for (const auto kind : {LoomSources::Pan, LoomSources::Gesture, LoomSources::Pointer}) {
    LoomSources::KindHooks hooks;
    hooks.attach = [kind](Tag tag, uint32_t) {
      currentEnv()->CallStaticVoidMethod(gPlatform, gAttachPan, static_cast<jint>(tag), static_cast<jint>(kind), JNI_TRUE);
    };
    hooks.detach = [kind](Tag tag, uint32_t) {
      currentEnv()->CallStaticVoidMethod(gPlatform, gAttachPan, static_cast<jint>(tag), static_cast<jint>(kind), JNI_FALSE);
    };
    LoomSources::shared().addKindHooks(kind, std::move(hooks));
  }
  LoomSources::setSpringDriver([] { currentEnv()->CallStaticVoidMethod(gPlatform, gStartSprings); });
  LoomSources::shared().addDemandHook(LoomSources::kKeyboardSource, [](bool wanted) {
    if (wanted) {
      currentEnv()->CallStaticVoidMethod(gPlatform, gKeyboardWanted);
    }
  });
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeSafeArea(
    JNIEnv*,
    jclass,
    jdouble top,
    jdouble right,
    jdouble bottom,
    jdouble left) {
  loom_interaction::setSafeArea(top, right, bottom, left);
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeKeyboardWanted(JNIEnv*, jclass) {
  return LoomSources::shared().keyboardUsed() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeTextGlyphBounds(JNIEnv*, jclass) {
  return LoomSettings::enabled(LoomSettingId::TextGlyphBounds) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_facebook_react_fabric_LoomPlatform_nativeKeyboard(JNIEnv*, jclass, jdouble height, jdouble progress) {
  loom_sources::keyboard(height, progress);
}

JNIEXPORT void JNICALL
Java_com_facebook_react_fabric_LoomPlatform_nativeMedia(JNIEnv*, jclass, jint colorScheme, jboolean reduceMotion) {
  LoomMediaState state;
  state.colorScheme = static_cast<uint8_t>(colorScheme);
  state.reduceMotion = reduceMotion != JNI_FALSE;
  loom_interaction::setMedia(state);
}

JNIEXPORT void JNICALL
Java_com_facebook_react_fabric_LoomPlatform_nativeState(JNIEnv*, jclass, jint tag, jint kind, jboolean on) {
  loom_interaction::setState(static_cast<Tag>(tag), static_cast<LoomStateKind>(kind), on != JNI_FALSE);
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeReportViewProblem(
    JNIEnv* env,
    jclass,
    jint tag,
    jstring message,
    jboolean isError) {
  const char* chars = env->GetStringUTFChars(message, nullptr);
  std::string text(chars != nullptr ? chars : "");
  if (chars != nullptr) {
    env->ReleaseStringUTFChars(message, chars);
  }
  return loom_diagnostics::reportViewProblem(static_cast<Tag>(tag), text, isError != JNI_FALSE) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeSourcesUsed(JNIEnv*, jclass) {
  return LoomSources::used() || loom_style_math::Env::used() || LoomObserverSignals::scrollUsed() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_facebook_react_fabric_LoomPlatform_nativeScrolled(JNIEnv*, jclass, jint tag, jdouble x, jdouble y) {
  loom_sources::scrolled(static_cast<Tag>(tag), x, y);
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeGestured(
    JNIEnv*,
    jclass,
    jint tag,
    jdouble scale,
    jdouble rotation,
    jdouble focalX,
    jdouble focalY,
    jboolean pressed,
    jint fingers) {
  loom_sources::gestured(static_cast<Tag>(tag), scale, rotation, focalX, focalY, pressed != JNI_FALSE, fingers);
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativePointed(
    JNIEnv*,
    jclass,
    jint tag,
    jdouble x,
    jdouble y,
    jboolean inside) {
  loom_sources::pointed(static_cast<Tag>(tag), x, y, inside != JNI_FALSE);
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativePanned(
    JNIEnv*,
    jclass,
    jint tag,
    jdouble x,
    jdouble y,
    jboolean active,
    jdouble vx,
    jdouble vy,
    jint fingers) {
  loom_sources::panned(static_cast<Tag>(tag), x, y, active != JNI_FALSE, vx, vy, fingers);
}

JNIEXPORT jboolean JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeStepSprings(JNIEnv*, jclass, jdouble dt) {
  return LoomSources::shared().stepSprings(dt) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeDisplayLinkTick(JNIEnv*, jclass, jdouble seconds) {
  LoomDisplayLink::tick(seconds);
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeFramesResumed(JNIEnv*, jclass) {
  LoomFrameMonitor::shared().resetFrameClock();
}

// The view apply (LoomViewApplier.applyBatchNow, debug builds): the same mount phase and jank timing as iOS's
// RCTSurfacePresenter apply. Begin and end pair on the UI thread; an apply never nests in another.
thread_local std::unique_ptr<LoomFramePhase> gApplyPhase;

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeJankApplyBegin(JNIEnv*, jclass) {
  gApplyPhase = std::make_unique<LoomFramePhase>(LoomPhase::Mount);
#if RN_JANK_REPORTER
  jank::Reporter::beginApply();
#endif
}

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomPlatform_nativeJankApplyEnd(JNIEnv*, jclass) {
  gApplyPhase.reset();
#if RN_JANK_REPORTER
  jank::Reporter::instance().endApply();
#endif
}

} // extern "C"
#endif // LOOM_RENDERER
