/**
 * The JavaScript side of launch replay, as the renderer calls it. Without an implementation every call does nothing; a
 * library that records and stores screens passes its own to `install`, before the first root renders.
 */
'use strict';

const no = () => false;
const none = () => {};

const replay = {
  trace: none,
  tracing: no,
  arm: none,
  record: none,
  refresh: none,
  disable: none,
  isHydrating: no,
  isCapturing: no,
  setRootFiberGetter(getter) {
    replay.rootFiberGetter = getter;
  },
  rootFiberGetter: null,
  setReplayed(value) {
    replay.replayed = value;
  },
  replayed: false,
  setHydrating: none,
  boundaryClaimed: no,
  boundaryResolved: none,
  install(implementation) {
    Object.assign(replay, implementation);
    if (replay.rootFiberGetter !== null) {
      replay.setRootFiberGetter(replay.rootFiberGetter);
    }
  },
};

module.exports = replay;
