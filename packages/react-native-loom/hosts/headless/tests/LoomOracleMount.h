/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

/* The model of the native views a host holds after Loom's batches, and Fabric's shadow tree edited in place: the two sides
 * of the differential oracle's edit tests and of the renderer fuzz target. */

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/element/ComponentBuilder.h>
#include <react/renderer/element/Element.h>
#include <react/renderer/mounting/Differentiator.h>
#include <react/renderer/loom/core/LoomRenderer.h>

#include "LoomOracleCommon.h"

namespace facebook::react {

using namespace oracle;

// Feeds a generator from fuzz input; an exhausted input yields zeros, which keeps every tree finite.
class ByteEngine {
 public:
  using result_type = uint32_t;
  ByteEngine(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  static constexpr result_type min() { return 0; }
  static constexpr result_type max() { return UINT32_MAX; }
  result_type operator()() {
    result_type value = 0;
    for (int i = 0; i < 4; ++i) {
      value = (value << 8) | (position_ < size_ ? data_[position_++] : 0);
    }
    return value;
  }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t position_{0};
};

// The density the tests lay out at: LOOM_ORACLE_SCALE, 1 by default.
inline float& oracleScaleRef() {
  static float scale = std::getenv("LOOM_ORACLE_SCALE") != nullptr ? static_cast<float>(std::atof(std::getenv("LOOM_ORACLE_SCALE"))) : 1.0f;
  return scale;
}
inline float oracleScale() {
  return oracleScaleRef();
}


struct MountedTree {
  Tag tag;
  folly::dynamic props;
  std::vector<MountedTree> children;
};

inline Tree plain(const MountedTree& tree) {
  Tree out;
  out.props = tree.props;
  for (const auto& child : tree.children) {
    out.children.push_back(plain(child));
  }
  return out;
}

inline MountedTree createMounted(LoomRenderer& renderer, const Tree& tree, Tag& next) {
  MountedTree out{next++, tree.props, {}};
  renderer.createNode(out.tag, isMeasureLeaf(tree.props) ? kOracleMeasureName : "RCTView", tree.props);
  std::vector<Tag> tags;
  for (const auto& child : tree.children) {
    out.children.push_back(createMounted(renderer, child, next));
    tags.push_back(out.children.back().tag);
  }
  renderer.setChildren(out.tag, tags);
  return out;
}

inline std::vector<Tag> tagsOf(const MountedTree& tree) {
  std::vector<Tag> tags;
  for (const auto& child : tree.children) {
    tags.push_back(child.tag);
  }
  return tags;
}

/** The order Fabric mounts the children of a view whose children are all views: statically positioned ones first, then a stable sort by `zIndex` (ignored on static views). */
inline std::vector<Tag> mountOrderOf(const MountedTree& tree) {
  const auto isStatic = [](const MountedTree& child) { return child.props.getDefault("position", "relative") == "static"; };
  const auto orderIndex = [&](const MountedTree& child) {
    return isStatic(child) ? 0.0 : child.props.getDefault("zIndex", 0).asDouble();
  };
  std::vector<const MountedTree*> ordered;
  for (const auto& child : tree.children) {
    if (isStatic(child)) ordered.push_back(&child);
  }
  for (const auto& child : tree.children) {
    if (!isStatic(child)) ordered.push_back(&child);
  }
  std::stable_sort(ordered.begin(), ordered.end(), [&](const MountedTree* left, const MountedTree* right) {
    return orderIndex(*left) < orderIndex(*right);
  });
  std::vector<Tag> tags;
  for (const auto* child : ordered) tags.push_back(child->tag);
  return tags;
}

inline void listNodes(MountedTree& tree, std::vector<MountedTree*>& out) {
  out.push_back(&tree);
  for (auto& child : tree.children) {
    listNodes(child, out);
  }
}

/** The native views a host would hold after applying Loom's batches in phase order. */
struct MountedViews {
  struct View {
    Tag parent{0};
    std::vector<Tag> children;
    float x{0}, y{0}, width{0}, height{0};
    std::array<float, 4> contentInsets{}, borderWidths{}, overflowInsets{};
    int displayType{0};
    bool rightToLeft{false};
    bool created{false};
  };
  std::map<Tag, View> views;

  void apply(const LoomMountBatch& batch) {
    for (const auto& phase : batch.phaseOperationIndexes) {
      for (const auto index : phase) {
        std::visit(
            [this](const auto& operation) {
              using T = std::decay_t<decltype(operation)>;
              if constexpr (std::is_same_v<T, DirectCreateOperation>) {
                views[operation.tag] = View{};
                views[operation.tag].created = true;
              } else if constexpr (std::is_same_v<T, DirectInsertOperation>) {
                auto& parent = views[operation.parentTag].children;
                parent.insert(parent.begin() + std::min(operation.index, parent.size()), operation.tag);
                views[operation.tag].parent = operation.parentTag;
              } else if constexpr (std::is_same_v<T, DirectRemoveOperation>) {
                auto& parent = views[operation.parentTag].children;
                parent.erase(std::remove(parent.begin(), parent.end(), operation.tag), parent.end());
                views[operation.tag].parent = 0;
              } else if constexpr (std::is_same_v<T, DirectLayoutOperation>) {
                auto& view = views[operation.tag];
                view.x = operation.x;
                view.y = operation.y;
                view.width = operation.width;
                view.height = operation.height;
                view.displayType = operation.displayType;
                view.rightToLeft = operation.layoutDirection == 2;
              } else if constexpr (std::is_same_v<T, DirectPaddingOperation>) {
                views[operation.tag].contentInsets = operation.insets;
                views[operation.tag].borderWidths = operation.borderWidths;
              } else if constexpr (std::is_same_v<T, DirectOverflowInsetOperation>) {
                views[operation.tag].overflowInsets = operation.insets;
              } else if constexpr (std::is_same_v<T, DirectDeleteOperation>) {
                views.erase(operation.tag);
              }
            },
            batch.operations[index]);
      }
    }
  }

  Frame absolute(Tag tag) const {
    Frame frame;
    for (Tag current = tag; current != 0 && views.count(current) != 0; current = views.at(current).parent) {
      frame.x += views.at(current).x;
      frame.y += views.at(current).y;
      if (current == tag) {
        frame.width = views.at(current).width;
        frame.height = views.at(current).height;
      }
    }
    return frame;
  }
};


/** Fabric's side of the edits: the shadow tree cloned in place (`cloneTree`) the way a commit does, never rebuilt. */
class FabricMirror {
 public:
  // `androidViews`: views slice as on Android with `useTraitHiddenOnAndroid` off (see OracleAndroidViewShadowNode).
  FabricMirror(const ComponentBuilder& builder, const MountedTree& tree, bool androidViews = false)
      : builder_(builder), androidViews_(androidViews) {
    root_ = build(tree);
  }

  void setProps(Tag tag, const folly::dynamic& props) {
    const auto family = families_.at(tag);
    const auto clone = [&](const ShadowNode& old) {
      auto parsed = std::make_shared<ViewProps>(loom_detail::parseViewProps(props));
      return old.clone({.props = parsed});
    };
    root_ = family == &root_->getFamily() ? clone(*root_) : root_->cloneTree(*family, clone);
  }

  void setChildren(const MountedTree& parent) {
    const auto family = families_.at(parent.tag);
    auto children = std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>();
    const auto current = currentNodes();
    for (const auto& child : parent.children) {
      const auto it = current.find(child.tag);
      children->push_back(it != current.end() ? it->second : std::shared_ptr<const ShadowNode>(build(child)));
    }
    const auto clone = [&](const ShadowNode& old) { return old.clone({.children = children}); };
    root_ = family == &root_->getFamily() ? clone(*root_) : root_->cloneTree(*family, clone);
  }

  std::shared_ptr<const ShadowNode> root() const { return root_; }

  // The frames of a layout of `tree` built from scratch: what Fabric's incremental clones are measured against.
  std::vector<Frame> fresh(const MountedTree& tree) const {
    FabricMirror scratch(builder_, tree, androidViews_);
    return scratch.layout();
  }

  std::vector<Frame> layout() {
    LayoutContext context;
    context.pointScaleFactor = oracleScale();
    std::static_pointer_cast<YogaLayoutableShadowNode>(root_)->layoutTree(
        context, LayoutConstraints{{0, 0}, {300, 400}, LayoutDirection::LeftToRight});
    std::vector<Frame> frames;
    collectFabric(*root_, 0, 0, frames);
    return frames;
  }

 private:
  std::shared_ptr<ShadowNode> build(const MountedTree& tree) {
    std::vector<std::shared_ptr<const ShadowNode>> children;
    for (const auto& child : tree.children) {
      children.push_back(build(child));
    }
    auto props = std::make_shared<ViewProps>(loom_detail::parseViewProps(tree.props));
    std::shared_ptr<ShadowNode> node = isMeasureLeaf(tree.props)
        ? std::shared_ptr<ShadowNode>(builder_.build(Element<OracleMeasureShadowNode>().tag(tree.tag).surfaceId(1).props([props] { return props; })))
        : androidViews_ ? std::shared_ptr<ShadowNode>(builder_.build(Element<OracleAndroidViewShadowNode>().tag(tree.tag).surfaceId(1).props([props] { return props; })))
                        : std::shared_ptr<ShadowNode>(builder_.build(Element<ViewShadowNode>().tag(tree.tag).surfaceId(1).props([props] { return props; })));
    for (const auto& child : children) {
      node->appendChild(child);
    }
    families_[tree.tag] = &node->getFamily();
    return node;
  }

  void collect(const std::shared_ptr<const ShadowNode>& node, std::map<Tag, std::shared_ptr<const ShadowNode>>& out) const {
    for (const auto& [tag, family] : families_) {
      if (family == &node->getFamily()) {
        out[tag] = node;
        break;
      }
    }
    for (const auto& child : node->getChildren()) {
      collect(child, out);
    }
  }

  std::map<Tag, std::shared_ptr<const ShadowNode>> currentNodes() const {
    std::map<Tag, std::shared_ptr<const ShadowNode>> out;
    collect(root_, out);
    return out;
  }

  const ComponentBuilder& builder_;
  bool androidViews_;
  std::shared_ptr<ShadowNode> root_;
  std::map<Tag, const ShadowNodeFamily*> families_;
};


/** The native view tree a host holds after applying Fabric's mutations in order. */
struct FabricNative {
  std::map<Tag, Tag> parent;
  std::map<Tag, std::vector<Tag>> children;
  std::map<Tag, Frame> local;
  std::map<int, int> counts;

  void drop(Tag tag) {
    for (const Tag child : children[tag]) {
      drop(child);
    }
    children.erase(tag);
    parent.erase(tag);
    local.erase(tag);
  }

  void apply(const ShadowViewMutationList& mutations) {
    for (const auto& mutation : mutations) {
      ++counts[mutation.type];
      const auto frameOf = [](const ShadowView& view) {
        const auto& frame = view.layoutMetrics.frame;
        return Frame{frame.origin.x, frame.origin.y, frame.size.width, frame.size.height};
      };
      switch (mutation.type) {
        case ShadowViewMutation::Create:
          local[mutation.newChildShadowView.tag] = frameOf(mutation.newChildShadowView);
          break;
        case ShadowViewMutation::Delete:
          drop(mutation.oldChildShadowView.tag);
          break;
        case ShadowViewMutation::Insert: {
          auto& list = children[mutation.parentTag];
          list.insert(list.begin() + std::min<size_t>(mutation.index, list.size()), mutation.newChildShadowView.tag);
          parent[mutation.newChildShadowView.tag] = mutation.parentTag;
          local[mutation.newChildShadowView.tag] = frameOf(mutation.newChildShadowView);
          break;
        }
        case ShadowViewMutation::Remove: {
          auto& list = children[mutation.parentTag];
          list.erase(std::remove(list.begin(), list.end(), mutation.oldChildShadowView.tag), list.end());
          parent.erase(mutation.oldChildShadowView.tag);
          break;
        }
        default:
          local[mutation.newChildShadowView.tag] = frameOf(mutation.newChildShadowView);
      }
    }
    // The root view of the tree is the host's own.
    local.erase(2);
  }

  Frame absolute(Tag tag) const {
    Frame result;
    for (Tag current = tag; local.count(current) != 0; current = parent.count(current) != 0 ? parent.at(current) : 0) {
      result.x += local.at(current).x;
      result.y += local.at(current).y;
      if (current == tag) {
        result.width = local.at(current).width;
        result.height = local.at(current).height;
      }
      if (parent.count(current) == 0) break;
    }
    return result;
  }
};


} // namespace facebook::react
