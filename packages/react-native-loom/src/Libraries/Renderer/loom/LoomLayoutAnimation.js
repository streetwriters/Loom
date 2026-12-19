/** `LayoutAnimation.configureNext` for the Loom renderer: native animates the next commit's created, moved and removed views. */
'use strict';

/** The C++ TurboModule of LoomLayoutAnimationLibrary.cpp. */
let layoutAnimationModule;
function nativeModule() {
  if (layoutAnimationModule === undefined) {
    layoutAnimationModule = require('../../TurboModule/TurboModuleRegistry').get('LoomLayoutAnimation');
  }
  return layoutAnimationModule;
}

/** Returns whether native took the animation; `onEnd` runs when everything it started has ended. */
function configureNext(config, onEnd) {
  const module = nativeModule();
  return module != null && module.configureNextLayoutAnimation(config, onEnd ?? null) === true;
}

module.exports = {configureNext};
