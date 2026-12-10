/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include <react/loom/LoomExtensions.h>

#include <glog/logging.h>

#include <variant>

#include "../core/LoomMountHooks.h"
#include "LoomTransitions.h"
#include "LoomViewTransitions.h"

namespace facebook::react {

namespace {

namespace loom = facebook::react::loom;

std::shared_ptr<LoomTransitions> transitionsOf(LoomMountHost& host) {
  return host.slot<LoomTransitions>("transitions", [&host] {
    LoomTransitions::Host transitionsHost;
    transitionsHost.applyBatch = host.applyBatch;
    transitionsHost.applyPaint = host.applyViewProps;
    transitionsHost.applyText = host.applyTextProps;
    transitionsHost.isSurfaceActive = host.isSurfaceActive;
    return std::make_shared<LoomTransitions>(std::move(transitionsHost));
  });
}

/** `<ViewTransition>`: the old views, captured before the batch that changes them mounts. */
struct BatchToken {
  std::shared_ptr<LoomViewTransitions::Pending> viewTransition;
};

std::vector<LoomViewTransitions::Entry> entriesOf(const loom::PropValue& list) {
  std::vector<LoomViewTransitions::Entry> entries;
  const auto dynamic = list.toDynamic();
  if (!dynamic.isArray()) {
    return entries;
  }
  entries.reserve(dynamic.size());
  for (const auto& item : dynamic) {
    if (!item.isArray() || item.size() < 3) {
      continue;
    }
    LoomViewTransitions::Entry entry;
    entry.name = item[0].asString();
    entry.tag = static_cast<Tag>(item[1].asInt());
    if (item[2].isString()) {
      entry.className = item[2].asString();
    }
    if (item.size() > 3 && item[3].isArray() && item[3].size() == 6) {
      const auto& values = item[3];
      entry.duration = values[0].asDouble() / 1000.0;
      entry.delay = values[1].asDouble() / 1000.0;
      for (size_t k = 0; k < 4; k++) {
        entry.easing[k] = values[2 + k].asDouble();
      }
    }
    entries.push_back(std::move(entry));
  }
  return entries;
}

} // namespace

void loomRegisterTransitions() {
  LoomMountHooks::Hooks hooks;
  hooks.before = [](LoomMountHost& host,
                    SurfaceId surface,
                    LoomMountBatch& batch,
                    const LoomLayoutAnimationGeometry* geometry) -> std::shared_ptr<void> {
    std::shared_ptr<BatchToken> token;
    if (LoomViewTransitions::armed() && !batch.animationFrame) {
      std::vector<Tag> tags;
      for (const auto& operation : batch.operations) {
        std::visit(
            [&](const auto& op) {
              using T = std::decay_t<decltype(op)>;
              if constexpr (
                  std::is_same_v<T, DirectCreateOperation> || std::is_same_v<T, DirectDeleteOperation> ||
                  std::is_same_v<T, DirectLayoutOperation> || std::is_same_v<T, DirectRemoveOperation> ||
                  std::is_same_v<T, DirectInsertOperation> || std::is_same_v<T, DirectUpdatePropsOperation>) {
                tags.push_back(op.tag);
              }
            },
            operation);
      }
      token = std::make_shared<BatchToken>();
      token->viewTransition = LoomViewTransitions::beforeBatch(surface, tags);
    }
    // `transition` styles: one key lookup per batch until a view uses one.
    if (geometry != nullptr && (LoomTransitions::used() || loomNextLayoutAnimationArmed().load(std::memory_order_relaxed))) {
      transitionsOf(host)->processBatch(surface, batch, *geometry);
    }
    return token;
  };
  hooks.after = [](const std::shared_ptr<void>& token) {
    if (token == nullptr) {
      return;
    }
    if (const auto& pending = std::static_pointer_cast<BatchToken>(token)->viewTransition; pending != nullptr) {
      LoomViewTransitions::afterBatch(pending);
    }
  };
  hooks.rewriteTextProps = [](LoomMountHost& host,
                              SurfaceId surface,
                              Tag tag,
                              const LoomProps& current,
                              const LoomProps& patch) -> std::optional<LoomProps> {
    const auto* next = patch.get(LoomKey::Color);
    const auto* previous = current.get(LoomKey::Color);
    if (next == nullptr || previous == nullptr || !next->isNumber() || !previous->isNumber() || *next == *previous) {
      return std::nullopt;
    }
    static const auto transitionKey = LoomPropKeys::idOf("transition");
    const auto* transition = patch.get(transitionKey);
    if (transition == nullptr) {
      transition = current.get(transitionKey);
    }
    if (transition == nullptr || transition->isNull()) {
      return std::nullopt;
    }
    auto shown = transitionsOf(host)->textColor(surface, tag, *previous, *next, *transition);
    if (!shown) {
      return std::nullopt;
    }
    LoomProps rewritten = patch;
    rewritten.set(LoomKey::Color, std::move(*shown));
    return rewritten;
  };
  LoomMountHooks::add(std::move(hooks));

  const auto error = loom::defineExtension("loom.transitions", [](loom::Extension& ext) {
    ext.callableFromJs("loom.transitions.beginViewTransition", [](const std::vector<loom::PropValue>& args) {
      if (args.size() < 2) {
        throw std::invalid_argument("loom.transitions.beginViewTransition: expected (surfaceId, entries)");
      }
      LoomViewTransitions::begin(static_cast<SurfaceId>(args[0].asDouble()), entriesOf(args[1]));
      return loom::PropValue();
    });
    ext.callableFromJs("loom.transitions.endViewTransition", [](const std::vector<loom::PropValue>& args) {
      if (args.size() < 2) {
        throw std::invalid_argument("loom.transitions.endViewTransition: expected (surfaceId, entries)");
      }
      LoomViewTransitions::end(static_cast<SurfaceId>(args[0].asDouble()), entriesOf(args[1]));
      return loom::PropValue();
    });
    ext.callableFromJs("loom.transitions.configureNextLayoutAnimation", [](const std::vector<loom::PropValue>& args) {
      if (args.size() < 2) {
        throw std::invalid_argument("loom.transitions.configureNextLayoutAnimation: expected (config, id)");
      }
      LoomTransitions::NextAnimation next;
      if (!LoomTransitions::parseNext(args[0].toDynamic(), next)) {
        return loom::PropValue(0.0);
      }
      const double id = args[1].asDouble();
      next.onEnd = [id]() { loom::emitToJs("loom.transitions.layoutAnimationEnded", {loom::PropValue(id)}); };
      LoomMountHooks::syncNextCommit();
      LoomTransitions::armNext(std::move(next));
      return loom::PropValue(1.0);
    });
  });
  if (!error.empty()) {
    LOG(ERROR) << "Loom transitions: " << error;
  }
}

} // namespace facebook::react
