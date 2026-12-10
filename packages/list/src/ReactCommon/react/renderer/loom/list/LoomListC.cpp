/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomListC.h"
#include "LoomListController.h"

#if LOOM_RENDERER
using facebook::react::loom_list::ListInbox;

extern "C" {

void LoomListPublish(int tag, double offset, double velocity, int touching, long long applied) {
  ListInbox::get().publish(static_cast<facebook::react::Tag>(tag), offset, velocity, touching != 0, applied);
}

void LoomListPublishDrag(int tag, int phase, int rowTag, double center, double cross) {
  ListInbox::get().publishDrag(static_cast<facebook::react::Tag>(tag), phase, static_cast<uint64_t>(rowTag), center, cross);
}

int LoomListDragGroup(int tag) {
  return ListInbox::get().dragGroup(static_cast<facebook::react::Tag>(tag));
}

void LoomListPublishForeign(int tag, int op, int sourceTag, double size, double center, double cross) {
  ListInbox::get().publishForeign(
      static_cast<facebook::react::Tag>(tag), op, static_cast<facebook::react::Tag>(sourceTag), size, center, cross);
}

int LoomListDragStatus(int tag) {
  return ListInbox::get().dragStatus(static_cast<facebook::react::Tag>(tag));
}

void LoomListPublishRefresh(int tag) {
  ListInbox::get().publishRefresh(static_cast<facebook::react::Tag>(tag));
}

} // extern "C"
#else
extern "C" {
void LoomListPublish(int, double, double, int, long long) {}
void LoomListPublishDrag(int, int, int, double, double) {}
int LoomListDragStatus(int) { return 0; }
int LoomListDragGroup(int) { return 0; }
void LoomListPublishForeign(int, int, int, double, double, double) {}
void LoomListPublishRefresh(int) {}
}
#endif
