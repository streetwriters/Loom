/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/renderer/componentregistry/ComponentDescriptorProvider.h>
#include <react/renderer/components/view/ViewShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>

namespace facebook::react {

/**
 * One descriptor class for the core components Loom lays out and draws itself: a view that goes by the component's
 * name. A library that asks for the node of one gets its name, view props, events and Loom's layout.
 */
class LoomNamedComponentDescriptor final : public ConcreteComponentDescriptor<ViewShadowNode> {
 public:
  using ConcreteComponentDescriptor::ConcreteComponentDescriptor;

  ComponentName getComponentName() const override {
    return static_cast<ComponentName>(flavor_.get());
  }

  ComponentHandle getComponentHandle() const override {
    return ComponentHandle(getComponentName());
  }

  /** \p name is the component's own name constant: its address is the component's handle. */
  static ComponentDescriptorProvider provider(ComponentName name) {
    return {
        ComponentHandle(name),
        name,
        Flavor(std::shared_ptr<void>(), name),
        &concreteComponentDescriptorConstructor<LoomNamedComponentDescriptor>};
  }
};

} // namespace facebook::react
