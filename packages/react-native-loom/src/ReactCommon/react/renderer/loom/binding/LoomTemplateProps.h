/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <stdexcept>
#include <string>

#include <react/renderer/loom/binding/LoomCommitFormat.h>

namespace facebook::react::loom_commit {

/**
 * The props of one template element in an instance (LoomCommitFormat.h `TemplateFlag`): the whole block, or the
 * static entries, then what the instance adds (its dynamic entries and, for the root of an instance flagged
 * `kInstantiateRootExtras`, the props a library cloned onto it), then the style section.
 *
 * `Source` supplies the instance's words: `need(n)`, `nextInteger()`, `readEntries(count, into)` and
 * `readPropsBlock(op)`. A template parameter keeps the reader's hot path free of indirection.
 */
template <class Source>
size_t readEntryCount(Source& source, const char* what) {
  source.need(1);
  const auto count = source.nextInteger();
  if (count < 0) {
    throw std::runtime_error(std::string("loomCommit: an instance's ") + what + " has no count");
  }
  return static_cast<size_t>(count);
}

template <class Source>
void readTemplateElementProps(
    Source& source,
    const TemplateNode& node,
    bool rootExtras,
    std::vector<Entry>& entries,
    Op& op) {
  if ((node.flags & TemplateFullProps) != 0) {
    source.readPropsBlock(op);
    return;
  }
  op.propsBegin = static_cast<uint32_t>(entries.size());
  entries.insert(entries.end(), node.props.begin(), node.props.end());
  if ((node.flags & TemplateDynamicProps) != 0) {
    source.readEntries(readEntryCount(source, "dynamic entries"), entries);
  }
  if (rootExtras) {
    source.readEntries(readEntryCount(source, "cloned props"), entries);
  }
  op.propsCount = static_cast<uint32_t>(entries.size() - op.propsBegin);
  op.styleBegin = static_cast<uint32_t>(entries.size());
  if ((node.flags & TemplateStyleDynamic) != 0) {
    source.readEntries(readEntryCount(source, "style section"), entries);
  } else {
    entries.insert(entries.end(), node.style.begin(), node.style.end());
  }
  op.styleCount = static_cast<int32_t>(entries.size() - op.styleBegin);
}

} // namespace facebook::react::loom_commit
