/**
 * `<LoomShell>`: a region of a screen that a snapshot stores as placeholders.
 *
 *   <LoomShell id="messages" ready={!loading}>
 *     <FlatList ... />
 *   </LoomShell>
 *
 * At capture the native export replaces everything inside the region with bars and boxes (no text,
 * no image URIs reach disk). At a replayed launch the region shows those placeholders; this
 * component adopts the replayed View, then mounts the children in its second commit, which is also
 * the commit that drops the placeholders (the mirror's stale-child removal). While `ready` is
 * false the children are not mounted, so the placeholders stay until the data is there.
 *
 * Off a replay (no snapshot, a miss, the setting off) it is a View rendering `ready ? children :
 * null`: the placeholders do not exist and nothing is deferred.
 */
'use strict';

const React = require('react');
const View = require('../../Components/View/View').default;
const Replay = require('./LoomReplay');
const processColor = require('../../StyleSheet/processColor').default;
const useColorScheme = require('../../Utilities/useColorScheme').default;

const {useLayoutEffect, useState} = React;

const DEFAULT_ID = 'shell';
const DEFAULT_LIGHT = 'rgba(0,0,0,0.08)';
const DEFAULT_DARK = 'rgba(255,255,255,0.14)';

function LoomShell(props) {
  const id = props.id !== undefined ? props.id : DEFAULT_ID;
  const ready = props.ready !== undefined ? props.ready : true;
  const scheme = useColorScheme();
  // Whether this instance's first render is part of a hydration, read once: the replayed View has
  // to be adopted with no children (React would treat unclaimed mirror children as a mismatch), and
  // the children go in the next commit, which drops the placeholders.
  const [hydrating] = useState(Replay.isHydrating);
  const [revealed, setRevealed] = useState(false);

  useLayoutEffect(() => {
    if (hydrating === true && revealed === false) {
      setRevealed(true);
    }
  }, [hydrating, revealed]);

  const children = hydrating === true && revealed === false ? null : ready === true ? props.children : null;

  const viewProps = {};
  for (const key in props) {
    if (key !== 'id' && key !== 'ready' && key !== 'color' && key !== 'children') {
      viewProps[key] = props[key];
    }
  }
  // JS-only props: the view config does not declare them, so they never reach native, but the
  // hydration digest covers them (capture and replay hash the same props).
  viewProps.loomShell = id;
  // Native has no CSS color parser: the placeholder color travels as the number the props writer
  // would send (null when the app's color cannot be processed; native then uses a neutral default).
  const processed = processColor(props.color !== undefined ? props.color : scheme === 'dark' ? DEFAULT_DARK : DEFAULT_LIGHT);
  viewProps.loomShellColor = typeof processed === 'number' ? processed : null;
  viewProps.children = children;
  return React.createElement(View, viewProps);
}

module.exports = {LoomShell};
