#include <fbjni/fbjni.h>

namespace facebook::react {
void loomRegisterLists();
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  return facebook::jni::initialize(vm, [] { facebook::react::loomRegisterLists(); });
}
