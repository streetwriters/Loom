/** LoomSnapshotSplash without the "startup" feature: no splash, and `onFinish` runs at once. */
'use strict';

const React = require('react');
const {warnOff} = require('./LoomFeatureOff');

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
