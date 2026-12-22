/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/cxxstableapi/FrameworksGuard.h>

#include <atomic>
#include <memory>

#include <React/RendererCore.h>
#include <React/RendererDebug.h>
#include <React/Utils.h>
#include <react/renderer/attributedstring/TextAttributes.h>
#include <react/renderer/core/Sealable.h>
#include <react/renderer/debug/DebugStringConvertible.h>
#include <react/renderer/mounting/ShadowView.h>
#include <react/utils/hash_combine.h>

namespace facebook::react {

/*
 * Simple, cross-platform, React-specific implementation of attributed string
 * (aka spanned string).
 * `AttributedString` is basically a list of `Fragments` which have `string` and
 * `textAttributes` + `shadowNode` associated with the `string`.
 */
class AttributedString : public Sealable, public DebugStringConvertible {
 public:
  class Fragment {
   public:
    static std::string AttachmentCharacter();

    std::string string;
    TextAttributes textAttributes;
    ShadowView parentShadowView;

    /*
     * Returns true is the Fragment represents an attachment.
     * Equivalent to `string == AttachmentCharacter()`.
     */
    bool isAttachment() const;

    /*
     * Returns whether the underlying text and attributes are equal,
     * disregarding layout or other information.
     */
    bool isContentEqual(const Fragment &rhs) const;

    bool operator==(const Fragment &rhs) const;
  };

  class Range {
   public:
    int location{0};
    int length{0};
  };

  using Fragments = std::vector<Fragment>;

  /*
   * Copies share their content until one of them is written to.
   */
  AttributedString() = default;
  AttributedString(const AttributedString &other);
  AttributedString &operator=(const AttributedString &other);
  AttributedString(AttributedString &&other) noexcept = default;
  AttributedString &operator=(AttributedString &&other) noexcept = default;

  /*
   * Appends `text` to the last fragment's string. Unlike writing through `getFragments()`, the content stays shareable.
   */
  void appendToLastFragment(const std::string &text);

  /*
   * Sets the size an attachment fragment reserves. Unlike writing through `getFragments()`, the content stays shareable.
   */
  void setFragmentFrameSize(size_t index, Size size);

  /*
   * The hash `std::hash<AttributedString>` returns, computed once for each content.
   */
  size_t hash() const;

  /*
   * Appends and prepends a `fragment` to the string.
   */
  void appendFragment(Fragment &&fragment);
  void prependFragment(Fragment &&fragment);

  /*
   * Sets attributes which would apply to hypothetical text not included in the
   * AttributedString.
   */
  void setBaseTextAttributes(const TextAttributes &defaultAttributes);

  /*
   * Returns a read-only reference to a list of fragments.
   */
  const Fragments &getFragments() const;

  /*
   * Returns a reference to a list of fragments.
   */
  Fragments &getFragments();

  /*
   * Returns a string constructed from all strings in all fragments.
   */
  std::string getString() const;

  const TextAttributes &getBaseTextAttributes() const;

  /*
   * Returns `true` if the string is empty (has no any fragments).
   */
  bool isEmpty() const;

  /**
   * Compares equality of TextAttributes of all Fragments on both sides.
   */
  bool compareTextAttributesWithoutFrame(const AttributedString &rhs) const;

  bool isContentEqual(const AttributedString &rhs) const;

  bool operator==(const AttributedString &rhs) const;

#pragma mark - DebugStringConvertible

#if RN_DEBUG_STRING_CONVERTIBLE
  SharedDebugStringConvertibleList getDebugChildren() const override;
#endif

 private:
  struct Content {
    Fragments fragments;
    TextAttributes baseAttributes;
    /* 0 until computed. Atomic: several threads hash a shared content. */
    std::atomic<size_t> hash{0};
    /* A mutable reference to the fragments was handed out: such content is copied, never shared. */
    bool exposed{false};
  };

  const Content &content() const;
  /* Content of this string alone, ready to be written. */
  Content &writable();
  static std::shared_ptr<Content> shareOrCopy(const std::shared_ptr<Content> &content);

  /* Null while empty with default attributes. */
  std::shared_ptr<Content> content_;
};

} // namespace facebook::react

namespace std {
template <>
struct hash<facebook::react::AttributedString::Fragment> {
  size_t operator()(const facebook::react::AttributedString::Fragment &fragment) const
  {
    return facebook::react::hash_combine(
        fragment.string,
        fragment.textAttributes,
        fragment.parentShadowView.tag,
        fragment.parentShadowView.layoutMetrics);
  }
};

template <>
struct hash<facebook::react::AttributedString> {
  size_t operator()(const facebook::react::AttributedString &attributedString) const
  {
    return attributedString.hash();
  }
};
} // namespace std
