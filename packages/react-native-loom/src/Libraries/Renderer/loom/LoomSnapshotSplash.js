/** LoomSnapshotSplash without @react-native-loom/startup: no splash, and `onFinish` runs at once. `loom materialize` replaces this file with the package's. */
'use strict';

const React = require('react');
const {warnOff} = require('./off/LoomFeatureOff');

function LoomSnapshotSplash(props) {
  warnOff('startup', 'LoomSnapshotSplash');
  const {onFinish} = props;
  React.useEffect(() => {
    if (typeof onFinish === 'function') {
      onFinish();
    }
  }, [onFinish]);
  return null;
}

module.exports = {LoomSnapshotSplash, sampleSplashAnimation: () => undefined};
