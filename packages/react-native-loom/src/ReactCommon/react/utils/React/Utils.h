/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

// Public entry point `<React/Utils.h>`, as in React Native's prebuilt core. It reaches the version header by
// path, so a library that includes it does not build the `cxxreact` module.
#include "../../../cxxreact/ReactNativeVersion.h"
