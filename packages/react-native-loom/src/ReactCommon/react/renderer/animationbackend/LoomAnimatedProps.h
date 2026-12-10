/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/renderer/animationbackend/AnimatedProps.h>
#include <react/renderer/loom/props/LoomProps.h>

namespace facebook::react {

/**
 * Loom: one view's animated props in Loom's typed form, for the animation backend and Loom's library
 * API (`loom::Renderer::updateAnimatedProps`).
 *
 * `loomProps` (C++ Animated, or a library that writes Loom's form) is taken as it is; `rawProps` is
 * read in place (a JS object through JSI, as Reanimated sends its worklet updates, or a
 * `folly::dynamic` without copying it); typed `props` (`AnimatedPropsBuilder`) are converted value
 * by value, layout props included. Only a typed prop with no direct form (filter, box shadow, cursor,
 * the layout enums, ...) goes through React Native's serializer. Later sources win, as the serializer
 * orders them. The sources are consumed (left empty).
 *
 * A JS object is read on the calling thread: call this where its runtime may be used (the animation
 * backend's frame runs on the UI thread, where Reanimated's UI runtime lives).
 */
LoomProps loomPropsFromAnimatedProps(AnimatedProps& animatedProps);

} // namespace facebook::react
