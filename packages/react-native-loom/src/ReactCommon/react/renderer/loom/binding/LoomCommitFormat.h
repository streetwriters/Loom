/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// The JS renderer's commit buffer: what `loomCommit` receives, the tables it
// defines, and the decoded form the apply step works from. The writer is
// src/Libraries/Renderer/loom/LoomBuffer.js; keep the two in step.

#include <array>
#include <deque>
#include <functional>
#include <unordered_map>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <folly/dynamic.h>
#include <react/loom/LoomApi.h>
#include <react/renderer/loom/props/LoomProps.h>
#include <react/renderer/core/ComponentDescriptor.h>
#include <react/renderer/core/InstanceHandle.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/loom/compat/LoomCompat.h>
#include <react/renderer/loom/host/LoomPlatformTraits.h>

#if LOOM_RENDERER
namespace facebook::react::loom_commit {

// The buffer format's version, read by the JS writer as `loomProtocolVersion`.
// Bump it on any change to opcodes, operands, entry kinds or the defs layout.
constexpr int kProtocolVersion = 1;

// Opcodes. An unknown one is rejected by the reader.
enum Opcode : int {
  DefineKey = 1,
  DefineType = 2,
  DefineString = 3,
  DefineStyle = 4,
  Create = 5,
  CreateText = 6,
  Update = 7,
  Text = 8,
  Append = 9,
  Insert = 10,
  Remove = 11,
  Hide = 12,
  Unhide = 13,
  /** Hydration: the replayed node `tag` takes `handle` as its instance handle (see LoomSnapshot). */
  Adopt = 14,
  /** Definitions: a block template, the static part of a folded tree (see `Template`). */
  DefineTemplate = 15,
  /** One mounted instance of a template: the reader expands it into the `Create` ops of its nodes. */
  Instantiate = 16,
  /** Definition: a channel by name (`[17, id, side]`; the side value is its name). */
  DefineChannel = 17,
  /**
   * A message on a channel (`[18, channel, tag, wordCount, word..., valueCount, side...]`): numbers, and values that
   * go through as typed values. A library decides what they mean (`loom::Api::defineChannel`).
   */
  Channel = 18,
  OpcodeCount = 19,
};

/** Set in an `Instantiate`'s template id: the root's cloned props follow its dynamic entries. */
constexpr uint32_t kInstantiateRootExtras = 1u << 30;

// Template node flags (LoomBuffer.js `defineTemplate`, LoomBlock.js `templateOf`).
enum TemplateFlag : uint32_t {
  /** An element whose single raw-text child is carried in its own `Create` (the child is a skipped node). */
  TemplateInline = 1,
  /** The instance sends the element's whole props block (a Text whose props are mapped in JS). */
  TemplateFullProps = 2,
  /** The instance sends the style section. */
  TemplateStyleDynamic = 4,
  /** The instance sends entries added to the static ones. */
  TemplateDynamicProps = 8,
  /** The instance sends this node's own handle; other nodes use the handle of `handleSource`. */
  TemplateOwnHandle = 16,
  /** The instance sends the text (of a raw text node, or an element's inline text). */
  TemplateDynamicText = 32,
};

// Entry kinds, the low 3 bits of an entry's first slot.
enum Kind : uint8_t {
  Number = 0,
  True = 1,
  False = 2,
  Reset = 3,
  String = 4,
  Side = 5,
  StyleRef = 6,
};

// Caps shared with the writer: interned strings and registered styles.
constexpr size_t kMaxStrings = 4096;
constexpr size_t kMaxStyles = 4096;

/** One prop or style entry. `number` is the number, a string ID or a style ID; the pointers are those IDs resolved. */
struct StyleDefinition;
struct Entry {
  uint32_t key{0};
  Kind kind{Kind::Number};
  double number{0};
  /** Resolved by the reader on the JS thread; the tables own what they point to. Null when the ID is not defined. */
  const std::string* name{nullptr};
  const std::string* text{nullptr}; // String
  const StyleDefinition* style{nullptr}; // StyleRef
  /** The process-wide id of `name` (LoomPropKeys); 0 when the name is not defined. */
  LoomPropKey propKey{0};
  /**
   * The typed value, resolved on the JS thread: a String's interned value (shared), or a Side
   * entry's object, array, parsed transform or long string. Unused for the other kinds.
   */
  LoomValue value;
};

struct TypeInfo {
  std::shared_ptr<const std::string> name;
  LoomComponentTable::Roles roles;
  const ComponentDescriptor* compatDescriptor{nullptr};
  bool compatDescriptorResolved{false};
};

/** A registered style: parsed once, shared by every node that refers to it, immutable. */
struct StyleDefinition {
  std::vector<Entry> entries;
  /**
   * The entries flattened once: sorted by key, nested styles resolved, the last entry of a key winning. A reset is a
   * null value (it still removes the key from a style layered under this one); `hasReset` says one is there. Shared
   * by every node whose style is just this one.
   */
  LoomProps compiled;
  bool hasReset{false};
};

/** Fills `compiled` from `entries`; the styles a style refers to are compiled already. */
void compileStyle(StyleDefinition& style);

/** One node of a template, in preorder. Node `i` of an instance gets the tag `baseTag + 2 * i`. */
struct TemplateNode {
  enum Kind : uint8_t { Element = 0, RawText = 1, Skip = 2 };
  Kind kind{Skip};
  uint32_t typeId{0};
  int32_t parentIndex{-1};
  int32_t handleSource{0};
  uint32_t flags{0};
  /** The static prop and style entries, resolved and converted once. */
  std::vector<Entry> props;
  std::vector<Entry> style;
  /** A static raw text, or the static inline text of an element. */
  std::string text;
};

/** The static part of a folded tree, defined once per runtime and expanded natively for every instance. */
struct Template {
  std::vector<TemplateNode> nodes;
};

/** What the reader needs to parse the props of components that have a descriptor of their own. */
struct CompatNode {
  const ComponentDescriptor* descriptor{nullptr};
  std::shared_ptr<const Props> props;
};
/**
 * Everything `DEFINE_*` defines, for the life of the runtime. Only the JS thread
 * reads or changes the tables; a decoded commit carries pointers into them, which
 * stay valid because nothing is ever removed (a deque does not move its elements).
 */
class Tables {
 public:
  Tables() {
    keys.emplace_back(); // index 0 is unused
    types.emplace_back();
    strings.emplace_back();
    styles.resize(kMaxStyles + 1);
    templates.emplace_back(); // index 0 is unused
  }
  std::deque<std::string> keys;
  /** `keys[i]`'s process-wide id. */
  std::vector<LoomPropKey> propKeys{0};
  std::deque<TypeInfo> types;
  std::deque<std::string> strings;
  /** `strings[i]` as a shared value: a string prop costs no allocation per commit. */
  std::deque<LoomValue> stringValues{LoomValue()};
  /** Null until defined. Indexed by style ID. */
  std::vector<std::unique_ptr<const StyleDefinition>> styles;
  /** Indexed by template ID; index 0 is unused. */
  std::vector<std::unique_ptr<const Template>> templates;
  /** Indexed by the channel ID JS defined; each is the registry index of the library channel, or -1. Index 0 is unused. */
  std::vector<int32_t> channels{-1};
  /** The props last parsed for each node of a component with a descriptor of its own. JS thread only. */
  std::unordered_map<Tag, CompatNode> compatNodes;
  /** Tags the renderer dropped: filled by whoever applies a commit, drained by the JS thread. */
  std::mutex droppedMutex;
  std::vector<Tag> dropped;
};

struct CompatContext {
  LoomCompat* compat{nullptr};
  std::function<const ComponentDescriptor*(const std::shared_ptr<const std::string>&)> descriptorFor;
  /** JS thread only. */
  std::unordered_map<Tag, CompatNode>* nodes{nullptr};
};

/** A decoded op. Entries live in `Commit::entries`, referenced by range. */
struct Op {
  Opcode code{Opcode::Create};
  Tag tag{0};
  Tag a{0}; // Append / Insert / Remove: the child; Insert: also `b`; Create / CreateText: the parent to append to, or 0
  Tag b{0};
  uint32_t typeId{0};
  /** The type's name, resolved by the reader. */
  std::shared_ptr<const std::string> typeName;
  uint64_t identity{0};
  InstanceHandle::Shared handle;
  /** A component with a descriptor of its own: its props, parsed from the JS values on the JS thread (see LoomCompat.h). */
  std::shared_ptr<const Props> compatProps;
  std::string text;
  /** A `Create` of a text view carries its single raw-text child (tag + 2) in `text`. */
  bool inlineText{false};
  uint64_t textIdentity{0};
  uint32_t propsBegin{0};
  uint32_t propsCount{0};
  /** The style section's entries; -1 when the style is unchanged. */
  int32_t styleCount{-1};
  /** The style section is a delta: only the changed keys, to apply to the node's baseline style. */
  bool styleDelta{false};
  uint32_t styleBegin{0};
};

struct Commit {
  SurfaceId surface{0};
  std::vector<Op> ops;
  /** Channel messages, in the order JS wrote them, with the registry index of their channel. Applied with the list ops. */
  std::vector<std::pair<int32_t, loom::ChannelMessage>> channelOps;
  std::vector<Entry> entries;
  /** The commit creates or changes text, so applying it may measure text. */
  bool hasText{false};
  /** How many keys were defined when the commit was read: sizes the style scratch arrays. */
  uint32_t keyCount{0};
  /** Any prop in the commit is one the text pipeline reads. */
  bool unsafeTextProps{false};
};

/** Per-commit numbers for profiling. Filled only when profiling is on. */
struct Stats {
  uint32_t defsSlots{0};
  uint32_t opsSlots{0};
  uint32_t sideEntries{0};
  uint32_t opsByCode[OpcodeCount]{};
  double readMs{0};
  double applyMs{0};
  // Worker side, stages of the apply (profiling only): the props, the node, an update, child edits, the final commit (prepare, layout, mount).
  double createPropsMs{0};
  double createNodeMs{0};
  double updateMs{0};
  double childrenMs{0};
  double commitMs{0};
  double submitMs{0}; // JS thread: handing the job to the worker (or running it inline)
  double rendererMs{0}; // JS thread: until the surface's renderer is found or created
  double executorMs{0}; // JS thread: resolving the UI executor
  double entryMs{0}; // JS thread: from the entry to the start of the read
  double afterReadMs{0}; // JS thread: from the end of the read to the end of the call
  uint32_t nodesCreated{0};
  uint32_t nodesUpdated{0};
  uint32_t nodesRemoved{0};
};

} // namespace facebook::react::loom_commit
#endif // LOOM_RENDERER
