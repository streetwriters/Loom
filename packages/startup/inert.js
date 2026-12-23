/** The snapshot API on stock React Native: components render their children and the methods do nothing. */
'use strict';

const React = require('react');
const {View} = require('react-native');

const noop = () => {};

function LoomSnapshot(props) {
  return props.children !== undefined ? props.children : null;
}
LoomSnapshot.capture = noop;
LoomSnapshot.disable = noop;
LoomSnapshot.clearAll = noop;
LoomSnapshot.invalidate = noop;
LoomSnapshot.setVariant = noop;
LoomSnapshot.status = () => null;
LoomSnapshot.isHydrating = () => false;
LoomSnapshot.isReplayed = () => false;

function LoomSnapshotSplash(props) {
  // `play` needs the Loom renderer's capture-free path; here the splash simply ends.
  React.useEffect(() => {
    if (props.play) {
      props.onFinish?.();
    }
  }, []); // eslint-disable-line react-hooks/exhaustive-deps
  if (props.play) {
    return null;
  }
  return props.children !== undefined ? props.children : null;
}
LoomSnapshotSplash.Target = function Target(props) {
  return React.createElement(View, {nativeID: props.id, style: props.style, pointerEvents: props.pointerEvents}, props.children);
};
function LoomScreenPrerender() {
  return null;
}

function LoomScreenSnapshot(props) {
  const {id, sensitive, ...rest} = props;
  return React.createElement(View, rest);
}

LoomSnapshotSplash.presets = require('./js/LoomSplashPresets');

module.exports = {LoomSnapshot, LoomSnapshotSplash, LoomScreenSnapshot, LoomScreenPrerender};
