/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// `LayoutAnimation.configureNext` on the Loom API: a C++ TurboModule (`LoomLayoutAnimation`) that arms the next
// animation, and the mount hook that applies it to the commit that follows. React Native's own components
// (KeyboardAvoidingView) call it, so it is always installed. A batch pays one atomic load while nothing is armed.

#include <react/loom/LoomApi.h>
#include <react/renderer/loom/core/LoomFunction.h>

#include <ReactCommon/CxxTurboModuleUtils.h>
#include <ReactCommon/TurboModule.h>
#include <glog/logging.h>
#include <jsi/JSIDynamic.h>
#include <react/bridging/Function.h>

#include "LoomTransitions.h"

namespace facebook::react {

std::shared_ptr<LoomTransitions> loomTransitionsOf(const loom::MountHost& host) {
  return host.state<LoomTransitions>("transitions", [&host] {
    LoomTransitions::Host transitionsHost;
    transitionsHost.applyBatch = [host](SurfaceId surface, loom::MountBatch batch) { host.apply(surface, std::move(batch)); };
    transitionsHost.applyPaint = [host](const std::vector<std::pair<Tag, loom::Props>>& updates) {
      host.applyViewProps(updates);
    };
    transitionsHost.applyText = [host](SurfaceId surface, Tag tag, loom::Props props) {
      return host.applyTextProps(surface, tag, std::move(props));
    };
    transitionsHost.isSurfaceActive = [host](SurfaceId surface) { return host.isSurfaceActive(surface); };
    return std::make_shared<LoomTransitions>(std::move(transitionsHost));
  });
}

namespace {

/** `LoomLayoutAnimation.configureNextLayoutAnimation(config, onEnd)`: true when native takes the animation; `onEnd` runs once it ended. */
class LoomLayoutAnimationModule : public TurboModule {
 public:
  explicit LoomLayoutAnimationModule(std::shared_ptr<CallInvoker> jsInvoker)
      : TurboModule("LoomLayoutAnimation", std::move(jsInvoker)) {
    methodMap_["configureNextLayoutAnimation"] =
        MethodMetadata{2, [](jsi::Runtime& rt, TurboModule& module, const jsi::Value* args, size_t count) {
          if (count < 1) {
            return jsi::Value(false);
          }
          LoomTransitions::NextAnimation next;
          if (!LoomTransitions::parseNext(jsi::dynamicFromValue(rt, args[0]), next)) {
            return jsi::Value(false);
          }
          if (count >= 2 && args[1].isObject() && args[1].getObject(rt).isFunction(rt)) {
            auto onEnd = std::make_shared<AsyncCallback<>>(
                rt, args[1].getObject(rt).getFunction(rt), static_cast<LoomLayoutAnimationModule&>(module).jsInvoker_);
            next.onEnd = [onEnd] { onEnd->call(); };
          }
          loom::syncNextCommit();
          LoomTransitions::armNext(std::move(next));
          return jsi::Value(true);
        }};
  }
};

} // namespace

void loomRegisterLayoutAnimation() {
  registerCxxModuleToGlobalModuleMap("LoomLayoutAnimation", [](std::shared_ptr<CallInvoker> jsInvoker) {
    return std::make_shared<LoomLayoutAnimationModule>(std::move(jsInvoker));
  });
  const auto error = loom::define("loom.layoutAnimation", [](loom::Api& api) {
    api.onMount([](const loom::MountHost& host,
                   SurfaceId surface,
                   loom::MountBatch& batch,
                   const loom::MountGeometry& geometry) -> std::function<void()> {
      if (geometry.available() && loom::keepsPreviousFrames() && !batch.isAnimationFrame()) {
        loomTransitionsOf(host)->applyNextBatch(surface, batch, geometry);
        return nullptr;
      }
      if (LoomTransitions::holdsViews() && !batch.isAnimationFrame()) {
        loomTransitionsOf(host)->aroundHeld(batch);
      }
      if (geometry.available() && LoomTransitions::followsTexts()) {
        loomTransitionsOf(host)->continueTexts(surface, batch, geometry);
      }
      return nullptr;
    });
  });
  if (!error.empty()) {
    LOG(ERROR) << "Loom layout animation: " << error;
  }
}

} // namespace facebook::react
