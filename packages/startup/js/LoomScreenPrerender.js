/**
 * `<LoomScreenPrerender screens>`: renders screens the user has not opened yet, hidden and one at a time once the app is
 * idle, so `<LoomScreenSnapshot>` stores them and their first visit opens at once. Place it inside the providers the
 * screens need; it renders nothing visible and skips every screen that already has a snapshot.
 */
'use strict';

const React = require('react');
const {View, useWindowDimensions} = require('react-native');
const LoomScreenSnapshot = require('./LoomScreenSnapshot');

const START_DELAY_MS = 1000;
const CAPTURE_WAIT_MS = 1400;
const done = new Set();

function hasSnapshot(id) {
  const ui = global.nativeFabricUIManager;
  return ui != null && typeof ui.loomScreenSnapshotHas === 'function' && ui.loomScreenSnapshotHas(String(id));
}

function supported() {
  const ui = global.nativeFabricUIManager;
  return ui != null && typeof ui.loomScreenSnapshotHas === 'function';
}

function whenIdle(callback, delay) {
  const timer = setTimeout(() => {
    if (typeof global.requestIdleCallback === 'function') {
      global.requestIdleCallback(callback);
    } else {
      callback();
    }
  }, delay);
  return () => clearTimeout(timer);
}

function LoomScreenPrerender({screens, enabled = true}) {
  if (!Array.isArray(screens)) {
    throw new TypeError(
      `LoomScreenPrerender: screens must be an array of {id, render}, got ${screens === null ? 'null' : typeof screens}.`,
    );
  }
  for (const screen of screens) {
    if (screen == null || typeof screen.id !== 'string' || screen.id.length === 0 || typeof screen.render !== 'function') {
      throw new TypeError(
        `LoomScreenPrerender: each screen must be {id: non-empty string, render: () => element}, got ${JSON.stringify(
          screen,
          (key, value) => (typeof value === 'function' ? 'function' : value),
        )}.`,
      );
    }
  }
  const window = useWindowDimensions();
  const [current, setCurrent] = React.useState(null);
  const pending = React.useMemo(
    () => (enabled && supported() ? screens.filter(s => !done.has(s.id) && !hasSnapshot(s.id)) : []),
    [screens, enabled, current],
  );
  React.useEffect(() => {
    if (current !== null) {
      return whenIdle(() => {
        done.add(current.id);
        setCurrent(null);
      }, CAPTURE_WAIT_MS);
    }
    if (pending.length === 0) {
      return undefined;
    }
    return whenIdle(() => React.startTransition(() => setCurrent(pending[0])), START_DELAY_MS);
  }, [current, pending]);
  if (current === null) {
    return null;
  }
  return React.createElement(
    View,
    {
      pointerEvents: 'none',
      accessibilityElementsHidden: true,
      importantForAccessibility: 'no-hide-descendants',
      style: {
        position: 'absolute',
        left: 0,
        top: 0,
        width: window.width,
        height: window.height,
        opacity: 0,
        transform: [{translateX: -2 * window.width}],
      },
    },
    React.createElement(
      LoomScreenSnapshot,
      {key: current.id, id: current.id, style: {width: window.width, height: window.height}},
      current.render(),
    ),
  );
}

module.exports = LoomScreenPrerender;
