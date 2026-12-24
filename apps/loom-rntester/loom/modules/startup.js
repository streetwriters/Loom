import * as React from 'react';
import {Button, ScrollView, Text, View} from 'react-native';
import {LoomShell} from 'react-native-loom';
import {LoomScreenPrerender, LoomScreenSnapshot, LoomSnapshot, LoomSnapshotSplash} from '@react-native-loom/startup';

// Target: 50 examples, written: 46. A replay needs a relaunch: the capture examples store a snapshot, and the scripted test kills and
// relaunches the app and reads isReplayed, status and the placeholders from the "launch" examples.
// Stock builds resolve react-native-loom to inert code: components render their children and every method does nothing.

const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});
const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const call = (fn, fallback = 'n/a') => {
  try {
    const v = fn();
    return v === undefined ? 'undefined' : typeof v === 'object' ? JSON.stringify(v) : String(v);
  } catch (e) {
    return `${e.name}: ${String(e.message).slice(0, 80)}`;
  }
};
const Rows = ({id, n = 6}) => (
  <View testID={`${id}-rows`}>
    {Array.from({length: n}, (_, i) => <Text key={i} testID={`${id}-row-${i}`} style={{padding: 8}}>Row {i}</Text>)}
  </View>
);

// A button per method, with its result shown.
function Api({id, calls}) {
  const [out, setOut] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      {calls.map(([name, fn]) => <Btn key={name} id={`${id}-${name}`} title={name} onPress={() => setOut(`${name}: ${call(fn)}`)} />)}
      <T id={`${id}-out`}>{out}</T>
    </View>
  );
}
const S = LoomSnapshot;
add('api-status', 'LoomSnapshot.status', () => <Api id="api-status" calls={[['status', () => S.status()], ['routes', () => S.status()?.routes?.map(r => r.route)], ['launch', () => S.status()?.lastLaunch], ['variant', () => S.status()?.variant], ['bundled', () => S.status()?.bundled]]} />);
add('api-flags', 'LoomSnapshot.isReplayed and isHydrating', () => <Api id="api-flags" calls={[['isReplayed', () => S.isReplayed()], ['isHydrating', () => S.isHydrating()]]} />);
add('api-capture', 'LoomSnapshot.capture with and without options', () => <Api id="api-capture" calls={[['capture', () => S.capture('rntester-api')], ['capture-sensitive', () => S.capture('rntester-api-sensitive', {sensitive: true})], ['capture-max-age', () => S.capture('rntester-api-age', {maxAgeMs: 60000})], ['status', () => S.status()?.routes?.map(r => r.route)]]} />);
add('api-disable', 'LoomSnapshot.disable', () => <Api id="api-disable" calls={[['capture', () => S.capture('rntester-disable')], ['disable', () => S.disable('rntester-disable')], ['status', () => S.status()?.routes?.filter(r => r.route === 'rntester-disable')]]} />);
add('api-clear-all', 'LoomSnapshot.clearAll and invalidate', () => <Api id="api-clear-all" calls={[['clearAll', () => S.clearAll()], ['invalidate', () => S.invalidate('content changed')], ['status', () => S.status()?.routes?.length]]} />);
add('api-variant', 'LoomSnapshot.setVariant', () => <Api id="api-variant" calls={[['dark', () => S.setVariant('dark')], ['light', () => S.setVariant('light')], ['none', () => S.setVariant('')], ['status', () => S.status()?.variant]]} />);
add('api-bad-calls', 'snapshot API called with invalid arguments', () => <Api id="api-bad" calls={[['capture-empty', () => S.capture('')], ['capture-number', () => S.capture(7)], ['disable-unknown', () => S.disable('no-such-route')], ['variant-number', () => S.setVariant(3)]]} />);

// Capture component
function Capture({id, route, props, delay = 100}) {
  const [on, setOn] = React.useState(false);
  return (
    <View testID={`${id}-root`}>
      <Btn id={`${id}-mount`} title={on ? 'Unmount' : 'Mount capture'} onPress={() => setOn(o => !o)} />
      {on ? <LoomSnapshot route={route} delay={delay} {...props}><Rows id={id} /></LoomSnapshot> : null}
      <T id={`${id}-mounted`}>{String(on)}</T>
    </View>
  );
}
add('capture-component', 'LoomSnapshot component captures after a delay', () => <Capture id="capture-component" route="rntester-capture" />);
add('capture-zero-delay', 'LoomSnapshot with delay 0', () => <Capture id="capture-zero-delay" route="rntester-capture-zero" delay={0} />);
add('capture-sensitive', 'LoomSnapshot sensitive stores nothing', () => <Capture id="capture-sensitive" route="rntester-capture-sensitive" props={{sensitive: true}} />);
add('capture-max-age', 'LoomSnapshot maxAgeMs', () => <Capture id="capture-max-age" route="rntester-capture-age" props={{maxAgeMs: 5000}} />);
add('capture-default-delay', 'LoomSnapshot default delay', () => <Capture id="capture-default-delay" route="rntester-capture-default" props={{delay: undefined}} />);
add('capture-render-only-children', 'LoomSnapshot renders only its children', () => (
  <View testID="capture-children-root"><LoomSnapshot route="rntester-children"><Text testID="capture-children-text">child only</Text></LoomSnapshot></View>
));
add('capture-twice', 'the same route captured twice keeps one entry', () => <Api id="capture-twice" calls={[['capture-1', () => S.capture('rntester-twice')], ['capture-2', () => S.capture('rntester-twice')], ['count', () => S.status()?.routes?.filter(r => r.route === 'rntester-twice').length]]} />);

// Shell
function ShellCase({id, props, ready = true}) {
  const [isReady, setReady] = React.useState(ready);
  const mounts = React.useRef(0);
  return (
    <View testID={`${id}-root`}>
      <LoomShell testID={`${id}-shell`} ready={isReady} {...props}>
        <Text testID={`${id}-content`} onLayout={() => { mounts.current += 1; }}>shell content</Text>
      </LoomShell>
      <T id={`${id}-ready`}>{String(isReady)}</T>
      <Btn id={`${id}-toggle`} title="Toggle ready" onPress={() => setReady(r => !r)} />
    </View>
  );
}
add('shell-default', 'LoomShell is a plain View outside a replay', () => <ShellCase id="shell-default" />);
add('shell-id', 'LoomShell id', () => <ShellCase id="shell-id" props={{id: 'feed'}} />);
add('shell-ready-false', 'LoomShell ready false does not mount its children', () => <ShellCase id="shell-ready-false" ready={false} />);
add('shell-color', 'LoomShell color', () => <ShellCase id="shell-color" props={{color: '#d94a4a', style: {height: 40}}} />);
add('shell-view-props', 'LoomShell takes View props', () => <ShellCase id="shell-view-props" props={{style: {padding: 10, backgroundColor: '#eee'}, accessibilityLabel: 'shell', pointerEvents: 'box-none'}} />);
add('shell-nested', 'nested LoomShell regions', () => (
  <LoomShell id="outer" testID="shell-nested-outer"><LoomShell id="inner" testID="shell-nested-inner"><Text testID="shell-nested-text">nested</Text></LoomShell></LoomShell>
));
add('shell-with-snapshot', 'LoomShell inside a LoomSnapshot', () => (
  <LoomSnapshot route="rntester-shell" delay={100}>
    <LoomShell id="list" testID="shell-snap-shell"><Rows id="shell-snap" /></LoomShell>
    <Text testID="shell-snap-footer">footer outside the shell</Text>
  </LoomSnapshot>
));

// Screen snapshot and prerender
add('screen-snapshot', 'LoomScreenSnapshot', () => (
  <LoomScreenSnapshot id="rntester-screen" testID="screen-snapshot-target"><Rows id="screen-snapshot" /></LoomScreenSnapshot>
));
add('screen-snapshot-sensitive', 'LoomScreenSnapshot sensitive', () => (
  <LoomScreenSnapshot id="rntester-screen-sensitive" sensitive testID="screen-snapshot-sensitive-target"><Rows id="screen-sensitive" n={3} /></LoomScreenSnapshot>
));
add('screen-snapshot-view-props', 'LoomScreenSnapshot takes View props', () => (
  <LoomScreenSnapshot id="rntester-screen-props" style={{height: 120, backgroundColor: '#eef'}} testID="screen-snapshot-props-target"><Text>content</Text></LoomScreenSnapshot>
));
function PrerenderCase({enabled}) {
  const [shown, setShown] = React.useState(false);
  const [rendered, setRendered] = React.useState([]);
  const screens = React.useMemo(() => ['a', 'b', 'c'].map(id => ({id: `rntester-pre-${id}`, render: () => { setTimeout(() => setRendered(r => (r.includes(id) ? r : [...r, id])), 0); return <Text>screen {id}</Text>; }})), []);
  return (
    <View testID="prerender-root">
      <LoomScreenPrerender screens={screens} enabled={enabled} />
      <T id="prerender-rendered">{rendered.join(',')}</T>
      <Btn id="prerender-open" title="Open screen a" onPress={() => setShown(true)} />
      {shown ? <LoomScreenSnapshot id="rntester-pre-a"><Text testID="prerender-screen-a">screen a</Text></LoomScreenSnapshot> : null}
    </View>
  );
}
add('screen-prerender', 'LoomScreenPrerender renders the screens one at a time while idle', () => <PrerenderCase enabled />);
add('screen-prerender-paused', 'LoomScreenPrerender enabled false', () => <PrerenderCase enabled={false} />);
add('screen-prerender-skips-stored', 'LoomScreenPrerender skips screens that have a snapshot', () => <PrerenderCase enabled />);

// Splash
const Splash = ({id, animation, props, children}) => {
  const [done, setDone] = React.useState('');
  const [key, setKey] = React.useState(0);
  return (
    <View testID={`${id}-root`}>
      <View style={{height: 160, backgroundColor: '#fff'}}>
        <LoomSnapshotSplash key={key} animation={animation} onFinish={() => setDone('finished')} style={{flex: 1, alignItems: 'center', justifyContent: 'center', backgroundColor: '#4a90d9'}} {...props}>
          {children ?? <LoomSnapshotSplash.Target id="logo" style={{width: 60, height: 60, backgroundColor: '#fff', borderRadius: 12}} testID={`${id}-logo`} />}
        </LoomSnapshotSplash>
      </View>
      <T id={`${id}-done`}>{done}</T>
      <Btn id={`${id}-again`} title="Play again" onPress={() => { setDone(''); setKey(k => k + 1); }} />
    </View>
  );
};
const presets = LoomSnapshotSplash.presets ?? {};
for (const name of ['fade', 'zoom', 'reveal', 'slideUp']) add(`splash-preset-${name}`, `splash preset ${name}`, () => <Splash id={`splash-preset-${name}`} animation={presets[name]?.() ?? {}} props={{play: true}} />);
add('splash-preset-options', 'splash preset with a logo id and duration', () => (
  <Splash id="splash-preset-options" animation={presets.zoom?.({logo: 'mark', duration: 800}) ?? {}} props={{play: true}}>
    <LoomSnapshotSplash.Target id="mark" style={{width: 60, height: 60, backgroundColor: '#fff'}} testID="splash-preset-options-logo" />
  </Splash>
));
add('splash-keyframes', 'splash keyframes by percentage', () => <Splash id="splash-keyframes" props={{play: true}} animation={{root: {from: {opacity: 1}, to: {opacity: 0}}, logo: {0: {scale: 1}, 50: {scale: 1.4, rotate: '20deg'}, 100: {scale: 1, translateY: -30, opacity: 0.5}}}} />);
add('splash-flat-and-transform', 'splash keyframes flat and in transform form', () => <Splash id="splash-flat-transform" props={{play: true}} animation={{logo: {0: {transform: [{scale: 0.5}, {rotate: '0deg'}]}, 100: {transform: [{scale: 1}, {rotateZ: '90deg'}, {translateX: 20}], opacity: 1}}}} />);
add('splash-duration-delay', 'splash target with duration and delay', () => <Splash id="splash-duration-delay" props={{play: true}} animation={{logo: {keyframes: {from: {opacity: 0}, to: {opacity: 1}}, duration: 900, delay: 200}}} />);
add('splash-default-duration', 'splash with a default duration and targets', () => <Splash id="splash-default-duration" props={{play: true}} animation={{duration: 700, targets: {logo: {from: {scale: 0.3}, to: {scale: 1}}}}} />);
add('splash-easing', 'splash keyframe easing', () => <Splash id="splash-easing" props={{play: true}} animation={{logo: {from: {translateY: 40}, to: {translateY: 0, easing: t => t * t}}}} />);
add('splash-hold', 'splash hold before play', () => <Splash id="splash-hold" props={{play: true, hold: 600}} animation={presets.fade?.() ?? {}} />);
add('splash-capture-delay', 'splash captureDelay', () => <Splash id="splash-capture-delay" props={{captureDelay: 50}} animation={presets.fade?.() ?? {}} />);
add('splash-no-play', 'splash without play renders its children', () => <Splash id="splash-no-play" animation={presets.fade?.() ?? {}} />);
add('splash-nested-targets', 'splash nested targets animate on their own', () => (
  <Splash id="splash-nested" props={{play: true}} animation={{outer: {from: {opacity: 0}, to: {opacity: 1}}, inner: {from: {scale: 0.5}, to: {scale: 1}}}}>
    <LoomSnapshotSplash.Target id="outer" style={{padding: 16, backgroundColor: '#ddd'}}><LoomSnapshotSplash.Target id="inner" style={{width: 40, height: 40, backgroundColor: '#fff'}} /></LoomSnapshotSplash.Target>
  </Splash>
));
add('splash-target-props', 'splash Target takes pointerEvents and style', () => (
  <Splash id="splash-target-props" animation={presets.fade?.() ?? {}}>
    <LoomSnapshotSplash.Target id="logo" pointerEvents="none" style={{width: 50, height: 50, backgroundColor: '#fff'}} testID="splash-target-props-logo" />
  </Splash>
));
add('splash-replayed-launch', 'splash on a replayed launch', () => <Api id="splash-replayed" calls={[['isReplayed', () => S.isReplayed()], ['status', () => S.status()?.lastLaunch?.outcome]]} />);

// Launch checks for the scripted relaunch test.
add('launch-report', 'what this launch did: replayed, hydrating, last outcome and routes', () => {
  const C = () => {
    const [out, setOut] = React.useState('');
    React.useEffect(() => {
      const s = call(() => S.status());
      setOut(`${call(() => S.isReplayed())} ${call(() => S.isHydrating())} ${s.slice(0, 160)}`);
    }, []);
    return <View testID="launch-report-root"><T id="launch-report-out">{out}</T><Rows id="launch-report" /></View>;
  };
  return <C />;
});
add('launch-misses', 'a screen whose first render differs from its snapshot', () => {
  const C = () => {
    const [value] = React.useState(() => Math.random() > 0.5 ? 'A' : 'B');
    return (
      <LoomSnapshot route="rntester-mismatch" delay={100}>
        <Text testID="launch-misses-text">{value}</Text>
      </LoomSnapshot>
    );
  };
  return <C />;
});
add('launch-stable-first-render', 'a screen whose first render is stable', () => (
  <LoomSnapshot route="rntester-stable" delay={100}><Rows id="launch-stable" /></LoomSnapshot>
));

export default {
  moduleKey: 'LoomStartup',
  title: 'LOOM Startup',
  description: 'LoomSnapshot, LoomShell, screen snapshots, prerendering and the snapshot splash.',
  category: 'Loom',
  examples,
};
