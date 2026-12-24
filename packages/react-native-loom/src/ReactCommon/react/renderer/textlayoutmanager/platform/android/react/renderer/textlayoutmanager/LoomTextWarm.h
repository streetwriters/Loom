/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <fbjni/fbjni.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/mapbuffer/MapBuffer.h>
#include <react/renderer/textlayoutmanager/JPreparedLayout.h>
#include <react/renderer/textlayoutmanager/TextMeasureCache.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace facebook::react::LoomTextWarm {

/**
 * Loom: the text laid out first under a configuration is recorded and saved for it (`LoomTextWarm.kt`); when the
 * app runs under that configuration again, it is laid out again on a background thread, and `take` hands such a
 * layout to the prepared-text cache instead of laying the text out again on the layout thread.
 *
 * A replayed layout is used only when every input the platform reads for it is byte-identical: the string, the
 * serialized fragment and base text attributes, the paragraph attributes, the constraints and the scale. What else
 * the layout depends on (fonts, font scale, density, locale, the app and the OS) is in the saved set's
 * configuration, and a set saved under another configuration is not replayed. Text with a font family is used only
 * if no font family was registered or replaced since its layout was built. Anything else is measured.
 */

/** A layout replayed for exactly these inputs, removed from the replay table. */
struct Taken {
  jni::global_ref<JPreparedLayout> layout;
  /** The layout lists its fragments' React tags (those of the launch it was recorded in). */
  bool hasReactTags{false};
  /** Its size under the constraints it was prepared for, measured under display metrics `sizeEpoch`. */
  std::optional<Size> size;
  uint64_t sizeEpoch{0};
};
Taken take(const PreparedTextCacheKey& key, const MapBuffer& paragraphAttributes);

/** Whether a replayed set waits to be taken or layouts are being recorded: otherwise `take` and `begin` do nothing. */
bool active();

/** The inputs of a layout being prepared while the active set is recorded. */
struct Recording {
  bool active{false};
  std::vector<uint8_t> identity;
  std::vector<uint8_t> attributedString;
  std::vector<uint8_t> paragraphAttributes;
  float minWidth{0}, maxWidth{0}, minHeight{0}, maxHeight{0};
};

/** Before the platform prepares a layout: copies its inputs while the active set is being recorded. */
Recording begin(const PreparedTextCacheKey& key, const MapBuffer& attributedString, const MapBuffer& paragraphAttributes);

/** After the platform prepared the layout: records its inputs. */
void commit(Recording&& recording);

/** Deletes the saved sets and saves nothing more in this process. */
void clear();

/** A font family was registered or replaced in the app's font registry. */
void fontsChanged();

/** Changes before React Native's display metrics change, which the platform reads to convert text sizes. */
uint64_t metricsEpoch();

/** Whether a layout lists its fragments' React tags. */
bool hasReactTags(JPreparedLayout::javaobject layout);

} // namespace facebook::react::LoomTextWarm
