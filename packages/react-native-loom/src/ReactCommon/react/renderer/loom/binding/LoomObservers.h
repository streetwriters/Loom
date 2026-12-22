/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <ReactCommon/CallInvoker.h>
#include <ReactCommon/TurboModule.h>

#include <memory>
#include <string>

#if LOOM_RENDERER
namespace facebook::react {

/** The native module `name` when it is one of the three observer modules, else null. */
std::shared_ptr<TurboModule> loomObserverModule(
    const std::string& name,
    const std::shared_ptr<CallInvoker>& jsInvoker);

} // namespace facebook::react
#endif // LOOM_RENDERER
