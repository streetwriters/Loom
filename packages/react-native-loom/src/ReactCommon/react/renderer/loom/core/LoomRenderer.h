/* Copyright (c) Meta Platforms, Inc. and affiliates. */
#pragma once

// Only the Loom renderer build (LOOM_RENDERER) compiles this header; without it Fabric is untouched.
#if LOOM_RENDERER

#include <algorithm>
#include <atomic>
#include <react/renderer/runtimescheduler/LoomSettings.h>

#include <array>
#include <cmath>
#include <limits>
#include <react/renderer/loom/core/LoomInteraction.h>
#include <chrono>
#include <cstdint>
#include <react/renderer/loom/core/LoomFunction.h>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <folly/dynamic.h>
#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/AttributedStringBox.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/core/EventEmitter.h>
#include <react/renderer/core/RawEvent.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/graphics/Rect.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/mounting/ShadowView.h>
#include <react/renderer/loom/compat/LoomCompat.h>
#include <react/renderer/loom/props/LoomEnums.h>
#include <react/renderer/loom/core/LoomLibraries.h>
#include <react/renderer/loom/core/LoomNodeArena.h>
#include <react/renderer/loom/core/LoomSignalTable.h>
#include <react/renderer/loom/core/LoomSnapshot.h>
#include <react/renderer/loom/mounting/LoomLayoutAnimations.h>
#include <react/renderer/loom/mounting/LoomMountBatch.h>
#include <react/renderer/loom/binding/LoomEventManager.h>
#include <react/renderer/loom/host/LoomLiveReads.h>
#include <react/renderer/loom/worker/LoomComputeGate.h>
#include <react/renderer/loom/host/LoomPlatformTraits.h>
#include <react/renderer/loom/worker/LoomWorkerProfile.h>
#include <react/renderer/loom/text/LoomTextMeasurement.h>
#include <yoga/Yoga.h>
#include <yoga/node/Node.h>

namespace facebook::react {

/** A Yoga layout result as Fabric hands it on (`floatFromYogaFloat`): Yoga's undefined (NaN) becomes infinity. */
inline float fabricLayoutValue(float value) {
  return std::isnan(value) ? std::numeric_limits<float>::infinity() : value;
}

/**
 * A size the host measured natively, kept apart from the node's style and props.
 * An axis that is set replaces that axis of the style; an unset one falls back
 * to the style. No React commit can overwrite it.
 */
struct LoomMeasuredSize {
  std::optional<float> width;
  std::optional<float> height;
  std::optional<float> minWidth;
  bool empty() const {
    return !width && !height && !minWidth;
  }
  bool operator==(const LoomMeasuredSize&) const = default;
};

/**
 * The layout-relevant style props this renderer understands, keyed so that the
 * Yoga style can be reset for every key a revision does not set.
 */
enum class LoomStyleKey : uint8_t {
  Width,
  Height,
  MinWidth,
  MinHeight,
  MaxWidth,
  MaxHeight,
  FlexBasis,
  Flex,
  FlexGrow,
  FlexShrink,
  AspectRatio,
  MarginAll,
  MarginHorizontal,
  MarginVertical,
  MarginStart,
  MarginEnd,
  MarginTop,
  MarginRight,
  MarginBottom,
  MarginLeft,
  PaddingAll,
  PaddingHorizontal,
  PaddingVertical,
  PaddingStart,
  PaddingEnd,
  PaddingTop,
  PaddingRight,
  PaddingBottom,
  PaddingLeft,
  BorderAll,
  BorderHorizontal,
  BorderVertical,
  BorderStart,
  BorderEnd,
  BorderTop,
  BorderRight,
  BorderBottom,
  BorderLeft,
  PositionAll,
  PositionHorizontal,
  PositionVertical,
  PositionStart,
  PositionEnd,
  PositionTop,
  PositionRight,
  PositionBottom,
  PositionLeft,
  GapAll,
  GapRow,
  GapColumn,
  Count,
};

/**
 * A direct JS-to-Yoga-to-host-view renderer used only by LOOM_RENDERER.
 *
 * This renderer owns the whole tree model: one `Node` per React tag holding the
 * *merged* props, a mirror of those props in a retained Yoga tree, and a
 * resolved text payload for every text run. It replaces the shadow-tree
 * renderer, so everything that path did for correctness has to be done here
 * explicitly - in particular text, which on Android Fabric is rendered from a
 * paragraph *state* rather than from props.
 *
 * Threading: all methods run on the JS/UI thread, inside a React commit.
 */
/**
 * How the animation fast lane treats one animated prop key
 *.
 *
 * Paint keys are applied to the native view by the host and folded into the
 * renderer with no style rebuild, no Yoga and no diff. Layout keys change the
 * box, so they need Yoga and take one incremental commit per frame. Text keys
 * drive font shaping and text measurement and always take the ordinary commit
 * path.
 */
enum class AnimatedPropClass {
  Paint,
  Layout,
  Text,
};

/**
 * Classifies one hoisted (top-level) prop key. Anything not recognised is
 * layout: an unknown key takes the ordinary patch-props-and-commit path rather
 * than being folded blind.
 */
AnimatedPropClass classifyAnimatedPropKey(const std::string& key);
AnimatedPropClass classifyAnimatedPropKey(LoomPropKey key);

/**
 * One animation frame's props, split by class. Keep this type distinct from
 * animationbackend/AnimatedProps.h's facebook::react::AnimatedProps: sharing
 * that name violates the ODR and can select the backend's constructor at link
 * time, leaving the lane's dynamic objects null.
 */
struct ClassifiedAnimatedProps {
  LoomProps paint;
  LoomProps layout;
  /**
   * True when any key of the payload is a text key. Such a payload has to go
   * through the normal commit path whole; the split is then unused.
   */
  bool text{false};

  bool empty() const {
    return paint.empty() && layout.empty() && !text;
  }
};

/**
 * Splits an animated props payload into the three classes, hoisting a nested
 * `style` first so the classification sees the keys the host sees.
 */
ClassifiedAnimatedProps classifyAnimatedProps(const LoomProps& props);
/** The map form (tests, tools): hoisted and typed once, then classified. */
inline ClassifiedAnimatedProps classifyAnimatedProps(const folly::dynamic& props) {
  return classifyAnimatedProps(LoomProps::hoisted(props));
}

/** Map-form patches, typed once (tests and tools; the hot paths build `LoomProps`). */
inline std::vector<std::pair<Tag, LoomProps>> loomTypedPatches(
    const std::vector<std::pair<Tag, folly::dynamic>>& patches) {
  std::vector<std::pair<Tag, LoomProps>> typed;
  typed.reserve(patches.size());
  for (const auto& [tag, patch] : patches) {
    typed.emplace_back(tag, LoomProps::hoisted(patch));
  }
  return typed;
}

/**
 * Hash for tag-keyed maps. The identity hash libc++ uses by default pairs with
 * a prime bucket count, so every lookup pays a software division on 32-bit
 * ARM (`__udivmodsi4`). Tags also advance in steps of 2 or 10, which a plain
 * mask would fold onto a fraction of the buckets, hence the multiplicative
 * mix. Used together with a power-of-two `reserve` so libc++ masks instead of
 * dividing (it keeps a power-of-two count as the table grows).
 */
struct LoomTagHash {
  size_t operator()(Tag tag) const noexcept {
    uint32_t h = static_cast<uint32_t>(tag) * 0x9E3779B1u;
    return static_cast<size_t>(h ^ (h >> 15));
  }
};

struct LoomEdgeHash {
  size_t operator()(uint64_t key) const noexcept {
    const uint64_t h = key * 0x9E3779B97F4A7C15ull;
    return static_cast<size_t>(h ^ (h >> 29));
  }
};

/** A set of parent-child keys with `TagMap`'s allocation: arena nodes and a power-of-two table. */
class EdgeSet
    : public std::unordered_set<uint64_t, LoomEdgeHash, std::equal_to<uint64_t>, LoomNodeAllocator<uint64_t>> {
  using Base = std::unordered_set<uint64_t, LoomEdgeHash, std::equal_to<uint64_t>, LoomNodeAllocator<uint64_t>>;

 public:
  std::pair<iterator, bool> insert(uint64_t key) {
    if (bucket_count() == 0) {
      rehash(8);
    }
    return Base::insert(key);
  }
};

/**
 * `std::unordered_map<Tag, V>` with `LoomTagHash` and a power-of-two initial
 * bucket count, so libc++ keeps indexing by mask as the table grows (see
 * LoomTagHash). Use it for any map keyed by a React tag on a commit path.
 *
 * Its nodes come from the map's own `LoomNodeArena` rather than one allocation
 * per insert; everything else, references and iterators included, behaves as
 * `std::unordered_map`.
 */
template <class V>
class TagMap : public std::unordered_map<
                   Tag,
                   V,
                   LoomTagHash,
                   std::equal_to<Tag>,
                   LoomNodeAllocator<std::pair<const Tag, V>>> {
  using Base = std::unordered_map<
      Tag,
      V,
      LoomTagHash,
      std::equal_to<Tag>,
      LoomNodeAllocator<std::pair<const Tag, V>>>;

  // Construction allocates nothing: most per-commit maps stay empty or small,
  // and an eager bucket array cost a malloc plus zeroing per map. The first
  // insert sizes the table to a power of two instead (libc++ would otherwise
  // start at 2 buckets and move to prime counts, i.e. division per lookup).
  static constexpr size_t kInitialBuckets = 8;

  void ensureBuckets() {
    if (Base::bucket_count() == 0) {
      Base::rehash(kInitialBuckets);
    }
  }

  static size_t roundUpPow2(size_t n) {
    size_t p = kInitialBuckets;
    while (p < n) {
      p <<= 1;
    }
    return p;
  }

 public:
  TagMap() = default;
  TagMap(std::initializer_list<typename Base::value_type> init) {
    reserve(init.size());
    for (const auto& value : init) {
      Base::insert(value);
    }
  }
  TagMap(const TagMap&) = default;
  TagMap(TagMap&&) noexcept = default;
  TagMap& operator=(const TagMap&) = default;
  TagMap& operator=(TagMap&&) noexcept = default;

  /**
   * Gives back the bucket array a much larger past size left behind (after a
   * large unmount, say): shrinks it when it is over 1024 buckets and more than
   * 8 per entry. Nodes are returned as they are erased (`LoomNodeArena`).
   */
  void releaseSlack() {
    const auto buckets = Base::bucket_count();
    if (buckets > 1024 && Base::size() * 8 < buckets) {
      Base::rehash(roundUpPow2(Base::size() * 2));
    }
  }

  /** Reserves a power-of-two bucket count so indexing stays on a mask. */
  void reserve(size_t count) {
    if (count == 0) {
      return;
    }
    const auto buckets = roundUpPow2(static_cast<size_t>(
        static_cast<float>(count) / Base::max_load_factor() + 0.5f));
    if (buckets > Base::bucket_count()) {
      Base::rehash(buckets);
    }
  }

  V& operator[](Tag tag) {
    ensureBuckets();
    return Base::operator[](tag);
  }

  template <class... Args>
  std::pair<typename Base::iterator, bool> emplace(Args&&... args) {
    ensureBuckets();
    return Base::emplace(std::forward<Args>(args)...);
  }

  template <class... Args>
  std::pair<typename Base::iterator, bool> try_emplace(
      Tag tag,
      Args&&... args) {
    ensureBuckets();
    return Base::try_emplace(tag, std::forward<Args>(args)...);
  }

  template <class M>
  std::pair<typename Base::iterator, bool> insert_or_assign(
      Tag tag,
      M&& value) {
    ensureBuckets();
    return Base::insert_or_assign(tag, std::forward<M>(value));
  }

  std::pair<typename Base::iterator, bool> insert(
      const typename Base::value_type& value) {
    ensureBuckets();
    return Base::insert(value);
  }

  std::pair<typename Base::iterator, bool> insert(
      typename Base::value_type&& value) {
    ensureBuckets();
    return Base::insert(std::move(value));
  }
};


/** A set of React tags whose nodes come from its own `LoomNodeArena`. */
using TagHashSet = std::unordered_set<
    Tag,
    LoomTagHash,
    std::equal_to<Tag>,
    LoomNodeAllocator<Tag>>;

/**
 * A component name held by reference to the renderer's interned copy
 * (`LoomRenderer::internComponentName`), so a node stores one pointer
 * instead of a string. Reads as a `const std::string&`.
 */
class LoomComponentName {
 public:
  LoomComponentName() : value_(&emptyName()) {}
  explicit LoomComponentName(const std::string& interned) : value_(&interned) {}
  const std::string& str() const {
    return *value_;
  }
  // NOLINTNEXTLINE(google-explicit-constructor)
  operator const std::string&() const {
    return *value_;
  }
  const char* c_str() const {
    return value_->c_str();
  }
  bool empty() const {
    return value_->empty();
  }
  friend bool operator==(const LoomComponentName& a, const std::string& b) {
    return *a.value_ == b;
  }
  friend bool operator==(const LoomComponentName& a, const char* b) {
    return *a.value_ == b;
  }
  friend std::ostream& operator<<(std::ostream& out, const LoomComponentName& name) {
    return out << *name.value_;
  }

 private:
  static const std::string& emptyName() {
    static const std::string kEmpty;
    return kEmpty;
  }
  const std::string* value_;
};

/**
 * A node's `when` style: entries `{minWidth?, maxWidth?, minHeight?, maxHeight?, style}` matched against its
 * layout parent's content size after layout. The matched entries' style overrides the node's props (later entries
 * win); React's own value of an overridden key is kept in `base` and comes back when no entry sets it.
 */
struct LoomQueryState {
  LoomValue spec;
  /** The style of each declared state (null: not declared). */
  std::array<LoomValue, kLoomStateCount> states;
  /** Bits of `states` that hold a style. */
  uint16_t declared{0};
  /** Event states active on this node (`LoomStateKind` bits). */
  uint16_t active{0};
  uint64_t mask{0};
  bool force{true};
  LoomProps applied;
  LoomProps base;
};

/** The `when` style key, or 0 until JavaScript first sends one. */
LoomPropKey loomWhenKey();
/** The style key of a state (`':pressed'`), or 0 until JavaScript first sends one. */
LoomPropKey loomStateKey(LoomStateKind kind);
/** True once JavaScript has sent `when` or any state key: until then no node has a query. */
bool loomQueryKeysUsed();

class LoomRenderer final {
 public:
  struct TextMeasurement {
    float width{0};
    float height{0};
    bool valid{false};
    LoomTextMeasurement prepared{};
    /** Frames of the inline views, from the platform layout; null without attachments. */
    LoomTextAttachments attachments;
  };

  /**
   * Host-side operations. Every one of them runs synchronously on the same
   * thread as the renderer.
   */
  struct NativeOperations {
    /** True only while this renderer's surface generation is still current. */
    LoomFunction<bool(SurfaceId)> isSurfaceActive;
    /**
     * The size a library wants a node of this component to start with, asked when the node is created
     * (before its first layout). Null, or an empty result, means the style decides.
     */
    LoomFunction<std::optional<LoomMeasuredSize>(Tag, const std::string&, const LoomProps&)>
        initialMeasuredSize;
    /** Invalidates a surface whose synchronous commit failed part-way through.
     */
    LoomFunction<void(SurfaceId, const std::string&)> failSurface;
    /** Applies one flat, ordered operation batch to the host view hierarchy. */
    LoomFunction<void(SurfaceId, LoomMountBatch)> applyBatch;
    /**
     * Optional. Sees a paragraph's props patch (with the props it has) before it commits: returns the patch to commit
     * instead, or nothing to commit it as is.
     */
    LoomFunction<std::optional<LoomProps>(Tag, const LoomProps& current, const LoomProps& patch)> rewriteTextProps;
    /**
     * Optional. Like `applyBatch`, but may reach the UI thread while this
     * commit is still computing; always before the commit's own batch.
     */
    LoomFunction<void(SurfaceId, LoomMountBatch)> applyBatchEarly;
    LoomFunction<void(SurfaceId, Tag, InstanceHandle::Shared)>
        registerEventTarget;
    LoomFunction<void(SurfaceId, Tag)> unregisterEventTarget;
    /**
     * Optional. Every event target an unmount releases, in one call. Without
     * it the renderer calls `unregisterEventTarget` once per tag.
     */
    LoomFunction<void(SurfaceId, std::vector<Tag>)> unregisterEventTargets;
    LoomFunction<void(
        SurfaceId,
        Tag,
        const std::string&,
        folly::dynamic,
        RawEvent::Category,
        bool)>
        dispatchEvent;
    /** An event whose payload the core built (layout events): delivered without a map in between. Unset on a host with only `dispatchEvent`. */
    LoomFunction<void(SurfaceId, Tag, const std::string&, SharedEventPayload, RawEvent::Category, bool)> dispatchPayload;
    /**
     * All layout events of a commit that have a handle, in order, instead of `dispatchPayload` for each. Optional; takes
     * the events and returns true, or leaves them and returns false when they have to go through `dispatchPayload`.
     */
    LoomFunction<bool(SurfaceId, std::vector<LoomLayoutEvent>&)> dispatchLayoutEvents;
    /**
     * Parses a node's text props through React Native's own props parser,
     * applying them on top of `inherited`. `outParagraphAttributes` is only
     * filled for paragraph components.
     */
    LoomFunction<TextAttributes(
        SurfaceId,
        const std::string& componentName,
        const LoomProps& props,
        const TextAttributes& inherited,
        ParagraphAttributes* outParagraphAttributes)>
        parseTextAttributes;
    /**
     * Real platform text measurement, in the layout's own coordinate space.
     * Absent or failing means the renderer falls back to an estimate that is
     * only good enough to bootstrap.
     */
    LoomFunction<TextMeasurement(
        SurfaceId,
        const AttributedString&,
        const ParagraphAttributes&,
        const Size& minimumSize,
        const Size& maximumSize)>
        measureText;
    /** The platform's default TextInput padding (start, end, top, bottom), for inputs that set none; empty when none. */
    LoomFunction<std::optional<std::array<float, 4>>(SurfaceId)> textInputThemePadding;
    /** The platform colour of a `PlatformColor` value's resource paths; unset on a host that has none. */
    LoomFunction<std::optional<int32_t>(SurfaceId, const std::vector<std::string>&)> resolvePlatformColor;
    /** Measures the text a native input holds itself, named by the id the view reported; empty on hosts without it. */
    LoomFunction<TextMeasurement(
        SurfaceId,
        int64_t contentId,
        const AttributedStringBox*,
        const ParagraphAttributes&,
        const Size& minimumSize,
        const Size& maximumSize)>
        measureNativeContent;
    LoomFunction<LoomTextMeasurement(
        SurfaceId,
        const AttributedString&,
        const ParagraphAttributes&,
        const Size& minimumSize,
        const Size& maximumSize)>
        prepareText;
    /** Builds current visual text state for mounting without measuring it for
     * Yoga. */
    LoomFunction<LoomTextMeasurement(
        SurfaceId,
        const AttributedString&,
        const ParagraphAttributes&,
        const Size& minimumSize,
        const Size& maximumSize)>
        prepareTextForMount;
    /** The lines of a paragraph in a content box of exactly that size, for `onTextLayout`. */
    LoomFunction<std::optional<LoomTextLines>(
        SurfaceId,
        const AttributedString&,
        const ParagraphAttributes&,
        const Size&)>
        measureLines;
    /** False when the host consumes paragraph state directly and cannot use
     * an opaque prepared-layout object returned by mount preparation. */
    bool prepareTextForMountProvidesLayout{true};
    /** Reads the host view's current scroll position, not just its props. */
    LoomFunction<std::pair<float, float>(SurfaceId, Tag)> getScrollOffset;
    /**
     * The live scroll positions of `scrollTags` and the origin of
     * `locationTag` (when not zero), read together.
     */
    LoomFunction<
        LoomLiveReads(SurfaceId, const std::vector<Tag>&, Tag)>
        readLive;
    /** Reads a mounted view's live origin relative to its surface root. */
    LoomFunction<std::optional<std::pair<float, float>>(SurfaceId, Tag)>
        getViewLocationInSurface;
    LoomFunction<void(SurfaceId, Tag, const std::string&)>
        reportUnsupportedIntrinsicMeasurement;
    /**
     * Publishes the paragraph state (attributed string + paragraph
     * attributes) for a text root. Android renders text styling exclusively
     * from this state, so this is what makes fonts, weights and line heights
     * come out right.
     */
    /**
     * Publishes the component's StateWrapper payload.  The Loom renderer
     * does not assume that every state is paragraph state: the host selects
     * the component-specific StateData while preserving the normal
     * ViewManager.updateState contract.
     */
    LoomFunction<void(LoomTextStateUpdate)> updateState;
    /**
     * Fabric compatibility layer: hands a compat node's own state object to
     * its host view (Fabric's UpdateState mutation).
     */
    LoomFunction<void(SurfaceId, Tag, State::Shared)> updateComponentState;
    LoomFunction<void(SurfaceId, Tag, const LoomProps&, const Rect&)>
        updateScrollContentBounds;
    /** `UIManager`-level host operations that need this renderer's tags only.
     */
    LoomFunction<void(
        SurfaceId,
        Tag,
        const std::string& commandName,
        const folly::dynamic& args)>
        dispatchCommand;
    LoomFunction<void(SurfaceId, Tag, const std::string& eventType)>
        sendAccessibilityEvent;
    LoomFunction<
        void(SurfaceId, Tag, bool isJSResponder, bool blockNativeResponder)>
        setIsJSResponder;
    /** Called after a complete commit and any renderer-local reentrant work. */
    LoomFunction<void(SurfaceId)> commitFinished;
  };

  LoomRenderer(SurfaceId surfaceId, NativeOperations operations);
  ~LoomRenderer();
  LoomRenderer(const LoomRenderer&) = delete;
  LoomRenderer& operator=(const LoomRenderer&) = delete;

  /**
   * The surface's viewport, exactly as the shadow tree receives it: a minimum
   * and a maximum size. The minimum is what gives the root a definite height,
   * without which a `flex: 1` child collapses to nothing.
   */
  void setConstraints(
      float minWidth,
      float minHeight,
      float maxWidth,
      float maxHeight,
      bool isRTL = false);
  /**
   * Sets the host scale factor and reports whether it actually changed. Callers
   * should only reflow when it did: the host republishes the scale on every
   * surface size update, and a reflow re-parses text and re-runs Yoga for the
   * whole tree.
   */
  bool setPointScaleFactor(float pointScaleFactor);
  /** The system's text size. Returns false when unchanged; otherwise every text has to be parsed and measured again. */
  bool setFontSizeMultiplier(float fontSizeMultiplier);
  /** Re-runs layout and publishes whatever the host does not have yet. */
  void reflow();
  /**
   * Fabric compatibility layer (LoomCompat.h). Without it no node gets a
   * ShadowNode of its own.
   */
  void setCompat(std::shared_ptr<LoomCompat> compat) {
    compat_ = std::move(compat);
  }
  /**
   * Applies a native state update to the compat node of its family and lays
   * the surface out again, as `UIManager::updateState` commits in Fabric.
   * False when no live node of this renderer belongs to that family.
   */
  bool applyComponentState(const StateUpdate& update);
  /**
   * A native `TextInput` changed its own text (typing, paste, autocorrect). The renderer measures that text, not the
   * React tree's, until React publishes different content, so a multiline field grows with what is typed as in
   * Fabric. `content` is the new string when the host has it, otherwise `contentId` names it for the host's
   * measurement.
   */
  bool applyNativeTextInput(
      Tag tag,
      int64_t contentId,
      std::shared_ptr<const AttributedStringBox> content);
  void createNode(
      Tag tag,
      const std::string& componentName,
      const folly::dynamic& props,
      InstanceHandle::Shared instanceHandle = nullptr);
  /** Typed props, already hoisted (no nested `style`). Shared, not copied. */
  void createNode(
      Tag tag,
      const std::string& componentName,
      LoomProps props,
      InstanceHandle::Shared instanceHandle = nullptr);
  void createRawTextNode(Tag tag, std::string text);
  void updateRawText(Tag tag, std::string text);
  /**
   * The animation backend's animated text (`AnimatedProps::text`): writes `text` to the first raw text
   * child of `tag` and commits (the paragraph is measured again), as Fabric's backend does when it
   * clones the node. React can replace a raw text, so it is looked up on every write. A node without
   * one keeps its children.
   */
  /** The native frame `tag` had before the current commit's layout, while a `LayoutAnimation.configureNext` waits. */
  std::optional<std::array<float, 4>> previousNativeFrame(Tag tag) const {
    const auto found = previousFrames_.find(tag);
    return found == previousFrames_.end() ? std::nullopt : std::optional(found->second);
  }
  /** What the paragraph `tag` draws, laid out as the last commit left it; null for any other node. */
  LoomSharedTextContent textContentOf(Tag tag) const;
  /**
   * An animated `children` or `text` value: the content of a text or text input. \p prop: the value of `text`, which a
   * component that draws no text of its own takes as that prop; null for `children`.
   */
  void setAnimatedText(Tag tag, std::string text, const LoomValue& prop = {});
  /** Attaches the NativeDOM document-element handle before/at first commit. */
  void setInstanceHandle(Tag tag, InstanceHandle::Shared instanceHandle);
  /** Stable React host identity, distinct from a potentially reused tag. */
  uint64_t identityOf(Tag tag) const;
  void setIdentity(Tag tag, uint64_t identity);
  /** Capture detach edges for old parents absent from a selected draft tree. */
  void captureRemovedMountedEdges(
      const TagMap<uint64_t>& selectedIdentities);
  /**
   * The incremental form of `captureRemovedMountedEdges`: only the live
   * subtrees under `removalRoots` can lose a node, so those are walked (in the
   * same children-first order) instead of the whole tree. A node whose
   * (tag, identity) is in `keptIdentities` stays in the tree, and so does its
   * subtree.
   */
  void captureRemovedMountedEdgesFrom(
      const TagMap<uint64_t>& keptIdentities,
      const std::vector<Tag>& removalRoots);
  /**
   * Tags this renderer dropped since the last call. Lets the binding keep its
   * mounted-identity bookkeeping as a delta instead of re-walking the tree.
   */
  std::vector<Tag> takeDroppedTags() {
    return std::exchange(droppedTags_, {});
  }
  /**
   * The commits until this is reset are frames of a JS-driven animation (a
   * requestAnimationFrame callback's), so their batches are animation frames.
   */
  void setAnimationFrameCommit(bool animationFrame) {
    animationFrameCommit_ = animationFrame;
  }
  /** True when the next commit walks the whole tree (first commit, recovery). */
  bool nextCommitIsFull() const {
    return fullPrepare_;
  }
  /** `propsPatch` is an attribute-payload diff, exactly as React produced it.
   */
  void cloneNodeWithNewProps(Tag tag, const folly::dynamic& propsPatch);
  /** The typed form: `propsPatch` is hoisted (a `style` entry may only be the null reset). */
  void cloneNodeWithNewProps(Tag tag, const LoomProps& propsPatch);
  /** Sets whether an offscreen boundary hides the node (see `offscreenHidden`). */
  void setOffscreenHidden(Tag tag, bool hidden);
  bool offscreenHidden(Tag tag) const;
  /**
   * Records the props a compat component's descriptor parsed for the props
   * this node holds now (call after the node's props are applied).
   */
  void setCompatProps(Tag tag, std::shared_ptr<const Props> props);
  void setChildren(Tag parentTag, const std::vector<Tag>& children);
  /**
   * Child-list edits for one React mutation each, used by the JS renderer's
   * commit buffer. They do what `setChildren` does for the one child they touch
   * and leave the rest of the list alone. `beforeTag` of 0 appends. A child
   * that is under a parent now (this one or another) moves. False, with nothing
   * changed, when a tag is unknown or `beforeTag` is not a child of the parent.
   */
  bool insertChildTag(Tag parentTag, Tag childTag, Tag beforeTag);
  bool removeChildTag(Tag parentTag, Tag childTag);
  /**
   * The commit. `containerTag` is the surface's own tag and `children` is the
   * authoritative child list of the surface root, which React passes along.
   */
  void completeRoot(Tag containerTag, const std::vector<Tag>& children);
  void completeRoot(
      Tag containerTag,
      const std::vector<Tag>& children,
      bool runCommit);
  /**
   * Prepares a commit. Reports false when a commit is already running, in which
   * case this one has been deferred onto `commitPending_` and the caller must not
   * continue: the running commit drains it.
   */
  bool beginCommitLayout();
  void calculateCommitLayout();
  void finishCommitAfterLayout();
  /** Applies only a prevalidated paint-only prop commit, without layout walks.
   */
  bool tryCommitPaintOnlyProps(
      const std::vector<std::pair<Tag, LoomProps>>& patches);
  bool tryCommitPaintOnlyProps(const std::vector<std::pair<Tag, folly::dynamic>>& patches) {
    return tryCommitPaintOnlyProps(loomTypedPatches(patches));
  }
  bool hasSameInstanceHandle(Tag tag, const InstanceHandle::Shared& handle)
      const;

  /**
   * Folds paint-class animated props into their nodes: one merged prop write
   * per tag, deliberately without the style rebuild, the text invalidation and
   * the batch emission a normal commit does, because the host has already
   * applied those values to the native views (design §3.2).
   *
   * Only legal while this renderer owns the computation, which every caller
   * guarantees by running inside a job.
   */
  void foldPaintProps(
      const std::vector<std::pair<Tag, LoomProps>>& patches);
  void foldPaintProps(const std::vector<std::pair<Tag, folly::dynamic>>& patches) {
    foldPaintProps(loomTypedPatches(patches));
  }

  /**
   * Applies one animation frame. The paint half is folded; the layout half goes
   * through `patchProps` and then ONE commit for the whole frame, whatever the
   * number of animated nodes (design §5.2). Layout keys are never sent to a
   * native view directly: a view's frame comes only from a Yoga layout
   * operation.
   */
  void applyAnimationFrame(
      const std::vector<std::pair<Tag, LoomProps>>& paintPatches,
      const std::vector<std::pair<Tag, LoomProps>>& layoutPatches);
  void applyAnimationFrame(
      const std::vector<std::pair<Tag, folly::dynamic>>& paintPatches,
      const std::vector<std::pair<Tag, folly::dynamic>>& layoutPatches) {
    applyAnimationFrame(loomTypedPatches(paintPatches), loomTypedPatches(layoutPatches));
  }

  /** The reserved layout-patch key that carries a measured size through the animation frame. */
  static constexpr const char* kMeasuredSizeKey = "__loomMeasuredSize";
  static LoomProps measuredSizeToPatch(const LoomMeasuredSize& size);

  /**
   * Sets (or, with an empty size, clears) the node's measured size and schedules its layout. The next
   * commit lays it out; nothing is committed here. False when the node does not exist.
   */
  bool setMeasuredSize(Tag tag, const LoomMeasuredSize& size);

  void dispatchCommand(
      Tag tag,
      const std::string& commandName,
      const folly::dynamic& args);
  void sendAccessibilityEvent(Tag tag, const std::string& eventType);
  void setIsJSResponder(Tag tag, bool isJSResponder, bool blockNativeResponder);

  bool isTextNode(Tag tag) const;
  bool exists(Tag tag) const;
  std::vector<Tag> childrenOf(Tag tag) const;
  /**
   * Borrowed form of `childrenOf` for hot paths that only read the list: a
   * commit walks every selected node, and copying a vector per node is pure
   * waste there. Null when the node is unknown. Invalidated by any mutation.
   */
  const std::vector<Tag>* childrenOfRef(Tag tag) const;
  bool isConnected(Tag tag) const;
  Tag findByNativeId(const std::string& nativeId) const;
  std::string componentName(Tag tag) const;
  /**
   * The roles resolved when the node was created; a raw text leaf has only
   * `RawText`, an unknown tag none.
   */
  LoomComponentTable::Roles componentRoles(Tag tag) const;
  std::string textContent(Tag tag) const;
  double numericProp(Tag tag, const char* name) const;
  std::array<double, 4> borderWidths(Tag tag) const;
  std::pair<float, float> scrollOffset(Tag tag) const;
  std::pair<float, float> scrollContentSize(Tag tag) const;
  bool isPositioned(Tag tag) const;
  bool isCommitting() const;
  /** A node's laid-out size (its Yoga box), or false when it has none yet. */
  bool layoutSizeOf(Tag tag, float& width, float& height) const;
  bool layoutIsRtl(Tag tag) const;
  /** Called after each commit's layout is applied (a library re-plans what depends on a size). Worker thread. */
  void setAfterCommit(LoomFunction<void()> callback) {
    afterCommit_ = std::move(callback);
  }
  /** The same moment, for libraries (`CommitPhase::LayoutDone`): a slot of its own, so it never replaces another's. */
  void setLibraryAfterCommit(LoomFunction<void()> callback) {
    libraryAfterCommit_ = std::move(callback);
  }
  /** Runs at the start of each commit, before its prepare walk (`CommitPhase::BeforeLayout`). */
  void setLibraryBeforeLayout(LoomFunction<void()> callback) {
    libraryBeforeLayout_ = std::move(callback);
  }
  /** Records what each commit creates, updates, moves and deletes, for the libraries' change sets. */
  void recordLibraryChanges(bool record) {
    if (record && libraryChanges_ == nullptr) {
      libraryChanges_ = std::make_unique<LoomCommitChanges>();
    } else if (!record) {
      libraryChanges_.reset();
    }
  }
  const LoomCommitChanges* libraryChanges() const {
    return libraryChanges_.get();
  }
  void clearLibraryChanges() {
    if (libraryChanges_ != nullptr) {
      libraryChanges_->clear();
    }
  }
  /** A node's laid-out frame in its parent (Yoga's, or a custom layout's), or false before its first layout. */
  bool layoutFrameOf(Tag tag, float& x, float& y, float& width, float& height) const;
  /** Lays a subtree out on its own within the constraints (DIP, an unbounded maximum is infinity) and reads its size. */
  bool measureDetached(Tag tag, float minWidth, float maxWidth, float minHeight, float maxHeight, float& width, float& height);
  /**
   * A copy of the subtree at `templateTag` with new tags, kept off the tree (retained) until inserted: its nodes share
   * the template's props and instance handles, so their events reach the template's handlers. 0 when there is none.
   */
  Tag instantiateSubtree(Tag templateTag);
  /** Takes the node out of its parent and keeps it alive off the tree. */
  bool detachRetained(Tag tag);
  /** Ends `detachRetained` / `instantiateSubtree`: the node is deleted once it is off the tree. */
  void releaseRetained(Tag tag);
  /** A node's component name as JS sent it, or false for a node that does not exist. */
  bool componentNameOf(Tag tag, std::string& name) const;
  /** A node's merged props, or null for a node that does not exist; valid until the node changes. */
  const LoomProps* propsOf(Tag tag) const;
  /**
   * The node's event handlers as Fabric's `ViewEvents` bitset, indexed by `ViewEvents::Offset`: a bit is set when the
   * `onPointer…`, `onClick`, `onGotPointerCapture`, ... prop is truthy. Read from the props once per props change.
   */
  uint64_t viewEventBitsOf(Tag tag) const;
  /**
   * Lays out one subtree on its own, at `crossSize` on the cross axis, and reads its
   * size. The props patched since the last commit are synced into Yoga and its texts are rebuilt first, so the size
   * is the one the next commit lays the cell out at. False when the subtree has not been through a commit yet.
   */
  bool layoutRow(Tag tag, float crossSize, bool horizontal, float& width, float& height);
  /** The node's `nativeID` prop, or empty. */
  std::string nativeIdOf(Tag tag) const;
  /** A boolean prop (a handler prop is `true`, see LoomBuffer.js `writeEntry`). */
  bool boolPropOf(Tag tag, const char* name) const;
  /** A direct event for the node's instance handle (`topAcmeEvent`, a library's own event). */
  void emitEvent(Tag tag, const std::string& name, folly::dynamic payload);

  /** A frame in DIP: an origin relative to some ancestor, plus the own size. */
  struct Metrics {
    float x{0};
    float y{0};
    float width{0};
    float height{0};
  };

  /** The instance handle React registered for `tag`, or null if it gave none.
   */
  InstanceHandle::Shared instanceHandle(Tag tag) const;
  Tag parentOf(Tag tag) const;
  /** The surface this renderer belongs to. */
  SurfaceId surfaceId() const;
  /** The surface root's tag, or 0 before React has created it. */
  Tag rootTag() const;

  /**
   * The deepest node under `tag` whose frame contains the point, following the
   * rules the shadow tree uses: children are hit back to front, and a node is
   * only reachable through an ancestor that lets children be touch targets.
   * Returns 0 for a miss.
   */
  Tag findNodeAtPoint(Tag tag, float x, float y) const;

  /**
   * `Node.compareDocumentPosition` for two of this renderer's nodes, using the
   * bit values the DOM API defines. A tag this renderer does not know is
   * disconnected.
   */
  unsigned compareDocumentPosition(Tag tag, Tag otherTag) const;

  /**
   * While one is alive on a thread, the live scroll offsets of `tag`'s
   * ancestors and (optionally) `tag`'s own origin are read from the host once,
   * when it is constructed, and every later read of them on this thread for
   * this renderer is answered from that. A measurement computes several
   * metrics for one view; without a scope each of them is its own trip to the
   * UI thread for a JS-thread caller.
   */
  class LiveReadScope {
   public:
    /**
     * `isMounted`, when set, says whether a tag has a native view yet. A view that does not exist
     * has no scroll offset and no position to read, so nothing is asked of the UI thread about it
     * (a measurement taken before its commit has been applied then needs no UI thread at all).
     */
    LiveReadScope(
        const LoomRenderer& renderer,
        Tag tag,
        bool withLocation,
        const LoomFunction<bool(Tag)>* isMounted = nullptr,
        LoomComputeGateLock* computeGate = nullptr,
        bool scrollContainersOnly = false);
    ~LiveReadScope();
    LiveReadScope(const LiveReadScope&) = delete;
    LiveReadScope& operator=(const LiveReadScope&) = delete;

   private:
    friend class LoomRenderer;
    const LoomRenderer* renderer_;
    LiveReadScope* previous_;
    std::unordered_map<Tag, std::pair<float, float>> scroll_;
    Tag locationTag_{0};
    std::optional<std::pair<float, float>> location_;
    // Skipped because there is no native view: zero offset, no location, no UI thread read.
    std::unordered_set<Tag> unmounted_;
    Tag unmountedLocationTag_{0};
    // `scrollContainersOnly`: only a scroll container has an offset to read; this view's position
    // comes from the layout, so it is not asked of the UI thread either.
    Tag layoutLocationTag_{0};
  };

  /**
   * `tag`'s size and its origin relative to `ancestorTag`, which has to be an
   * ancestor of `tag` (`ancestorTag == 0` means the surface root). False when
   * `tag` is unknown, has no frame of its own, or `ancestorTag` is not an
   * ancestor - the cases `measureLayout` reports as a failure.
   */
  /**
   * True when a scroll view, or another host view that places its children itself outside Yoga's
   * layout (a native-stack header's items, a Modal, a pager, a drawer), sits between `tag` and the
   * root. A view with no such ancestor is positioned by the layout alone, so a measure of it needs no
   * UI thread read of its position; one inside them still asks the host where it really is.
   */
  bool hasNativelyPositionedAncestor(Tag tag) const;
  /** Whether a measure of `tag` reads the mounted view: on a platform that does (`measureReadsLivePosition`), and in a LoomList. */
  bool readsLivePosition(Tag tag, bool platformReadsLive) const;

  bool metricsRelativeTo(
      Tag tag,
      Tag ancestorTag,
      Metrics& out,
      bool includeTransform = true,
      bool includeScroll = true) const;
  std::optional<std::pair<float, float>> viewLocationInSurface(Tag tag) const;

  /** The boxes of a node a ResizeObserver reports, from the computed layout. */
  struct ObservedBox {
    /** Under the surface root. */
    bool connected{false};
    /** `display: none` on the node or an ancestor. */
    bool hidden{false};
    /** Nodes from this one to the root, both included. */
    size_t depth{0};
    float width{0};
    float height{0};
    float contentWidth{0};
    float contentHeight{0};
    float paddingLeft{0};
    float paddingTop{0};
    float pointScaleFactor{1};
  };
  ObservedBox observedBox(Tag tag) const;
  /** Adds the scroll views `tag` is inside of to `out`. */
  void collectScrollAncestors(Tag tag, std::vector<Tag>& out) const;
  /** The live scroll offsets of `tags`, in order. One host read; hold no compute gate. */
  std::vector<std::pair<float, float>> readScrollOffsets(const std::vector<Tag>& tags) const {
    return liveScrollOffsets(tags);
  }
  /**
   * `tag`'s box in the coordinates of `ancestorTag` (0: the surface), with transforms and the given scroll offsets.
   * `clip` cuts it by every clipping ancestor below `ancestorTag`. False when the node is not under the ancestor, is
   * not displayed, or nothing of it is left.
   */
  bool observedRect(
      Tag tag,
      Tag ancestorTag,
      bool clip,
      const TagMap<std::pair<float, float>>& scrollOffsets,
      Metrics& out) const;

  /**
   * A node as the last finished compute left it: what the UI thread's reads of it need while the next commit
   * computes into the renderer, as Fabric's reads see the committed revision while JavaScript commits the next.
   */
  struct PublishedNode {
    uint64_t identity{0};
    Tag parent{0};
    uint32_t propsGeneration{0};
    std::string componentName;
    LoomProps props;
    bool hasFrame{false};
    bool rootNodeKind{false};
    bool scrollView{false};
    bool layoutOnly{false};
    bool virtualNode{false};
    float left{0};
    float top{0};
    float width{0};
    float height{0};
    /** A Fabric component's `getContentOriginOffset(true)`, where it places its children (zero for a scroll view). */
    float originX{0};
    float originY{0};
    /** A Fabric component's descriptor and parsed props, and its ShadowNode's revision (`LoomCompatNode::revision`). */
    const ComponentDescriptor* compatDescriptor{nullptr};
    Props::Shared compatProps;
    uint64_t compatRevision{0};
    /** Its published children, in the renderer's order. */
    std::vector<Tag> children;
  };
  /** The published nodes: the ones a library holds, and their ancestors. Immutable once published. */
  struct PublishedView {
    Tag rootTag{0};
    TagMap<std::shared_ptr<const PublishedNode>> nodes;
    const PublishedNode* find(Tag tag) const {
      const auto it = nodes.find(tag);
      return it == nodes.end() ? nullptr : it->second.get();
    }
  };
  /**
   * Computing thread, between computes or at the end of one: the view of \p held and their ancestors. A node whose
   * record did not change keeps \p previous's, and \p previous itself is returned when nothing changed.
   */
  std::shared_ptr<const PublishedView> publish(
      const std::vector<Tag>& held,
      const std::shared_ptr<const PublishedView>& previous) const;
  /** `metricsRelativeTo` over a published view. Any thread: reads only the view (and live scroll offsets). */
  bool metricsFromPublished(
      const PublishedView& view,
      Tag tag,
      Tag ancestorTag,
      Metrics& out,
      bool includeTransform = true,
      bool includeScroll = true) const;

 private:
  /** One node on the way from a measured node to its ancestor (`metricsAlong`). */
  struct ChainLink {
    Tag tag{0};
    Tag parent{0};
    bool hasFrame{false};
    bool rootNodeKind{false};
    bool scrollView{false};
    float left{0};
    float top{0};
    float width{0};
    float height{0};
    const LoomProps* props{nullptr};
  };
  struct LiveChain;
  struct PublishedChain;
  /** `metricsRelativeTo` over a source of links: the live renderer or a published view. */
  template <typename Source>
  bool metricsAlong(
      const Source& source,
      Tag tag,
      Tag ancestorTag,
      Metrics& out,
      bool includeTransform,
      bool includeScroll) const;

  /** The live scroll offsets of `tags`, in order, from one host read at most. */
  std::vector<std::pair<float, float>> liveScrollOffsets(
      const std::vector<Tag>& tags) const;
  static thread_local LiveReadScope* activeLiveReads_;

 public:

  /**
   * Fabric compatibility layer: what a Fabric node of `tag` is built from when
   * a library asks for one. Pointers are borrowed and invalidated by any
   * mutation, so callers read them right after the worker is synchronized.
   */
  struct FabricNodeInfo {
    const std::string* componentName{nullptr};
    const LoomProps* props{nullptr};
    uint64_t propsGeneration{0};
    uint64_t identity{0};
    Tag parent{0};
    /** Mounts no view of its own (flattened). */
    bool layoutOnly{false};
    bool virtualNode{false};
    const LoomCompatNode* compat{nullptr};
  };
  std::optional<FabricNodeInfo> fabricNodeInfo(Tag tag) const;
  /** How many views are mounted in `tag`'s view (flattened children excluded). */
  size_t mountedChildCount(Tag tag) const;

  /** Applies a props patch outside a commit, for `setNativeProps`. */
  void setNativeProps(Tag tag, const folly::dynamic& propsPatch);
  void setNativeProps(Tag tag, const LoomProps& propsPatch);
  /**
   * Native signals: a host prop path whose value arrives from JS as `loomSignalSet`. The value is
   * applied paint-only when the table's paths allow it, and through the normal props path and one
   * commit when they do not. `unbindSignals` drops a deleted node's paths.
   */
  /**
   * First-screen snapshots (see LoomSnapshot.h): the tree under `rootTag` as this renderer holds it,
   * with parents before children and raw text leaves included. `jsType`/`propsHash` stay empty here:
   * the binding fills them from the JS capture records by tag.
   *
   * A `<LoomShell>` region named in `shells` is exported as its root plus synthetic placeholders
   * (bars where text was, boxes for images and unknown views): nothing inside the region is stored.
   * A node in `excluded` (a `<LoomSnapshotSplash>`, which a replayed launch never renders) is left out
   * with everything under it.
   */
  Snapshot exportSnapshot(
      Tag rootTag,
      const std::vector<SnapshotShell>& shells = {},
      const std::unordered_set<Tag>& excluded = {}) const;
  /**
   * Rebuilds a captured tree under `rootTag` with every tag moved by `tagOffset`, then commits once.
   * Keeps the hydration mirror (same tree, `tag + tagOffset`) until JS takes it. The nodes get no
   * instance handle, so an event on one is dropped (`LoomEventManager::dispatch`).
   */
  void replaySnapshot(const Snapshot& snapshot, Tag tagOffset, Tag rootTag);
  /**
   * `<LoomScreenSnapshot>`: shows a stored screen as the children of `parent` (a view React gave no children) until
   * React deletes it. The nodes have no instance handles and are never hydrated. False when it cannot be shown.
   */
  bool showScreenSnapshot(Tag parent, const Snapshot& snapshot);
  /** The screen under `tag` as a snapshot (its children, laid out now), for `showScreenSnapshot` later. */
  Snapshot exportScreen(Tag tag) const {
    return exportSnapshot(tag, {}, {});
  }
  /**
   * `replaySnapshot` in two steps. The first builds the nodes and the hydration mirror, which is all JS needs
   * to start hydrating; the second is the surface's first commit (layout and mount), which JS's own commits
   * queue behind on the worker, so JS renders while it runs.
   */
  void buildSnapshotReplay(const Snapshot& snapshot, Tag tagOffset, Tag rootTag);
  void completeSnapshotReplay();
  /** The mirror of the last replayed snapshot, once; empty when nothing was replayed. */
  std::optional<SnapshotMirror> takeHydrationMirror();
  bool hasHydrationMirror() const {
    return hydrationMirror_.has_value();
  }
  /**
   * The children a restored snapshot gave a virtualized container, once: they stay until the library that owns the
   * container shows its first complete frame (React never sees them, as a LoomShell root's placeholders).
   */
  std::vector<Tag> takeRestoredChildren(Tag containerTag) {
    const auto it = restoredChildren_.find(containerTag);
    if (it == restoredChildren_.end()) {
      return {};
    }
    auto cells = std::move(it->second);
    restoredChildren_.erase(it);
    return cells;
  }
  /** Replayed tags start here: even, far above anything the JS allocator hands out. */
  static constexpr Tag kReplayTagOffset = 1000000000;

  /**
   * Turns an event state on or off for `tag` (`Pressed`, `Hovered`: the view and every ancestor that declares it;
   * `Focused`: the view, with `FocusWithin` on its ancestors; `PlaceholderShown`, `Stuck`: the view) and commits
   * when a declared style changes. No React render: the style swaps through the `when` override path.
   */
  void setInteraction(Tag tag, LoomStateKind kind, bool on);
  /** Matches every query again (the media state changed). */
  void refreshQueries();
  /** Env values (`loom_style_math::Dependency` bits) changed: re-resolves the styles that read them and commits. */
  void refreshEnv(uint8_t changed);
  /** Native-source layout lengths (LoomSources): patched into their nodes, then one commit. */
  void applySourceLayout(const std::vector<std::pair<Tag, LoomProps>>& patches);
  /** `LoomPerformance` memory counters, as of the last commit (any thread). */
  size_t nodeCountStat() const {
    return statNodes_.load(std::memory_order_relaxed);
  }
  size_t textAttributesStat() const {
    return statTextAttributes_.load(std::memory_order_relaxed);
  }
  void bindSignal(Tag tag, const std::string& key, uint32_t signalId);
  void unbindSignals(Tag tag);
  void setSignals(uint32_t signalId, LoomValue value);
  /** Several signals written in one tick: one patch per bound node and one native commit for all of them. */
  void setSignalValues(std::vector<std::pair<uint32_t, LoomValue>> values);
  /** Stops this surface after host publication or reconciliation fails. */
  void abortCommit(const std::string& reason) noexcept;
  bool hasFailed() const;
 private:
  /**
   * The native suite drives `measureTextNode` through this named accessor. The
   * measurement cache can only be shown to work by asking for one constraint
   * pair, then another, then the first again, and the method that answers is
   * private to this class.
   */
  friend struct LoomRendererTestAccess;

  using StyleKey = LoomStyleKey;

  /** Surface roots are owned by the host; they only receive child operations.
   */
  static constexpr const char* kRootComponentName = "Root";

  /** A single Yoga style value as React expresses it. */
  struct StyleValue {
    enum class Unit : uint8_t { Point, Percent };
    float value{0};
    Unit unit{Unit::Point};

    bool operator==(const StyleValue& other) const {
      return value == other.value && unit == other.unit;
    }
  };

  /**
   * The layout-relevant slice of a node's props, parsed from the full prop set
   * on every change. Keyed by `StyleKey` rather than stored as raw props so
   * that yoga can be reset for keys this revision does not set.
   */
  struct LayoutStyle {
    std::array<std::optional<StyleValue>, size_t(StyleKey::Count)> values{};
    /** Only meaningful for the keys that accept `auto`. */
    std::array<bool, size_t(StyleKey::Count)> autoFlags{};

    bool operator==(const LayoutStyle& other) const {
      return values == other.values && autoFlags == other.autoFlags;
    }
    bool operator!=(const LayoutStyle& other) const {
      return !(*this == other);
    }
  };
  static const std::shared_ptr<const TextAttributes>&
  defaultTextAttributesShared() {
    static const auto kDefault = std::make_shared<const TextAttributes>(
        TextAttributes::defaultTextAttributes());
    return kDefault;
  }
  /** The style of a node whose props set no layout keys, shared by all of them. */
  static const std::shared_ptr<const LayoutStyle>& emptyLayoutStyle() {
    static const auto kEmpty = std::make_shared<const LayoutStyle>();
    return kEmpty;
  }

  /**
   * [LoomPerf item 2] Parsed layout inputs of a props shape: everything
   * `refreshStyle`, the layout-related role flags and `applyYogaProps` derive
   * from the props, keyed by the layout-relevant keys only (paint props do not
   * take part, so rows that differ only in colour share a shape). `entries`
   * holds the keys themselves so a hash hit is verified, never trusted.
   */
  struct LayoutShape {
    std::vector<LoomPropEntry> entries;
    std::string componentName;
    bool hasOtherKeys{false};
    std::shared_ptr<const LayoutStyle> style;
    YGDirection direction{YGDirectionInherit};
    YGBoxSizing boxSizing{YGBoxSizingBorderBox};
    bool displayNone{false};
    bool displayContents{false};
    bool layoutOnly{false};
    float zIndex{0};
    bool clipsOverflow{false};
    /** A configured Yoga node whose style is copied into new nodes. */
    mutable YGNodeRef yogaTemplate{nullptr};
    /** A shape used once configures its node directly: the template is worth building from the second use. */
    mutable bool used{false};
    LayoutShape() = default;
    LayoutShape(const LayoutShape&) = delete;
    LayoutShape& operator=(const LayoutShape&) = delete;
    ~LayoutShape() {
      if (yogaTemplate != nullptr) {
        YGNodeFree(yogaTemplate);
      }
    }
  };

  struct Node {
    Tag tag{0};
    Tag parent{0};
    uint64_t identity{0};
    /**
     * Bumped whenever `props` changes. Two funnels mutate props — `mergeProps`
     * for a patch and `createNode` for the initial set — so this is a reliable
     * key for anything derived from them.
     */
    uint32_t propsGeneration{0};
    uint32_t shapeGeneration{0};
    mutable uint32_t eventBitsGeneration{0};
    /** Valid only while `shapeGeneration == propsGeneration`. */
    std::shared_ptr<const LayoutShape> shape;
    /** Component name as JS sent it (`RCTText`, `RCTView`, ...), interned. */
    LoomComponentName componentName;
    /** Resolved from `componentName` once, in `createNode`. */
    LoomComponentTable::Roles componentRoles;
    /**
     * Merged, flattened props. Never a diff. Shared with the JS-side version
     * that created the node when that version's props were already flat, and
     * copied on the first write (`LoomSharedProps`).
     */
    LoomProps props;
    /** The `when` style: its entries and the keys they override now. Null without one. */
    std::unique_ptr<LoomQueryState> query;
    /** `viewEventBitsOf`, valid while `eventBitsGeneration == propsGeneration + 1`. */
    mutable uint64_t eventBits{0};
    /**
     * Everything only text needs. A View, an Image or a ScrollView carries none
     * of this (about 3.5 KB), so `Node::text` is allocated by the first write
     * (`ensureText`) on a text root, a nested text or a TextInput, and readers
     * of a node without one see the defaults (`textOrEmpty`).
     */
    struct TextData {
      /** Non-zero while a native input's own text, not the React tree's, is what gets measured. */
      int64_t nativeContentId{0};
      /** The native input's text as its platform holds it, when the host reports it by value instead of by id. */
      std::shared_ptr<const AttributedStringBox> nativeContentBox;
      /**
       * The last `parseTextAttributes` result for this node.
       *
       * Rebuilding a text subtree calls the platform bridge once per node in it,
       * including nodes whose props did not change. The parse depends only on
       * `props`, the inherited attributes and whether this is a paragraph root, so
       * those three are the key: a match means the previous answer is still exact
       * and no invalidation is needed anywhere.
       */
      struct ParsedTextAttributes {
        bool valid{false};
        uint64_t propsGeneration{0};
        bool textRoot{false};
        /** Interned (`LoomRenderer::internTextAttributes`); null until parsed. */
        std::shared_ptr<const TextAttributes> inherited;
        std::shared_ptr<const TextAttributes> attributes;
        // A paragraph's parsed `paragraphAttributes` are the field below: only
        // this parse writes it, so a cache hit finds it already current.
      };
      ParsedTextAttributes parsedTextAttributes;
      /** Last successful measure; avoids repeated bridge calls during one
       * tree layout. */
      bool hasTextMeasurementCache{false};
      /** The direction Yoga resolved for this paragraph (`direction` styles), or -1 until it measures: 0 LTR, 1 RTL. */
      int8_t resolvedDirection{-1};
      /**
       * Bumped when `measurementAttributedString` or the paragraph attributes
       * change what a measurement depends on; a cached measurement is valid
       * only for the generation it was taken at.
       */
      uint64_t measurementContentGeneration{1};
      uint64_t measuredContentGeneration{0};
      /**
       * Text attributes with the inherited chain already applied. Interned:
       * identically styled paragraphs share one object. Never null.
       */
      std::shared_ptr<const TextAttributes> textAttributes{
          defaultTextAttributesShared()};
      /** Paragraph attributes; only filled for text roots. */
      ParagraphAttributes paragraphAttributes{};
      /** Bumped when `paragraphAttributes` changes; the measured and prepared records hold the one they saw. */
      uint32_t paragraphGeneration{1};
      uint32_t measuredParagraphGeneration{0};
      uint32_t preparedParagraphGeneration{0};
      /**
       * The styled strings below are shared and immutable: one text change
       * builds one `AttributedString` and every user (measurement, the measured
       * and prepared records, the state published to the host) holds the same
       * object. Comparisons test the pointer first and fall back to the content
       * compare only when two different builds meet.
       */
      using SharedString = std::shared_ptr<const AttributedString>;
      static const AttributedString& stringOf(const SharedString& string) {
        static const AttributedString kEmpty;
        return string ? *string : kEmpty;
      }
      /** Text content of this subtree. */
      SharedString attributedString;
      /**
       * The inline views of this paragraph (nodes that are not text), in fragment order, the index of each one's
       * fragment in `attributedString`, and the sizes the fragments currently carry. Empty for plain text.
       */
      struct AttachmentData {
        std::vector<Tag> tags;
        std::vector<uint32_t> fragments;
        std::vector<Size> sizes;
        /**
         * Bumped each time the attachments are measured; `layoutAttachments` skips a paragraph whose final content
         * size, content generation and measurement stamp are the ones it last laid out at.
         */
        uint64_t measureStamp{0};
        uint64_t laidOutStamp{0};
        uint64_t laidOutGeneration{0};
        Size laidOutSize{-1, -1};
      };
      std::unique_ptr<AttachmentData> attachments;
      /** Frames the platform text layout reported for those attachments; null for plain text. */
      LoomTextAttachments latestAttachments() const {
        return latestMeasurement().attachments;
      }
      /**
       * Text content to *measure* with, which is not always `attributedString`.
       *
       * An empty `TextInput` that has a `placeholder` measures the placeholder, so
       * that an auto-height input stays as tall as its hint instead of collapsing
       * to zero. Fabric makes the same split: `attributedStringBoxToMeasure` in
       * `BaseTextInputShadowNode.h` substitutes the placeholder, while the state
       * box keeps the real text. The published state therefore still carries the
       * *actual* content - appending the placeholder to `attributedString` would
       * send the hint to the host as if the user had typed it.
       */
      SharedString measurementAttributedString;
      /** Text attributes used to key Yoga measurement; paint-only fields are
       * ignored. */
      SharedString measuredAttributedString;
      /** Full attributes represented by the latest entry's prepared layout. */
      SharedString preparedAttributedString;
      /**
       * Recent measurements of the same content under other constraints.
       *
       * Yoga measures one text node with several `(min, max)` pairs in a single
       * layout pass — a bounded measure and then an exact one, for instance — so a
       * single slot misses on nearly every call and each miss rebuilds the
       * platform text layout. These entries are consulted before the bridge call;
       * the one stored last (`latestMeasurement`) is what mounting reads, with
       * `preparedAttributedString` describing exactly that measurement.
       *
       * One measurement, keyed by its constraints. Stores a `TextMeasurement`
       * without the host's profiling counters, which are consumed when the
       * measurement is taken and were most of each entry's size.
       */
      struct TextMeasurementEntry {
        Size minimumSize{};
        Size maximumSize{};
        float pointScaleFactor{1.0f};
        float width{0};
        float height{0};
        bool valid{false};
        bool preparedValid{false};
        float preparedPointScaleFactor{1.0f};
        Size preparedSize{};
        Size preparedMinimumSize{};
        Size preparedMaximumSize{};
        std::shared_ptr<void> preparedLayout;
        LoomTextAttachments attachments;

        void setMeasurement(const TextMeasurement& measurement) {
          width = measurement.width;
          height = measurement.height;
          valid = measurement.valid;
          attachments = measurement.attachments;
          setPrepared(measurement.prepared);
        }
        void setPrepared(const LoomTextMeasurement& prepared) {
          preparedValid = prepared.valid;
          preparedPointScaleFactor = prepared.pointScaleFactor;
          preparedSize = prepared.size;
          preparedMinimumSize = prepared.minimumSize;
          preparedMaximumSize = prepared.maximumSize;
          preparedLayout = prepared.preparedLayout;
        }
        LoomTextMeasurement prepared() const {
          LoomTextMeasurement result;
          result.size = preparedSize;
          result.minimumSize = preparedMinimumSize;
          result.maximumSize = preparedMaximumSize;
          result.pointScaleFactor = preparedPointScaleFactor;
          result.valid = preparedValid;
          result.preparedLayout = preparedLayout;
          return result;
        }
        TextMeasurement measurement() const {
          TextMeasurement result;
          result.width = width;
          result.height = height;
          result.valid = valid;
          result.attachments = attachments;
          result.prepared = prepared();
          return result;
        }
      };
      static constexpr size_t kTextMeasurementCacheEntries = 4;
      /**
       * The first entry lives in the node; each further one is allocated when a paragraph is measured under another
       * constraint pair (all of them at once). Copies are deep.
       */
      class RecentMeasurements {
       public:
        RecentMeasurements() = default;
        RecentMeasurements(const RecentMeasurements& other) : first_(other.first_) {
          if (other.more_) {
            more_ = std::make_unique<More>(*other.more_);
          }
        }
        RecentMeasurements& operator=(const RecentMeasurements& other) {
          if (this != &other) {
            first_ = other.first_;
            more_ = other.more_ ? std::make_unique<More>(*other.more_) : nullptr;
          }
          return *this;
        }
        RecentMeasurements(RecentMeasurements&&) noexcept = default;
        RecentMeasurements& operator=(RecentMeasurements&&) noexcept = default;
        const TextMeasurementEntry& operator[](size_t index) const {
          if (index == 0) {
            return first_;
          }
          static const TextMeasurementEntry kEmpty;
          return more_ ? (*more_)[index - 1] : kEmpty;
        }
        TextMeasurementEntry& operator[](size_t index) {
          if (index == 0) {
            return first_;
          }
          if (!more_) {
            more_ = std::make_unique<More>();
          }
          return (*more_)[index - 1];
        }

       private:
        using More = std::array<TextMeasurementEntry, kTextMeasurementCacheEntries - 1>;
        TextMeasurementEntry first_{};
        std::unique_ptr<More> more_;
      };
      RecentMeasurements recentTextMeasurements_;
      uint8_t recentTextMeasurementCount_{0};
      /** The entry stored last: what mounting reads (`prepared`). */
      uint8_t latestTextMeasurement_{0};
      const TextMeasurementEntry& latestMeasurement() const {
        return recentTextMeasurements_[latestTextMeasurement_];
      }
      TextMeasurementEntry& latestMeasurement() {
        return recentTextMeasurements_[latestTextMeasurement_];
      }
    };
    std::unique_ptr<TextData> text;
    TextData& ensureText() {
      if (!text) {
        text = std::make_unique<TextData>();
      }
      return *text;
    }
    const TextData& textOrEmpty() const {
      static const TextData kEmpty;
      return text ? *text : kEmpty;
    }
    /**
     * The parsed Yoga inputs, shared with the node's `LayoutShape` (rows with
     * the same layout props share one). Never null: `kEmptyLayoutStyle` until
     * the first parse. Replaced, never mutated in place.
     */
    std::shared_ptr<const LayoutStyle> style{emptyLayoutStyle()};

    YGNodeRef yogaNode{nullptr};
    std::vector<Tag> children;
    /** Children the host currently has (its own, view-forming ones). */
    std::vector<Tag> mountedChildren;
    /**
     * The handle React registered with `createNode`. Kept because a hit test
     * has to hand the target's handle back to JS, and a node that React never
     * gave a handle for is not a valid hit-test answer.
     */
    InstanceHandle::Shared instanceHandle;
    float mountedLeft{0};
    float mountedTop{0};
    float mountedNativeLeft{0};
    float mountedNativeTop{0};
    float mountedWidth{0};
    float mountedHeight{0};
    Tag mountedParentTag{0};
    /** The parent view this node was last prepared under (see the prepare marks). */
    Tag lastParentViewTag{0};
    /** Last values handed to the host, so only real changes are re-emitted. */
    int mountedDisplayType{1};
    int mountedDirection{1};
    // The host view whose mounted list it was last put in (set when that list is assigned;
    // verified against the list before use, so a stale value is harmless).
    Tag mountedInTag{0};
    // `deferHiddenViews`: the hidden node this deferred node is registered under in
    // `deferredByHider_` (0: none). Re-registered whenever the node that hides it changes.
    Tag deferredUnder{0};
    /** The insets last sent to the host; null while all of them are zero. */
    struct MountedInsets {
      std::array<float, 4> content{};
      std::array<float, 4> border{};
      std::array<float, 4> overflow{};
    };
    std::unique_ptr<MountedInsets> insets;
    const MountedInsets& mountedInsets() const {
      static constexpr MountedInsets kZero{};
      return insets ? *insets : kZero;
    }
    /** The enumerated style values, parsed when the props are written. */
    LoomStyleEnums enums;
    /** The frame `onLayout` last reported (none yet: null): Fabric reports only a frame that differs from it. */
    std::unique_ptr<std::array<float, 4>> reportedLayout;
    /**
     * Per-commit marks, replacing the two hash containers this used to consult.
     * `commitStamp_` is bumped once per commit, so "was this node reached by the
     * current prepare walk" and "is `commitOverflow` current" are one integer
     * comparison instead of a hash lookup - and, in `prepare`'s case, one
     * allocation per node per commit. Zero means "never", so the counter starts
     * above it and is 64-bit to keep wraparound out of the argument.
     */
    uint32_t visitedStamp{0};
    /** The `syncYogaChildren` pass that last listed this node among its owner's children. */
    uint32_t yogaSyncStamp{0};
    uint32_t overflowStamp{0};
    /** Reached by the post-layout walk in the commit with this stamp. */
    uint32_t layoutVisitStamp{0};
    /** Cached `calculateOverflow` result for the stamping commit. */
    std::array<float, 4> commitOverflow{};
    /** `zIndex` as the mount order sees it (0 when absent), cached with the role flags. */
    float roleZIndex{0};
    /** What the host builds a state for; set with the other role flags. */
    LoomTextStateKind roleStateKind{LoomTextStateKind::Other};
    // Flags, packed one bit each. Only the renderer thread writes a node.
    /**
     * Props changed since the host last saw them. The host is always sent the
     * whole merged set, which is what the shadow-tree path mounts too, so a
     * prop that a patch removed is reset instead of lingering.
     */
    bool propsDirty : 1 {false};
    YGDirection direction : 3 {YGDirectionInherit};
    YGBoxSizing boxSizing : 2 {YGBoxSizingBorderBox};
    /** `componentSendsPropDiffs(componentName)`: whether `mergeProps` records a delta in `propsDeltas_`. */
    bool collectPropsDelta : 1 {false};
    bool textLike : 1 {false};
    bool inlineAttachment : 1 {false};
    /**
     * The paragraph an inline view belongs to (0 otherwise) and its position in the paragraph's attachment list.
     * Filled when the paragraph builds its text, and by `measureAttachments` for a new attachment.
     */
    /** The platform text layout reported the placeholder as not shown (a clipped line). */
    bool attachmentClipped : 1 {false};
    /**
     * No Yoga node, no host view, no operations. A text node nested in another
     * text node is rendered by the enclosing paragraph and must not create a
     * second TextView; the same is true of raw text and of the non-text
     * children of a paragraph, which the platform cannot lay out inline.
     */
    bool virtualNode : 1 {false};
    /** Yoga-only View whose children mount under its nearest native ancestor.
     */
    bool layoutOnlyNode : 1 {false};
    /**
     * A mounted View that does not form a stacking context (Fabric's
     * FormsView && !FormsStackingContext): it is mounted as a leaf, and its
     * children are mounted next to it in its host ancestor, right after it,
     * then ordered by zIndex with the host's other children
     * (sliceChildShadowNodeViewPairs). Decided by the parent's prepare
     * (`hoistsChildrenUnder`).
     */
    bool hoistsChildren : 1 {false};
    /**
     * A child reachable through this node's chain of flattened and hoisting
     * nodes (the children Fabric would slice into the same list) has a
     * non-zero zIndex or Android elevation. Computed by `prepare`, bottom-up.
     */
    bool orderChain : 1 {false};
    /** `hoistsChildren` flipped this commit: its children change host view. */
    bool hoistFlipped : 1 {false};
    /** Outermost text node: owns the host view, the measure function, state. */
    bool textRoot : 1 {false};
    /** Surface root: host-owned, never created, laid out or deleted here. */
    bool hostOwned : 1 {false};
    /** Kept alive off the tree by a library (`NodeTree::detach`, `instantiate`). */
    bool retained : 1 {false};
    /** A library's custom layout lays out its children (`cold->layout`). */
    bool customLayout : 1 {false};
    /** Placed by its parent's custom layout (`cold->placedFrame`), not by Yoga. */
    bool customPlaced : 1 {false};
    /** Content changed since the attributed string was last built. */
    bool textDirty : 1 {false};
    /** The host still needs the paragraph state for this text root. */
    bool needsState : 1 {false};
    /** The host has received the initial generic StateWrapper, if required. */
    bool genericStateInitialized : 1 {false};
    bool intrinsicMeasurementReported : 1 {false};
    /** The selected child order or host-child representation changed. */
    bool childrenDirty : 1 {true};
    bool styleDirty : 1 {true};
    /** What its layout style reads (`loom_style_math::Dependency`): a change re-resolves it. */
    uint8_t envDependencies{0};
    bool hasEventTarget : 1 {false};
    bool hostCreated : 1 {false};
    /** `animatedInputText` is a TextInput content the host has not received yet. */
    bool animatedInputPending : 1 {false};
    bool hostLayoutable : 1 {false};
    /** A StateWrapper emitted before this node's first direct create. */
    bool createdThisCommit : 1 {false};
    /** This identity replaces an older Java ViewState with the same tag. */
    bool replacesHostTagThisCommit : 1 {false};
    bool hasMountedLayout : 1 {false};
    bool displayNone : 1 {false};
    /** `hiddenForCreate`'s answer, `(epoch << 1) | hidden`, for the pass `hiddenMemoEpoch_` names. */
    mutable uint32_t hiddenMemo{0};
    /** `display: none` by style (an offscreen boundary sets `displayNone` without it). */
    bool styleDisplayNone : 1 {false};
    /** `display: contents` on a node with a box of its own to give up (not text): Yoga lays its children out as its parent's. */
    bool displayContents : 1 {false};
    /**
     * Hidden by an offscreen boundary (Activity, Suspense, react-freeze): React
     * commits a hidden clone of the version rather than new props, and shows
     * the node again by committing the version itself. It is version state,
     * not a prop, so showing again needs no props to be undone.
     */
    bool offscreenHidden : 1 {false};
    // `deferHiddenViews`: never created because it (or an ancestor) was hidden when it first
    // mounted. It is created, and joins its host parent's list, once it is shown.
    bool hostDeferred : 1 {false};
    // `deferHiddenViews`: prepared for the first time in the current commit. Only such a node
    // (or one already deferred) may be deferred: a node that existed before - a flattened
    // wrapper that becomes a view while hidden - has children with live views to insert.
    bool firstMountThisCommit : 1 {false};
    bool hasMountedInsets : 1 {false};
    /**
     * Incremental commit. A change marks its node (`prepareSelf`) and every
     * ancestor (`prepareDescendant`), so a commit follows only those paths and
     * never visits an unchanged subtree. `lastInsideText` and
     * `lastParentViewTag` are the context the node was last prepared in; a
     * different context (a move, or an ancestor changing role) re-prepares it.
     */
    bool prepareSelf : 1 {true};
    bool prepareDescendant : 1 {true};
    bool preparedOnce : 1 {false};
    bool lastInsideText : 1 {false};
    /**
     * `experimental_LayoutConformance`: whether the nearest LayoutConformance
     * ancestor asked for strict layout (`inheritedStrictLayout`, part of the
     * prepare context like `lastInsideText`), and what this node resolved to
     * (its own mode when it is a LayoutConformance node).
     */
    bool inheritedStrictLayout : 1 {false};
    bool layoutConformance : 1 {false};
    /** Android's horizontal scroll content: under right-to-left its frame starts at 0, not off to the left. */
    bool horizontalScrollContent : 1 {false};
    /**
     * A content child of a scroll view on a platform whose scroll view starts right-to-left content at its origin
     * (`LoomPlatformTraits::rtlScrollContentAtOrigin`): set when prepared, read by the layout emit and the scroll
     * content bounds.
     */
    bool scrollContentAtOrigin : 1 {false};
    bool strictLayout : 1 {false};
    /**
     * Role flags derived from `componentName` and `props`, cached across commits.
     *
     * `prepare` recomputed these for every node on every commit, and
     * `isLayoutOnlyView` is not a name check: it walks every prop and, for each
     * key that is not one of its thirteen special names, linearly scans the
     * whole style table with string comparisons. That made it the most expensive
     * thing in the commit walk, for a result that only changes when `props` or
     * `componentName` does. Both writes go through `createNode` and `mergeProps`,
     * which clear `roleFlagsValid`.
     */
    bool roleFlagsValid : 1 {false};
    /** `position: static`: its host-list entries come before every positioned one, as Fabric's slicer orders them. */
    bool rolePositionStatic : 1 {false};
    bool roleIsText : 1 {false};
    bool roleIsParagraph : 1 {false};
    bool roleIsTextInput : 1 {false};
    /** A paragraph whose props ask for `onTextLayout`. */
    bool roleWantsTextLayout : 1 {false};
    bool roleRequiresIntrinsicMeasurement : 1 {false};
    bool roleRequiresGenericStateWrapper : 1 {false};
    bool roleIsLayoutOnlyView : 1 {false};
    /**
     * `display: contents` on a component that keeps its view anyway
     * (`LoomCompat::keepsViewWithDisplayContents`): its frame is the bounding box of its
     * children, which are positioned inside it (`contentsBoxFrame`).
     */
    bool roleContentsBox : 1 {false};
    /** Fabric's ForceFlattenView (`display: contents`): no view even under a parent that keeps its children's views. */
    bool roleForceFlattened : 1 {false};
    /** Non-zero `elevation`: Android orders siblings by it (an order key). */
    bool roleElevated : 1 {false};
    /** A `mixBlendMode` other than normal: blends against what its host layer holds, so it must not sit inside a non-stacking-context view. */
    bool roleBlends : 1 {false};
    /**
     * Fabric's FormsStackingContext and ChildrenFormStackingContext traits
     * (ViewShadowNode::initialize), parsed from the props only when a hoist
     * decision needs them (`refreshStackingRoles`). Cleared with the other
     * role flags.
     */
    bool roleStackingValid : 1 {false};
    bool roleFormsStackingContext : 1 {false};
    /** `collapsableChildren={false}`: this node's children keep their host views (Fabric's trait). */
    bool roleCollapsableChildrenFalse : 1 {false};
    /** Its ShadowNode is a RootNodeKind (a presented RNHostView): measuring its content stops at it. */
    bool roleRootNodeKind : 1 {false};
    /**
     * Its ShadowNode is a LeafYogaNode: Yoga does not own its children. Each child is laid out
     * as a detached root by the component's own measurement (`syncHostedContent`).
     */
    bool roleCompatLeaf : 1 {false};
    /** The flag flipped in this prepare; the children's skip check must not run. */
    bool roleCollapsableChildrenFlipped : 1 {false};
    /** `overflow` is "hidden" or "scroll": the node's own bounds clip. */
    bool roleClipsOverflow : 1 {false};
    /**
     * Android core view manager known to apply props incrementally (it did so
     * for the legacy architecture's diff updates), so updates can carry only
     * the changed keys. Every other component gets the full merged set, which
     * is what Fabric sends.
     */
    bool roleSendsPropDiffs : 1 {false};
    bool compatChecked : 1 {false};

    /**
     * What few nodes use, kept out of line so a plain View does not carry it:
     * the Fabric compatibility layer (components whose descriptor carries C++
     * logic, LoomCompat.h) and a ScrollView's mounted content bounds.
     * Allocated by the first write (`ensureCold`); readers go through the
     * accessors below, which see the defaults when it is absent.
     */
    struct ColdData {
      /** The component's own ShadowNode. */
      std::unique_ptr<LoomCompatNode> compat;
      const ComponentDescriptor* compatDescriptor{nullptr};
      /** The ShadowNode a `LeafYogaNode` parent reads this child's props from, when the child has no compat node. */
      std::unique_ptr<LoomCompatNode> hostedShadow;
      /**
       * Props the component's own descriptor parsed from the JSI value on the
       * JS thread, current while `compatPropsGeneration == propsGeneration`.
       */
      std::shared_ptr<const Props> compatProps;
      uint64_t compatPropsGeneration{0};
      bool hasScrollContentBounds{false};
      Rect mountedScrollContentBounds{};
      /** The host-measured size (`setMeasuredSize`); survives prop updates. */
      std::optional<LoomMeasuredSize> measured;
      /** What library props did to this node (`LoomLibraries`). Null until one is set. */
      std::unique_ptr<LoomNodeLibraries> libraries;
      /** The custom layout of a `customLayout` node. */
      const loom::LayoutFn* layout{nullptr};
      /** Where its parent's custom layout placed a `customPlaced` node: x, y, width, height. */
      std::array<float, 4> placedFrame{};
      /** A TextInput's content written by an animation (Reanimated `text`), not by React. */
      std::string animatedInputText;
      /**
       * What React last wrote for the keys a non-React writer has overwritten since: the key's value before that
       * write, or null when React never set it. A snapshot exports these, not the animated values.
       */
      LoomProps reactBaseline;
      /** Props reset since the last update to the host: they are gone from `props`, and the update carries them as null. */
      std::vector<LoomPropKey> resetKeys;
      /** The paragraph an inline view belongs to, and its fragment there. */
      Tag attachmentParagraph{0};
      uint32_t attachmentFragmentIndex{0};
      /** The lines last sent to `onTextLayout`; only a paragraph with that handler ever has any. */
      LoomTextLines reportedLines;
    };
    std::unique_ptr<ColdData> cold;
    ColdData& ensureCold() {
      if (!cold) {
        cold = std::make_unique<ColdData>();
      }
      return *cold;
    }
    LoomCompatNode* compatNode() const {
      return cold ? cold->compat.get() : nullptr;
    }
    const ComponentDescriptor* compatDescriptor() const {
      return cold ? cold->compatDescriptor : nullptr;
    }
    /** Drops the compat ShadowNode and descriptor. */
    void resetCompat() {
      if (cold) {
        cold->compat.reset();
        cold->compatDescriptor = nullptr;
      }
    }
  };

  /** Raw text is a paragraph-owned string leaf, not a mounted renderer node. */
  struct RawTextLeaf {
    Tag tag{0};
    uint64_t identity{0};
    Tag parent{0};
    std::string text;
    /** See `Node::visitedStamp`; raw text is reachable but not a `Node`. */
    uint32_t visitedStamp{0};
  };

  struct RemovedMountedEdge {
    Tag parentTag{0};
    Tag childTag{0};
    size_t index{0};
  };

  struct LayoutParent {
    Tag tag{0};
    float offsetX{0};
    float offsetY{0};
  };

  /**
   * Direct operation codes. They must stay in sync with
   * `FabricMountingManager::directApplyBatch` and `LoomViewApplier`,
   * which walk the same flat array. Operations are emitted in phase order
   * (create, props, structural, layout, delete) so that every host call finds
   * the views it needs already in place.
   *
   *   0 Create      [0, tag, isLayoutable, componentName, props]
   *   1 UpdateProps [1, tag, props]
   *   2 Insert      [2, parentTag, tag, index]
   *   3 Remove      [3, parentTag, tag, index]
   *   4 Layout      [4, tag, parentTag, displayType, layoutDirection, x, y, w,
   * h] 5 Delete      [5, tag] 6 Padding     [6, tag, left, top, right, bottom]
   *   7 OverflowInset [7, tag, left, top, right, bottom]
   */
  /** First baseline of a paragraph or an input. Yoga asks only for a child of an `alignItems: baseline` row. */
  static float textBaseline(YGNodeConstRef yogaNode, float width, float height);
  static YGSize measureText(
      YGNodeConstRef node,
      float width,
      YGMeasureMode widthMode,
      float height,
      YGMeasureMode heightMode);
  /** Yoga measure function of a compat node: its ShadowNode's measureContent. */
  static YGSize measureCompat(
      YGNodeConstRef node,
      float width,
      YGMeasureMode widthMode,
      float height,
      YGMeasureMode heightMode);
  /**
   * Creates or re-props the node's compat ShadowNode when its component needs
   * one, and queues its state for the host when that changed. True when the
   * ShadowNode was built or re-propped, so the roles read from its traits are stale.
   */
  bool syncCompatNode(Node& node);

  Node* find(Tag tag);
  const Node* find(Tag tag) const;
  RawTextLeaf* findRawText(Tag tag);
  const RawTextLeaf* findRawText(Tag tag) const;
  Tag parentOfAny(Tag tag) const;
  void detachRawTextFromParent(RawTextLeaf& leaf);

  /** A stable `const char*` view of a component name. */
  const char* internComponentName(const std::string& name) const;
  /** The same, as the interned string itself (stable for the renderer's life). */
  const std::string& internComponentNameString(const std::string& name) const;
  /** The renderer that owns a Yoga node (its config's context). */
  static LoomRenderer* rendererOf(YGNodeConstRef yogaNode);
  /** A fragment's identity: the tag React gave it, and where it lives. */
  ShadowView shadowView(Tag tag) const;

  void mergeProps(Node& node, const LoomProps& patch);
  void mergePropsNow(Node& node, const LoomProps& patch);
  /** `props` with each platform colour object replaced by the colour the host resolves it to; empty when it has none. */
  std::optional<LoomProps> resolvedPlatformColors(Tag tag, const LoomProps& props) const;
  /** Takes in a React write of `when`, and diverts React's writes of keys a matched entry overrides. */
  bool mergeQueryProps(Node& node, const LoomProps& patch);
  /** Applies the `when` entries that match each parent's laid-out size; true if any props changed. */
  bool resolveQueries();
  /** Reads `when` and the state keys of a node's initial props into its query. */
  void initQuery(Node& node);
  /** `position: 'sticky'` nodes (`applyYogaProps`): their geometry goes to `LoomSources` after layout. */
  std::unordered_set<Tag> stickyNodes_;
  /** Nodes whose layout style reads the viewport or env values. */
  std::unordered_set<Tag> envNodes_;
  /** Re-resolves the styles of `envNodes_` that read `changed`; true when any did. */
  bool restyleEnv(uint8_t changed);
  /** Hands each sticky node's laid-out place in its scroll view to `LoomSources`. */
  void publishStickyGeometry();
  /** Native frames of the views the current commit laid out again, kept while `LayoutAnimation.configureNext` waits. */
  std::unordered_map<Tag, std::array<float, 4>> previousFrames_;
  /** The mounted content of the paragraphs whose text sizes the next batch changes (`LoomMountBatch::previousTexts`). */
  std::unordered_map<Tag, LoomSharedTextContent> previousTexts_;
  /** Nodes holding each event state (`LoomStateKind` index), so the state is cleared where it was set. */
  std::array<std::vector<Tag>, kLoomStateCount> interactionNodes_;
  /** Nodes with a `when` style (or that still have to restore what one overrode). */
  std::unordered_set<Tag> queryNodes_;
  bool queryWrite_{false};
  /**
   * True while a non-React writer (animation frame, native props) merges: `mergeProps` then keeps
   * React's value of each key in `Node::reactBaseline`; any other write is React's and clears it.
   */
  bool nativeWrite_{false};
  struct NativeWriteScope {
    explicit NativeWriteScope(LoomRenderer& renderer)
        : renderer_(renderer), previous_(renderer.nativeWrite_) {
      renderer.nativeWrite_ = true;
    }
    ~NativeWriteScope() {
      renderer_.nativeWrite_ = previous_;
    }
    LoomRenderer& renderer_;
    bool previous_;
  };
  /** Applies a props patch to a live node and re-derives everything from it. */
  void patchProps(Node& node, const LoomProps& propsPatch);
  /** What the library props of `patch` expand to for `node` (`add`, merged after the patch); false when nothing. */
  bool extendProps(Node& node, const LoomProps& patch, LoomProps& add);
  /** The color a paragraph's patch should commit while `transition` animates its `color`, or nothing. */
  void refreshStyle(Node& node);
  /** Set by a merge that changed a key the layout style derives from. */
  bool mergedLayoutShape_{false};
  /** `display: contents` drops the node's own box; text, paragraphs and inputs keep theirs, as in Fabric. */
  static bool givesUpItsBox(const Node& node) {
    const auto& roles = node.componentRoles;
    return !roles.isText() && !roles.isParagraph() && !roles.textInput;
  }
  static YGDisplay yogaDisplay(const Node& node) {
    return node.displayNone ? YGDisplayNone : node.displayContents ? YGDisplayContents : YGDisplayFlex;
  }
  uint8_t resolveMath(
      const Node& node,
      LoomStyleKey key,
      const char* name,
      const std::string& text,
      LayoutStyle& next);
  void applyYogaProps(Node& node);

  /** Marks the paragraph this node belongs to as needing a rebuild. */
  void markTextDirty(Tag tag);
  std::shared_ptr<const TextAttributes> attributesFor(
      Node& node,
      const TextAttributes& inherited);
  /**
   * The shared copy of `attributes`: equal attributes yield one object, so
   * paragraphs styled alike hold a pointer each instead of a full copy.
   */
  std::shared_ptr<const TextAttributes> internTextAttributes(
      const TextAttributes& attributes);
  /** Rebuilds a text root's attributed string from its subtree. */
  void buildTextContent(Node& root);
  /**
   * Measures the paragraph's inline views against the paragraph's constraint before the paragraph's own measure
   * function runs, and rebuilds the sized attributed string when a size changed - the place Fabric's
   * `getContentWithMeasuredAttachments` holds. Returns true when the content changed. Does nothing, and allocates
   * nothing, for plain text.
   */
  bool measureAttachments(Node& paragraph, const Size& maximumSize);
  /**
   * Lays out every inline view's own subtree at the frame the platform text layout reported, after the main Yoga
   * pass. A clipped attachment is left to `emitLayout`, which hides it.
   */
  void layoutAttachments();
  /**
   * Lays out an attachment's detached Yoga root with explicit constraints, as Fabric's
   * `YogaLayoutableShadowNode::layoutTree` does: the constraints become the root's min/max style (Yoga infers its
   * sizing mode from them) and the maximum is also the owner size for percent styles.
   */
  void calculateAttachmentLayout(
      Node& attachment,
      const Size& minimumSize,
      const Size& maximumSize) const;
  /**
   * Before the main Yoga pass: if any attachment root is dirty (a child changed, a nested text changed), its
   * paragraph's text is out of date. Marks those paragraphs for a rebuild. Zero cost when no paragraph has
   * attachments.
   */
  void measureDirtyAttachmentParagraphs();
  /**
   * Before the main Yoga pass: hands each `roleCompatLeaf` component its current children, and
   * dirties its measurement when they or their subtrees changed. Zero cost when there is none.
   */
  void syncHostedContent();
  /**
   * After the main Yoga pass: lays each hosted child out once more within the component's final
   * size, the constraints its own `layout()` uses under Fabric.
   */
  void layoutHostedContent();
  /** A hosted child's subtree laid out as a detached root within `constraints`; its size. */
  Size layoutHostedChild(Tag tag, const LayoutConstraints& constraints);
  /** Yoga's measure function of a `customLayout` node: runs the library's layout. */
  static YGSize measureCustomLayout(
      YGNodeConstRef yogaNode,
      float width,
      YGMeasureMode widthMode,
      float height,
      YGMeasureMode heightMode);
  /** Runs a node's custom layout within the constraints; places its children. */
  loom::Measurement runCustomLayout(Node& node, const loom::Constraints& constraints);
  /** Before the main Yoga pass: dirties a custom layout whose children changed. */
  void syncCustomLayouts();
  /** After the main Yoga pass: runs each custom layout once more at its final size, so its placements are final. */
  void layoutCustomContent();
  /** Updates `customLayout` from the node's component and props. */
  void refreshCustomLayout(Node& node);
  /** An inline view's frame is the platform text layout's, not Yoga's (Yoga only lays out its subtree). */
  bool inlineAttachmentFrame(
      const Node& node,
      float& left,
      float& top,
      float& width,
      float& height) const;
  void appendTextContent(
      Node& node,
      const TextAttributes& inherited,
      AttributedString& out);
  TextMeasurement measureTextNode(
      const Node& node,
      const Size& minimumSize,
      const Size& maximumSize) const;
  /** The platform measurement alone: no cache lookup, no cache store. */
  TextMeasurement measureTextWithPlatform(
      const Node& node,
      const Size& minimumSize,
      const Size& maximumSize) const;
  void storeTextMeasurement(
      const Node& node,
      const Size& minimumSize,
      const Size& maximumSize,
      const TextMeasurement& measurement) const;
  /** Gated by `Loom.parallelText` (LoomSettings.h), read per commit. */
  void speculateTextMeasurements();
  /** Gated by `Loom.earlyCreate` (LoomSettings.h), read per commit. */
  void emitEarlyCreates();
  static bool sameTextMeasurementContent(
      const AttributedString& left,
      const AttributedString& right);
  /** The same compare, answered by pointer identity when both are one build. */
  static bool sameTextMeasurementContent(
      const std::shared_ptr<const AttributedString>& left,
      const std::shared_ptr<const AttributedString>& right) {
    if (left == right) {
      return true;
    }
    if (!left || !right) {
      return false;
    }
    return sameTextMeasurementContent(*left, *right);
  }

  void syncYogaNode(Node& node);
  /** `layoutRow`: syncs a prepared subtree's patched styles and texts into Yoga; false for an unprepared node. */
  bool syncRowForLayout(Node& node);
  void syncYogaChildren(Node& node);
  /** Recomputes the retained tree's layout. Emits nothing. */
  void layoutTree();
  /** Resolves roles and prepares the subtree while collecting preorder once. */
  void prepare(
      Node& node,
      bool insideText,
      bool strictLayout,
      LayoutParent parentView,
      std::vector<Tag>& traversal,
      std::vector<LayoutParent>& layoutParents,
      std::vector<Node*>& nodes,
      bool parentKeepsChildViews = false);
  /** Marks `node` and the path above it for the next commit's prepare walk. */
  void markNeedsPrepare(Node& node);
  void markNeedsPrepare(Tag tag);
  /** A node that may have left the tree; checked by `collectUnreachable`. */
  void noteOrphanCandidate(Tag tag) {
    orphanCandidates_.push_back(tag);
  }
  /**
   * Post-layout walk: the nodes whose geometry may have changed, i.e. those
   * this commit prepared plus those Yoga reports a new layout for, with the
   * host parent each one is positioned in.
   */
  void collectLayoutNodes(
      Node& node,
      LayoutParent parentView,
      bool ancestorOffsetChanged,
      bool hiddenAbove = false,
      bool forceDescend = false);
  /** Runs one full commit: prepare, layout, then the emission phases. */
  void commit();
  /**
   * Tells JavaScript that a node's frame changed, for the nodes whose props
   * declare an `onLayout`. The shadow-tree path does the same after every
   * commit; virtualized lists size their render window from it.
   */
  void emitLayoutEvents();
  /** Sends one `topLayout` event with the node's current Yoga frame. */
  /** Sends a payload the core built through `dispatchPayload`, or as a map when the host has only `dispatchEvent`. */
  template <typename Payload>
  void sendPayload(Tag tag, const char* type, std::shared_ptr<Payload> payload);
  void dispatchLayoutEvent(Tag tag);
  /** Sends `topTextLayout` with the paragraph's lines, unless they are the ones it last sent. */
  void dispatchTextLayoutEvent(Tag tag);

 public:
  /** Hydration: a replayed node taken over by JS reports its layout once, if it asks for `onLayout`/`onTextLayout`. */
  void reportLayoutOfAdopted(Tag tag);

 private:
  bool isSurfaceActive() const;
  void failSurface(const std::string& reason) noexcept;

  void emitCreate(Node& node);
  /**
   * Fabric's slicer leaves a `display: none` subtree out of the mounted tree: always on iOS, on Android only with
   * `useTraitHiddenOnAndroid`. Such a subtree has no views, and gets them (new ones) when it is shown.
   */
  static bool unmountsHidden();
 public:
  /** Tests only: pretend to be Android without `useTraitHiddenOnAndroid` (false) or iOS (true); -1 reads the platform. */
  static void overrideUnmountsHiddenForTesting(int value);

 private:
  /** Whether hidden subtrees are kept out of the mounted tree: Fabric's rule, or the `deferHiddenViews` extra. */
  bool defersHidden() const;
  /** A node that was mounted becomes `display: none`: its views are deleted and it waits to be shown. */
  void unmountHiddenSubtree(Node& root);
  /** Whether a not-yet-created node is hidden by itself or an ancestor, in the sense `defersHidden` uses. */
  bool hiddenForCreate(const Node& node) const;
  /** Whether a `display: none` ancestor of the node kept this commit's layout walk from reaching it. */
  bool layoutHiddenByAncestor(const Node& node) const;
  /** Whether `node` itself hides its subtree from the mounted tree. */
  bool hidesItsSubtree(const Node& node) const;
  /** `deferHiddenViews`: the nearest node, itself or an ancestor, that hides it (0: none). */
  Tag nearestHider(const Node& node) const;
  /** `deferHiddenViews`: a node became visible; its never-created subtree is prepared and created. */
  void revealDeferred(Node& node);
  void emitUpdateProps(Node& node);
  static std::shared_ptr<const Props> currentCompatProps(const Node& node);
  /** The real ShadowNode of a childless child of a `LeafYogaNode` component, which reads its props from it. */
  std::shared_ptr<const ShadowNode> hostedShadowOf(Node& child);
  /** `ends`: how many children the old and new lists share at the start and at the end. */
  void emitRemovals(
      Node& node,
      std::pair<size_t, size_t> ends,
      const EdgeSet& stationaryChildren);
  void emitInsertions(
      Node& node,
      const Tag* next,
      size_t nextCount,
      std::pair<size_t, size_t> ends,
      const EdgeSet& stationaryChildren);
  void emitLayout(
      Node& node,
      const LayoutParent& parent,
      const std::array<float, 4>& overflowInsets);
  void emitDelete(Tag tag);
  /**
   * A view replaced under the same tag (another component, or a node that gains or loses its
   * view): its old instance is detached and deleted at the start of the batch, before the
   * create that reuses the tag. Its children's edges, then its own edge in its host parent, are
   * removed highest index first, and the mounted lists are updated, so the rest of the commit
   * diffs against what the host really has. `markHost` asks for the host to be prepared again
   * (a replacement found before the prepare walk).
   */
  void retireHostView(Node& node, bool markHost);
  void retireEdge(Tag parentTag, Tag childTag, size_t index);
  /** Detaches a node from whichever parent currently claims it. */
  void detachFromParent(Node& node);
  void dropSubtree(Tag tag);
  /** Releases `tags`' event targets: one batched call when the host has it. */
  void unregisterEventTargets(std::vector<Tag> tags);
  /** Set while `collectUnreachable` runs: `dropSubtree` collects here. */
  std::vector<Tag>* releasedEventTargets_{nullptr};
  void collectUnreachable();
  void sweepUnreachable();
  void flush();
  /**
   * Whether `tag` was reached by the current commit's prepare walk, using the
   * per-node stamp rather than a visited set. Callers that already hold the node
   * compare the stamp directly; this is for the ones that only have a tag.
   */
  bool wasVisitedThisCommit(Tag tag) const;
  /** Whether `tag`'s parent chain reaches the surface root (it stays mounted). */
  bool reachesRoot(Tag tag) const;
  /**
   * Recomputes the name- and props-derived role flags cached on `node`. Call it
   * only through `roleFlagsValid`; every write to `props` or `componentName`
   * clears that.
   */
  void refreshRoleFlags(Node& node);
  /** Updates `roleCollapsableChildrenFalse` from the props and the compat node's traits. */
  void refreshChildrenStackingContext(Node& node);
  /** Parses the stacking traits behind `roleStackingValid` when stale. */
  void refreshStackingRoles(Node& node);
  /**
   * Whether `child`, a child of `parent`, is mounted as a leaf with its
   * children hoisted into its host ancestor (`Node::hoistsChildren`).
   */
  bool hoistsChildrenUnder(Node& parent, Node& child);
  /** A `roleContentsBox` node's frame, in its Yoga parent's space: its children's bounding box. */
  Rect contentsBoxFrame(const Node& node) const;
  /**
   * Where `node` and what overflows it can be touched, in its parent: its box with its hit slop, as laid out and as
   * transformed, as Fabric's YogaLayoutableShadowNode::getContentBounds counts a child.
   */
  Rect reachOf(const Node& node, const std::array<float, 4>& overflow) const;
  /**
   * A paint-only patch that resets a prop (null, `opacity: 1`) and so leaves
   * the view with nothing that keeps it: it has to be flattened, which only the
   * full commit does. Rare (a fade ending at 1 on a view with nothing else).
   */
  bool paintPatchMayFlatten(const Node& node, const LoomProps& patch) const;
  /** [LoomPerf item 2] `refreshStyle` through the layout shape cache. */
  void refreshStyleCached(Node& node);
  /** `style`, or the one equal to it among the last few made: nodes updated alike keep one copy. */
  std::shared_ptr<const LayoutStyle> sharedStyle(LayoutStyle&& style);
  std::array<std::shared_ptr<const LayoutStyle>, 4> recentStyles_;
  /** The hashes of `shapeCache_`, in insertion order once full. */
  std::vector<uint64_t> shapeOrder_;
  uint32_t nextEvictedShape_{0};
  uint32_t nextRecentStyle_{0};
  /** `refreshStyleCached`'s list of layout props, kept so that a create does not allocate one. */
  std::vector<const LoomPropEntry*> scratchPicked_;
  static bool shapeValid(const Node& node) {
    return node.shape != nullptr && node.shapeGeneration == node.propsGeneration;
  }
  std::unordered_map<uint64_t, std::shared_ptr<const LayoutShape>> shapeCache_;
  /** `internTextAttributes`, by hash. Bounded; clearing it only stops sharing. */
  std::unordered_multimap<size_t, std::shared_ptr<const TextAttributes>>
      textAttributesCache_;
  std::atomic<size_t> statNodes_{0};
  std::atomic<size_t> statTextAttributes_{0};

  SurfaceId surfaceId_;
  std::optional<std::array<float, 4>> textInputThemePadding_;
  NativeOperations operations_;
  std::shared_ptr<LoomCompat> compat_;
  /** The host name of `ScrollView`, resolved once. */
  const std::string scrollViewName_;
  /** Android's horizontal ScrollView host name; on other platforms it never occurs. */
  const std::string horizontalScrollViewName_;
  /** Either ScrollView host name. */
  bool isScrollViewName(const LoomComponentName& name) const {
    return name == scrollViewName_ || name == horizontalScrollViewName_;
  }
  YGConfigRef yogaConfig_{nullptr};
  /** Strict `experimental_LayoutConformance` subtrees (Fabric's resolveErrata). */
  YGConfigRef strictYogaConfig_{nullptr};
  float pointScaleFactor_{1.0f};
  float fontSizeMultiplier_{1.0f};
  TagMap<std::unique_ptr<Node>> nodes_;
  /**
   * The text roots, readable from any thread: animation and native-props paths ask whether a tag is text while
   * the worker adds and removes nodes, which `nodes_` cannot serve.
   */
  mutable std::mutex textRootsMutex_;
  std::unordered_set<Tag> textRoots_;
  void noteTextRoot(Tag tag, bool textRoot);
  /** Host prop paths owned by JS signals (see `bindSignal`). */
  LoomSignalTable signalTable_;
  /** The last replayed tree, waiting for one `takeHydrationMirror` (S5). */
  std::optional<SnapshotMirror> hydrationMirror_;
  std::unordered_map<Tag, std::vector<Tag>> restoredChildren_;
  /** The replayed root and its children between `buildSnapshotReplay` and `completeSnapshotReplay`. */
  Tag pendingReplayRoot_{0};
  std::vector<Tag> pendingReplayChildren_;
  /**
   * Direct-mapped cache in front of `nodes_` for the non-const `find`: a commit
   * resolves the same few tags (a node, its parent, its children) over and
   * over, and each map lookup is a hash plus two dependent cache misses. Entries
   * hold stable `Node*`s (nodes are unique_ptr-owned) and are dropped when the
   * node is erased. Worker-confined like the rest of the tree; the const
   * `find`, which other threads may call, never touches it.
   */
  struct FindCacheEntry {
    Tag tag{0};
    Node* node{nullptr};
  };
  static constexpr size_t kFindCacheSize = 128;
  FindCacheEntry findCache_[kFindCacheSize];
  static size_t findCacheSlot(Tag tag) {
    return (static_cast<uint32_t>(tag) * 0x9E3779B1u) >> 25; // 7 bits
  }
  void invalidateFindCache(Tag tag) {
    auto& entry = findCache_[findCacheSlot(tag)];
    if (entry.node != nullptr && entry.tag == tag) {
      entry.node = nullptr;
    }
  }
  TagMap<RawTextLeaf> rawTextLeaves_;
  /** Component names a `ShadowView` points at; kept alive as long as this. */
  mutable std::unordered_set<std::string> internedComponentNames_;
  /**
   * The current commit's mark, stamped onto every node `prepare` reaches (and
   * every raw text leaf it passes over). Replaces a `std::unordered_set<Tag>`
   * that had to insert - and therefore allocate - one node per tag per commit,
   * then be cleared again. Zero means "no commit yet".
   */
  uint32_t commitStamp_{0};
  uint32_t yogaSyncEpoch_{0};
  /** Nodes a `syncYogaChildren` pass took out of a child list this commit; those no parent adopted are reset before layout. */
  std::vector<Tag> departedYogaChildren_;
  static void resetDetachedYogaNode(yoga::Node* detached);
  void resetDepartedYogaChildren();
  /**
   * `deferHiddenViews`: deferred nodes keyed by the nearest hidden node that keeps them
   * hidden (`nearestHider`; the node itself when it is hidden). Showing a node only looks at
   * its own entry: what it reveals, wherever below it that sits (under flattened wrappers or
   * views created before it was hidden). The cost is the views it reveals, not how much is
   * hidden elsewhere. Entries for nodes since deleted or created are skipped and dropped.
   */
  std::unordered_map<Tag, std::vector<Tag>> deferredByHider_;
  /** Some node has had `display: none` by style: until then no node can be hidden from the mounted tree. */
  bool anyStyleHidden_{false};
  /** Moves on at the start of each create or layout-event pass: `Node::hiddenMemo` is valid for one value of it. */
  mutable uint32_t hiddenMemoEpoch_{1};
  /** The next commit walks everything (first commit, scale change, recovery). */
  bool fullPrepare_{true};
  std::vector<Tag> scratchMounted_;
  std::vector<size_t> scratchChildStarts_;
  std::vector<size_t> scratchChildCounts_;
  std::vector<uint8_t> scratchChildUnchanged_;
  std::vector<std::pair<size_t, size_t>> scratchChildEnds_;
  EdgeSet scratchStationary_;
  template <class V>
  static void trimScratch(V& v) {
    if (v.capacity() > 1024 && v.size() * 4 < v.capacity()) {
      V().swap(v);
    }
  }
  void releaseSlack();
  std::vector<Tag> orphanCandidates_;
  std::vector<Tag> droppedTags_;
  std::vector<Node*> layoutNodes_;
  std::vector<LayoutParent> layoutNodeParents_;
  /**
   * Tags in insertion order, each at most once.
   *
   * Holds the pending state updates and layout events. Membership is tracked
   * here rather than with a `std::find` per insert, so a commit stays linear in
   * the number of nodes that report layout or text state.
   */
  class TagSet {
   public:
    void push_back(Tag tag) {
      if (members_.insert(tag).second) {
        order_.push_back(tag);
      }
    }

    bool empty() const {
      return order_.empty();
    }

    size_t size() const {
      return order_.size();
    }

    void clear() {
      order_.clear();
      members_.clear();
    }

    /** Clears, and drops storage a much larger past use left behind. */
    void clearAndTrim() {
      const auto used = order_.size();
      clear();
      if (order_.capacity() > 1024 && used * 4 < order_.capacity()) {
        std::vector<Tag>().swap(order_);
        TagHashSet().swap(members_);
      }
    }

    std::vector<Tag>::const_iterator begin() const {
      return order_.begin();
    }

    std::vector<Tag>::const_iterator end() const {
      return order_.end();
    }

   private:
    std::vector<Tag> order_;
    TagHashSet members_;
  };

  /** Text roots whose state has to be published after the batch. */
  TagSet stateUpdates_;
  /** Nodes whose frame changed and whose props asked for `onLayout`. */
  TagSet layoutEvents_;
  /** Paragraphs laid out in this commit whose props ask for `onTextLayout`. */
  TagSet textLayoutEvents_;
  /** While `emitLayoutEvents` runs with `dispatchLayoutEvents`: the events it sends together. */
  std::vector<LoomLayoutEvent>* layoutEventBatch_{nullptr};
  Tag rootTag_{0};
  /** `applyAnimationFrame` is committing: its batch is an animation frame. */
  bool animationFrameCommit_{false};
  /**
   * `foldPaintProps` changed a prop a hoist decision reads (`orderChain`
   * nodes, or elevation turning on or off): the frame needs a commit so the
   * mounted children follow the new stacking context.
   */
  bool foldNeedsCommit_{false};
  float minWidth_{0};
  float minHeight_{0};
  float maxWidth_{0};
  float maxHeight_{0};
  bool isRTL_{false};
  /** True after at least one valid constraint set has produced layout. */
  bool hasCommittedLayout_{false};
  /** Constraints already written onto the root's Yoga style. */
  float laidOutMinWidth_{-1};
  float laidOutMinHeight_{-1};
  float laidOutMaxWidth_{-1};
  float laidOutMaxHeight_{-1};
  /** Guards against a host callback re-entering the commit machinery. */
  bool insideCommit_{false};
  bool surfaceFailed_{false};
  bool commitPending_{false};
  std::vector<Tag> buildingAttachmentTags_;
  std::vector<uint32_t> buildingAttachmentFragments_;
  /** Paragraphs whose text contains inline views; filled by `buildTextContent`, never scanned when empty. */
  TagHashSet attachmentParagraphs_;
  /** `roleCompatLeaf` nodes; never scanned when empty. */
  TagHashSet compatLeafHosts_;
  std::vector<LoomCompatNode::HostedChild> hostedChildrenScratch_;
  struct SpeculativeTextRequest {
    const Node* node;
    Size minimumSize;
    Size maximumSize;
  };
  // Set only during the estimating Yoga pass of `speculateTextMeasurements`:
  // text measure calls record their constraints here and return an estimate.
  mutable std::vector<SpeculativeTextRequest>* speculativeTextRequests_{nullptr};
  LoomMountBatch pendingOperations_;
  /**
   * Per node, the keys merged since the host last saw it, for the core view
   * managers in `roleSendsPropDiffs`: an update ships these instead of the
   * whole merged set, and reset values arrive as explicit nulls. Only nodes
   * patched since their last emit have an entry, so the delta is not a field
   * every node carries.
   */
  TagMap<LoomProps> propsDeltas_;
  std::vector<RemovedMountedEdge> removedMountedEdges_;
  /**
   * `insertsCarryInitialLayout` only: the index in `pendingOperations_` of this
   * commit's insert of each node created in it. Empty otherwise.
   */
  TagMap<size_t> initialInsertIndexes_;
  /**
   * Membership for `removedMountedEdges_`, keyed by the pair the list is
   * deduplicated on. Kept next to the list and cleared with it, like
   * `removedNodeTagSet_` below; the alternative was an `any_of` scan before
   * every recorded edge, which is quadratic in the number of removed edges.
   */
  EdgeSet removedMountedEdgeKeys_;
  /** Edges removed by `retireHostView`: a captured copy of one is not removed again. */
  EdgeSet retiredEdgeKeys_;
  std::vector<Tag> removedNodeTags_;
  TagHashSet removedNodeTagSet_;
  std::vector<Tag> commitTraversal_;
  /**
   * The `Node` for each entry in `commitTraversal_`, in the same order.
   *
   * Every emission phase used to re-resolve its tags with `find()`, so one
   * commit hashed and pointer-chased the same nodes about six times over. The
   * `Node`s are stable for the whole of `finishCommitAfterLayout`: the only
   * erasure is `dropSubtree`, and its sole caller is `collectUnreachable`, which
   * runs after every phase that reads this. `prepare` already holds the
   * reference it fills in here, so keeping the two vectors in lockstep costs one
   * push_back and removes a hash lookup per node per phase.
   */
  std::vector<Node*> commitNodes_;
  std::vector<LayoutParent> commitLayoutParents_;
  bool commitPrepared_{false};
  LoomFunction<void()> afterCommit_;
  LoomFunction<void()> libraryAfterCommit_;
  LoomFunction<void()> libraryBeforeLayout_;
  bool inLibraryBeforeLayout_{false};
  std::unique_ptr<LoomCommitChanges> libraryChanges_;
  /** Tags `instantiateSubtree` hands out: odd, above the replay offset, so they never meet React's or a snapshot's. */
  Tag nextNativeTag_{1500000001};
  /** `customLayout` nodes; never scanned when empty. */
  TagHashSet customLayoutHosts_;
  bool inAfterCommit_{false};
  LoomWorkerProfile::Clock::time_point workerCommitStart_{};
  LoomWorkerProfile::Clock::time_point workerPreparedAt_{};
  LoomWorkerProfile::Clock::time_point workerLaidOutAt_{};
#if LOOM_PROFILE
  std::chrono::steady_clock::time_point profileCommitStart_{};
  std::chrono::steady_clock::time_point profileAfterPrepare_{};
  std::chrono::steady_clock::time_point profileAfterLayout_{};
#endif
#if LOOM_PROFILE
  mutable uint64_t profileTextMeasureCalls_{0};
  mutable uint64_t profileTextMeasureCacheHits_{0};
  mutable uint64_t profileTextMeasureNanoseconds_{0};
  mutable uint64_t profileTextSpannableBuildNanos_{0};
  mutable uint64_t profileTextLayoutCreateNanos_{0};
  mutable uint64_t profileTextMeasurementResultNanos_{0};
  uint64_t profileStateUpdateCalls_{0};
  uint64_t profileStateUpdateNanoseconds_{0};
  uint64_t profileApplyBatchNanoseconds_{0};
  uint64_t profilePreparedTextStateCount_{0};
  mutable uint64_t profileTextPaintSetupNanos_{0};
  mutable uint64_t profileTextIsBoringNanos_{0};
  mutable uint64_t profileTextBoringMakeNanos_{0};
  mutable uint64_t profileTextBoringLayouts_{0};
  mutable uint64_t profileTextStaticLayouts_{0};
  mutable uint64_t profileSimplePlainTextLayouts_{0};
#endif
};

} // namespace facebook::react

#endif // LOOM_RENDERER
