/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomCommitApply.h"

#include "../core/LoomMarks.h"

#include <glog/logging.h>

#include <algorithm>
#include <chrono>
#include <unordered_set>

#include "../worker/LoomWorkerProfile.h"
#include "LoomCommitProfile.h"

#if LOOM_RENDERER
namespace facebook::react::loom_commit {
namespace {

/** The typed value of an entry: scalars inline, strings and side values shared (no copy). */
LoomValue toValue(const Entry& entry) {
  switch (entry.kind) {
    case Kind::Number:
      return entry.number;
    case Kind::True:
      return true;
    case Kind::False:
      return false;
    case Kind::String:
    case Kind::Side:
      return entry.value;
    case Kind::Reset:
    case Kind::StyleRef:
      break;
  }
  return nullptr;
}

/** Moves a single-use entry's value into a prop list without bumping refcounts. */
LoomValue takeValue(Entry& entry) {
  switch (entry.kind) {
    case Kind::Number:
      return entry.number;
    case Kind::True:
      return true;
    case Kind::False:
      return false;
    case Kind::String:
    case Kind::Side:
      return std::move(entry.value);
    case Kind::Reset:
    case Kind::StyleRef:
      break;
  }
  return nullptr;
}

/** Sorts a list built in entry order by key; for a key that occurs twice the later entry wins. */
void finishProps(LoomProps& props) {
  auto entries = props.mutableEntries();
  const size_t n = entries.size();
  if (n < 2) {
    return;
  }
  bool sortedUnique = true;
  for (size_t i = 1; i < n; ++i) {
    if (entries[i].key <= entries[i - 1].key) {
      sortedUnique = false;
      break;
    }
  }
  if (sortedUnique) {
    return;
  }
  std::stable_sort(entries.begin(), entries.end(), [](const LoomPropEntry& a, const LoomPropEntry& b) {
    return a.key < b.key;
  });
  size_t write = 0;
  for (size_t read = 0; read < n; ++read) {
    if (write > 0 && entries[write - 1].key == entries[read].key) {
      entries[write - 1] = std::move(entries[read]);
    } else {
      if (write != read) {
        entries[write] = std::move(entries[read]);
      }
      ++write;
    }
  }
  entries.erase(entries.begin() + write, entries.end());
}

bool validKey(const Entry& entry) {
  return entry.kind == Kind::StyleRef || entry.propKey != 0;
}

/** Appends one style layer entry in layer order: a nested style's compiled entries, a reset as null. */
void appendLayer(Entry& entry, LoomProps::Entries out, bool move) {
  if (entry.kind == Kind::StyleRef) {
    if (entry.style != nullptr) {
      out.append(entry.style->compiled.begin(), entry.style->compiled.end());
    }
    return;
  }
  if (entry.propKey == 0) {
    return;
  }
  out.push_back(LoomPropEntry{
      entry.propKey,
      entry.kind == Kind::Reset ? LoomValue() : (move ? takeValue(entry) : toValue(entry))});
}

/** The style section as one list: the last layer that has a key wins and a reset removes it. */
LoomProps styleOf(Entry* layers, size_t count) {
  LOOM_TRACE("loomCommit.apply.styleMerge");
  if (count == 1) {
    if (layers[0].kind == Kind::StyleRef) {
      if (layers[0].style == nullptr) {
        return LoomProps();
      }
      if (!layers[0].style->hasReset) {
        return layers[0].style->compiled; // shared: no copy, no merge
      }
    } else {
      if (layers[0].propKey == 0 || layers[0].kind == Kind::Reset) {
        return LoomProps();
      }
      LoomProps single;
      single.mutableEntries().push_back(LoomPropEntry{layers[0].propKey, takeValue(layers[0])});
      return single;
    }
  }
  size_t total = 0;
  for (size_t i = 0; i < count; i++) {
    if (layers[i].kind == Kind::StyleRef) {
      if (layers[i].style != nullptr) {
        total += layers[i].style->compiled.size();
      }
    } else if (layers[i].propKey != 0) {
      ++total;
    }
  }
  LoomProps merged;
  auto out = merged.mutableEntries();
  out.reserve(total);
  for (size_t i = 0; i < count; i++) {
    appendLayer(layers[i], out, true);
  }
  finishProps(merged);
  auto entries = merged.mutableEntries();
  entries.erase(
      std::remove_if(entries.begin(), entries.end(), [](const LoomPropEntry& entry) { return entry.value.isNull(); }),
      entries.end());
  return merged;
}

/** Writes into `patch` what changed from `baseline` to `style`, and a reset for what is gone. Both sorted by key. */
void diffStyle(const LoomProps& style, const LoomProps& baseline, LoomProps& patch) {
  LOOM_TRACE("loomCommit.apply.styleDiff");
  auto out = patch.mutableEntries();
  const auto* next = style.begin();
  const auto* nextEnd = style.end();
  const auto* prev = baseline.begin();
  const auto* prevEnd = baseline.end();
  while (next != nextEnd || prev != prevEnd) {
    if (prev == prevEnd || (next != nextEnd && next->key < prev->key)) {
      out.push_back(*next++);
    } else if (next == nextEnd || prev->key < next->key) {
      out.push_back(LoomPropEntry{prev->key, LoomValue()});
      ++prev;
    } else {
      if (!next->value.identical(prev->value) && next->value != prev->value) {
        out.push_back(*next);
      }
      ++next;
      ++prev;
    }
  }
}

/** The props of a `CREATE`: its top-level entries, then its style over them. */
LoomProps createProps(
    SurfaceState& state,
    Commit& commit,
    const Op& op) {
  auto* entries = commit.entries.data() + op.propsBegin;
  uint32_t topLevel = 0;
  for (uint32_t i = 0; i < op.propsCount; i++) {
    if (entries[i].kind != Kind::Reset && validKey(entries[i])) {
      topLevel++;
    }
  }
  LoomProps style;
  if (op.styleCount > 0) {
    style = styleOf(commit.entries.data() + op.styleBegin, static_cast<size_t>(op.styleCount));
  }
  if (topLevel == 0) {
    if (!style.empty()) {
      state.styleBaseline[op.tag] = style;
    }
    return style; // the node's props are its style: one shared list
  }
  LoomProps props;
  auto out = props.mutableEntries();
  out.reserve(topLevel + style.size());
  for (uint32_t i = 0; i < op.propsCount; i++) {
    if (entries[i].kind != Kind::Reset && validKey(entries[i])) {
      out.push_back(LoomPropEntry{entries[i].propKey, takeValue(entries[i])});
    }
  }
  out.append(style.begin(), style.end());
  if (!style.empty()) {
    state.styleBaseline[op.tag] = std::move(style);
  }
  finishProps(props);
  return props;
}

/** The patch of an `UPDATE`: changed props, then the style's changes over them. */
LoomProps updatePatch(
    SurfaceState& state,
    Commit& commit,
    const Op& op) {
  LoomProps patch;
  auto* entries = commit.entries.data() + op.propsBegin;
  if (op.propsCount > 0) {
    patch.mutableEntries().reserve(op.propsCount);
    for (uint32_t i = 0; i < op.propsCount; i++) {
      if (validKey(entries[i])) {
        patch.mutableEntries().push_back(LoomPropEntry{entries[i].propKey, takeValue(entries[i])});
      }
    }
  }
  if (op.styleDelta) {
    // Only the changed keys: compare against the node's baseline style just like
    // `diffStyle` so a fresh array/object reference with equal contents (e.g.
    // `transform`) never overwrites an imperative or animated value.
    auto& baseline = state.styleBaseline[op.tag];
    auto* styleEntries = commit.entries.data() + op.styleBegin;
    for (int32_t i = 0; i < op.styleCount; i++) {
      auto& entry = styleEntries[i];
      if (entry.propKey == 0) {
        continue;
      }
      if (entry.kind == Kind::Reset) {
        if (baseline.get(entry.propKey) != nullptr) {
          patch.mutableEntries().push_back(LoomPropEntry{entry.propKey, LoomValue()});
          baseline.erase(entry.propKey);
        }
      } else {
        auto value = takeValue(entry);
        const auto* prev = baseline.get(entry.propKey);
        if (prev == nullptr || (!value.identical(*prev) && value != *prev)) {
          patch.mutableEntries().push_back(LoomPropEntry{entry.propKey, value});
          baseline.set(entry.propKey, std::move(value));
        }
      }
    }
    if (baseline.empty()) {
      state.styleBaseline.erase(op.tag);
    }
  } else if (op.styleCount >= 0) {
    LoomProps style;
    if (op.styleCount > 0) {
      style = styleOf(commit.entries.data() + op.styleBegin, static_cast<size_t>(op.styleCount));
    }
    const auto baseline = state.styleBaseline.find(op.tag);
    if (baseline == state.styleBaseline.end()) {
      diffStyle(style, LoomProps(), patch);
    } else if (!baseline->second.sharesWith(style)) {
      diffStyle(style, baseline->second, patch);
    }
    if (style.empty()) {
      if (baseline != state.styleBaseline.end()) {
        state.styleBaseline.erase(baseline);
      }
    } else if (baseline == state.styleBaseline.end()) {
      state.styleBaseline.emplace(op.tag, std::move(style));
    } else {
      baseline->second = std::move(style);
    }
  }
  finishProps(patch);
  return patch;
}

#ifndef NDEBUG
/**
 * Debug builds: every tag an op names exists or is created earlier in this
 * commit, and every ID is defined. Returns the first problem, or empty.
 */
std::string validate(
    const LoomRenderer& renderer,
    const Commit& commit) {
  std::unordered_set<Tag> created;
  const auto known = [&](Tag tag) {
    return created.count(tag) != 0 || renderer.exists(tag);
  };
  const auto entriesDefined = [&](const Op& op) {
    for (uint32_t i = 0; i < op.propsCount; i++) {
      if (!validKey(commit.entries[op.propsBegin + i])) {
        return false;
      }
    }
    for (int32_t i = 0; i < op.styleCount; i++) {
      const auto& entry = commit.entries[op.styleBegin + i];
      if (!validKey(entry) ||
          (entry.kind == Kind::StyleRef && entry.style == nullptr) ||
          (entry.kind == Kind::String && entry.text == nullptr)) {
        return false;
      }
    }
    return true;
  };
  size_t index = 0;
  for (const auto& op : commit.ops) {
    bool ok = true;
    switch (op.code) {
      case Opcode::Create:
        ok = entriesDefined(op) &&
            (op.a == 0 || op.a == commit.surface || known(op.a));
        created.insert(op.tag);
        if (op.inlineText) {
          created.insert(op.tag + 2);
        }
        break;
      case Opcode::CreateText:
        ok = op.a == 0 || op.a == commit.surface || known(op.a);
        created.insert(op.tag);
        break;
      case Opcode::Update:
        ok = known(op.tag) && entriesDefined(op);
        break;
      case Opcode::Text:
      case Opcode::Hide:
      case Opcode::Unhide:
        ok = known(op.tag);
        break;
      case Opcode::Append:
      case Opcode::Remove:
        ok = (op.tag == commit.surface || known(op.tag)) && known(op.a);
        break;
      case Opcode::Insert:
        ok = (op.tag == commit.surface || known(op.tag)) && known(op.a) &&
            known(op.b);
        break;
      default:
        break;
    }
    if (!ok) {
      return "op " + std::to_string(index) + " (code " +
          std::to_string(static_cast<int>(op.code)) +
          ") names an unknown tag or an undefined ID";
    }
    ++index;
  }
  return {};
}
#endif

void skip(ApplyResult& result, const Op& op, const char* why) {
  if (result.skippedOps++ == 0) {
    result.firstProblem = std::string(why) + " (op code " +
        std::to_string(static_cast<int>(op.code)) + ", tag " +
        std::to_string(op.tag) + ")";
  }
}

/** Adds the time of its scope to `into`; does nothing when `into` is null (profiling off). */
struct StageTimer {
  double* into;
  std::chrono::steady_clock::time_point start;
  explicit StageTimer(double* target)
      : into(target),
        start(target != nullptr ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
  ~StageTimer() {
    if (into != nullptr) {
      *into += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
  }
};

} // namespace

void compileStyle(StyleDefinition& style) {
  LoomProps compiled;
  for (auto& entry : style.entries) {
    appendLayer(entry, compiled.mutableEntries(), false);
  }
  finishProps(compiled);
  style.hasReset = false;
  for (const auto& entry : compiled) {
    if (entry.value.isNull()) {
      style.hasReset = true;
      break;
    }
  }
  style.compiled = compiled.empty() ? LoomProps() : std::move(compiled);
}


void applyCommit(
    LoomRenderer& renderer,
    SurfaceState& state,
    Commit& commit,
    ApplyResult& result,
    Stats* stats,
    const TagMap<LoomProps>* animationProps) {
  LOOM_TRACE("loomCommit.apply");
  const auto start = stats != nullptr ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};
#ifndef NDEBUG
  if (auto problem = validate(renderer, commit); !problem.empty()) {
    renderer.abortCommit("Invalid loomCommit buffer: " + problem);
    return;
  }
#endif
  bool adopted = false;
  size_t adoptedCount = 0;
  const Tag rootTag = commit.surface;
  if (!renderer.exists(rootTag)) {
    renderer.completeRoot(rootTag, {}, /*runCommit*/ false);
  }
  if (state.libraries != nullptr) {
    // Before the ops, so the commit's change set records them.
    LoomLibraries::attach(*state.libraries, renderer);
  }
  // Single pass: gather removed subtree roots and check whether every op is an Update.
  std::vector<Tag> removalRoots;
  bool onlyUpdates = !commit.ops.empty() && commit.channelOps.empty();
  size_t createCount = 0;
  for (const auto& op : commit.ops) {
    if (op.code == Opcode::Remove) {
      removalRoots.push_back(op.a);
      onlyUpdates = false;
    } else if (op.code == Opcode::Create || op.code == Opcode::CreateText) {
      ++createCount;
      onlyUpdates = false;
    } else if (op.code != Opcode::Update) {
      onlyUpdates = false;
    }
  }
  if (createCount > 0) {
    result.created.reserve(createCount * 2);
  }
  if (!removalRoots.empty()) {
    renderer.captureRemovedMountedEdgesFrom(TagMap<uint64_t>{}, removalRoots);
  }
  std::vector<std::pair<Tag, LoomProps>> updates;
  // Compat props wait for the end of an updates-only commit, which may take the paint-only path.
  std::vector<std::pair<Tag, std::shared_ptr<const Props>>> pendingCompat;

  for (auto& op : commit.ops) {
    switch (op.code) {
      case Opcode::Create: {
        LOOM_TRACE("loomCommit.apply.create");
        LoomProps props;
        {
          StageTimer timer(stats != nullptr ? &stats->createPropsMs : nullptr);
          props = createProps(state, commit, op);
        }
        {
          StageTimer timer(stats != nullptr ? &stats->createNodeMs : nullptr);
          renderer.createNode(
              op.tag,
              *op.typeName,
              std::move(props),
              op.handle);
        }
        if (op.compatProps != nullptr) {
          renderer.setCompatProps(op.tag, op.compatProps);
        }
        renderer.setIdentity(op.tag, op.identity);
        result.created.emplace_back(op.tag, op.identity);
        if (op.inlineText) {
          // The raw text child of a text view: its tag is the view's tag + 2 (the writer reserves it).
          const Tag textTag = op.tag + 2;
          renderer.createRawTextNode(textTag, std::move(op.text));
          renderer.setIdentity(textTag, op.textIdentity);
          result.created.emplace_back(textTag, op.textIdentity);
          if (!renderer.insertChildTag(op.tag, textTag, 0)) {
            skip(result, op, "inline text insert failed");
          }
        }
        if (op.a != 0 && !renderer.insertChildTag(op.a, op.tag, 0)) {
          skip(result, op, "child insert failed");
        }
        break;
      }
      case Opcode::CreateText:
        renderer.createRawTextNode(op.tag, std::move(op.text));
        renderer.setIdentity(op.tag, op.identity);
        result.created.emplace_back(op.tag, op.identity);
        if (op.a != 0 && !renderer.insertChildTag(op.a, op.tag, 0)) {
          skip(result, op, "child insert failed");
        }
        break;
      case Opcode::Update: {
        LOOM_TRACE("loomCommit.apply.update");
        if (!renderer.exists(op.tag)) {
          skip(result, op, "update of an unknown node");
          break;
        }
        LoomProps patch;
        {
          StageTimer timer(stats != nullptr ? &stats->updateMs : nullptr);
          patch = updatePatch(state, commit, op);
        }
        if (patch.empty()) {
          if (op.compatProps != nullptr) {
            renderer.setCompatProps(op.tag, op.compatProps);
          }
          break;
        }
        if (animationProps != nullptr) {
          // An animation started by this very change (a CSS transition) already knows the values the
          // node must show in this commit, as Fabric's commit hooks merge them. They go on top of
          // React's patch, after `updatePatch` recorded React's values as the baseline.
          if (const auto animated = animationProps->find(op.tag); animated != animationProps->end()) {
            patch.merge(animated->second);
          }
        }
        if (stats != nullptr) {
          ++stats->nodesUpdated;
        }
        if (onlyUpdates) {
          updates.emplace_back(op.tag, std::move(patch));
          if (op.compatProps != nullptr) {
            pendingCompat.emplace_back(op.tag, op.compatProps);
          }
        } else {
          renderer.cloneNodeWithNewProps(op.tag, patch);
          if (op.compatProps != nullptr) {
            renderer.setCompatProps(op.tag, op.compatProps);
          }
        }
        break;
      }
      case Opcode::Text: {
        LOOM_TRACE("loomCommit.apply.text");
        if (renderer.exists(op.tag)) {
          renderer.updateRawText(op.tag, std::move(op.text));
        } else {
          skip(result, op, "text of an unknown node");
        }
        break;
      }
      case Opcode::Append:
      case Opcode::Insert: {
        LOOM_TRACE("loomCommit.apply.children");
        const Tag before = op.code == Opcode::Insert ? op.b : 0;
        StageTimer timer(stats != nullptr ? &stats->childrenMs : nullptr);
        if (!renderer.insertChildTag(op.tag, op.a, before)) {
          skip(result, op, "child insert failed");
        }
        break;
      }
      case Opcode::Remove: {
        LOOM_TRACE("loomCommit.apply.children");
        StageTimer timer(stats != nullptr ? &stats->childrenMs : nullptr);
        if (!renderer.removeChildTag(op.tag, op.a)) {
          skip(result, op, "child remove failed");
        } else if (stats != nullptr) {
          ++stats->nodesRemoved;
        }
        break;
      }
      case Opcode::Adopt: {
        // Hydration: the replayed node takes the JS instance handle (and with it the event target).
        if (op.handle == nullptr || !renderer.exists(op.tag)) {
          skip(result, op, "adopt of an unknown node");
          break;
        }
        renderer.setInstanceHandle(op.tag, op.handle);
        renderer.setIdentity(op.tag, op.identity);
        result.created.emplace_back(op.tag, op.identity);
        renderer.reportLayoutOfAdopted(op.tag);
        adopted = true;
        adoptedCount++;
        break;
      }
      case Opcode::Hide:
      case Opcode::Unhide: {
        LOOM_TRACE("loomCommit.apply.hide");
        renderer.setOffscreenHidden(op.tag, op.code == Opcode::Hide);
        break;
      }
      default:
        break;
    }
  }

  if (state.libraries != nullptr) {
    // Channel messages: in the order JS sent them, in the same batch as the nodes they belong to.
    LoomLibraries::deliverAll(*state.libraries, renderer, commit.channelOps);
  }

  {
    LOOM_TRACE("loomCommit.apply.commit");
    StageTimer timer(stats != nullptr ? &stats->commitMs : nullptr);
    if (onlyUpdates) {
      if (!updates.empty() &&
          (!pendingCompat.empty() || !renderer.tryCommitPaintOnlyProps(updates))) {
        for (const auto& [tag, patch] : updates) {
          renderer.cloneNodeWithNewProps(tag, patch);
        }
        for (const auto& [tag, props] : pendingCompat) {
          renderer.setCompatProps(tag, props);
        }
        renderer.reflow();
      }
    } else {
      // The root's children were edited above, so this only runs the commit.
      renderer.completeRoot(rootTag, renderer.childrenOf(rootTag));
    }
  }
  if (adopted) {
    LoomMarks::trace("adopt ops", "applied=" + std::to_string(adoptedCount));
  }
  if (result.skippedOps != 0) {
    LOG(ERROR) << "loomCommit skipped " << result.skippedOps
               << " op(s); the first: " << result.firstProblem;
  }
  if (stats != nullptr) {
    stats->nodesCreated += static_cast<uint32_t>(result.created.size());
    stats->applyMs = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - start)
                         .count();
  }
}

void forgetNodes(SurfaceState& state, const std::vector<Tag>& tags) {
  if (state.styleBaseline.empty()) {
    return;
  }
  for (const auto tag : tags) {
    state.styleBaseline.erase(tag);
  }
}

} // namespace facebook::react::loom_commit
#endif // LOOM_RENDERER
