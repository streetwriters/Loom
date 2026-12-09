/**
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 *
 * @noformat
 * @nolint
 * @flow
 * @generated SignedSource<<8b6b4d01340cfba2de5eabc3936dfbdd>>
 */

'use strict';

import {BatchedBridge} from 'react-native/react-private-interface';

import type {ReactFabricType} from './ReactNativeTypes';

let ReactFabric: ReactFabricType;

// React Native's environment setup is a run-before-main module of the bundle, and Metro runs only a module that is in
// the bundle. ReactFabric imports it, and the Loom renderer, which stands in for ReactFabric, must keep it there.
require('react-native/setup-env');

// Loom: the JS renderer is chosen once, before React loads (see loom/LoomSelect).
if (require('../loom/LoomSelect').isEnabled()) {
  ReactFabric = require('../loom/LoomRenderer');
} else if (__DEV__) {
  ReactFabric = require('../implementations/ReactFabric-dev');
} else {
  ReactFabric = require('../implementations/ReactFabric-prod');
}

global.RN$stopSurface = ReactFabric.stopSurface;

if (global.RN$Bridgeless !== true) {
  BatchedBridge.registerCallableModule('ReactFabric', ReactFabric);
}

export default ReactFabric;
