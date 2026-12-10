/** `LayoutAnimation.configureNext` for the Loom renderer: native animates the next commit's created, moved and removed views. */
'use strict';

const {callNativeFunction, onNativeEvent} = require('./LoomExtensions');

const ends = new Map();
let nextId = 0;
let listening = false;

function listen() {
  if (listening) {
    return;
  }
  listening = true;
  onNativeEvent('loom.transitions.layoutAnimationEnded', id => {
    const done = ends.get(id);
    ends.delete(id);
    done?.();
  });
}

/** Returns whether native took the animation; `onEnd` runs when everything it started has ended. */
function configureNext(config, onEnd) {
  listen();
  const id = ++nextId;
  if (onEnd != null) {
    ends.set(id, onEnd);
  }
  const taken = callNativeFunction('loom.transitions.configureNextLayoutAnimation', config, id) === 1;
  if (!taken) {
    ends.delete(id);
  }
  return taken;
}

module.exports = {configureNext};
