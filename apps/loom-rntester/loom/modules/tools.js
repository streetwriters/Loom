import * as React from 'react';
import {Button, ScrollView, Text, View} from 'react-native';
import {Loom, LoomDevOverlay, LoomDevtools, LoomPerformance, useLoomComputed, useLoomSignal} from 'react-native-loom';
import * as internals from 'react-native-loom/internals';

// Target: 40 examples, written: 29. Each LoomPerformance call is made and its result shown; the devtools stream is read while signals change;
// the jank reporter is provoked with blocks of known length. Stock builds show the inert results (or the TypeError the call throws).

const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});
const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const show = fn => {
  try {
    const v = fn();
    return v === undefined ? 'undefined' : typeof v === 'object' ? JSON.stringify(v) : String(v);
  } catch (e) {
    return `${e.name}: ${String(e.message).slice(0, 90)}`;
  }
};
const busy = ms => { const t = Date.now(); while (Date.now() - t < ms); };

function Calls({id, calls}) {
  const [out, setOut] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      {calls.map(([name, fn]) => <Btn key={name} id={`${id}-${name}`} title={name} onPress={() => setOut(`${name}: ${show(fn).slice(0, 400)}`)} />)}
      <T id={`${id}-out`}>{out}</T>
    </View>
  );
}
const P = LoomPerformance;
const C = (name, title, calls) => add(name, title, () => <Calls id={name} calls={calls} />);

// ---- LoomPerformance --------------------------------------------------------------------------------------------------
C('perf-start-stop', 'LoomPerformance start, isRunning and stop', [['start', () => P.start()], ['start-budget', () => P.start({budgetMs: 16})], ['isRunning', () => P.isRunning()], ['stop', () => P.stop()], ['isRunning-after', () => P.isRunning()]]);
add('perf-long-frames', 'LoomPerformance takeLongFrames after blocking the frame', () => {
  const D = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="perf-long-frames-root">
        <Btn id="perf-long-frames-start" title="Start" onPress={() => setOut(`started ${show(() => P.start({budgetMs: 16}))}`)} />
        <Btn id="perf-long-frames-block" title="Block 120 ms" onPress={() => busy(120)} />
        <Btn id="perf-long-frames-take" title="Take" onPress={() => { const r = P.takeLongFrames(); setOut(`frames ${r.frames.length} dropped ${r.dropped} worst ${r.frames.reduce((m, f) => Math.max(m, f.duration), 0)} phases ${r.frames[0] ? Object.keys(r.frames[0].phases).join(',') : '-'}`); }} />
        <Btn id="perf-long-frames-again" title="Take again" onPress={() => setOut(`again ${P.takeLongFrames().frames.length}`)} />
        <T id="perf-long-frames-out">{out}</T>
      </View>
    );
  };
  return <D />;
});
C('perf-launch-timings', 'LoomPerformance launchTimings', [['launchTimings', () => P.launchTimings()], ['keys', () => Object.keys(P.launchTimings())]]);
C('perf-memory-counters', 'LoomPerformance memoryCounters', [['memoryCounters', () => P.memoryCounters()], ['views', () => P.memoryCounters().views], ['snapshotBytes', () => P.memoryCounters().snapshotBytes]]);
add('perf-memory-grows', 'memoryCounters views grows with mounted views', () => {
  const D = () => {
    const [n, setN] = React.useState(0);
    const [out, setOut] = React.useState('');
    return (
      <View testID="perf-memory-grows-root">
        {Array.from({length: n}, (_, i) => <View key={i} style={{width: 4, height: 4, backgroundColor: '#4a90d9'}} />)}
        <Btn id="perf-memory-grows-add" title="Mount 100" onPress={() => setN(100)} />
        <Btn id="perf-memory-grows-remove" title="Unmount" onPress={() => setN(0)} />
        <Btn id="perf-memory-grows-read" title="Read" onPress={() => setOut(`${show(() => P.memoryCounters().views)} ${n}`)} />
        <T id="perf-memory-grows-out">{out}</T>
      </View>
    );
  };
  return <D />;
});
C('perf-marks', 'LoomPerformance mark and markReady', [['mark', () => P.mark('rntester_mark')], ['mark-again', () => P.mark('rntester_mark')], ['markReady', () => P.markReady()], ['launchTimings', () => P.launchTimings()]]);
add('perf-profiling-session', 'LoomPerformance startProfiling, report and isProfiling', () => {
  const D = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="perf-profiling-root">
        <Btn id="perf-profiling-start" title="Start" onPress={() => setOut(`start ${show(() => P.startProfiling({sampleHz: 1000, budgetMs: 32}))} profiling ${show(() => P.isProfiling())}`)} />
        <Btn id="perf-profiling-work" title="Work 200 ms" onPress={() => busy(200)} />
        <Btn id="perf-profiling-report" title="Report" onPress={() => { try { const r = P.report(); setOut(`duration ${r.durationMs > 0} marks ${r.launch.marks.length} frames ${r.frames.count} commits ${r.commits.count} js ${r.js ? r.js.self.length > 0 : 'none'} targets ${r.targets.length} profile ${r.cpuProfile ? 'yes' : 'no'}`); } catch (e) { setOut(`${e.name}: ${String(e.message).slice(0, 80)}`); } }} />
        <Btn id="perf-profiling-after" title="isProfiling" onPress={() => setOut(`profiling ${show(() => P.isProfiling())}`)} />
        <T id="perf-profiling-out">{out}</T>
      </View>
    );
  };
  return <D />;
});
C('perf-profiling-defaults', 'LoomPerformance startProfiling with no options', [['startProfiling', () => P.startProfiling()], ['isProfiling', () => P.isProfiling()], ['report', () => Object.keys(P.report())]]);
C('perf-report-without-session', 'LoomPerformance report without a session', [['report', () => Object.keys(P.report())]]);
C('perf-reporter', 'LoomPerformance enableReporter (call once before the root registers)', [['enableReporter', () => P.enableReporter({sampleHz: 500, budgetMs: 24})]]);
add('perf-reporter-ui', 'the in-app reporter bar and report tabs', () => <View testID="perf-reporter-ui-root"><Text>Enable it from index.js with LoomPerformance.enableReporter(); the bar floats over the app, drags, shrinks and opens Targets, Launch, Jank and Profiler.</Text></View>);

// ---- jank reporter -----------------------------------------------------------------------------------------------------
const J = (ms) => add(`jank-block-${ms}`, `jank reporter: a ${ms} ms JavaScript task`, () => (
  <View testID={`jank-block-${ms}-root`}>
    <T id={`jank-block-${ms}-budget`}>{`budget ${show(() => Loom.jankBudgetMs)} reporter ${show(() => Loom.jankReporter)}`}</T>
    <Btn id={`jank-block-${ms}-run`} title={`Block ${ms} ms`} onPress={() => busy(ms)} />
  </View>
));
for (const ms of [20, 80, 250]) J(ms);
add('jank-budget', 'jank reporter budget changed', () => {
  const D = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="jank-budget-root">
        <Btn id="jank-budget-set" title="Budget 20 ms" onPress={() => { Loom.jankBudgetMs = 20; setOut(show(() => Loom.jankBudgetMs)); }} />
        <Btn id="jank-budget-block" title="Block 40 ms" onPress={() => busy(40)} />
        <Btn id="jank-budget-restore" title="Restore 50 ms" onPress={() => { Loom.jankBudgetMs = 50; setOut(show(() => Loom.jankBudgetMs)); }} />
        <T id="jank-budget-out">{out}</T>
      </View>
    );
  };
  return <D />;
});
add('jank-off', 'jank reporter off', () => {
  const D = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="jank-off-root">
        <Btn id="jank-off-off" title="Reporter off" onPress={() => { Loom.jankReporter = false; setOut(show(() => Loom.jankReporter)); }} />
        <Btn id="jank-off-block" title="Block 100 ms" onPress={() => busy(100)} />
        <Btn id="jank-off-on" title="Reporter on" onPress={() => { Loom.jankReporter = true; setOut(show(() => Loom.jankReporter)); }} />
        <T id="jank-off-out">{out}</T>
      </View>
    );
  };
  return <D />;
});
add('jank-timer-and-raf', 'jank reporter names a timer and an animation-frame callback', () => (
  <View testID="jank-timer-root">
    <Btn id="jank-timer-timeout" title="Timer blocks 100 ms" onPress={() => setTimeout(() => busy(100), 0)} />
    <Btn id="jank-timer-raf" title="Frame callback blocks 100 ms" onPress={() => requestAnimationFrame(() => busy(100))} />
    <Btn id="jank-timer-promise" title="Microtask blocks 100 ms" onPress={() => Promise.resolve().then(() => busy(100))} />
  </View>
));
add('jank-render', 'jank reporter names a slow React render', () => {
  const Slow = ({n}) => { busy(120); return <Text testID="jank-render-text">{n}</Text>; };
  const D = () => {
    const [n, setN] = React.useState(0);
    return <View testID="jank-render-root">{n > 0 ? <Slow n={n} /> : null}<Btn id="jank-render-run" title="Render slowly" onPress={() => setN(c => c + 1)} /></View>;
  };
  return <D />;
});
add('jank-view-apply', 'jank reporter: a large batch of view updates', () => {
  const D = () => {
    const [n, setN] = React.useState(0);
    return (
      <View testID="jank-apply-root">
        <Btn id="jank-apply-run" title="Mount 3000 views" onPress={() => setN(c => (c ? 0 : 3000))} />
        <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>{Array.from({length: n}, (_, i) => <View key={i} style={{width: 3, height: 3, margin: 1, backgroundColor: i % 2 ? '#4a90d9' : '#d94a4a'}} />)}</View>
      </View>
    );
  };
  return <D />;
});

// ---- devtools -------------------------------------------------------------------------------------------------------
add('devtools-events', 'LoomDevtools events for signal writes', () => {
  const D = () => {
    const count = useLoomSignal(0);
    const [out, setOut] = React.useState('');
    const [events, setEvents] = React.useState([]);
    React.useEffect(() => (LoomDevtools ? LoomDevtools.subscribe(e => setEvents(list => [...list.slice(-20), e.type])) : undefined), []);
    return (
      <View testID="devtools-events-root">
        <Btn id="devtools-events-write" title="Write a signal" onPress={() => (count.value += 1)} />
        <Btn id="devtools-events-read" title="getEvents" onPress={() => setOut(show(() => LoomDevtools.getEvents().length > 0))} />
        <Btn id="devtools-events-clear" title="clear" onPress={() => setOut(show(() => { LoomDevtools.clear(); return LoomDevtools.getEvents().length; }))} />
        <Btn id="devtools-events-verbose" title="setVerbose" onPress={() => setOut(show(() => { LoomDevtools.setVerbose(true); LoomDevtools.setVerbose(false); return 'ok'; }))} />
        <T id="devtools-events-count">{count.value}</T>
        <T id="devtools-events-seen">{events.join(',')}</T>
        <T id="devtools-events-out">{out}</T>
        <T id="devtools-events-available">{String(LoomDevtools != null)}</T>
      </View>
    );
  };
  return <D />;
});
add('devtools-list-signals', 'LoomDevtools listSignals with bindings and sources', () => {
  const D = () => {
    const a = useLoomSignal(1, {name: 'rntester.a'});
    const b = useLoomComputed(() => a.value * 2, {name: 'rntester.b'});
    const [out, setOut] = React.useState('');
    return (
      <View testID="devtools-list-root">
        <Text testID="devtools-list-text">{b}</Text>
        <Btn id="devtools-list-read" title="listSignals" onPress={() => setOut(show(() => LoomDevtools.listSignals().filter(s => s.name.startsWith('rntester.')).map(s => `${s.name}:${s.kind}:${s.value}:${s.sources.length}:${s.bindings.length}`)))} />
        <T id="devtools-list-out">{out}</T>
      </View>
    );
  };
  return <D />;
});
add('devtools-highlight', 'LoomDevtools highlight and nativeSnapshots', () => (
  <Calls id="devtools-highlight" calls={[['highlight-unknown', () => LoomDevtools.highlight(-1)], ['nativeSnapshots', () => LoomDevtools.nativeSnapshots()], ['deleteSnapshot', () => LoomDevtools.deleteSnapshot('rntester-none')], ['disableSnapshot', () => LoomDevtools.disableSnapshot('rntester-none')]]} />
));
add('devtools-production-null', 'LoomDevtools is null in production and under stock', () => <View testID="devtools-null-root"><T id="devtools-null-out">{`devtools ${LoomDevtools == null ? 'null' : 'present'} dev ${String(__DEV__)}`}</T></View>);
add('devtools-overlay', 'LoomDevOverlay opens the Signals, Renders, Snapshots and Renderer tabs', () => <View testID="devtools-overlay-root"><LoomDevOverlay bottom={60} /><Text>The pill floats over the app in development builds.</Text></View>);
add('devtools-overlay-bottom', 'LoomDevOverlay bottom offset', () => <View testID="devtools-overlay-bottom-root"><LoomDevOverlay bottom={200} /></View>);
add('devtools-style-mistake', 'propCheck reports a style value native would drop', () => (
  <View testID="devtools-style-root"><View testID="devtools-style-target" style={{width: 20, height: 20, backgroundColor: 'notacolor', margin: '5vq'}} /><T id="devtools-style-prop-check">{`propCheck=${show(() => Loom.propCheck)}`}</T></View>
));

// ---- internals ---------------------------------------------------------------------------------------------------------
add('internals-entry', 'react-native-loom/internals exposes the renderer modules, null under stock', () => (
  <View testID="internals-root"><T id="internals-signals">{`LoomSignals ${internals.LoomSignals ? 'object' : 'null'}`}</T><T id="internals-buffer">{`LoomBuffer ${internals.LoomBuffer ? 'object' : 'null'}`}</T></View>
));
add('internals-signal-table', 'LoomSignals reads a signal id from the renderer', () => <Calls id="internals-table" calls={[['keys', () => Object.keys(internals.LoomSignals ?? {}).slice(0, 12)], ['buffer-keys', () => Object.keys(internals.LoomBuffer ?? {}).slice(0, 12)]]} />);

// ---- scrolled content for the long list of results -------------------------------------------------------------------
add('perf-while-scrolling', 'long frames recorded while a list scrolls and JavaScript works', () => {
  const D = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="perf-scrolling-root">
        <Btn id="perf-scrolling-start" title="Start" onPress={() => P.start({budgetMs: 16})} />
        <Btn id="perf-scrolling-take" title="Take" onPress={() => { const r = P.takeLongFrames(); setOut(`${r.frames.length} ${r.dropped}`); }} />
        <T id="perf-scrolling-out">{out}</T>
        <ScrollView testID="perf-scrolling-scroll" style={{height: 160}} onScroll={() => busy(20)} scrollEventThrottle={16}>{Array.from({length: 60}, (_, i) => <Text key={i} style={{padding: 10}}>row {i}</Text>)}</ScrollView>
      </View>
    );
  };
  return <D />;
});

export default {
  moduleKey: 'LoomTools',
  title: 'LOOM Tools',
  description: 'LoomPerformance, the jank reporter, the devtools stream and overlay, and the internals entry.',
  category: 'Loom',
  examples,
};
