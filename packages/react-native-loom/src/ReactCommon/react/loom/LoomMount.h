/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// The mount pipeline of the Loom API: each batch of view operations before the platform applies it, on the thread
// that applies it (the UI thread). A library animates or holds views here (`Api::onMount`).

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <react/loom/LoomTypes.h>
#include <react/renderer/core/ReactPrimitives.h>

namespace facebook::react {
struct LoomMountBatch;
class LoomLayoutAnimationGeometry;
struct LoomMountHost;
struct LoomTextContent;
} // namespace facebook::react

namespace facebook::react::loom {

enum class MountOp : uint8_t { Create, UpdateProps, Insert, Remove, Layout, Delete, Padding, OverflowInset };

/** A view's frame as a batch carries it: relative to its mounted parent, in DIP. */
struct ViewFrame {
  float x{0};
  float y{0};
  float width{0};
  float height{0};
  int displayType{1};
  int layoutDirection{1};
};

/**
 * What a paragraph's view draws: its text with the sizes it is laid out in. A value: copies share it. Empty for a view
 * that is not a paragraph.
 */
class TextContent {
 public:
  TextContent() = default;
  explicit operator bool() const {
    return content_ != nullptr;
  }
  /** The font size of the text that sets none of its own. */
  float fontSize() const;
  /** Whether both draw in the same font sizes, line heights and letter spacings. */
  bool hasSizesOf(const TextContent& other) const;
  /**
   * `to` with the font sizes, line heights and letter spacings it has at `progress` on the way from `from`. Each run
   * moves between its own sizes when both have the same strings in the same runs; else the whole text scales.
   */
  static TextContent between(const TextContent& from, const TextContent& to, double progress);

  /** Loom's own content (for Loom's code; not API). */
  explicit TextContent(std::shared_ptr<const LoomTextContent> content) : content_(std::move(content)) {}
  const std::shared_ptr<const LoomTextContent>& internalContent() const {
    return content_;
  }

 private:
  std::shared_ptr<const LoomTextContent> content_;
};

/**
 * One batch of view operations, in the order the platform applies them. Read it by index; a library may change a
 * frame or props, take operations out (to apply them later: a held exit), or build a batch of its own to apply.
 */
class MountBatch {
 public:
  /** An empty batch; it allocates on its first operation. */
  MountBatch();
  ~MountBatch();
  MountBatch(MountBatch&& other) noexcept;
  MountBatch& operator=(MountBatch&& other) noexcept;
  MountBatch(const MountBatch&) = delete;
  MountBatch& operator=(const MountBatch&) = delete;

  size_t size() const;
  bool empty() const {
    return size() == 0 && !hasTexts();
  }
  MountOp op(size_t index) const;
  Tag tag(size_t index) const;
  /** The parent of an Insert, Remove or Layout; 0 otherwise. */
  Tag parentTag(size_t index) const;
  /** The child index of an Insert or Remove. */
  size_t childIndex(size_t index) const;
  /** The component of a Create. */
  const std::string& componentName(size_t index) const;
  /** The props of a Create, or of an UpdateProps (only the changed keys for a component with prop diffs). */
  const Props& props(size_t index) const;
  void setProps(size_t index, Props props);
  /** The frame of a Layout, or of an Insert that carries its first frame. */
  std::optional<ViewFrame> frame(size_t index) const;
  void setFrame(size_t index, const ViewFrame& frame);

  /** A frame of an animation, not a React commit (text resized by it is drawn in the same frame). */
  bool isAnimationFrame() const;
  void setAnimationFrame(bool animationFrame);

  void appendLayout(Tag tag, Tag parentTag, const ViewFrame& frame);
  void appendProps(Tag tag, Props props);
  /** The paragraph `tag` draws `content` from this batch on, until another batch or a commit gives it other text. */
  void setText(Tag tag, const TextContent& content);
  /**
   * Moves the operations `take(index)` selects into a batch of their own, each in the place it had: what a library
   * uses to hold a view (its remove and delete) and apply them later.
   */
  MountBatch extract(const std::function<bool(size_t index)>& take);
  /** Moves `other`'s operations to the end of this batch, each in its place. */
  void append(MountBatch&& other);

  /** Loom's own batch (for Loom's code; not API). */
  explicit MountBatch(LoomMountBatch* borrowed);
  LoomMountBatch& internalBatch();
  LoomMountBatch takeInternal();
  static MountBatch adopt(LoomMountBatch&& batch);

 private:
  bool hasTexts() const;
  LoomMountBatch& ensure();
  /** The batch read, or null while an owned one was never written. */
  LoomMountBatch* batch_{nullptr};
  std::unique_ptr<LoomMountBatch> owned_;
  bool animationFrame_{false};
};

/** What the renderer knows about the views of a batch, read while the batch is being processed. */
class MountGeometry {
 public:
  explicit MountGeometry(const LoomLayoutAnimationGeometry* geometry) : geometry_(geometry) {}
  /** False when the surface has no renderer (then every read is empty). */
  bool available() const {
    return geometry_ != nullptr;
  }
  /** The node's layout frame in the surface, without transforms or scroll offsets. */
  std::optional<ViewFrame> frameInSurface(Tag tag) const;
  Tag parentOf(Tag tag) const;
  size_t mountedChildCount(Tag tag) const;
  /** The node's component and props, also for a node that mounts no view (flattened). Null when unknown. */
  const std::string* componentNameOf(Tag tag) const;
  const Props* propsOf(Tag tag) const;
  /** Origin of the mounted view in the surface (scroll offsets and transforms included). UI thread. */
  std::optional<std::pair<float, float>> viewOriginInSurface(Tag tag) const;
  /** The node's frame before this commit's layout; only while `keepPreviousFrames(true)`. */
  std::optional<ViewFrame> previousFrameOf(Tag tag) const;
  /** What a paragraph draws after this commit, or already after a later one that has not mounted yet. */
  TextContent textOf(Tag tag) const;
  /** What it drew before this commit, when the commit changed its text sizes; only after `watchTextSizes()`. */
  TextContent previousTextOf(Tag tag) const;
  /** The paragraphs whose text sizes this commit changed; only after `watchTextSizes()`. */
  std::vector<Tag> resizedTexts() const;

 private:
  const LoomLayoutAnimationGeometry* geometry_;
};

/** What a mount callback can do to the views of its app instance. Valid while the instance lives. */
class MountHost {
 public:
  explicit MountHost(LoomMountHost& host) : host_(host) {}
  /** Mounts `batch` on the UI thread as a batch of the renderer's own. */
  void apply(SurfaceId surface, MountBatch batch) const;
  /** Writes props straight to views, bypassing the commit (paint-only keys). */
  void applyViewProps(const std::vector<std::pair<Tag, Props>>& updates) const;
  /** Writes a paragraph's props natively (its text lays out again); false when the node is gone. */
  bool applyTextProps(SurfaceId surface, Tag tag, Props props) const;
  bool isSurfaceActive(SurfaceId surface) const;
  /** One object a library keeps for this instance, made by `make` on first use. */
  template <typename T>
  std::shared_ptr<T> state(const std::string& name, const std::function<std::shared_ptr<T>()>& make) const {
    return std::static_pointer_cast<T>(stateOf(name, [&make] { return std::static_pointer_cast<void>(make()); }));
  }

 private:
  std::shared_ptr<void> stateOf(const std::string& name, const std::function<std::shared_ptr<void>()>& make) const;
  LoomMountHost& host_;
};

/**
 * Sees a batch before the platform applies it, and may change it. What it returns runs once the batch has mounted
 * (or is empty).
 */
using BeforeMountFn =
    std::function<std::function<void()>(const MountHost& host, SurfaceId surface, MountBatch& batch, const MountGeometry& geometry)>;
/** Sees a paragraph's props patch before it commits: the patch to commit instead, or nullopt to commit it as is. */
using TextPatchFn = std::function<
    std::optional<Props>(const MountHost& host, SurfaceId surface, Tag tag, const Props& current, const Props& patch)>;

/** The next commit of every instance mounts synchronously (in the frame it is made). Any thread. */
void syncNextCommit();
/** Loom records each view's frame before a commit's layout replaces it (`MountGeometry::previousFrameOf`). */
void keepPreviousFrames(bool keep);
bool keepsPreviousFrames();
/** From now on a commit that changes the text sizes of a paragraph keeps what it drew (`MountGeometry::previousTextOf`). */
void watchTextSizes();

} // namespace facebook::react::loom
