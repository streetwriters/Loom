/**
 * `<LoomScreenSnapshot id>`: a screen that opens at once. Its first commit is one view, which native fills with the
 * screen as it looked last time (a stored snapshot, laid out again for this window); the real children render in a
 * transition and replace it when they commit. After the screen settles it is captured again for the next visit.
 * Nothing is hydrated: the snapshot is only a picture made of native views, and taps on it are dropped.
 */
'use strict';

const React = require('react');
const {StyleSheet, View} = require('react-native');

const SETTLE_MS = 800;

function hasSnapshot(id) {
  const ui = global.nativeFabricUIManager;
  return ui != null && typeof ui.loomScreenSnapshotHas === 'function' && ui.loomScreenSnapshotHas(String(id));
}

function LoomScreenSnapshot(props) {
  const {id, sensitive, style, children, ...rest} = props;
  if (typeof id !== 'string' || id.length === 0) {
    throw new TypeError(`LoomScreenSnapshot: id must be a non-empty string naming the screen, got ${JSON.stringify(id)}.`);
  }
  const [ready, setReady] = React.useState(() => sensitive === true || !hasSnapshot(id));
  const [captured, setCaptured] = React.useState(null);
  React.useEffect(() => {
    if (!ready) {
      React.startTransition(() => setReady(true));
    }
  }, [ready]);
  React.useEffect(() => {
    if (!ready || sensitive === true) {
      return undefined;
    }
    const timer = setTimeout(() => setCaptured(id), SETTLE_MS);
    return () => clearTimeout(timer);
  }, [ready, id, sensitive]);
  return React.createElement(
    View,
    {...rest, style, collapsable: false, loomScreenCapture: captured === null ? undefined : id},
    ready
      ? children
      : React.createElement(View, {style: StyleSheet.absoluteFill, collapsable: false, loomScreenShow: id}),
  );
}

module.exports = LoomScreenSnapshot;
