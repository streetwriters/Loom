#include <jni.h>
#include <react/renderer/loom/transitions/LoomViewTransitions.h>

#include <memory>
#include <vector>

namespace facebook::react {

namespace {
JavaVM* gVm = nullptr;
jclass gHost = nullptr;
jmethodID gCapture = nullptr;
jmethodID gAnimate = nullptr;

/** The entries as parallel Java arrays: tags, names, class names, and six timing values each (seconds, easing). */
struct JavaEntries {
  jintArray tags;
  jobjectArray names;
  jobjectArray classes;
  jdoubleArray timings;
};

JavaEntries toJava(JNIEnv* env, const std::vector<LoomViewTransitions::Entry>& entries) {
  const auto count = static_cast<jsize>(entries.size());
  JavaEntries out{env->NewIntArray(count), nullptr, nullptr, env->NewDoubleArray(count * 6)};
  std::vector<jdouble> timings;
  timings.reserve(entries.size() * 6);
  jclass string = env->FindClass("java/lang/String");
  out.names = env->NewObjectArray(count, string, nullptr);
  out.classes = env->NewObjectArray(count, string, nullptr);
  std::vector<jint> tags(entries.size());
  for (jsize i = 0; i < count; i++) {
    tags[i] = static_cast<jint>(entries[i].tag);
    timings.insert(timings.end(), {entries[i].duration, entries[i].delay, entries[i].easing[0], entries[i].easing[1],
                                   entries[i].easing[2], entries[i].easing[3]});
    jstring name = env->NewStringUTF(entries[i].name.c_str());
    jstring className = env->NewStringUTF(entries[i].className.c_str());
    env->SetObjectArrayElement(out.names, i, name);
    env->SetObjectArrayElement(out.classes, i, className);
    env->DeleteLocalRef(name);
    env->DeleteLocalRef(className);
  }
  env->SetIntArrayRegion(out.tags, 0, count, tags.data());
  env->SetDoubleArrayRegion(out.timings, 0, count * 6, timings.data());
  env->DeleteLocalRef(string);
  return out;
}

void release(JNIEnv* env, const JavaEntries& entries) {
  env->DeleteLocalRef(entries.tags);
  env->DeleteLocalRef(entries.names);
  env->DeleteLocalRef(entries.classes);
  env->DeleteLocalRef(entries.timings);
}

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

JNIEXPORT void JNICALL Java_com_facebook_react_fabric_LoomTransitionsHost_nativeInstall(JNIEnv* env, jclass cls) {
  if (gHost != nullptr) {
    return;
  }
  env->GetJavaVM(&gVm);
  gHost = static_cast<jclass>(env->NewGlobalRef(cls));
  gCapture = env->GetStaticMethodID(
      gHost, "onViewTransitionCapture", "([I[Ljava/lang/String;[Ljava/lang/String;[D)Ljava/lang/Object;");
  gAnimate = env->GetStaticMethodID(
      gHost, "onViewTransitionAnimate", "(Ljava/lang/Object;[I[Ljava/lang/String;[Ljava/lang/String;[D)V");
  LoomViewTransitions::Platform transitions;
  transitions.capture = [](const LoomViewTransitions::Pending& pending) -> std::shared_ptr<void> {
    JNIEnv* env = currentEnv();
    const auto entries = toJava(env, pending.old);
    jobject captured = env->CallStaticObjectMethod(gHost, gCapture, entries.tags, entries.names, entries.classes, entries.timings);
    release(env, entries);
    if (captured == nullptr) {
      return nullptr;
    }
    jobject global = env->NewGlobalRef(captured);
    env->DeleteLocalRef(captured);
    return std::shared_ptr<void>(global, [](void* ref) { currentEnv()->DeleteGlobalRef(static_cast<jobject>(ref)); });
  };
  transitions.animate = [](std::shared_ptr<LoomViewTransitions::Pending> pending) {
    if (pending->captured == nullptr) {
      return;
    }
    JNIEnv* env = currentEnv();
    const auto entries = toJava(env, pending->next);
    env->CallStaticVoidMethod(
        gHost,
        gAnimate,
        static_cast<jobject>(pending->captured.get()),
        entries.tags,
        entries.names,
        entries.classes,
        entries.timings);
    release(env, entries);
  };
  LoomViewTransitions::setPlatform(std::move(transitions));
}

} // extern "C"

} // namespace facebook::react
