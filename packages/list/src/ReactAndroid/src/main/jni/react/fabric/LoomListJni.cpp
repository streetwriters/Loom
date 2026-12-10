/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// The JNI entry points of com.facebook.react.views.loomlist.LoomListNative: registered by name (no registerNatives), so
// they exist as soon as this library is loaded.

#include <jni.h>

#include <react/renderer/loom/list/LoomListController.h>

#if LOOM_RENDERER
using facebook::react::loom_list::ListInbox;

extern "C" {

JNIEXPORT void JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_publish(
    JNIEnv*,
    jclass,
    jint tag,
    jdouble offset,
    jdouble velocity,
    jboolean touching,
    jint applied) {
  ListInbox::get().publish(static_cast<facebook::react::Tag>(tag), offset, velocity, touching != JNI_FALSE, applied);
}

JNIEXPORT void JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_publishDrag(
    JNIEnv*,
    jclass,
    jint tag,
    jint phase,
    jint rowTag,
    jdouble center,
    jdouble cross) {
  ListInbox::get().publishDrag(static_cast<facebook::react::Tag>(tag), phase, static_cast<uint64_t>(rowTag), center, cross);
}

JNIEXPORT jint JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_dragStatus(JNIEnv*, jclass, jint tag) {
  return ListInbox::get().dragStatus(static_cast<facebook::react::Tag>(tag));
}

JNIEXPORT jint JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_dragGroup(JNIEnv*, jclass, jint tag) {
  return ListInbox::get().dragGroup(static_cast<facebook::react::Tag>(tag));
}

JNIEXPORT void JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_publishForeign(
    JNIEnv*,
    jclass,
    jint tag,
    jint op,
    jint sourceTag,
    jdouble size,
    jdouble center,
    jdouble cross) {
  ListInbox::get().publishForeign(
      static_cast<facebook::react::Tag>(tag), op, static_cast<facebook::react::Tag>(sourceTag), size, center, cross);
}

JNIEXPORT void JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_publishRefresh(JNIEnv*, jclass, jint tag) {
  ListInbox::get().publishRefresh(static_cast<facebook::react::Tag>(tag));
}

JNIEXPORT void JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_publishCosts(
    JNIEnv*,
    jclass,
    jint tag,
    jfloat create,
    jfloat patch,
    jfloat attach) {
  ListInbox::get().publishCosts(static_cast<facebook::react::Tag>(tag), create, patch, attach);
}

JNIEXPORT void JNICALL Java_com_facebook_react_views_loomlist_LoomListNative_publishBudget(
    JNIEnv*,
    jclass,
    jint tag,
    jint microseconds) {
  ListInbox::get().publishBudget(static_cast<facebook::react::Tag>(tag), static_cast<uint32_t>(microseconds));
}

} // extern "C"
#endif // LOOM_RENDERER
