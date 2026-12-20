/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "ComponentDescriptorRegistry.h"

#include "componentNameByReactViewName.h"

#include <react/debug/react_native_assert.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#ifndef RCT_REMOVE_LEGACY_COMPONENT_INTEROP
#include <react/renderer/components/legacyviewmanagerinterop/UnstableLegacyViewManagerAutomaticComponentDescriptor.h>
#include <react/renderer/components/legacyviewmanagerinterop/UnstableLegacyViewManagerAutomaticShadowNode.h>
#endif // RCT_REMOVE_LEGACY_COMPONENT_INTEROP
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/ShadowNodeFragment.h>
#include <utility>

namespace facebook::react {

ComponentDescriptorRegistry::ComponentDescriptorRegistry(
    ComponentDescriptorParameters parameters,
    const ComponentDescriptorProviderRegistry& providerRegistry,
    std::shared_ptr<const ContextContainer> contextContainer)
    : parameters_(std::move(parameters)),
      providerRegistry_(providerRegistry),
      contextContainer_(std::move(contextContainer)) {}

void ComponentDescriptorRegistry::add(
    const ComponentDescriptorProvider& componentDescriptorProvider) const {
  std::unique_lock lock(mutex_);
  _registryByHandle.erase(componentDescriptorProvider.handle);
  _registryByName.erase(componentDescriptorProvider.name);
  _pendingByHandle[componentDescriptorProvider.handle] =
      componentDescriptorProvider;
  _pendingByName[componentDescriptorProvider.name] =
      componentDescriptorProvider.handle;
}

const ComponentDescriptor* ComponentDescriptorRegistry::materialize(
    ComponentHandle componentHandle) const {
  ComponentDescriptorProvider componentDescriptorProvider;
  {
    std::shared_lock lock(mutex_);
    auto registered = _registryByHandle.find(componentHandle);
    if (registered != _registryByHandle.end()) {
      return registered->second.get();
    }
    auto pending = _pendingByHandle.find(componentHandle);
    if (pending == _pendingByHandle.end()) {
      return nullptr;
    }
    componentDescriptorProvider = pending->second;
  }

  auto componentDescriptor = componentDescriptorProvider.constructor(
      {.eventDispatcher = parameters_.eventDispatcher,
       .contextContainer = parameters_.contextContainer,
       .flavor = componentDescriptorProvider.flavor});
  react_native_assert(
      componentDescriptor->getComponentHandle() ==
      componentDescriptorProvider.handle);
  react_native_assert(
      componentDescriptor->getComponentName() ==
      componentDescriptorProvider.name);

  std::unique_lock lock(mutex_);
  // Another thread may have built it meanwhile; the first one stays.
  auto registered = _registryByHandle.find(componentHandle);
  if (registered != _registryByHandle.end()) {
    return registered->second.get();
  }
  auto sharedComponentDescriptor = std::shared_ptr<const ComponentDescriptor>(
      std::move(componentDescriptor));
  _registryByHandle[componentDescriptorProvider.handle] =
      sharedComponentDescriptor;
  _registryByName[componentDescriptorProvider.name] = sharedComponentDescriptor;
  _pendingByHandle.erase(componentDescriptorProvider.handle);
  _pendingByName.erase(componentDescriptorProvider.name);
  return sharedComponentDescriptor.get();
}

const ComponentDescriptor* ComponentDescriptorRegistry::materialize(
    const std::string& componentName) const {
  ComponentHandle componentHandle;
  {
    std::shared_lock lock(mutex_);
    auto registered = _registryByName.find(componentName);
    if (registered != _registryByName.end()) {
      return registered->second.get();
    }
    auto pending = _pendingByName.find(componentName);
    if (pending == _pendingByName.end()) {
      return nullptr;
    }
    componentHandle = pending->second;
  }
  return materialize(componentHandle);
}

void ComponentDescriptorRegistry::registerComponentDescriptor(
    const SharedComponentDescriptor& componentDescriptor) const {
  ComponentHandle componentHandle = componentDescriptor->getComponentHandle();
  _registryByHandle[componentHandle] = componentDescriptor;

  ComponentName componentName = componentDescriptor->getComponentName();
  _registryByName[componentName] = componentDescriptor;
}

const ComponentDescriptor& ComponentDescriptorRegistry::at(
    const std::string& componentName) const {
  auto unifiedComponentName = componentNameByReactViewName(componentName);

  if (const auto* componentDescriptor = materialize(unifiedComponentName)) {
    return *componentDescriptor;
  }
  providerRegistry_.request(unifiedComponentName.c_str());
  if (const auto* componentDescriptor = materialize(unifiedComponentName)) {
    return *componentDescriptor;
  }

  /*
   * TODO: T54849676
   * The registry should always find the component once
   * `componentDescriptorProviderRequest` registered it; the fallback below is
   * for requests that register nothing.
   */
#ifndef RCT_REMOVE_LEGACY_COMPONENT_INTEROP
  if (ReactNativeFeatureFlags::useFabricInterop()) {
    // When interop is enabled, if the component is not found we rely on
    // UnstableLegacyViewManagerAutomaticComponentDescriptor to support legacy
    // components in new architecture.
    auto componentDescriptor = std::make_shared<
        const UnstableLegacyViewManagerAutomaticComponentDescriptor>(
        parameters_, unifiedComponentName);
    std::unique_lock lock(mutex_);
    auto registered = _registryByName.find(unifiedComponentName);
    if (registered == _registryByName.end()) {
      registerComponentDescriptor(componentDescriptor);
      registered = _registryByName.find(unifiedComponentName);
    }
    return *registered->second;
  }
#endif // RCT_REMOVE_LEGACY_COMPONENT_INTEROP
  // When interop is disabled, if the component is not found we rely on
  // fallbackComponentDescriptor (default:
  // UnimplementedNativeViewComponentDescriptor).
  // UnimplementedNativeViewComponentDescriptor displays a View in debug
  // mode to alert the developer that the component is not properly
  // configured, and an empty view in release mode.
  if (_fallbackComponentDescriptor == nullptr) {
    throw std::invalid_argument(
        ("Unable to find componentDescriptor for " + unifiedComponentName)
            .c_str());
  }
  return *_fallbackComponentDescriptor.get();
}

const ComponentDescriptor* ComponentDescriptorRegistry::
    findComponentDescriptorByHandle_DO_NOT_USE_THIS_IS_BROKEN(
        ComponentHandle componentHandle) const {
  return materialize(componentHandle);
}

const ComponentDescriptor& ComponentDescriptorRegistry::at(
    ComponentHandle componentHandle) const {
  const auto* componentDescriptor = materialize(componentHandle);
  if (componentDescriptor == nullptr) {
    throw std::out_of_range("No component descriptor for this handle");
  }
  return *componentDescriptor;
}

bool ComponentDescriptorRegistry::hasComponentDescriptorAt(
    ComponentHandle componentHandle) const {
  std::shared_lock lock(mutex_);

  return _registryByHandle.find(componentHandle) != _registryByHandle.end() ||
      _pendingByHandle.find(componentHandle) != _pendingByHandle.end();
}

void ComponentDescriptorRegistry::setFallbackComponentDescriptor(
    const SharedComponentDescriptor& descriptor) {
  _fallbackComponentDescriptor = descriptor;
  std::unique_lock lock(mutex_);
  registerComponentDescriptor(descriptor);
}

ComponentDescriptor::Shared
ComponentDescriptorRegistry::getFallbackComponentDescriptor() const {
  return _fallbackComponentDescriptor;
}

} // namespace facebook::react
