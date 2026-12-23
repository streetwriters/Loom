'use strict';

const React = require('react');
const Snapshot = require('./LoomSnapshot');
const {LoomSnapshotSplash} = require('./LoomSnapshotSplash');
const LoomScreenSnapshot = require('./LoomScreenSnapshot');
const LoomScreenPrerender = require('./LoomScreenPrerender');

const DEFAULT_DELAY = 500;

/**
 * `<LoomSnapshot route="home">`: captures the screen under `route` once, `delay` ms after it mounts; the next
 * launch of that route replays it, with every `LoomShell` in it shown as placeholders. Renders its children
 * and no view of its own. The methods are the imperative API.
 */
function LoomSnapshot(props) {
  const {route, delay, sensitive, maxAgeMs} = props;
  React.useEffect(() => {
    const timer = setTimeout(() => Snapshot.capture(route, {sensitive, maxAgeMs}), delay !== undefined ? delay : DEFAULT_DELAY);
    return () => clearTimeout(timer);
  }, [route, delay, sensitive, maxAgeMs]);
  return props.children !== undefined ? props.children : null;
}
LoomSnapshot.capture = Snapshot.capture;
LoomSnapshot.disable = Snapshot.disable;
LoomSnapshot.clearAll = Snapshot.clearAll;
LoomSnapshot.setVariant = Snapshot.setVariant;
LoomSnapshot.invalidate = Snapshot.invalidate;
LoomSnapshot.status = Snapshot.status;
LoomSnapshot.isHydrating = Snapshot.isHydrating;
LoomSnapshot.isReplayed = Snapshot.isReplayed;

module.exports = {LoomSnapshot, LoomSnapshotSplash, LoomScreenSnapshot, LoomScreenPrerender};
