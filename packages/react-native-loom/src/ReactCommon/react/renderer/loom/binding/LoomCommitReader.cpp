/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomCommitReader.h"
#include "../core/LoomLibraries.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

#include "../core/LoomRendererInternals.h"
#include <glog/logging.h>
#include <jsi/JSIDynamic.h>

#include "../worker/LoomWorkerProfile.h"
#include "LoomCommitProfile.h"

#if LOOM_RENDERER
namespace facebook::react::loom_commit {
namespace {

struct Reader {
  jsi::Runtime& runtime;
  Tables& tables;
  const jsi::Array& side;
  const size_t sideSize;
  const double* cursor;
  const double* end;
  Commit& commit;
  uint64_t& nextIdentity;
  CompatContext* compatContext;
  /** The last `paint` value read in this commit: views that share one program object convert it once. */
  /** The last object a library prop carried and its conversion: the same object again skips converting it. */
  std::optional<jsi::Object> lastLibraryObject;
  LoomValue lastLibraryValue;

  [[noreturn]] void fail(const char* message) const {
    throw std::runtime_error(std::string("loomCommit: ") + message);
  }

  void need(size_t slots) const {
    if (static_cast<size_t>(end - cursor) < slots) {
      fail("the buffer ends inside an op");
    }
  }

  double next() {
    return *cursor++;
  }

  int64_t nextInteger() {
    return static_cast<int64_t>(next());
  }

  jsi::Value sideValue(double index) {
    if (index < 0 || index >= static_cast<double>(sideSize)) {
      fail("a side index is out of range");
    }
    return side.getValueAtIndex(runtime, static_cast<size_t>(index));
  }

  std::string sideString(double index) {
    auto value = sideValue(index);
    if (!value.isString()) {
      fail("a side entry is not a string");
    }
    return value.getString(runtime).utf8(runtime);
  }

  /** An entry's value as the JS value a descriptor parses. A registered style's entries have no live `side` index. */
  jsi::Value entryValue(const Entry& entry, bool inDefinition) {
    switch (entry.kind) {
      case Kind::Number:
        return jsi::Value(entry.number);
      case Kind::True:
        return jsi::Value(true);
      case Kind::False:
        return jsi::Value(false);
      case Kind::String:
        return jsi::String::createFromUtf8(runtime, *entry.text);
      case Kind::Side:
        // A registered style's or template's entry has no live `side` index.
        return inDefinition ? jsi::valueFromDynamic(runtime, entry.value.toDynamic())
                            : sideValue(entry.number);
      default:
        return jsi::Value::null();
    }
  }

  void setProp(jsi::Object& object, const Entry& entry, bool inDefinition) {
    object.setProperty(runtime, entry.name->c_str(), entryValue(entry, inDefinition));
  }

  /** Parses the props of a component with a descriptor of its own, from the same JS values React gave, as Fabric does. */
  std::shared_ptr<const Props> parseCompatProps(
      const Op& op,
      const ComponentDescriptor& descriptor,
      const std::shared_ptr<const Props>& previous) {
    LOOM_TRACE("loomCommit.read.boundary");
    try {
      jsi::Object object(runtime);
      for (uint32_t i = 0; i < op.propsCount; i++) {
        setProp(object, commit.entries[op.propsBegin + i], false);
      }
      for (int32_t i = 0; i < op.styleCount; i++) {
        const auto& entry = commit.entries[op.styleBegin + i];
        if (entry.kind == Kind::StyleRef) {
          if (const auto* definition = entry.style) {
            for (const auto& inner : definition->entries) {
              setProp(object, inner, true);
            }
          }
        } else {
          setProp(object, entry, false);
        }
      }
      PropsParserContext context{commit.surface, compatContext->compat->contextContainer()};
      return descriptor.cloneProps(context, previous, RawProps(runtime, jsi::Value(runtime, object)));
    } catch (const std::exception& error) {
      LOG(ERROR) << "Loom compat: cannot parse props: " << error.what();
      return nullptr;
    }
  }

  /** Looks the IDs of an entry up in the tables, so the apply step never reads them. */
  void resolve(Entry& entry) const {
    if (entry.kind == Kind::StyleRef) {
      const auto id = static_cast<size_t>(entry.number);
      entry.style = id > 0 && id <= kMaxStyles ? tables.styles[id].get() : nullptr;
      return;
    }
    if (entry.key < tables.keys.size()) {
      entry.name = &tables.keys[entry.key];
      entry.propKey = tables.propKeys[entry.key];
    }
    if (entry.kind == Kind::String) {
      const auto id = static_cast<size_t>(entry.number);
      entry.text = id < tables.strings.size() ? &tables.strings[id] : nullptr;
      if (entry.text != nullptr) {
        entry.value = tables.stringValues[id];
      }
    }
  }

  /** `count` entries, each `keyId * 8 + kind` and a value. */
  void readEntries(size_t count, std::vector<Entry>& into) {
    need(count * 2);
    for (size_t i = 0; i < count; i++) {
      const auto slot = static_cast<uint64_t>(next());
      const double value = next();
      auto& entry = into.emplace_back();
      entry.key = static_cast<uint32_t>(slot >> 3);
      entry.kind = static_cast<Kind>(slot & 7);
      entry.number = value;
      resolve(entry);
      if (entry.kind == Kind::Side) {
        jsi::Value js = sideValue(value);
        if (js.isObject() && LoomPropKeys::has(entry.propKey, kLoomKeyLibrary)) {
          if (lastLibraryObject && jsi::Object::strictEquals(runtime, js.getObject(runtime), *lastLibraryObject)) {
            entry.value = lastLibraryValue;
          } else {
            entry.value = LoomValue::fromJsi(runtime, js, false);
            lastLibraryObject = js.getObject(runtime);
            lastLibraryValue = entry.value;
          }
        } else {
          entry.value = LoomValue::fromJsi(runtime, js, entry.propKey == LoomKey::Transform);
        }
      }
    }
  }

  /** A props block: the prop entries, then the style section. */
  void readPropsBlock(Op& op) {
    need(1);
    const auto propCount = static_cast<size_t>(nextInteger());
    op.propsBegin = static_cast<uint32_t>(commit.entries.size());
    op.propsCount = static_cast<uint32_t>(propCount);
    readEntries(propCount, commit.entries);
    need(1);
    op.styleCount = static_cast<int32_t>(nextInteger());
    if (op.styleCount <= -2) {
      // A style delta: `-(count + 2)` in the count slot, then `count` entries.
      op.styleDelta = true;
      op.styleCount = -op.styleCount - 2;
    }
    op.styleBegin = static_cast<uint32_t>(commit.entries.size());
    if (op.styleCount > 0) {
      readEntries(static_cast<size_t>(op.styleCount), commit.entries);
    }
  }
};

using Handler = void (*)(Reader&);

// --- Definitions -----------------------------------------------------------

void defineKey(Reader& r) {
  r.need(2);
  const auto id = static_cast<size_t>(r.next());
  auto name = r.sideString(r.next());
  if (id == r.tables.keys.size()) {
    r.tables.propKeys.push_back(LoomPropKeys::idOf(name));
    r.tables.keys.push_back(std::move(name));
  } else if (id > r.tables.keys.size()) {
    r.fail("a key is defined out of order");
  }
}

void defineType(Reader& r) {
  r.need(2);
  const auto id = static_cast<size_t>(r.next());
  auto name = std::make_shared<const std::string>(r.sideString(r.next()));
  if (id == r.tables.types.size()) {
    TypeInfo info;
    info.roles = LoomPlatformTraits::current().components.classify(*name);
    info.name = std::move(name);
    r.tables.types.push_back(std::move(info));
  } else if (id > r.tables.types.size()) {
    r.fail("a type is defined out of order");
  }
}

void defineString(Reader& r) {
  r.need(2);
  const auto id = static_cast<size_t>(r.next());
  auto text = r.sideString(r.next());
  if (id == r.tables.strings.size()) {
    if (id > kMaxStrings) {
      r.fail("the string table is full");
    }
    r.tables.stringValues.emplace_back(text);
    r.tables.strings.push_back(std::move(text));
  } else if (id > r.tables.strings.size()) {
    r.fail("a string is defined out of order");
  }
}

void defineStyle(Reader& r) {
  r.need(2);
  const auto id = static_cast<size_t>(r.next());
  const auto count = static_cast<size_t>(r.next());
  if (id == 0 || id > kMaxStyles) {
    r.fail("a style ID is out of range");
  }
  auto style = std::make_unique<StyleDefinition>();
  r.readEntries(count, style->entries);
  compileStyle(*style);
  if (r.tables.styles[id] == nullptr) {
    r.tables.styles[id] = std::move(style);
  }
}

/**
 * `[15, id, nodeCount, node...]`, each node in preorder: its kind, then
 *  - an element: `typeId, parentIndex, handleSource, flags, propCount, entries..., styleCount, entries..., text`
 *    (text: a side index for a static inline text, or -1);
 *  - a raw text: `parentIndex, flags, text` (a side index, or -1 when each instance sends it);
 *  - a skipped node (a hole, or the inline text child of an element): nothing.
 * Entries are converted here, once: a template outlives the commit whose side array defined it.
 */
void defineTemplate(Reader& r) {
  r.need(2);
  const auto id = static_cast<size_t>(r.next());
  const auto count = static_cast<size_t>(r.next());
  auto made = std::make_unique<Template>();
  made->nodes.resize(count);
  for (size_t i = 0; i < count; i++) {
    auto& node = made->nodes[i];
    r.need(1);
    node.kind = static_cast<TemplateNode::Kind>(r.nextInteger());
    if (node.kind == TemplateNode::Element) {
      r.need(5);
      node.typeId = static_cast<uint32_t>(r.nextInteger());
      node.parentIndex = static_cast<int32_t>(r.nextInteger());
      node.handleSource = static_cast<int32_t>(r.nextInteger());
      node.flags = static_cast<uint32_t>(r.nextInteger());
      if (node.typeId == 0 || node.typeId >= r.tables.types.size()) {
        r.fail("a template uses a type before it is defined");
      }
      if (node.handleSource < 0 || static_cast<size_t>(node.handleSource) > i) {
        r.fail("a template node takes its handle from a later node");
      }
      r.readEntries(static_cast<size_t>(r.nextInteger()), node.props);
      r.need(1);
      r.readEntries(static_cast<size_t>(r.nextInteger()), node.style);
      r.need(1);
      const double text = r.next();
      if (text >= 0) {
        node.text = r.sideString(text);
      }
    } else if (node.kind == TemplateNode::RawText) {
      r.need(3);
      node.parentIndex = static_cast<int32_t>(r.nextInteger());
      node.flags = static_cast<uint32_t>(r.nextInteger());
      const double text = r.next();
      if (text >= 0) {
        node.text = r.sideString(text);
      }
    } else if (node.kind != TemplateNode::Skip) {
      r.fail("a template node has an unknown kind");
    }
    if (node.kind != TemplateNode::Skip && (node.parentIndex >= static_cast<int32_t>(i) || (i > 0 && node.parentIndex < 0))) {
      r.fail("a template node's parent does not come before it");
    }
  }
  if (id == r.tables.templates.size()) {
    r.tables.templates.push_back(std::move(made));
  } else if (id > r.tables.templates.size()) {
    r.fail("a template is defined out of order");
  }
}

// --- Ops -------------------------------------------------------------------

Op& newOp(Reader& r, Opcode code) {
  r.commit.ops.emplace_back();
  auto& op = r.commit.ops.back();
  op.code = code;
  return op;
}

/** What every `Create` gets once its tag, type, handle, text and props are read: identities, type, compat props. */
void finishCreate(Reader& r, Op& op) {
  op.identity = ++r.nextIdentity;
  if (op.inlineText) {
    op.textIdentity = ++r.nextIdentity;
    r.commit.hasText = true;
  }
  auto& typeInfo = r.tables.types[op.typeId];
  op.typeName = typeInfo.name;
  const auto& roles = typeInfo.roles;
  r.commit.hasText = r.commit.hasText || roles.carriesText();
  if (r.compatContext != nullptr && r.compatContext->compat != nullptr) {
    if (!typeInfo.compatDescriptorResolved) {
      typeInfo.compatDescriptor = r.compatContext->descriptorFor(typeInfo.name);
      typeInfo.compatDescriptorResolved = true;
    }
    if (const auto* descriptor = typeInfo.compatDescriptor) {
      op.compatProps = r.parseCompatProps(op, *descriptor, nullptr);
      (*r.compatContext->nodes)[op.tag] = {descriptor, op.compatProps};
    }
  }
}

void createOp(Reader& r) {
  r.need(3);
  auto& op = newOp(r, Opcode::Create);
  op.tag = static_cast<Tag>(r.nextInteger());
  // The type word is `typeId * 4 + flags`: bit 0, the parent follows the handle; bit 1, so does an inline raw text.
  const auto typeWord = r.nextInteger();
  op.typeId = static_cast<uint32_t>(typeWord >> 2);
  const bool hasParent = (typeWord & 1) != 0;
  const bool hasText = (typeWord & 2) != 0;
  const auto handleIndex = r.next();
  if (op.typeId == 0 || op.typeId >= r.tables.types.size()) {
    r.fail("a type is used before it is defined");
  }
  if (hasParent) {
    r.need(1);
    op.a = static_cast<Tag>(r.nextInteger());
  }
  if (hasText) {
    r.need(1);
    op.text = r.sideString(r.next());
    op.inlineText = true;
  }
  auto fiber = r.sideValue(handleIndex);
  if (!fiber.isNull() && !fiber.isUndefined()) {
    op.handle = std::make_shared<InstanceHandle>(r.runtime, fiber, op.tag);
  }
  r.readPropsBlock(op);
  finishCreate(r, op);
}

void createTextOp(Reader& r) {
  r.need(2);
  auto& op = newOp(r, Opcode::CreateText);
  op.tag = static_cast<Tag>(r.nextInteger());
  // `textIndex * 2 + hasParent`, then the parent when there is one.
  const auto word = r.nextInteger();
  op.text = r.sideString(static_cast<double>(word >> 1));
  if ((word & 1) != 0) {
    r.need(1);
    op.a = static_cast<Tag>(r.nextInteger());
  }
  op.identity = ++r.nextIdentity;
  r.commit.hasText = true;
}

void updateOp(Reader& r) {
  r.need(1);
  auto& op = newOp(r, Opcode::Update);
  op.tag = static_cast<Tag>(r.nextInteger());
  r.readPropsBlock(op);
  if (r.compatContext != nullptr && r.compatContext->compat != nullptr) {
    auto node = r.compatContext->nodes->find(op.tag);
    if (node != r.compatContext->nodes->end()) {
      op.compatProps = r.parseCompatProps(op, *node->second.descriptor, node->second.props);
      node->second.props = op.compatProps;
    }
  }
}

void textOp(Reader& r) {
  r.need(2);
  auto& op = newOp(r, Opcode::Text);
  op.tag = static_cast<Tag>(r.nextInteger());
  op.text = r.sideString(r.next());
  r.commit.hasText = true;
}

void appendOp(Reader& r) {
  r.need(2);
  auto& op = newOp(r, Opcode::Append);
  op.tag = static_cast<Tag>(r.nextInteger());
  op.a = static_cast<Tag>(r.nextInteger());
}

void insertOp(Reader& r) {
  r.need(3);
  auto& op = newOp(r, Opcode::Insert);
  op.tag = static_cast<Tag>(r.nextInteger());
  op.a = static_cast<Tag>(r.nextInteger());
  op.b = static_cast<Tag>(r.nextInteger());
}

void removeOp(Reader& r) {
  r.need(2);
  auto& op = newOp(r, Opcode::Remove);
  op.tag = static_cast<Tag>(r.nextInteger());
  op.a = static_cast<Tag>(r.nextInteger());
}

void hideOp(Reader& r) {
  r.need(1);
  newOp(r, Opcode::Hide).tag = static_cast<Tag>(r.nextInteger());
}

void unhideOp(Reader& r) {
  r.need(1);
  newOp(r, Opcode::Unhide).tag = static_cast<Tag>(r.nextInteger());
}

/**
 * `[16, templateId, baseTag, parentTag, rootHandle, ...]`: one instance of a template, expanded here into the
 * `Create` / `CreateText` ops of its nodes (node `i` has the tag `baseTag + 2 * i`, linked to its parent; the root is
 * linked to `parentTag` unless it is 0). Then, per node in preorder, only what the instance sends: an element's own
 * handle, its props (the whole block, or entries added to the static ones, the root's cloned ones when the id carries
 * `kInstantiateRootExtras`, and the style section), its inline text;
 * a raw text's text. The static rest comes from the template.
 */
void instantiateOp(Reader& r) {
  r.need(4);
  const auto idWord = static_cast<uint32_t>(r.next());
  const bool rootExtras = (idWord & kInstantiateRootExtras) != 0;
  const auto id = static_cast<size_t>(idWord & ~kInstantiateRootExtras);
  const auto base = static_cast<Tag>(r.nextInteger());
  const auto parentTag = static_cast<Tag>(r.nextInteger());
  const double rootHandle = r.next();
  if (id == 0 || id >= r.tables.templates.size() || r.tables.templates[id] == nullptr) {
    r.fail("an instance of a template that is not defined");
  }
  const auto& nodes = r.tables.templates[id]->nodes;
  // The handle values the instance sent: the root's, then those of nodes with their own.
  std::vector<jsi::Value> handles(nodes.size());
  handles[0] = r.sideValue(rootHandle);
  auto& entries = r.commit.entries;
  for (size_t i = 0; i < nodes.size(); i++) {
    const auto& node = nodes[i];
    const Tag tag = base + 2 * static_cast<Tag>(i);
    const Tag parent = i == 0 ? parentTag : base + 2 * static_cast<Tag>(node.parentIndex);
    if (node.kind == TemplateNode::Skip) {
      continue;
    }
    if (node.kind == TemplateNode::RawText) {
      std::string text = (node.flags & TemplateDynamicText) != 0 ? (r.need(1), r.sideString(r.next())) : node.text;
      auto& op = newOp(r, Opcode::CreateText);
      op.tag = tag;
      op.a = parent;
      op.text = std::move(text);
      op.identity = ++r.nextIdentity;
      r.commit.hasText = true;
      continue;
    }
    if (i > 0 && (node.flags & TemplateOwnHandle) != 0) {
      r.need(1);
      handles[i] = r.sideValue(r.next());
    }
    auto& op = newOp(r, Opcode::Create);
    op.tag = tag;
    op.typeId = node.typeId;
    op.a = parent;
    const auto& fiber = handles[static_cast<size_t>(node.handleSource)];
    if (!fiber.isNull() && !fiber.isUndefined()) {
      op.handle = std::make_shared<InstanceHandle>(r.runtime, fiber, tag);
    }
    if ((node.flags & TemplateFullProps) != 0) {
      r.readPropsBlock(op);
    } else {
      op.propsBegin = static_cast<uint32_t>(entries.size());
      entries.insert(entries.end(), node.props.begin(), node.props.end());
      if ((node.flags & TemplateDynamicProps) != 0) {
        r.need(1);
        r.readEntries(static_cast<size_t>(r.nextInteger()), entries);
      }
      if (i == 0 && rootExtras) {
        r.need(1);
        r.readEntries(static_cast<size_t>(r.nextInteger()), entries);
      }
      op.propsCount = static_cast<uint32_t>(entries.size() - op.propsBegin);
      op.styleBegin = static_cast<uint32_t>(entries.size());
      if ((node.flags & TemplateStyleDynamic) != 0) {
        r.need(1);
        const auto styleCount = r.nextInteger();
        if (styleCount < 0) {
          r.fail("an instance's style section has no count");
        }
        r.readEntries(static_cast<size_t>(styleCount), entries);
      } else {
        entries.insert(entries.end(), node.style.begin(), node.style.end());
      }
      op.styleCount = static_cast<int32_t>(entries.size() - op.styleBegin);
    }
    if ((node.flags & TemplateInline) != 0) {
      op.inlineText = true;
      if ((node.flags & TemplateDynamicText) != 0) {
        r.need(1);
        op.text = r.sideString(r.next());
      } else {
        op.text = node.text;
      }
    }
    finishCreate(r, op);
  }
}

/** `[op, tag, handle side index]`: hydration adopts a replayed node. */
void adoptOp(Reader& r) {
  r.need(2);
  auto& op = newOp(r, Opcode::Adopt);
  op.tag = static_cast<Tag>(r.nextInteger());
  // The adopted node is a JS-owned node from here on: it gets an identity like a created one, so
  // node handles (loomNode) and native props find it.
  op.identity = ++r.nextIdentity;
  auto fiber = r.sideValue(r.next());
  if (!fiber.isNull() && !fiber.isUndefined()) {
    op.handle = std::make_shared<InstanceHandle>(r.runtime, fiber, op.tag);
  }
}

// --- Channels ------------------------------------------------------------------------------------------------

void defineChannel(Reader& r) {
  r.need(2);
  const auto id = static_cast<size_t>(r.next());
  const auto name = r.sideString(r.next());
  if (id == r.tables.channels.size()) {
    r.tables.channels.push_back(LoomLibraries::channelIndex(name));
  } else if (id > r.tables.channels.size()) {
    r.fail("a channel is defined out of order");
  }
}

void channelOp(Reader& r) {
  r.need(3);
  const auto channel = static_cast<size_t>(r.nextInteger());
  auto& [index, message] = r.commit.channelOps.emplace_back();
  index = channel < r.tables.channels.size() ? r.tables.channels[channel] : -1;
  message.tag = static_cast<Tag>(r.nextInteger());
  const auto wordCount = static_cast<size_t>(r.nextInteger());
  r.need(wordCount + 1);
  message.words.reserve(wordCount);
  for (size_t i = 0; i < wordCount; i++) {
    message.words.push_back(r.next());
  }
  const auto valueCount = static_cast<size_t>(r.nextInteger());
  r.need(valueCount);
  message.values.reserve(valueCount);
  for (size_t i = 0; i < valueCount; i++) {
    auto value = r.sideValue(r.next());
    message.values.push_back(
        value.isUndefined() ? loom::PropValue() : loom::PropValue(LoomValue::fromJsi(r.runtime, std::move(value))));
  }
}

// One table for every opcode. A definition op in the ops region and an unknown one are rejected.
constexpr Handler kOpHandlers[OpcodeCount] = {
    nullptr, // 0
    nullptr, // DefineKey: only in `defs`
    nullptr, // DefineType
    nullptr, // DefineString
    nullptr, // DefineStyle
    createOp,
    createTextOp,
    updateOp,
    textOp,
    appendOp,
    insertOp,
    removeOp,
    hideOp,
    unhideOp,
    adoptOp,
    nullptr, // DefineTemplate: only in `defs`
    instantiateOp,
    nullptr, // DefineChannel: only in `defs`
    channelOp,
};

constexpr Handler kDefinitionHandlers[OpcodeCount] = {
    nullptr,
    defineKey,
    defineType,
    defineString,
    defineStyle,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, // 5 to 14: ops
    defineTemplate,
    nullptr, // Instantiate: an op
    defineChannel,
    nullptr, // Channel: an op
};

} // namespace

Commit readCommit(
    jsi::Runtime& runtime,
    Tables& tables,
    SurfaceId surface,
    const double* defs,
    size_t defsLength,
    const double* ops,
    size_t opsLength,
    const jsi::Array& side,
    uint64_t& nextIdentity,
    Stats* stats,
    CompatContext* compat) {
  LOOM_TRACE("loomCommit.read");
  Commit commit;
  commit.surface = surface;
  commit.ops.reserve(opsLength / 4 + 1);
  // Growth is geometric from here: a reserve per op would reallocate the whole vector every time.
  commit.entries.reserve(opsLength / 3 + 16);
  Reader reader{runtime, tables, side, side.size(runtime), defs, defs + defsLength, commit, nextIdentity, compat};

  {
    LOOM_TRACE("loomCommit.read.definitions");
    while (reader.cursor < reader.end) {
      const auto code = static_cast<size_t>(*reader.cursor++);
      if (code >= OpcodeCount || kDefinitionHandlers[code] == nullptr) {
        reader.fail("an op other than a definition in the definitions");
      }
      kDefinitionHandlers[code](reader);
    }
  }
  commit.keyCount = static_cast<uint32_t>(tables.keys.size());
  reader.cursor = ops;
  reader.end = ops + opsLength;
  {
    LOOM_TRACE("loomCommit.read.ops");
    while (reader.cursor < reader.end) {
      const auto code = static_cast<size_t>(*reader.cursor++);
      if (code >= OpcodeCount || kOpHandlers[code] == nullptr) {
        const auto at = static_cast<long>(reader.cursor - 1 - ops);
        std::string around;
        for (long i = std::max(0L, at - 24); i < std::min<long>(static_cast<long>(opsLength), at + 8); i++) {
          around += (i == at ? " [" : " ") + std::to_string(ops[i]) + (i == at ? "]" : "");
        }
        reader.fail(("an unknown, reserved or misplaced opcode " + std::to_string(code) + " at slot " +
                     std::to_string(at) + " of " + std::to_string(opsLength) + " after" + around).c_str());
      }
      kOpHandlers[code](reader);
      if (stats != nullptr) {
        ++stats->opsByCode[code];
      }
    }
  }
  if (stats != nullptr) {
    stats->defsSlots = static_cast<uint32_t>(defsLength);
    stats->opsSlots = static_cast<uint32_t>(opsLength);
    stats->sideEntries = static_cast<uint32_t>(reader.sideSize);
  }
  return commit;
}

} // namespace facebook::react::loom_commit
#endif // LOOM_RENDERER
