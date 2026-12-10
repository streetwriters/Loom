/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// A plain C entry into the list inbox, for hosts that are not JNI (the iOS host).

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The list's scroll offset (points), velocity (points per second) and whether a finger is on it (dragging). Any
 * thread; queues at most one worker step.
 */
void LoomListPublish(int tag, double offset, double velocity, int touching, long long applied);
/** Drag: phase 1 begin (with the row's view tag), 2 move (centre in content points), 3 end, 4 cancel. */
void LoomListPublishDrag(int tag, int phase, int rowTag, double center, double cross);
int LoomListDragStatus(int tag);
int LoomListDragGroup(int tag);
void LoomListPublishForeign(int tag, int op, int sourceTag, double size, double center, double cross);
/** The host's pull-to-refresh gesture completed. */
void LoomListPublishRefresh(int tag);

#ifdef __cplusplus
}
#endif
