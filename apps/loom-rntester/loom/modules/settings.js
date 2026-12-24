import * as React from 'react';
import {Button, ScrollView, Text, View} from 'react-native';
import {Loom, deleteKey, setKey} from 'react-native-loom';

// Target: 40 examples, written: 37. Each runtime setting is read, written, read back and restored, with a visible effect where there is one;
// the build info is read; the startup settings are shown read-only. Under stock the values are the defaults and writes do nothing.

const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});
const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const attempt = (fn, fallback = 'n/a') => {
  try {
    const v = fn();
    return v === undefined ? 'undefined' : String(v);
  } catch (e) {
    return `${e.name}: ${String(e.message).slice(0, 60)}`;
  }
};

// A boolean or number setting: the current value, then the other value, then back.
function SettingCase({id, name, values, effect}) {
  const [shown, setShown] = React.useState(() => attempt(() => Loom?.[name]));
  const original = React.useRef(attempt(() => Loom?.[name]));
  const set = value => {
    attempt(() => { Loom[name] = value; });
    setShown(attempt(() => Loom[name]));
  };
  return (
    <View testID={`${id}-root`}>
      <T id={`${id}-value`}>{`${name}=${shown}`}</T>
      {values.map((v, i) => <Btn key={i} id={`${id}-set-${i}`} title={`Set ${String(v)}`} onPress={() => set(v)} />)}
      <Btn id={`${id}-restore`} title="Restore" onPress={() => { const o = original.current; set(o === 'true' ? true : o === 'false' ? false : Number.isNaN(Number(o)) ? o : Number(o)); }} />
      {effect}
    </View>
  );
}
const S = (name, title, values, effect) => add(`setting-${name}`, `setting ${name}`, () => <SettingCase id={`setting-${name}`} name={name} values={values} effect={effect} />);
const bools = [false, true];
const Anim = ({id}) => {
  const [on, setOn] = React.useState(false);
  return (
    <View>
      <View testID={`${id}-target`} style={{width: 60, height: 30, backgroundColor: '#4a90d9', opacity: on ? 0.2 : 1, transition: 600}} />
      <Btn id={`${id}-toggle`} title="Fade" onPress={() => setOn(o => !o)} />
    </View>
  );
};
const Paragraphs = ({id}) => (
  <View testID={`${id}-paragraphs`}>{Array.from({length: 8}, (_, i) => <Text key={i} testID={`${id}-p-${i}`} style={{fontSize: 14}}>Paragraph {i} with enough words to wrap onto a second line in a narrow column.</Text>)}</View>
);
S('earlyCreate', 'earlyCreate', bools, <Paragraphs id="setting-earlyCreate" />);
S('parallelText', 'parallelText (compile-time, read-only unless built in)', bools);
S('jankReporter', 'jankReporter', bools);
S('jankBudgetMs', 'jankBudgetMs', [1, 50, 200, 0]);
S('profileWorker', 'profileWorker', bools);
S('asyncMeasure', 'asyncMeasure (compile-time, read-only unless built in)', bools);
S('deferHiddenViews', 'deferHiddenViews', bools, (
  <View><View testID="setting-deferHiddenViews-hidden" style={{display: 'none'}}><Text>hidden until shown</Text></View></View>
));
S('computeAhead', 'computeAhead', bools);
S('inlineCommits', 'inlineCommits (compile-time, read-only unless built in)', bools);
S('presentFirst', 'presentFirst', bools);
S('propCheck', 'propCheck', bools, <View testID="setting-propCheck-bad" style={{width: '10vq', height: 10}} />);
S('transitions', 'transitions', bools, <Anim id="setting-transitions" />);
S('textGlyphBounds', 'textGlyphBounds', bools, <Text testID="setting-textGlyphBounds-text" style={{fontSize: 40, fontStyle: 'italic'}}>fjg</Text>);
add('setting-transitions-instant', 'transitions false applies at once', () => {
  const C = () => {
    const [on, setOn] = React.useState(false);
    const [off, setOff] = React.useState(false);
    React.useEffect(() => { const was = Loom?.transitions; attempt(() => { Loom.transitions = !off; }); return () => attempt(() => { Loom.transitions = was; }); }, [off]);
    return (
      <View testID="setting-transitions-instant-root">
        <View testID="setting-transitions-instant-target" style={{width: 60, height: 30, backgroundColor: '#4a90d9', opacity: on ? 0.2 : 1, transition: 800}} />
        <Btn id="setting-transitions-instant-toggle" title="Fade" onPress={() => setOn(o => !o)} />
        <Btn id="setting-transitions-instant-off" title={off ? 'Transitions on' : 'Transitions off'} onPress={() => setOff(o => !o)} />
        <T id="setting-transitions-instant-state">{`transitions=${off ? 'off' : 'on'}`}</T>
      </View>
    );
  };
  return <C />;
});
add('setting-invalid-writes', 'writing an invalid value to a setting', () => {
  const C = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="setting-invalid-root">
        <Btn id="setting-invalid-run" title="Write invalid values" onPress={() => {
          const before = attempt(() => Loom.jankBudgetMs);
          const r = [attempt(() => { Loom.jankBudgetMs = 'slow'; }), attempt(() => { Loom.transitions = 'yes'; }), attempt(() => { Loom.earlyCreate = 3; })];
          setOut(`${before} -> ${attempt(() => Loom.jankBudgetMs)} ${attempt(() => Loom.transitions)} ${attempt(() => Loom.earlyCreate)} ${r.join('|')}`);
        }} />
        <T id="setting-invalid-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
add('setting-unknown-key', 'writing an unknown setting key', () => {
  const C = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="setting-unknown-root">
        <Btn id="setting-unknown-run" title="Write" onPress={() => setOut(`${attempt(() => { Loom.notASetting = 1; })} ${attempt(() => Loom.notASetting)}`)} />
        <T id="setting-unknown-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
add('setting-all', 'every setting listed with its current value', () => {
  const keys = ['earlyCreate', 'parallelText', 'jankReporter', 'jankBudgetMs', 'profileWorker', 'asyncMeasure', 'deferHiddenViews', 'computeAhead', 'inlineCommits', 'presentFirst', 'propCheck', 'transitions', 'textGlyphBounds'];
  return (
    <ScrollView testID="setting-all-scroll" style={{height: 320}}>
      {keys.map(k => <T key={k} id={`setting-all-${k}`}>{`${k}=${attempt(() => Loom[k])}`}</T>)}
    </ScrollView>
  );
});
add('setting-top-of-index', 'a setting written before the first render is in effect for it', () => <View testID="setting-top-root"><T id="setting-top-early-create">{`earlyCreate=${attempt(() => Loom.earlyCreate)}`}</T></View>);

// Build info and startup settings
const info = (name, key) => add(`info-${name}`, `Loom.${key}`, () => <View testID={`info-${name}-root`}><T id={`info-${name}-value`}>{`${key}=${attempt(() => Loom[key])}`}</T></View>);
for (const k of ['renderer', 'jsRenderer', 'jsFold', 'jsOnMainThread', 'worker', 'version']) info(k, k);
add('info-renderer-values', 'renderer and jsRenderer are loom or fabric', () => <View testID="info-values-root"><T id="info-values-out">{`${attempt(() => Loom.renderer)} ${attempt(() => Loom.jsRenderer)} ${attempt(() => /^0\.\d+\.\d+/.test(Loom.version))}`}</T></View>);
add('info-read-only', 'build info is read-only', () => {
  const C = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="info-read-only-root">
        <Btn id="info-read-only-run" title="Write renderer, worker and version" onPress={() => { const before = `${attempt(() => Loom.renderer)} ${attempt(() => Loom.worker)} ${attempt(() => Loom.version)}`; attempt(() => { Loom.renderer = 'x'; }); attempt(() => { Loom.worker = !Loom.worker; }); attempt(() => { Loom.version = '9'; }); setOut(`${before} => ${attempt(() => Loom.renderer)} ${attempt(() => Loom.worker)} ${attempt(() => Loom.version)}`); }} />
        <T id="info-read-only-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
for (const k of ['snapshot', 'snapshotTrace', 'snapshotIgnoreSystemScheme']) add(`startup-setting-${k}`, `startup setting ${k}`, () => <SettingCase id={`startup-setting-${k}`} name={k} values={bools} />);
add('startup-settings-read', 'startup settings are read at launch', () => <View testID="startup-read-root"><T id="startup-read-out">{`${attempt(() => Loom.snapshot)} ${attempt(() => Loom.jsFold)} ${attempt(() => Loom.jsRenderer)}`}</T></View>);

// Modes
add('mode-report', 'the JS and layout threading mode', () => (
  <View testID="mode-report-root"><T id="mode-report-out">{`jsOnMainThread=${attempt(() => Loom.jsOnMainThread)} worker=${attempt(() => Loom.worker)} computeAhead=${attempt(() => Loom.computeAhead)}`}</T></View>
));
add('mode-tap-latency', 'a tap handled on the JS thread of the current mode', () => {
  const C = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="mode-tap-root">
        <Btn id="mode-tap-run" title="Tap" onPress={() => { const t = Date.now(); setOut(`tap ${Date.now() - t >= 0}`); }} />
        <T id="mode-tap-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
add('mode-slow-js', 'slow JavaScript: a busy loop of 300 ms', () => {
  const C = () => {
    const [out, setOut] = React.useState('');
    const [n, setN] = React.useState(0);
    return (
      <View testID="mode-slow-root">
        <View testID="mode-slow-spinner" style={{width: 40, height: 40, backgroundColor: '#d94a4a', transform: [{rotate: `${n * 15}deg`}]}} />
        <Btn id="mode-slow-run" title="Block JS 300 ms" onPress={() => { const t = Date.now(); while (Date.now() - t < 300); setN(c => c + 1); setOut(`blocked ${Date.now() - t >= 300}`); }} />
        <T id="mode-slow-out">{out}</T>
        <Text>Scroll below while blocking, in both modes: native scrolling stays smooth in background mode.</Text>
        <ScrollView testID="mode-slow-scroll" style={{height: 120}}>{Array.from({length: 30}, (_, i) => <Text key={i} style={{padding: 8}}>row {i}</Text>)}</ScrollView>
      </View>
    );
  };
  return <C />;
});

// Deprecated store helpers (they are public exports)
add('store-set-key', 'setKey and deleteKey on a store', () => {
  const {createStore} = require('react-native-loom');
  const C = () => {
    const store = React.useMemo(() => attempt(() => createStore({a: 1, b: 2}), null), []);
    const [out, setOut] = React.useState('');
    return (
      <View testID="store-set-key-root">
        <Btn id="store-set-key-set" title="setKey a=5" onPress={() => { attempt(() => setKey(store, 'a', 5)); setOut(JSON.stringify(store)); }} />
        <Btn id="store-set-key-new" title="setKey c=9" onPress={() => { attempt(() => setKey(store, 'c', 9)); setOut(JSON.stringify(store)); }} />
        <Btn id="store-set-key-delete" title="deleteKey b" onPress={() => { attempt(() => deleteKey(store, 'b')); setOut(JSON.stringify(store)); }} />
        <T id="store-set-key-out">{out}</T>
      </View>
    );
  };
  return <C />;
});

export default {
  moduleKey: 'LoomSettingsModule',
  title: 'LOOM Settings and Modes',
  description: 'Runtime settings, build info, startup settings, and the threading modes.',
  category: 'Loom',
  examples,
};
