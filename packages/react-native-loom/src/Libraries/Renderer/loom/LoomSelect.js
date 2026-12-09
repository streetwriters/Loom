/**
 * Which JS renderer this app runs: the one it was bundled with (`LoomJsRendererChoice`, Loom's by default). Kept once
 * the native binding is installed; modules such as StyleSheet can ask before that, and get `false` without it being
 * kept. The `ReactFabric` shim and `StyleSheet.create` both read it from here.
 */
'use strict';

let selected = null;

function isEnabled() {
  if (selected === null) {
    if (global.nativeFabricUIManager == null) {
      return false;
    }
    selected = require('./LoomJsRendererChoice').loom === true;
  }
  return selected;
}

module.exports = {isEnabled};
