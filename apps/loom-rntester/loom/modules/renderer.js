import * as React from 'react';
import {startTransition, useDeferredValue} from 'react';
import {Button, Platform, ScrollView, Text, View} from 'react-native';
import {Loom, useLoomSignal, useLoomComputed, useScrollSource} from 'react-native-loom';

// Module 1, renderer basics. Every example runs in every flavor; under stock it shows the fallback values.
const box = {width: 120, height: 40, backgroundColor: '#4a90d9'};

function Row({id, label, value}) {
  return (
    <Text testID={id}>
      {label}: {String(value)}
    </Text>
  );
}

function RendererInfo() {
  return (
    <View testID="loom-renderer-info">
      <Row id="info-renderer" label="renderer" value={Loom?.renderer ?? 'fabric'} />
      <Row id="info-js-renderer" label="jsRenderer" value={Loom?.jsRenderer ?? 'fabric'} />
      <Row id="info-js-fold" label="jsFold" value={Loom?.jsFold ?? false} />
      <Row id="info-main-thread" label="jsOnMainThread" value={Loom?.jsOnMainThread ?? false} />
      <Row id="info-worker" label="worker" value={Loom?.worker ?? false} />
      <Row id="info-version" label="version" value={Loom?.version ?? 'none'} />
    </View>
  );
}

function MeasureExample() {
  const ref = React.useRef(null);
  const parent = React.useRef(null);
  const [out, setOut] = React.useState('');
  const run = () => {
    ref.current.measure((x, y, w, h, px, py) => setOut(s => `${s}measure ${x},${y},${w},${h},${px},${py}\n`));
    ref.current.measureInWindow((x, y, w, h) => setOut(s => `${s}window ${x},${y},${w},${h}\n`));
    ref.current.measureLayout(parent.current, (x, y, w, h) => setOut(s => `${s}layout ${x},${y},${w},${h}\n`));
  };
  return (
    <View testID="loom-measure-root">
      <View ref={parent} style={{padding: 10}} collapsable={false}>
        <View ref={ref} testID="measured" style={box} collapsable={false} />
      </View>
      <Button testID="measure-run" title="Measure" onPress={run} />
      <Text testID="measure-out">{out}</Text>
    </View>
  );
}

function SetNativeProps() {
  const ref = React.useRef(null);
  const [renders, setRenders] = React.useState(0);
  return (
    <View testID="loom-set-native-props-root">
      <View ref={ref} testID="native-target" style={box} collapsable={false} />
      <Button
        testID="native-apply"
        title="Set native props"
        onPress={() => ref.current.setNativeProps({style: {backgroundColor: '#d94a4a', opacity: 0.5, width: 200}})}
      />
      <Button testID="native-render" title="Render" onPress={() => setRenders(n => n + 1)} />
      <Text testID="native-renders">renders: {renders}</Text>
    </View>
  );
}

function OnLayout() {
  const [wide, setWide] = React.useState(false);
  const [events, setEvents] = React.useState([]);
  return (
    <View testID="loom-on-layout-root">
      <View
        testID="layout-target"
        style={{...box, width: wide ? 240 : 120}}
        onLayout={e => setEvents(list => [...list, `${Math.round(e.nativeEvent.layout.width)}x${Math.round(e.nativeEvent.layout.height)}`])}
      />
      <Button testID="layout-toggle" title="Toggle width" onPress={() => setWide(w => !w)} />
      <Text testID="layout-events">{events.join(' | ')}</Text>
      <Text testID="layout-count">{events.length}</Text>
    </View>
  );
}

function DisplayModes() {
  const [mode, setMode] = React.useState('flex');
  const next = {flex: 'none', none: 'contents', contents: 'flex'};
  return (
    <View testID="loom-display-root">
      <View testID="display-parent" style={{flexDirection: 'row', backgroundColor: '#eee', padding: 4}}>
        <View testID="display-switch" style={{display: mode, backgroundColor: '#ccc', padding: 4}}>
          <View testID="display-child-a" style={{width: 30, height: 30, backgroundColor: '#4a90d9'}} />
          <View testID="display-child-b" style={{width: 30, height: 30, backgroundColor: '#d94a4a'}} />
        </View>
        <View testID="display-sibling" style={{width: 30, height: 30, backgroundColor: '#4ad94a'}} />
      </View>
      <Button testID="display-next" title={`display: ${mode}`} onPress={() => setMode(next[mode])} />
    </View>
  );
}

function UrgentUpdate() {
  const [count, setCount] = React.useState(0);
  const [log, setLog] = React.useState('');
  return (
    <View testID="loom-urgent-root">
      <Text testID="urgent-count">{count}</Text>
      <Button
        testID="urgent-press"
        title="Press"
        onPress={() => {
          const t = global.performance.now();
          setCount(c => c + 1);
          requestAnimationFrame(() => setLog(`first frame after press: ${Math.round(global.performance.now() - t)} ms`));
        }}
      />
      <Text testID="urgent-log">{log}</Text>
    </View>
  );
}

function LargeUpdate({count}) {
  const [tick, setTick] = React.useState(0);
  const [ms, setMs] = React.useState('');
  const [mounted, setMounted] = React.useState(false);
  const run = () => {
    const t = global.performance.now();
    setMounted(true);
    setTick(n => n + 1);
    requestAnimationFrame(() => setMs(`${Math.round(global.performance.now() - t)} ms`));
  };
  return (
    <View testID={`loom-large-${count}-root`}>
      <Button testID={`large-${count}-run`} title={`Mount / update ${count}`} onPress={run} />
      <Button testID={`large-${count}-clear`} title="Unmount" onPress={() => setMounted(false)} />
      <Text testID={`large-${count}-ms`}>{ms}</Text>
      <Text testID={`large-${count}-tick`}>{tick}</Text>
      <View testID={`large-${count}-list`} style={{flexDirection: 'row', flexWrap: 'wrap', height: 120, overflow: 'hidden'}}>
        {mounted
          ? Array.from({length: count}, (_, i) => (
              <View key={i} style={{width: 6, height: 6, margin: 1, backgroundColor: (i + tick) % 2 ? '#4a90d9' : '#d94a4a'}} />
            ))
          : null}
      </View>
    </View>
  );
}

function StyleMistake() {
  return (
    <View testID="loom-style-root">
      <View testID="style-unknown" style={{width: 40, height: 40, notAStyleKey: 1, backgroundColor: '#4a90d9'}} />
      <Text testID="style-note">An unknown style key is ignored, with React Native's own warning.</Text>
    </View>
  );
}

function PointerEvents() {
  const [log, setLog] = React.useState('');
  return (
    <View testID="loom-pointer-root">
      <View
        testID="pointer-outer"
        style={{width: 160, height: 80, backgroundColor: '#ddd', padding: 20}}
        onPointerDown={() => setLog(s => `${s}outer `)}>
        <View testID="pointer-none" pointerEvents="none" style={{...box, width: 80}} onPointerDown={() => setLog(s => `${s}inner `)} />
      </View>
      <Text testID="pointer-log">{log}</Text>
    </View>
  );
}

const examples = [
  {name: 'renderer-info', title: 'LOOM: renderer info', description: 'Loom build info: renderer, jsRenderer, jsFold, thread, worker and version.', render: RendererInfo},
  {name: 'measure', title: 'LOOM: measure, measureInWindow, measureLayout', render: MeasureExample},
  {name: 'set-native-props', title: 'LOOM: setNativeProps', render: SetNativeProps},
  {name: 'on-layout', title: 'LOOM: onLayout', render: OnLayout},
  {name: 'display-modes', title: 'LOOM: display flex, none and contents', render: DisplayModes},
  {name: 'urgent-update', title: 'LOOM: urgent update', render: UrgentUpdate},
  {name: 'large-update-1k', title: 'LOOM: 1k nodes mount and update', render: () => <LargeUpdate count={1000} />},
  {name: 'large-update-5k', title: 'LOOM: 5k nodes mount and update', render: () => <LargeUpdate count={5000} />},
  {name: 'style-mistake', title: 'LOOM: style mistakes warn as in React Native', render: StyleMistake},
  {name: 'pointer-events', title: 'LOOM: pointerEvents none', platform: undefined, render: PointerEvents},
];

// ---- rendering docs: setup, what stays the same, keeping JavaScript fast --------------------------------------------
const TB = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const TT = ({id, children}) => <Text testID={id}>{children}</Text>;
const busy = ms => { const t = Date.now(); while (Date.now() - t < ms); };

function WhichRuns() {
  return (
    <View testID="which-runs-root">
      <TT id="which-runs-native">{`renderer ${Loom?.renderer ?? 'fabric'}`}</TT>
      <TT id="which-runs-js">{`jsRenderer ${Loom?.jsRenderer ?? 'fabric'}`}</TT>
      <TT id="which-runs-fold">{`jsFold ${Loom?.jsFold ?? false}`}</TT>
      <TT id="which-runs-probe">{`renderer probe ${typeof globalThis.__LOOM_JS_RENDERER__ ?? 'none'}`}</TT>
    </View>
  );
}
function StateAndEffects() {
  const [n, setN] = React.useState(0);
  const [effects, setEffects] = React.useState(0);
  const layoutEffects = React.useRef(0);
  React.useLayoutEffect(() => { layoutEffects.current += 1; });
  React.useEffect(() => { setEffects(e => e + 1); }, [n]);
  return (
    <View testID="same-state-root">
      <TT id="same-state-n">{n}</TT>
      <TT id="same-state-effects">{effects}</TT>
      <TT id="same-state-layout-effects">{layoutEffects.current}</TT>
      <TB id="same-state-inc" title="Increment" onPress={() => setN(c => c + 1)} />
      <TB id="same-state-batch" title="Three updates in one handler" onPress={() => { setN(c => c + 1); setN(c => c + 1); setN(c => c + 1); }} />
    </View>
  );
}
const Ctx = React.createContext('none');
function Contexts() {
  const [v, setV] = React.useState('a');
  return (
    <View testID="same-context-root">
      <Ctx.Provider value={v}><Ctx.Consumer>{x => <TT id="same-context-value">{x}</TT>}</Ctx.Consumer></Ctx.Provider>
      <TB id="same-context-change" title="Change" onPress={() => setV(c => (c === 'a' ? 'b' : 'a'))} />
    </View>
  );
}
function Refs() {
  const ref = React.useRef(null);
  const [out, setOut] = React.useState('');
  return (
    <View testID="same-refs-root">
      <View ref={ref} testID="same-refs-target" style={box} />
      <TB id="same-refs-read" title="Read" onPress={() => setOut(`${typeof ref.current?.measure} ${typeof ref.current?.setNativeProps} ${typeof ref.current?.focus} ${typeof ref.current?.blur}`)} />
      <TT id="same-refs-out">{out}</TT>
    </View>
  );
}
function ManyFibers() {
  const [n, setN] = React.useState(0);
  return (
    <View testID="fibers-root">
      <View testID="fibers-tree" style={{flexDirection: 'row', flexWrap: 'wrap'}}>
        {Array.from({length: 200}, (_, i) => <View key={i} style={{width: 6, height: 6, margin: 1, backgroundColor: (i + n) % 2 ? '#4a90d9' : '#d94a4a'}}><View style={{flex: 1}} /></View>)}
      </View>
      <TB id="fibers-update" title="Update every cell" onPress={() => setN(c => c + 1)} />
      <TT id="fibers-n">{n}</TT>
    </View>
  );
}
function ErrorBoundaryCase() {
  class Boundary extends React.Component {
    state = {error: null};
    static getDerivedStateFromError(error) { return {error}; }
    render() { return this.state.error ? <Text testID="same-boundary-caught">caught {this.state.error.message}</Text> : this.props.children; }
  }
  const Bomb = ({go}) => { if (go) throw new Error('boom'); return <Text testID="same-boundary-ok">fine</Text>; };
  const [go, setGo] = React.useState(false);
  return (
    <View testID="same-boundary-root">
      <Boundary><Bomb go={go} /></Boundary>
      <TB id="same-boundary-throw" title="Throw in render" onPress={() => setGo(true)} />
    </View>
  );
}
function SuspenseCase() {
  const [ready, setReady] = React.useState(false);
  const resource = React.useRef(null);
  if (!resource.current) {
    let status = 'pending';
    const promise = new Promise(res => setTimeout(() => { status = 'done'; res(); }, 300));
    resource.current = {read() { if (status === 'pending') throw promise; return 'loaded'; }};
  }
  const Lazy = () => <Text testID="same-suspense-content">{resource.current.read()}</Text>;
  return (
    <View testID="same-suspense-root">
      <React.Suspense fallback={<Text testID="same-suspense-fallback">loading</Text>}>{ready ? <Lazy /> : null}</React.Suspense>
      <TB id="same-suspense-show" title="Show suspending child" onPress={() => setReady(true)} />
    </View>
  );
}
function NonUrgent() {
  const [n, setN] = React.useState(500);
  const deferred = useDeferredValue(n);
  const [pending, setPending] = React.useState(false);
  return (
    <View testID="nonurgent-root">
      <TT id="nonurgent-n">{n}</TT>
      <TT id="nonurgent-deferred">{deferred}</TT>
      <TT id="nonurgent-pending">{String(pending)}</TT>
      <TB id="nonurgent-urgent" title="Urgent: 3000 views" onPress={() => setN(3000)} />
      <TB id="nonurgent-transition" title="startTransition: 3000 views" onPress={() => { setPending(true); startTransition(() => { setN(3000); setPending(false); }); }} />
      <TB id="nonurgent-reset" title="Reset 500" onPress={() => setN(500)} />
      <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>{Array.from({length: deferred}, (_, i) => <View key={i} style={{width: 3, height: 3, margin: 1, backgroundColor: '#4a90d9'}} />)}</View>
    </View>
  );
}
function SplitLoop() {
  const [done, setDone] = React.useState('');
  const run = async () => {
    const t = Date.now();
    let chunks = 0;
    for (let i = 0; i < 20; i++) { busy(10); chunks += 1; await new Promise(r => setTimeout(r, 0)); }
    setDone(`${chunks} chunks in ${Date.now() - t >= 200}`);
  };
  return (
    <View testID="split-loop-root">
      <TB id="split-loop-run" title="Split loop (20 x 10 ms)" onPress={run} />
      <TB id="split-loop-block" title="One 200 ms block" onPress={() => { busy(200); setDone('blocked'); }} />
      <TT id="split-loop-done">{done}</TT>
    </View>
  );
}
function WorkerCase() {
  const [out, setOut] = React.useState('');
  const run = () => {
    let W;
    try { W = require('@ammarahmed/react-native-workers'); } catch (e) { setOut('workers not installed'); return; }
    setOut(`workers ${Object.keys(W).slice(0, 4).join(',') || 'loaded'}`);
  };
  return <View testID="worker-root"><TB id="worker-run" title="Load the workers library" onPress={run} /><TT id="worker-out">{out}</TT></View>;
}
function CheapItems() {
  const [n, setN] = React.useState(0);
  const renders = React.useRef(0);
  renders.current += 1;
  const Item = React.memo(({i}) => <Text style={{padding: 4}}>item {i}</Text>);
  return (
    <View testID="cheap-items-root">
      <TT id="cheap-items-renders">{renders.current}</TT>
      <TB id="cheap-items-bump" title="Bump" onPress={() => setN(c => c + 1)} />
      <ScrollView style={{height: 120}}>{Array.from({length: 40}, (_, i) => <Item key={i} i={i} />)}</ScrollView>
      <TT id="cheap-items-n">{n}</TT>
    </View>
  );
}
function AnimateNoJs() {
  const scroll = useScrollSource();
  return (
    <View testID="animate-nojs-root">
      <View testID="animate-nojs-target" style={{...box, opacity: scroll.y.interpolate([0, 200], [1, 0.1])}} />
      <ScrollView testID="animate-nojs-scroll" style={{height: 140}} onScroll={scroll} scrollEventThrottle={16}>{Array.from({length: 30}, (_, i) => <Text key={i} style={{padding: 8}}>row {i}</Text>)}</ScrollView>
      <TB id="animate-nojs-block" title="Block JS 400 ms" onPress={() => busy(400)} />
    </View>
  );
}
function MainThreadMode() {
  return (
    <View testID="mode-main-root">
      <TT id="mode-main-flag">{`jsOnMainThread ${Loom?.jsOnMainThread ?? false}`}</TT>
      <TB id="mode-main-block" title="Block 150 ms in a handler" onPress={() => busy(150)} />
      <TB id="mode-main-timer" title="Timer blocks 150 ms" onPress={() => setTimeout(() => busy(150), 0)} />
    </View>
  );
}
function SignalVsState() {
  const s = useLoomSignal(0);
  const label = useLoomComputed(() => `signal ${s.value}`);
  const [n, setN] = React.useState(0);
  return (
    <View testID="signal-vs-state-root">
      <Text testID="signal-vs-state-signal">{label}</Text>
      <TT id="signal-vs-state-state">{`state ${n}`}</TT>
      <TB id="signal-vs-state-both" title="Both +1" onPress={() => { s.value += 1; setN(c => c + 1); }} />
    </View>
  );
}

examples.push(
  {name: 'which-renderer-runs', title: 'LOOM: checking which renderer runs', render: WhichRuns},
  {name: 'same-state-effects', title: 'LOOM: state, effects and batching behave as in React Native', render: StateAndEffects},
  {name: 'same-context', title: 'LOOM: context providers and consumers', render: Contexts},
  {name: 'same-refs', title: 'LOOM: host refs have the same methods', render: Refs},
  {name: 'same-error-boundary', title: 'LOOM: an error boundary catches a render error', render: ErrorBoundaryCase},
  {name: 'same-suspense', title: 'LOOM: Suspense shows its fallback then the content', render: SuspenseCase},
  {name: 'fewer-fibers', title: 'LOOM: 200 folded cells updated together', render: ManyFibers},
  {name: 'signal-vs-state', title: 'LOOM: a signal and React state side by side', render: SignalVsState},
  {name: 'keep-fast-non-urgent', title: 'LOOM: large update as a transition and deferred value', render: NonUrgent},
  {name: 'keep-fast-split-loop', title: 'LOOM: a long loop split into chunks', render: SplitLoop},
  {name: 'keep-fast-worker', title: 'LOOM: heavy work in a worker', render: WorkerCase},
  {name: 'keep-fast-cheap-items', title: 'LOOM: memoised items stay cheap', render: CheapItems},
  {name: 'keep-fast-animate-no-js', title: 'LOOM: animation with no JavaScript per frame', render: AnimateNoJs},
  {name: 'keep-fast-main-thread-mode', title: 'LOOM: blocking JavaScript in the current mode', render: MainThreadMode},
);

export default {
  moduleKey: 'LoomRenderer',
  title: 'LOOM Renderer',
  description: 'Which renderer runs, and that host components behave as in React Native.',
  category: 'Loom',
  examples: examples.filter(e => e.platform == null || e.platform === Platform.OS),
};
