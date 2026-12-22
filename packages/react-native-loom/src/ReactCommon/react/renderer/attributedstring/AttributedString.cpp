/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "AttributedString.h"

#include <react/renderer/debug/DebugStringConvertibleItem.h>
#include <react/utils/hash_combine.h>

namespace facebook::react {

using Fragment = AttributedString::Fragment;
using Fragments = AttributedString::Fragments;

#pragma mark - Fragment

std::string Fragment::AttachmentCharacter() {
  // C++20 makes char8_t a distinct type from char, and u8 string literals
  // consist of char8_t instead of char, which in turn requires std::u8string,
  // etc. Here we were assuming char was UTF-8 anyway, so just cast to that
  // (which is valid because char* is allowed to alias anything).
  return reinterpret_cast<const char*>(
      u8"\uFFFC"); // Unicode `OBJECT REPLACEMENT CHARACTER`
}

bool Fragment::isAttachment() const {
  return string == AttachmentCharacter();
}

bool Fragment::operator==(const Fragment& rhs) const {
  return std::tie(
             string,
             textAttributes,
             parentShadowView.tag,
             parentShadowView.layoutMetrics) ==
      std::tie(
             rhs.string,
             rhs.textAttributes,
             rhs.parentShadowView.tag,
             rhs.parentShadowView.layoutMetrics);
}

bool Fragment::isContentEqual(const Fragment& rhs) const {
  return std::tie(string, textAttributes) ==
      std::tie(rhs.string, rhs.textAttributes);
}

#pragma mark - AttributedString

AttributedString::AttributedString(const AttributedString& other)
    : Sealable(other),
      DebugStringConvertible(other),
      content_(shareOrCopy(other.content_)) {}

AttributedString& AttributedString::operator=(const AttributedString& other) {
  Sealable::operator=(other);
  content_ = shareOrCopy(other.content_);
  return *this;
}

std::shared_ptr<AttributedString::Content> AttributedString::shareOrCopy(
    const std::shared_ptr<Content>& content) {
  if (content == nullptr || !content->exposed) {
    return content;
  }
  auto copy = std::make_shared<Content>();
  copy->fragments = content->fragments;
  copy->baseAttributes = content->baseAttributes;
  return copy;
}

const AttributedString::Content& AttributedString::content() const {
  static const Content empty{};
  return content_ != nullptr ? *content_ : empty;
}

AttributedString::Content& AttributedString::writable() {
  if (content_ == nullptr) {
    content_ = std::make_shared<Content>();
  } else if (content_.use_count() > 1) {
    auto copy = std::make_shared<Content>();
    copy->fragments = content_->fragments;
    copy->baseAttributes = content_->baseAttributes;
    content_ = std::move(copy);
  } else {
    // Another thread may just have dropped its reference: see its writes before writing in place.
    std::atomic_thread_fence(std::memory_order_acquire);
    content_->hash.store(0, std::memory_order_relaxed);
  }
  return *content_;
}

void AttributedString::appendFragment(Fragment&& fragment) {
  ensureUnsealed();
  if (!fragment.string.empty()) {
    writable().fragments.push_back(std::move(fragment));
  }
}

void AttributedString::appendToLastFragment(const std::string& text) {
  ensureUnsealed();
  if (!isEmpty()) {
    writable().fragments.back().string += text;
  }
}

void AttributedString::prependFragment(Fragment&& fragment) {
  ensureUnsealed();
  if (!fragment.string.empty()) {
    auto& fragments = writable().fragments;
    fragments.insert(fragments.begin(), std::move(fragment));
  }
}

void AttributedString::setBaseTextAttributes(
    const TextAttributes& defaultAttributes) {
  writable().baseAttributes = defaultAttributes;
}

const Fragments& AttributedString::getFragments() const {
  return content().fragments;
}

Fragments& AttributedString::getFragments() {
  auto& content = writable();
  content.exposed = true;
  return content.fragments;
}

void AttributedString::setFragmentFrameSize(size_t index, Size size) {
  ensureUnsealed();
  if (index < content().fragments.size()) {
    writable().fragments[index].parentShadowView.layoutMetrics.frame.size = size;
  }
}

size_t AttributedString::hash() const {
  const auto& content = this->content();
  auto seed = content.exposed ? 0 : content.hash.load(std::memory_order_relaxed);
  if (seed != 0) {
    return seed;
  }
  facebook::react::hash_combine(seed, content.baseAttributes);
  for (const auto& fragment : content.fragments) {
    facebook::react::hash_combine(seed, fragment);
  }
  if (content_ != nullptr && !content.exposed) {
    content_->hash.store(seed, std::memory_order_relaxed);
  }
  return seed;
}

std::string AttributedString::getString() const {
  auto string = std::string{};
  for (const auto& fragment : getFragments()) {
    string += fragment.string;
  }
  return string;
}

const TextAttributes& AttributedString::getBaseTextAttributes() const {
  return content().baseAttributes;
}

bool AttributedString::isEmpty() const {
  return content().fragments.empty();
}

bool AttributedString::compareTextAttributesWithoutFrame(
    const AttributedString& rhs) const {
  if (content_ == rhs.content_) {
    return true;
  }
  const auto& fragments = getFragments();
  const auto& others = rhs.getFragments();
  if (fragments.size() != others.size()) {
    return false;
  }

  for (size_t i = 0; i < fragments.size(); i++) {
    if (fragments[i].textAttributes != others[i].textAttributes ||
        fragments[i].string != others[i].string) {
      return false;
    }
  }

  return true;
}

bool AttributedString::operator==(const AttributedString& rhs) const {
  return content_ == rhs.content_ ||
      std::tie(content().fragments, content().baseAttributes) ==
      std::tie(rhs.content().fragments, rhs.content().baseAttributes);
}

bool AttributedString::isContentEqual(const AttributedString& rhs) const {
  if (content_ == rhs.content_) {
    return true;
  }
  const auto& fragments = getFragments();
  const auto& others = rhs.getFragments();
  if (fragments.size() != others.size()) {
    return false;
  }

  for (size_t i = 0; i < fragments.size(); i++) {
    if (!fragments[i].isContentEqual(others[i])) {
      return false;
    }
  }

  return true;
}

#pragma mark - DebugStringConvertible

#if RN_DEBUG_STRING_CONVERTIBLE
SharedDebugStringConvertibleList AttributedString::getDebugChildren() const {
  auto list = SharedDebugStringConvertibleList{};

  for (auto&& fragment : getFragments()) {
    auto propsList =
        fragment.textAttributes.DebugStringConvertible::getDebugProps();

    list.push_back(
        std::make_shared<DebugStringConvertibleItem>(
            "Fragment",
            fragment.string,
            SharedDebugStringConvertibleList(),
            propsList));
  }

  return list;
}
#endif

} // namespace facebook::react
