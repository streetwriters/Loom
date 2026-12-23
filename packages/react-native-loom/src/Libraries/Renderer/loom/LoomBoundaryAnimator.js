/**
 * What animates React's `<ViewTransition>` boundaries: a library passes `begin`, `end` and `timingOfClass` to `install`.
 * Without one, boundaries update with no animation.
 */
'use strict';

const animator = {
  available: false,
  /** Entries are [name, tag, className, timing]: the old side, before the commit mounts. */
  begin() {},
  /** The new side, once the commit is written. */
  end() {},
  /** The timing of a boundary's class, or null for the default. */
  timingOfClass: () => null,
  install(implementation) {
    Object.assign(animator, implementation, {available: true});
  },
};

module.exports = animator;
