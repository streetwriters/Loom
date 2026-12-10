/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include "LoomMountHooks.h"

#include <atomic>

namespace facebook::react {

namespace {
std::vector<LoomMountHooks::Hooks>& hooks() {
  static std::vector<LoomMountHooks::Hooks> value;
  return value;
}
std::atomic<bool> gActive{false};
std::atomic<bool> gRewritesText{false};
} // namespace

void LoomMountHooks::add(Hooks added) {
  if (added.rewriteTextProps) {
    gRewritesText.store(true, std::memory_order_relaxed);
  }
  hooks().push_back(std::move(added));
  gActive.store(true, std::memory_order_release);
}

bool LoomMountHooks::active() {
  return gActive.load(std::memory_order_relaxed);
}

bool LoomMountHooks::rewritesText() {
  return gRewritesText.load(std::memory_order_relaxed);
}

const std::vector<LoomMountHooks::Hooks>& LoomMountHooks::all() {
  return hooks();
}

void LoomMountHooks::reset() {
  hooks().clear();
  gActive.store(false, std::memory_order_relaxed);
  gRewritesText.store(false, std::memory_order_relaxed);
}

} // namespace facebook::react
