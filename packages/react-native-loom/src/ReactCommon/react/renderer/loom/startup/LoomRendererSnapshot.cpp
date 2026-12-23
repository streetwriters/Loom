/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// LoomRenderer: first-screen snapshots — exporting the live tree, replaying a captured one and
// keeping the hydration mirror (see core/LoomSnapshot.h).

#include <react/renderer/runtimescheduler/LoomFrameMonitor.h>
#include "../core/LoomMarks.h"
#include "../core/LoomRendererShared.h"
#include "../binding/LoomCommitProfile.h"
#include "../core/LoomLibraries.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <react/renderer/loom/core/LoomFunction.h>
#include <cstring>
#include <stdexcept>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

#include <yoga/YGNode.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#if LOOM_RENDERER
namespace facebook::react {

namespace {

/**
 * A snapshot is applied only when it is structurally sound (`snapshotIsSound`). Throwing here means nothing has been created yet, so a corrupt file
 * cannot leave a half-built tree on screen.
 */
void validateSnapshot(const Snapshot& snapshot) {
  if (snapshot.version != Snapshot::kVersion) {
    throw std::runtime_error("unsupported snapshot version");
  }
  if (!snapshotIsSound(snapshot)) {
    throw std::runtime_error("snapshot is not a sound tree (tags, references or a cycle)");
  }
}


/**
 * LoomShell placeholders: the only props a placeholder copies from a live node are its paint
 * (background, border, opacity, transform), so no text, URI or accessibility label can reach a
 * snapshot through a region. Layout is not copied: a placeholder is placed by its captured frame.
 */
bool isDecorationKey(const std::string& key) {
  return key == "backgroundColor" || key == "opacity" || key == "transform" ||
      key.rfind("border", 0) == 0;
}

double numberProp(const folly::dynamic& props, const char* key, double fallback) {
  if (!props.isObject()) {
    return fallback;
  }
  const auto found = props.find(key);
  if (found == props.items().end() || !(found->second.isNumber())) {
    return fallback;
  }
  return found->second.asDouble();
}

/** The processed ARGB of a numeric color, or -1 for anything else (a dynamic color object). */
int64_t argbOf(const folly::dynamic& props, const char* key) {
  if (!props.isObject()) {
    return -1;
  }
  const auto found = props.find(key);
  if (found == props.items().end() || !found->second.isNumber()) {
    return -1;
  }
  return static_cast<int64_t>(static_cast<uint32_t>(found->second.asInt()));
}

/** A frame inside the shell region, with the props that paint it. */
struct PlaceholderRect {
  float x{0};
  float y{0};
  float width{0};
  float height{0};
  folly::dynamic paint = folly::dynamic::object;
  bool opaque{false}; // covers whatever lies fully under it
};

/** The nearest ancestor that clips its children to a rounded frame (`overflow: hidden` + radius). */
struct RoundedClip {
  bool active{false};
  float x{0};
  float y{0};
  float width{0};
  float height{0};
  double radius{0};
};

/** Whether the live props paint anything on their own: a background or a border. */
bool paintsItself(const folly::dynamic& props) {
  if (!props.isObject()) {
    return false;
  }
  const auto background = props.find("backgroundColor");
  if (background != props.items().end()) {
    if (!background->second.isNumber() ||
        ((static_cast<uint32_t>(background->second.asInt()) >> 24) & 0xFF) != 0) {
      return true;
    }
  }
  for (const auto& entry : props.items()) {
    if (entry.first.isString() && entry.second.isNumber()) {
      const auto& key = entry.first.getString();
      if (key.rfind("border", 0) == 0 && key.size() > 5 &&
          key.compare(key.size() - 5, 5, "Width") == 0 && entry.second.asDouble() > 0) {
        return true;
      }
    }
  }
  return false;
}

bool isImageName(const std::string& name) {
  return name.find("Image") != std::string::npos && name.find("Background") == std::string::npos;
}

bool isContainerName(const std::string& name) {
  return name == "View" || name == "RCTView" || LoomLibraries::persistence(name) != nullptr || name.find("ScrollView") != std::string::npos ||
      name.find("ScrollContentView") != std::string::npos || name == "SafeAreaView";
}

} // namespace

Snapshot LoomRenderer::exportSnapshot(
    Tag rootTag,
    const std::vector<SnapshotShell>& shells,
    const std::unordered_set<Tag>& excluded) const {
  const auto withoutExcluded = [&excluded](std::vector<Tag> tags) {
    if (!excluded.empty()) {
      tags.erase(
          std::remove_if(tags.begin(), tags.end(), [&excluded](Tag tag) { return excluded.count(tag) != 0; }),
          tags.end());
    }
    return tags;
  };
  // Viewport pruning: a snapshot only has to reproduce the first screen. Frames exist here (the
  // capture runs after layout) and are used only to decide what to drop - never stored for replay,
  // which always lays out again. Only a tail of a children list is ever dropped: the kept prefix
  // keeps every sibling's position, and an ancestor of a kept node is never dropped.
  const float windowHeight = maxHeight_ > 0 ? maxHeight_ : 800.0f;
  const float windowTopForCut = windowHeight;
  // The margin must absorb variation on relaunch (insets, a window up to ~25 % taller, row heights
  // off by a few percent), so it is at least 1.5 window heights and never fewer than 8 children past
  // the fold of a cut container; if in doubt, keep more.
  // Tunable in one place: the window plus half a screen of margin (owner: cut most of the off-screen
  // part; JS appends the rest a few hundred ms later), and at least four children past the fold so a
  // slightly taller window or a bigger inset still has replayed rows where the window now ends.
  // Tunable without a rebuild: `adb shell setprop debug.loom.prune_margin 1.25` and
  // `debug.loom.prune_min_rows 3` (iOS: LOOM_PRUNE_MARGIN / LOOM_PRUNE_MIN_ROWS in the environment).
  float kPruneMarginScreens = kSnapshotPruneMarginScreens;
  size_t kMinKeptPastFold = 2;
#if defined(__ANDROID__)
  {
    char value[32] = {0};
    if (__system_property_get("debug.loom.prune_margin", value) > 0) {
      const auto parsed = std::strtof(value, nullptr);
      if (parsed > 0.1f && parsed < 10.0f) {
        kPruneMarginScreens = parsed;
      }
    }
    std::memset(value, 0, sizeof(value));
    if (__system_property_get("debug.loom.prune_min_rows", value) > 0) {
      const auto parsed = std::strtol(value, nullptr, 10);
      if (parsed >= 0 && parsed <= 100) {
        kMinKeptPastFold = static_cast<size_t>(parsed);
      }
    }
  }
#else
  if (const char* value = std::getenv("LOOM_PRUNE_MARGIN"); value != nullptr) {
    const auto parsed = std::strtof(value, nullptr);
    if (parsed > 0.1f && parsed < 10.0f) {
      kPruneMarginScreens = parsed;
    }
  }
  if (const char* value = std::getenv("LOOM_PRUNE_MIN_ROWS"); value != nullptr) {
    const auto parsed = std::strtol(value, nullptr, 10);
    if (parsed >= 0 && parsed <= 100) {
      kMinKeptPastFold = static_cast<size_t>(parsed);
    }
  }
#endif
  const float limitY = windowHeight * kPruneMarginScreens;
  LoomMarks::trace(
      "snapshot prune config",
      "window=" + std::to_string(static_cast<int>(windowHeight)) + " margin_screens=" +
          std::to_string(static_cast<int>(kPruneMarginScreens * 100)) + " min_past_fold=" +
          std::to_string(kMinKeptPastFold));
  std::unordered_map<Tag, std::vector<Tag>> keptChildren;
  size_t prunedTotal = 0;
  size_t keptTotal = 0;
  std::unordered_map<Tag, float> absoluteTop;
  struct ListShift {
    float shift;
    bool horizontal;
  };
  std::unordered_map<Tag, ListShift> listShift;
  {
    std::vector<std::pair<Tag, float>> stack;
    if (const auto* rootKids = childrenOfRef(rootTag); rootKids != nullptr) {
      for (auto it = rootKids->rbegin(); it != rootKids->rend(); ++it) {
        stack.push_back({*it, 0.0f});
      }
    }
    while (!stack.empty()) {
      const auto [tag, parentTop] = stack.back();
      stack.pop_back();
      const auto* node = find(tag);
      const float top = parentTop +
          (node != nullptr && node->yogaNode != nullptr ? YGNodeLayoutGetTop(node->yogaNode) : 0.0f);
      absoluteTop[tag] = top;
      const auto* children = find(tag) != nullptr ? childrenOfRef(tag) : nullptr;
      if (children == nullptr) {
        continue;
      }
      // A virtualized container places its children at content positions and scrolls natively, so a child is kept
      // when it shows in the viewport, and is stored at its viewport position: the replay has no scroll offset.
      const auto* container = node != nullptr ? LoomLibraries::persistence(node->componentName.str()) : nullptr;
      if (container != nullptr && node->yogaNode != nullptr) {
        const bool horizontal = boolPropOf(tag, "horizontal");
        const float shift = container->scrollOffset ? static_cast<float>(container->scrollOffset(tag)) : 0.0f;
        const float extent = horizontal ? YGNodeLayoutGetWidth(node->yogaNode) : YGNodeLayoutGetHeight(node->yogaNode);
        std::vector<Tag> kept;
        for (const auto child : *children) {
          const auto* cell = find(child);
          if (cell == nullptr || cell->yogaNode == nullptr || YGNodeStyleGetDisplay(cell->yogaNode) == YGDisplayNone) {
            continue;
          }
          const float start = (horizontal ? YGNodeLayoutGetLeft(cell->yogaNode) : YGNodeLayoutGetTop(cell->yogaNode)) - shift;
          const float size = horizontal ? YGNodeLayoutGetWidth(cell->yogaNode) : YGNodeLayoutGetHeight(cell->yogaNode);
          if (start + size <= 0 || start >= extent || (!horizontal && top + start > limitY)) {
            continue;
          }
          kept.push_back(child);
          listShift[child] = {shift, horizontal};
        }
        prunedTotal += children->size() - kept.size();
        keptTotal += kept.size();
        LoomMarks::trace(
            "snapshot list cells",
            "parent=" + std::to_string(tag) + " offset=" + std::to_string(static_cast<int>(shift)) +
                " kept=" + std::to_string(kept.size()) + " of=" + std::to_string(children->size()));
        for (auto it = kept.rbegin(); it != kept.rend(); ++it) {
          stack.push_back({*it, horizontal ? top : top - shift});
        }
        keptChildren[tag] = std::move(kept);
        continue;
      }
      // A paragraph's text runs (raw and virtual text) have no layout of their own: they are one
      // unit with the paragraph, kept whole or dropped with it, never cut between runs (a cut there
      // also leaves fewer runs than the capture recorded for a compiled block's hole).
      bool textRuns = false;
      for (const auto child : *children) {
        const auto* childNode = find(child);
        if (childNode == nullptr || childNode->yogaNode == nullptr) {
          textRuns = true;
          break;
        }
      }
      if (textRuns) {
        keptChildren[tag] = *children;
        for (auto it = children->rbegin(); it != children->rend(); ++it) {
          stack.push_back({*it, top});
        }
        continue;
      }
      // A container is cut only when its layout does not depend on the children after the cut:
      // a `justifyContent` other than flex-start distributes the free space based on the whole set,
      // so cutting its tail would move what stays.
      if (node != nullptr && node->yogaNode != nullptr) {
        const auto justify = YGNodeStyleGetJustifyContent(node->yogaNode);
        if (justify != YGJustifyFlexStart && justify != YGJustifySpaceBetween) {
          LoomMarks::trace(
              "prune skipped",
              "parent=" + std::to_string(tag) + " reason=justify-" + std::to_string(static_cast<int>(justify)));
          keptChildren[tag] = *children;
          for (auto it = children->rbegin(); it != children->rend(); ++it) {
            stack.push_back({*it, top});
          }
          continue;
        }
      }
      size_t keep = 0;
      size_t firstPastFold = 0;
      bool sawPastFold = false;
      for (size_t index = 0; index < children->size(); index++) {
        const auto child = (*children)[index];
        const auto* childNode = find(child);
        const float childTop = top + (childNode != nullptr && childNode->yogaNode != nullptr
                ? YGNodeLayoutGetTop(childNode->yogaNode)
                : 0.0f);
        if (childTop <= windowTopForCut) {
          keep = index + 1;
        } else if (!sawPastFold) {
          sawPastFold = true;
          firstPastFold = index;
        }
        if (childTop <= limitY) {
          keep = index + 1;
        }
      }
      // At least kMinKeptPastFold children past the fold stay, so a slightly taller window on the
      // next launch still has replayed rows where the window now ends.
      if (sawPastFold) {
        keep = std::max(keep, std::min(children->size(), firstPastFold + kMinKeptPastFold));
      }
      std::vector<Tag> kept(children->begin(), children->begin() + static_cast<long>(keep));
      if (keep < children->size()) {
        prunedTotal += children->size() - keep;
        LoomMarks::trace(
            "snapshot pruned",
            "parent=" + std::to_string(tag) + " dropped=" +
                std::to_string(children->size() - keep) + " kept=" + std::to_string(keep));
      }
      keptTotal += keep;
      for (auto it = kept.rbegin(); it != kept.rend(); ++it) {
        stack.push_back({*it, top});
      }
      keptChildren[tag] = std::move(kept);
    }
  }

  Snapshot snapshot;
  snapshot.version = Snapshot::kVersion;
  snapshot.capturedAtMs = snapshotNowMs();

  const auto* rootChildren = childrenOfRef(rootTag);
  if (rootChildren != nullptr) {
    snapshot.rootChildren = withoutExcluded(*rootChildren);
  }
  if (snapshot.rootChildren.empty()) {
    return snapshot;
  }

  LoomMarks::trace(
      "snapshot prune totals",
      "kept=" + std::to_string(keptTotal) + " dropped=" + std::to_string(prunedTotal));
  // LoomShell regions: placeholder tags start above every real tag (same parity), so they cannot
  // collide with a node of the snapshot or with a JS tag at replay (all tags move by one offset).
  std::unordered_map<Tag, const SnapshotShell*> shellByTag;
  for (const auto& shell : shells) {
    shellByTag[shell.tag] = &shell;
  }
  Tag nextPlaceholderTag = 0;
  if (!shellByTag.empty()) {
    for (const auto root : snapshot.rootChildren) {
      nextPlaceholderTag = std::max(nextPlaceholderTag, root);
    }
    for (const auto& entry : keptChildren) {
      nextPlaceholderTag = std::max(nextPlaceholderTag, entry.first);
      for (const auto child : entry.second) {
        nextPlaceholderTag = std::max(nextPlaceholderTag, child);
      }
    }
    nextPlaceholderTag += 2;
  }
  const auto childrenAfterPrune = [&](Tag tag) -> std::vector<Tag> {
    const auto kept = keptChildren.find(tag);
    if (kept != keptChildren.end()) {
      return kept->second;
    }
    const auto* all = childrenOfRef(tag);
    return all != nullptr ? *all : std::vector<Tag>{};
  };
  const float fontScale = std::max(0.5f, LoomSnapshotStore::shared().env().fontScale);

  // A region's placeholders are flat: one absolutely positioned rect for everything that paints (a
  // decorated container, an image or unknown component as a box, a paragraph as bars), in paint
  // order, at its captured frame. Nothing that would not show is kept: below the window, invisible,
  // or fully covered by a later opaque rect (the swipe actions behind a row). Nested layout is not
  // reproduced, so the replay is a few dozen cheap views whatever the screen's structure.
  const auto round2 = [](float value) { return std::round(value * 100.0f) / 100.0f; };
  LoomFunction<void(Tag, float, float, float, float, const folly::dynamic&, const RoundedClip&, std::vector<PlaceholderRect>&)>
      collect = [&](Tag tag,
                    float offsetX,
                    float offsetY,
                    float inheritedOpacity,
                    float limitBottom,
                    const folly::dynamic& color,
                    const RoundedClip& clip,
                    std::vector<PlaceholderRect>& rects) {
    const auto* live = find(tag);
    if (live == nullptr) {
      return;
    }
    const auto& roles = live->componentRoles;
    if (roles.isRawText() || (roles.isText() && !roles.isParagraph())) {
      return;
    }
    const std::string name = live->componentName.str();
    // Capture only (not a commit path): the placeholder rules read the map form.
    const folly::dynamic liveProps = live->props.toDynamic();
    if (liveProps.isObject()) {
      const auto display = liveProps.find("display");
      if (display != liveProps.items().end() && display->second.isString()) {
        if (display->second.getString() == "none") {
          return;
        }
        // `display: contents` (a gesture detector, a provider view) has no frame of its own.
        if (display->second.getString() == "contents" && !roles.isParagraph()) {
          for (const auto child : childrenAfterPrune(tag)) {
            collect(child, offsetX, offsetY, inheritedOpacity, limitBottom, color, clip, rects);
          }
          return;
        }
      }
    }
    const float opacity = inheritedOpacity * static_cast<float>(numberProp(liveProps, "opacity", 1.0));
    if (opacity <= 0.01f) {
      return;
    }
    if (live->yogaNode == nullptr) {
      return;
    }
    float x = offsetX + YGNodeLayoutGetLeft(live->yogaNode);
    float y = offsetY + YGNodeLayoutGetTop(live->yogaNode);
    if (const auto cell = listShift.find(tag); cell != listShift.end()) {
      (cell->second.horizontal ? x : y) -= cell->second.shift; // a list cell: at its viewport position
    }
    const float width = YGNodeLayoutGetWidth(live->yogaNode);
    const float height = YGNodeLayoutGetHeight(live->yogaNode);
    if (y >= limitBottom) {
      return; // starts below the window: it and what it holds are never on the first frame
    }
    const auto decorate = [&](PlaceholderRect& rect) {
      if (liveProps.isObject()) {
        for (const auto& entry : liveProps.items()) {
          if (entry.first.isString() && isDecorationKey(entry.first.getString()) &&
              entry.first.getString() != "opacity") {
            rect.paint[entry.first.getString()] = entry.second;
          }
        }
      }
      if (opacity < 0.999f) {
        rect.paint["opacity"] = opacity;
      }
    };
    // A rect that fills a rounded clipping ancestor (an avatar image in its circle) is rounded the same.
    const auto inheritClip = [&](PlaceholderRect& rect) {
      if (clip.active && rect.paint.find("borderRadius") == rect.paint.items().end() &&
          std::abs(rect.x - clip.x) < 0.5f && std::abs(rect.y - clip.y) < 0.5f &&
          std::abs(rect.width - clip.width) < 0.5f && std::abs(rect.height - clip.height) < 0.5f) {
        rect.paint["borderRadius"] = clip.radius;
      }
    };
    const auto place = [&](PlaceholderRect& rect) {
      rect.x = round2(x);
      rect.y = round2(y);
      rect.width = round2(width);
      rect.height = round2(height);
    };
    if (roles.isParagraph()) {
      if (width <= 0 || height <= 0) {
        return;
      }
      const double fontSize = std::max(1.0, numberProp(liveProps, "fontSize", 14.0));
      const double lineHeight = numberProp(liveProps, "lineHeight", fontSize * 1.25);
      const double slot = std::max(1.0, lineHeight * fontScale);
      const double barHeight = std::max(4.0, std::round(fontSize * fontScale * 0.7));
      const int lines = std::max(1, std::min(6, static_cast<int>(std::lround(height / slot))));
      for (int line = 0; line < lines; line++) {
        PlaceholderRect bar;
        bar.x = round2(x);
        bar.y = round2(y + static_cast<float>(line * slot + (slot - barHeight) / 2));
        bar.width = round2(lines > 1 && line == lines - 1 ? width * 0.6f : width);
        bar.height = round2(static_cast<float>(barHeight));
        bar.paint["borderRadius"] = barHeight / 2;
        bar.paint["backgroundColor"] = color;
        if (opacity < 0.999f) {
          bar.paint["opacity"] = opacity;
        }
        rects.push_back(std::move(bar));
      }
      return;
    }
    const bool container = !roles.textInput && !isImageName(name) &&
        (roles.has(LoomComponentTable::Box) || isContainerName(name));
    if (container) {
      if (width > 0 && height > 0 && paintsItself(liveProps)) {
        PlaceholderRect rect;
        place(rect);
        decorate(rect);
        inheritClip(rect);
        const auto argb = argbOf(liveProps, "backgroundColor");
        rect.opaque = argb >= 0 && ((argb >> 24) & 0xFF) == 255 && opacity >= 0.999f &&
            numberProp(liveProps, "borderRadius", 0.0) == 0.0;
        rects.push_back(std::move(rect));
      }
      RoundedClip childClip = clip;
      const double radius = numberProp(liveProps, "borderRadius", 0.0);
      const auto overflow = liveProps.isObject() ? liveProps.find("overflow") : liveProps.items().end();
      if (radius > 0 && overflow != liveProps.items().end() && overflow->second.isString() &&
          overflow->second.getString() == "hidden") {
        childClip = RoundedClip{true, round2(x), round2(y), round2(width), round2(height), radius};
      }
      if (LoomLibraries::persistence(name) == nullptr) {
        for (const auto child : childrenAfterPrune(tag)) {
          collect(child, x, y, opacity, limitBottom, color, childClip, rects);
        }
        return;
      }
      // A list shows its cells through its frame: a cell's rects are cut to it.
      std::vector<PlaceholderRect> cells;
      for (const auto child : childrenAfterPrune(tag)) {
        collect(child, x, y, opacity, limitBottom, color, childClip, cells);
      }
      for (auto& rect : cells) {
        const float left = std::max(rect.x, round2(x));
        const float top = std::max(rect.y, round2(y));
        const float right = std::min(rect.x + rect.width, round2(x + width));
        const float bottom = std::min(rect.y + rect.height, round2(y + height));
        if (right <= left || bottom <= top) {
          continue;
        }
        rect.x = left;
        rect.y = top;
        rect.width = round2(right - left);
        rect.height = round2(bottom - top);
        rects.push_back(std::move(rect));
      }
      return;
    }
    // An image or anything the table does not know: a box of its captured frame.
    if (width > 0 && height > 0) {
      PlaceholderRect rect;
      place(rect);
      decorate(rect);
      inheritClip(rect);
      rect.paint["backgroundColor"] = color;
      rects.push_back(std::move(rect));
    }
  };

  // The region's placeholders: collected flat, then the ones a later opaque rect fully covers dropped.
  const auto placeholdersOf = [&](Tag shellTag, const folly::dynamic& color) {
    std::vector<PlaceholderRect> rects;
    float limitBottom = windowHeight;
    if (const auto top = absoluteTop.find(shellTag); top != absoluteTop.end()) {
      limitBottom = windowHeight - top->second;
    }
    for (const auto child : childrenAfterPrune(shellTag)) {
      collect(child, 0.0f, 0.0f, 1.0f, limitBottom, color, RoundedClip{}, rects);
    }
    std::vector<PlaceholderRect> shown;
    shown.reserve(rects.size());
    for (size_t index = 0; index < rects.size(); index++) {
      const auto& rect = rects[index];
      bool covered = false;
      for (size_t later = index + 1; later < rects.size() && !covered; later++) {
        const auto& cover = rects[later];
        covered = cover.opaque && cover.x <= rect.x + 0.5f && cover.y <= rect.y + 0.5f &&
            cover.x + cover.width >= rect.x + rect.width - 0.5f &&
            cover.y + cover.height >= rect.y + rect.height - 0.5f;
      }
      if (!covered) {
        shown.push_back(rects[index]);
      }
    }
    return shown;
  };

  // Preorder, parents before children: a replay creates the nodes in this order.
  std::vector<Tag> pending(snapshot.rootChildren.rbegin(), snapshot.rootChildren.rend());
  while (!pending.empty()) {
    const Tag tag = pending.back();
    pending.pop_back();
    if (const auto* node = find(tag)) {
      SnapshotNode exported;
      exported.tag = node->tag;
      exported.componentName = node->componentName.str();
      // A captured value is React's, not an animation's: a key a native writer overwrote exports
      // React's value, or none when React never set it. Snapshots store props by name.
      LoomProps reactProps = node->props;
      for (const auto& item : (node->cold != nullptr ? node->cold->reactBaseline : LoomProps())) {
        if (item.value.isNull()) {
          reactProps.erase(item.key);
        } else {
          reactProps.set(item.key, item.value);
        }
      }
      exported.props = reactProps.toDynamic();
      const auto* exportedContainer = LoomLibraries::persistence(exported.componentName);
      if (exportedContainer != nullptr && exported.props.isObject()) {
        std::vector<std::string> core;
        for (const auto& [key, value] : exported.props.items()) {
          if (key.isString() &&
              std::find(exportedContainer->transientProps.begin(), exportedContainer->transientProps.end(), key.getString()) !=
                  exportedContainer->transientProps.end()) {
            core.push_back(key.getString());
          }
        }
        for (const auto& key : core) {
          exported.props.erase(key);
        }
      }
      if (const auto cell = listShift.find(tag); cell != listShift.end() && exported.props.isObject()) {
        const char* key = cell->second.horizontal ? "left" : "top";
        const auto start = exported.props.find(key);
        if (start != exported.props.items().end() && start->second.isNumber()) {
          exported.props[key] = start->second.asDouble() - cell->second.shift;
        }
      }
      if (const auto shell = shellByTag.find(tag); shell != shellByTag.end()) {
        // A LoomShell root: kept as is (it is adopted by React); everything inside it is replaced.
        exported.shellId = shell->second->id;
        exported.shellColor = shell->second->color;
        const folly::dynamic color = shell->second->color.isNull()
            ? folly::dynamic(static_cast<int64_t>(0x14000000))
            : shell->second->color;
        const auto rects = placeholdersOf(tag, color);
        std::vector<SnapshotNode> placeholders;
        // One layer holds every rect, so the swap removes the region's placeholders with one edit; it
        // also clips them to the region's frame.
        SnapshotNode layer;
        layer.tag = nextPlaceholderTag;
        nextPlaceholderTag += 2;
        layer.placeholder = true;
        layer.componentName = exported.componentName;
        layer.props = folly::dynamic::object("position", "absolute")("left", 0)("top", 0)("right", 0)(
            "bottom", 0)("overflow", "hidden")("pointerEvents", "none")("accessibilityElementsHidden", true)(
            "importantForAccessibility", "no-hide-descendants");
        for (const auto& rect : rects) {
          SnapshotNode node;
          node.tag = nextPlaceholderTag;
          nextPlaceholderTag += 2;
          node.placeholder = true;
          node.componentName = exported.componentName;
          node.props = rect.paint;
          node.props["position"] = "absolute";
          node.props["left"] = rect.x;
          node.props["top"] = rect.y;
          node.props["width"] = rect.width;
          node.props["height"] = rect.height;
          node.props["pointerEvents"] = "none";
          layer.children.push_back(node.tag);
          placeholders.push_back(std::move(node));
        }
        exported.children.push_back(layer.tag);
        placeholders.insert(placeholders.begin(), std::move(layer));
        snapshot.nodes.push_back(std::move(exported));
        for (auto& made : placeholders) {
          snapshot.nodes.push_back(std::move(made));
        }
        continue;
      }
      const auto kept = keptChildren.find(tag);
      if (kept != keptChildren.end()) {
        exported.children = withoutExcluded(kept->second);
        pending.insert(pending.end(), exported.children.rbegin(), exported.children.rend());
      }
      snapshot.nodes.push_back(std::move(exported));
      continue;
    }
    if (const auto* leaf = findRawText(tag)) {
      SnapshotNode exported;
      exported.tag = leaf->tag;
      exported.componentName = "RCTRawText";
      exported.isText = true;
      exported.text = leaf->text;
      snapshot.nodes.push_back(std::move(exported));
    }
  }
  return snapshot;
}

bool LoomRenderer::showScreenSnapshot(Tag parent, const Snapshot& snapshot) {
  // Each screen snapshot takes its own tag range above the launch replay's, so two never collide with each other,
  // with React's tags or with a replayed launch.
  static constexpr Tag kBase = 1100000000;
  static constexpr Tag kSpan = 10000000;
  static Tag next = 0;
  auto* host = find(parent);
  if (host == nullptr || !host->children.empty() || snapshot.nodes.empty()) {
    return false;
  }
  for (const auto& node : snapshot.nodes) {
    if (node.tag <= 0 || node.tag >= kSpan) {
      return false;
    }
  }
  const Tag offset = kBase + (next++ % 100) * kSpan;
  for (const auto& node : snapshot.nodes) {
    if (find(node.tag + offset) != nullptr || findRawText(node.tag + offset) != nullptr) {
      return false; // the range is still in use by a screen shown earlier
    }
  }
  for (const auto& node : snapshot.nodes) {
    const Tag tag = node.tag + offset;
    if (node.isText) {
      createRawTextNode(tag, node.text);
    } else {
      createNode(tag, node.componentName, node.props, nullptr);
    }
  }
  for (const auto& node : snapshot.nodes) {
    if (node.children.empty()) {
      continue;
    }
    std::vector<Tag> children;
    children.reserve(node.children.size());
    for (const auto child : node.children) {
      children.push_back(child + offset);
    }
    setChildren(node.tag + offset, children);
  }
  std::vector<Tag> roots;
  roots.reserve(snapshot.rootChildren.size());
  for (const auto child : snapshot.rootChildren) {
    roots.push_back(child + offset);
  }
  setChildren(parent, roots);
  commit();
  return true;
}

void LoomRenderer::replaySnapshot(const Snapshot& snapshot, Tag tagOffset, Tag rootTag) {
  LoomFramePhase framePhase(LoomPhase::Replay);
  buildSnapshotReplay(snapshot, tagOffset, rootTag);
  completeSnapshotReplay();
}

void LoomRenderer::buildSnapshotReplay(const Snapshot& snapshot, Tag tagOffset, Tag rootTag) {
  LOOM_TRACE("loom.snapshot.replay");
  if (rootTag == 0) {
    // A renderer created for the replay has no root tag yet: without it every child edit and the
    // commit are silent no-ops (beginCommitLayout returns false when find(rootTag_) is null).
    throw std::runtime_error("snapshot replay needs the surface root tag");
  }
  validateSnapshot(snapshot);
  const auto replayStart = std::chrono::steady_clock::now();
  auto elapsed = [&replayStart] {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - replayStart)
        .count();
  };
  for (const auto& node : snapshot.nodes) {
    const Tag tag = node.tag + tagOffset;
    if (node.isText) {
      createRawTextNode(tag, node.text);
    } else {
      // No instance handle: these nodes exist before JS, and an event on one is dropped until JS
      // hydrates it and an `Adopt` op gives it the real handle.
      createNode(tag, node.componentName, node.props, nullptr);
    }
  }
  LoomMarks::trace(
      "replay stage", "create_nodes_ms=" + std::to_string(static_cast<int>(elapsed())));
  for (const auto& node : snapshot.nodes) {
    if (node.children.empty()) {
      continue;
    }
    std::vector<Tag> children;
    children.reserve(node.children.size());
    for (const auto child : node.children) {
      children.push_back(child + tagOffset);
    }
    setChildren(node.tag + tagOffset, children);
  }

  std::vector<Tag> roots;
  roots.reserve(snapshot.rootChildren.size());
  for (const auto child : snapshot.rootChildren) {
    roots.push_back(child + tagOffset);
  }
  LoomMarks::trace(
      "replay stage", "set_children_ms=" + std::to_string(static_cast<int>(elapsed())));
  pendingReplayRoot_ = rootTag;
  pendingReplayChildren_ = roots;

  SnapshotMirror mirror;
  mirror.rootChildren = std::move(roots);
  mirror.nodes.reserve(snapshot.nodes.size());
  for (const auto& node : snapshot.nodes) {
    if (node.placeholder) {
      continue; // reachable only through its shell root's `shellPlaceholders`, never hydrated
    }
    SnapshotNode mirrored;
    mirrored.tag = node.tag + tagOffset;
    mirrored.shellId = node.shellId;
    mirrored.boundaryOpen = node.boundaryOpen;
    mirrored.boundaryClose = node.boundaryClose;
    mirrored.componentName = node.componentName;
    mirrored.jsType = node.jsType;
    mirrored.propsHash = node.propsHash;
    mirrored.text = node.text;
    mirrored.isText = node.isText;
    // A shell root reports no children to React (an unclaimed mirror child is a hydration
    // mismatch); its placeholders are removed when the real children mount. A list's cells are its
    // core's: they stay until it shows its own (`takeRestoredChildren`).
    if (LoomLibraries::persistence(node.componentName) != nullptr) {
      auto& cells = restoredChildren_[mirrored.tag];
      for (const auto child : node.children) {
        cells.push_back(child + tagOffset);
      }
      mirror.nodes.push_back(std::move(mirrored));
      continue;
    }
    auto& target = node.shellId.empty() ? mirrored.children : mirrored.shellPlaceholders;
    target.reserve(node.children.size());
    for (const auto child : node.children) {
      target.push_back(child + tagOffset);
    }
    mirror.nodes.push_back(std::move(mirrored));
  }
  hydrationMirror_ = std::move(mirror);
}

void LoomRenderer::completeSnapshotReplay() {
  if (pendingReplayRoot_ == 0) {
    return;
  }
  const auto start = std::chrono::steady_clock::now();
  const Tag rootTag = pendingReplayRoot_;
  auto roots = std::move(pendingReplayChildren_);
  pendingReplayRoot_ = 0;
  pendingReplayChildren_.clear();
  // The surface's first commit: creates the root node, sets `rootTag_`, the children, and runs the
  // full layout + mount batch a React commit runs. A bare `commit()` was a silent no-op here.
  completeRoot(rootTag, roots, /*runCommit=*/true);
  LoomMarks::trace(
      "replay stage",
      "complete_root_ms=" +
          std::to_string(static_cast<int>(
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count())));
}

std::optional<SnapshotMirror> LoomRenderer::takeHydrationMirror() {
  auto mirror = std::move(hydrationMirror_);
  hydrationMirror_.reset();
  return mirror;
}

} // namespace facebook::react

#endif // LOOM_RENDERER
