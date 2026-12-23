/** `@react-native-loom/motion`: the device's motion as native values. */
'use strict';

const {createSource} = require('react-native-loom');
const {TurboModuleRegistry} = require('react-native');

const CHANNELS = ['gravityX', 'gravityY', 'gravityZ', 'rotationX', 'rotationY', 'rotationZ', 'shake'];

let motion = null;

/**
 * Gravity, rotation rate and shake as native values, the same ones for every caller. The sensors run while a style, a
 * watch or a paint reads one of them. Without the Loom renderer the values stay 0.
 */
function useMotionSource() {
  if (motion === null) {
    TurboModuleRegistry.get('LoomMotion')?.install();
    const source = createSource('loom.motion', CHANNELS);
    motion = {
      gravity: {x: source.gravityX, y: source.gravityY, z: source.gravityZ},
      rotation: {x: source.rotationX, y: source.rotationY, z: source.rotationZ},
      shake: source.shake,
    };
  }
  return motion;
}

module.exports = {useMotionSource};
