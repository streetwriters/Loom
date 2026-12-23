#include <fbjni/fbjni.h>
#include <react/renderer/loom/motion/LoomMotion.h>

using namespace facebook;
using namespace facebook::react;

namespace {
struct Sensors : jni::JavaClass<Sensors> {
  static constexpr auto kJavaDescriptor = "Lcom/reactnativeloom/motion/LoomMotionSensors;";

  static void publish(jni::alias_ref<jclass>, jint first, jdouble x, jdouble y, jdouble z) {
    loom_motion::publish(static_cast<loom_motion::Channel>(first), {x, y, z});
  }
  static void publishShake(jni::alias_ref<jclass>, jdouble value) {
    loom_motion::publish(loom_motion::kShake, {value});
  }
};
} // namespace

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  return jni::initialize(vm, [] {
    Sensors::javaClassStatic()->registerNatives({
        makeNativeMethod("nativePublish", Sensors::publish),
        makeNativeMethod("nativePublishShake", Sensors::publishShake),
    });
    loom_motion::setSensors([](bool on) {
      static const auto run = Sensors::javaClassStatic()->getStaticMethod<void(jboolean)>("run");
      run(Sensors::javaClassStatic(), static_cast<jboolean>(on));
    });
    loom_motion::registerModule();
  });
}
