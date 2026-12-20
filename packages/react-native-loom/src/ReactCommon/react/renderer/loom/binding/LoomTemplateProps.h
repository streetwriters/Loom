/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <stdexcept>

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
    source.need(1);
    source.readEntries(static_cast<size_t>(source.nextInteger()), entries);
  }
  if (rootExtras) {
    source.need(1);
    source.readEntries(static_cast<size_t>(source.nextInteger()), entries);
  }
  op.propsCount = static_cast<uint32_t>(entries.size() - op.propsBegin);
  op.styleBegin = static_cast<uint32_t>(entries.size());
  if ((node.flags & TemplateStyleDynamic) != 0) {
    source.need(1);
    const auto styleCount = source.nextInteger();
    if (styleCount < 0) {
      throw std::runtime_error("loomCommit: an instance's style section has no count");
    }
    source.readEntries(static_cast<size_t>(styleCount), entries);
  } else {
    entries.insert(entries.end(), node.style.begin(), node.style.end());
  }
  op.styleCount = static_cast<int32_t>(entries.size() - op.styleBegin);
}

} // namespace facebook::react::loom_commit
