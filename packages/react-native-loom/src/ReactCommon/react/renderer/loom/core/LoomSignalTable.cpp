/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomSignalTable.h"

#if LOOM_RENDERER

#include <algorithm>

namespace facebook::react {

const LoomSignalTable::Ref* LoomSignalTable::refOf(Tag tag, LoomPropKey key) const {
  const auto tags = byTag_.find(tag);
  if (tags == byTag_.end()) {
    return nullptr;
  }
  for (const auto& ref : tags->second) {
    if (ref.key == key) {
      return &ref;
    }
  }
  return nullptr;
}

void LoomSignalTable::removeAt(uint32_t signalId, uint32_t index) {
  const auto signal = bySignal_.find(signalId);
  if (signal == bySignal_.end()) {
    return;
  }
  auto& bindings = signal->second;
  const auto last = static_cast<uint32_t>(bindings.size() - 1);
  if (index != last) {
    const auto moved = bindings[last];
    bindings[index] = moved;
    const auto tags = byTag_.find(moved.tag);
    if (tags != byTag_.end()) {
      for (auto& ref : tags->second) {
        if (ref.signal == signalId && ref.key == moved.key) {
          ref.index = index;
          break;
        }
      }
    }
  }
  bindings.pop_back();
  if (bindings.empty()) {
    values_.erase(signalId);
    bySignal_.erase(signal);
  }
}

void LoomSignalTable::bind(Tag tag, std::string name, uint32_t signalId) {
  const auto key = LoomPropKeys::idOf(name);
  if (const auto* existing = refOf(tag, key); existing != nullptr) {
    if (existing->signal == signalId) {
      return; // idempotent
    }
    const auto previous = *existing;
    auto& refs = byTag_[tag];
    refs.erase(
        std::remove_if(refs.begin(), refs.end(), [&](const Ref& ref) { return ref.signal == previous.signal && ref.key == key; }),
        refs.end());
    removeAt(previous.signal, previous.index);
  }
  auto& bindings = bySignal_[signalId];
  byTag_[tag].push_back(Ref{signalId, key, static_cast<uint32_t>(bindings.size())});
  bindings.push_back(Binding{tag, key});
}

void LoomSignalTable::unbindTag(Tag tag) {
  const auto tags = byTag_.find(tag);
  if (tags == byTag_.end()) {
    return;
  }
  auto& refs = tags->second;
  while (!refs.empty()) {
    const auto ref = refs.back();
    refs.pop_back();
    removeAt(ref.signal, ref.index);
  }
  byTag_.erase(tag);
}

void LoomSignalTable::set(uint32_t signalId, LoomValue value) {
  values_[signalId] = std::move(value);
  if (pendingSet_.insert(signalId).second) {
    pending_.push_back(signalId);
  }
}

std::vector<LoomSignalTable::Patch> LoomSignalTable::takePending() {
  std::vector<Patch> patches;
  if (pending_.empty()) {
    return patches;
  }
  std::unordered_map<Tag, LoomProps> byTag;
  std::vector<Tag> order;
  for (const auto signalId : pending_) {
    const auto signal = bySignal_.find(signalId);
    const auto value = values_.find(signalId);
    if (signal == bySignal_.end() || value == values_.end()) {
      continue;
    }
    for (const auto& binding : signal->second) {
      auto entry = byTag.find(binding.tag);
      if (entry == byTag.end()) {
        order.push_back(binding.tag);
        entry = byTag.emplace(binding.tag, LoomProps()).first;
      }
      if (binding.key == LoomKey::Transform && value->second.isArray()) {
        // A transform is kept parsed, as a commit stores it.
        auto* transform = LoomTransform::parse(*value->second.array());
        entry->second.set(binding.key, transform != nullptr ? LoomValue::adopt(transform) : value->second);
      } else {
        entry->second.set(binding.key, value->second);
      }
    }
  }
  pending_.clear();
  pendingSet_.clear();
  patches.reserve(order.size());
  for (const auto tag : order) {
    patches.emplace_back(tag, std::move(byTag[tag]));
  }
  return patches;
}

const std::unordered_set<std::string>& LoomSignalTable::paintKeys() {
  // The one list of the paint-only lane (`isConservativePaintOnlyPatch` reads it too). A key belongs
  // here only if changing its value can neither change layout nor change which views exist: no
  // Yoga input, no text input, and nothing `isLayoutOnlyView` reads except through
  // `paintPatchMayFlatten`, which sends a patch that could flatten the view to the full commit.
  // `zIndex` stays out: it reorders siblings, which needs the mounting diff.
  static const std::unordered_set<std::string> keys = {
      "opacity",
      "backgroundColor",
      "transform",
      "transformOrigin",
      "tintColor",
      "color",
      "shadowColor",
      "shadowOpacity",
      "shadowRadius",
      "backfaceVisibility",
      "borderColor",
      "borderTopColor",
      "borderRightColor",
      "borderBottomColor",
      "borderLeftColor",
      "borderStartColor",
      "borderEndColor",
      "borderBlockColor",
      "borderBlockStartColor",
      "borderBlockEndColor"};
  return keys;
}

} // namespace facebook::react

#endif // LOOM_RENDERER
