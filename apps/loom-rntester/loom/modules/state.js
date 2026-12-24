import * as React from 'react';
import {Pressable, ScrollView, Text, TextInput, View, Modal, I18nManager} from 'react-native';
import {
  signal,
  computed,
  effect,
  batch,
  untracked,
  isSignal,
  isSignalsUsed,
  IS_SIGNAL,
  useLoomSignal,
  useLoomState,
  useLoomComputed,
  useLoomEffect,
  useLoomLayoutEffect,
  useLoomMount,
  useLoomStore,
  createStore,
  snapshot,
  isStore,
  loomComponent,
} from 'react-native-loom';
import {Btn, Frame, Out, each, show, swatch, useRenders} from './state.shared';

// Target: 100 examples (RNTester's closest, ViewExample/TextExample, has 40-60); written: 101. Every Loom example has a useState twin
// ("plain") that must render the same text; the render counts are what differs.

const EDGE = {
  zero: [0, 1],
  negative: [-5, 5],
  'negative-zero': [-0, 0],
  nan: [NaN, 1],
  empty: ['', 'x'],
  null: [null, 'x'],
  undefined: [undefined, 'x'],
  huge: [Number.MAX_SAFE_INTEGER, 1],
  fraction: [0.1 + 0.2, 1],
  object: [{a: {b: 1}}, {a: {b: 2}}],
  array: [[1, 2, 3], []],
  boolean: [true, false],
  'long-string': ['x'.repeat(2000), 'y'],
};

// ---- signal ---------------------------------------------------------------------------------------------------

function SignalEdge({first, second, plain}) {
  const s = useLoomSignal(first);
  const [p, setP] = React.useState(first);
  const renders = useRenders();
  const value = plain ? p : s.value;
  return (
    <Frame id="state-edge">
      <Out id="edge-value">{show(value)}</Out>
      <Out id="edge-renders">{renders}</Out>
      <Btn id="edge-set" title="Set" onPress={() => (plain ? setP(second) : (s.value = second))} />
      <Btn id="edge-reset" title="Reset" onPress={() => (plain ? setP(first) : (s.value = first))} />
    </Frame>
  );
}

function SignalDefaultAndWrite({plain}) {
  const count = useLoomSignal(0, {name: 'count'});
  const [n, setN] = React.useState(0);
  const renders = useRenders();
  return (
    <Frame id="state-signal">
      <Text testID="signal-text">{plain ? n : count.value}</Text>
      <Out id="signal-renders">{renders}</Out>
      <Btn id="signal-inc" title="Increment" onPress={() => (plain ? setN(v => v + 1) : count.value++)} />
    </Frame>
  );
}

function SignalPeekSubscribe() {
  const s = useLoomSignal(1);
  const [log, setLog] = React.useState('');
  const subscribed = React.useRef(null);
  React.useEffect(() => {
    subscribed.current = s.subscribe(v => setLog(l => `${l}${v},`));
    return () => subscribed.current();
  }, [s]);
  return (
    <Frame id="state-peek">
      <Out id="peek-peek">{String(s.peek())}</Out>
      <Out id="peek-log">{log}</Out>
      <Btn id="peek-inc" title="Write" onPress={() => (s.value = s.peek() + 1)} />
      <Btn id="peek-unsub" title="Unsubscribe" onPress={() => subscribed.current()} />
    </Frame>
  );
}

function SignalOutsideComponent() {
  const outside = React.useRef(signal(10, {name: 'outside'})).current;
  const [seen, setSeen] = React.useState(0);
  React.useEffect(() => outside.subscribe(v => setSeen(v)), [outside]);
  return (
    <Frame id="state-outside">
      <Out id="outside-seen">{seen}</Out>
      <Btn id="outside-write" title="Write outside" onPress={() => (outside.value = outside.peek() + 1)} />
    </Frame>
  );
}

function RapidToggle({batched}) {
  const s = useLoomSignal(0);
  const renders = useRenders();
  const seen = React.useRef(0);
  const [notified, setNotified] = React.useState(0);
  React.useEffect(() => s.subscribe(() => (seen.current += 1)), [s]);
  return (
    <Frame id="state-rapid">
      <Text testID="rapid-value">{s.value}</Text>
      <Out id="rapid-renders">{renders}</Out>
      <Out id="rapid-notified">{notified}</Out>
      <Btn
        id="rapid-run"
        title="100 writes"
        onPress={() => {
          seen.current = 0;
          const run = () => {
            for (let i = 0; i < 100; i++) s.value = i + 1;
          };
          if (batched) batch(run);
          else run();
          setNotified(seen.current);
        }}
      />
    </Frame>
  );
}

function MountRemount() {
  const [mounted, setMounted] = React.useState(true);
  const [mounts, setMounts] = React.useState(0);
  const Inner = React.useMemo(
    () =>
      function Inner() {
        const s = useLoomSignal(5);
        useLoomMount(() => {
          setMounts(n => n + 1);
        });
        return (
          <View>
            <Text testID="remount-value">{s.value}</Text>
            <Btn id="remount-inc" title="Inc" onPress={() => s.value++} />
          </View>
        );
      },
    [],
  );
  return (
    <Frame id="state-remount">
      {mounted ? <Inner /> : <Out id="remount-gone">unmounted</Out>}
      <Out id="remount-mounts">{mounts}</Out>
      <Btn id="remount-toggle" title="Toggle" onPress={() => setMounted(m => !m)} />
    </Frame>
  );
}

function SignalInitializer() {
  const calls = React.useRef(0);
  const s = useLoomSignal(() => {
    calls.current += 1;
    return 7;
  });
  const [, force] = React.useState(0);
  return (
    <Frame id="state-init">
      <Text testID="init-value">{s.value}</Text>
      <Out id="init-calls">{calls.current}</Out>
      <Btn id="init-force" title="Render" onPress={() => force(n => n + 1)} />
    </Frame>
  );
}

function SignalMarkers() {
  const s = signal(1);
  const c = computed(() => s.value + 1);
  return (
    <Frame id="state-markers">
      <Out id="markers-signal">{String(isSignal(s))}</Out>
      <Out id="markers-computed">{String(isSignal(c))}</Out>
      <Out id="markers-plain">{String(isSignal({value: 1}))}</Out>
      <Out id="markers-null">{String(isSignal(null))}</Out>
      <Out id="markers-symbol">{String(s[IS_SIGNAL] === true)}</Out>
      <Out id="markers-used">{String(isSignalsUsed())}</Out>
    </Frame>
  );
}

function SignalAsPrimitive() {
  const s = useLoomSignal(3);
  const [msg, setMsg] = React.useState('');
  return (
    <Frame id="state-primitive">
      <Btn
        id="primitive-run"
        title="Use as a number"
        onPress={() => {
          try {
            setMsg(String(s + 1));
          } catch (e) {
            setMsg('throws');
          }
        }}
      />
      <Out id="primitive-out">{msg}</Out>
    </Frame>
  );
}

// ---- computed -------------------------------------------------------------------------------------------------

function ComputedBasic({plain}) {
  const a = useLoomSignal(2);
  const b = useLoomSignal(3);
  const [pa, setPa] = React.useState(2);
  const [pb, setPb] = React.useState(3);
  const runs = React.useRef(0);
  const sum = useLoomComputed(() => {
    runs.current += 1;
    return a.value + b.value;
  });
  const renders = useRenders();
  return (
    <Frame id="state-computed">
      <Text testID="computed-sum">{plain ? pa + pb : sum.value}</Text>
      <Out id="computed-runs">{plain ? '-' : runs.current}</Out>
      <Out id="computed-renders">{renders}</Out>
      <Btn id="computed-a" title="A+1" onPress={() => (plain ? setPa(v => v + 1) : a.value++)} />
      <Btn id="computed-b" title="B+1" onPress={() => (plain ? setPb(v => v + 1) : b.value++)} />
    </Frame>
  );
}

function ComputedChain() {
  const base = useLoomSignal(1);
  const double = useLoomComputed(() => base.value * 2);
  const quad = useLoomComputed(() => double.value * 2);
  return (
    <Frame id="state-chain">
      <Text testID="chain-quad">{quad.value}</Text>
      <Btn id="chain-inc" title="Inc" onPress={() => base.value++} />
    </Frame>
  );
}

function ComputedDiamond() {
  const base = useLoomSignal(1);
  const left = useLoomComputed(() => base.value + 1);
  const right = useLoomComputed(() => base.value * 10);
  const runs = React.useRef(0);
  const join = useLoomComputed(() => {
    runs.current += 1;
    return left.value + right.value;
  });
  return (
    <Frame id="state-diamond">
      <Text testID="diamond-join">{join.value}</Text>
      <Out id="diamond-runs">{runs.current}</Out>
      <Btn id="diamond-inc" title="Inc" onPress={() => base.value++} />
    </Frame>
  );
}

function ComputedConditional() {
  const useA = useLoomSignal(true);
  const a = useLoomSignal('a');
  const b = useLoomSignal('b');
  const runs = React.useRef(0);
  const picked = useLoomComputed(() => {
    runs.current += 1;
    return useA.value ? a.value : b.value;
  });
  return (
    <Frame id="state-conditional">
      <Text testID="conditional-value">{picked.value}</Text>
      <Out id="conditional-runs">{runs.current}</Out>
      <Btn id="conditional-flip" title="Flip" onPress={() => (useA.value = !useA.value)} />
      <Btn id="conditional-b" title="Write b" onPress={() => (b.value += 'b')} />
      <Btn id="conditional-a" title="Write a" onPress={() => (a.value += 'a')} />
    </Frame>
  );
}

function ComputedLatestClosure({plain}) {
  const [prop, setProp] = React.useState(1);
  const base = useLoomSignal(10);
  const sum = useLoomComputed(() => base.value + prop);
  return (
    <Frame id="state-closure">
      <Text testID="closure-sum">{plain ? 10 + prop : sum.value}</Text>
      <Btn id="closure-prop" title="Prop+1" onPress={() => setProp(p => p + 1)} />
      <Btn id="closure-base" title="Base+1" onPress={() => base.value++} />
    </Frame>
  );
}

// ---- effect ---------------------------------------------------------------------------------------------------

function EffectCleanup() {
  const s = useLoomSignal(0);
  const log = useLoomSignal('');
  useLoomEffect(() => {
    const v = s.value;
    untracked(() => (log.value += `run${v} `));
    return () => untracked(() => (log.value += `clean${v} `));
  });
  return (
    <Frame id="state-effect">
      <Text testID="effect-log">{log.value}</Text>
      <Btn id="effect-inc" title="Inc" onPress={() => s.value++} />
    </Frame>
  );
}

function EffectDispose() {
  const s = useLoomSignal(0);
  const [runs, setRuns] = React.useState(0);
  const dispose = React.useRef(null);
  React.useEffect(() => {
    dispose.current = effect(() => {
      s.value;
      setRuns(n => n + 1);
    });
    return () => dispose.current();
  }, [s]);
  return (
    <Frame id="state-dispose">
      <Out id="dispose-runs">{runs}</Out>
      <Btn id="dispose-inc" title="Inc" onPress={() => s.value++} />
      <Btn id="dispose-stop" title="Dispose" onPress={() => dispose.current()} />
    </Frame>
  );
}

function LayoutEffectOrder() {
  const [log, setLog] = React.useState('');
  const s = useLoomSignal(0);
  useLoomLayoutEffect(() => {
    s.value;
    setLog(l => `${l}L`);
  });
  useLoomEffect(() => {
    s.value;
    setLog(l => `${l}E`);
  });
  return (
    <Frame id="state-order">
      <Out id="order-log">{log}</Out>
      <Btn id="order-inc" title="Inc" onPress={() => s.value++} />
    </Frame>
  );
}

function MountCleanup() {
  const [shown, setShown] = React.useState(true);
  const [log, setLog] = React.useState('');
  const Child = React.useMemo(
    () =>
      function Child() {
        useLoomMount(() => {
          setLog(l => `${l}mount `);
          return () => setLog(l => `${l}cleanup `);
        });
        return <Text testID="mountcleanup-child">child</Text>;
      },
    [],
  );
  return (
    <Frame id="state-mountcleanup">
      {shown ? <Child /> : null}
      <Out id="mountcleanup-log">{log}</Out>
      <Btn id="mountcleanup-toggle" title="Toggle" onPress={() => setShown(v => !v)} />
    </Frame>
  );
}

function BatchAndUntracked() {
  const a = useLoomSignal(0);
  const b = useLoomSignal(0);
  const runs = React.useRef(0);
  const sum = useLoomComputed(() => {
    runs.current += 1;
    return a.value + b.value;
  });
  const [ret, setRet] = React.useState('');
  const hidden = useLoomSignal(0);
  const seen = useLoomComputed(() => untracked(() => hidden.value) + a.value);
  return (
    <Frame id="state-batch">
      <Text testID="batch-sum">{sum.value}</Text>
      <Out id="batch-runs">{runs.current}</Out>
      <Out id="batch-return">{ret}</Out>
      <Text testID="batch-seen">{seen.value}</Text>
      <Btn
        id="batch-both"
        title="Batch both"
        onPress={() => setRet(String(batch(() => {
          a.value++;
          b.value++;
          return 'done';
        })))}
      />
      <Btn id="batch-nested" title="Nested" onPress={() => batch(() => batch(() => { a.value++; b.value++; }))} />
      <Btn id="batch-hidden" title="Write untracked" onPress={() => hidden.value++} />
    </Frame>
  );
}

function UseLoomStateKeys() {
  const form = useLoomState({name: 'Ada', age: 36});
  return (
    <Frame id="state-keys">
      <Text testID="keys-name">{form.name.value}</Text>
      <Text testID="keys-age">{form.age.value}</Text>
      <Btn id="keys-name-write" title="Rename" onPress={() => (form.name.value = 'Bo')} />
      <Btn id="keys-age-write" title="Age+1" onPress={() => form.age.value++} />
    </Frame>
  );
}

// ---- stores ---------------------------------------------------------------------------------------------------

function StoreBasic({plain}) {
  const store = useLoomStore({user: {name: 'Ada'}, todos: ['a']});
  const [user, setUser] = React.useState({name: 'Ada'});
  const [todos, setTodos] = React.useState(['a']);
  const renders = useRenders();
  return (
    <Frame id="state-store">
      <Text testID="store-name">{plain ? user.name : store.user.name}</Text>
      <Text testID="store-todos">{plain ? todos.join(',') : store.todos.join(',')}</Text>
      <Out id="store-renders">{renders}</Out>
      <Btn id="store-rename" title="Rename" onPress={() => (plain ? setUser({name: 'Bo'}) : (store.user.name = 'Bo'))} />
      <Btn id="store-push" title="Push" onPress={() => (plain ? setTodos(t => [...t, 'b']) : store.todos.push('b'))} />
      <Btn id="store-pop" title="Pop" onPress={() => (plain ? setTodos(t => t.slice(0, -1)) : store.todos.pop())} />
      <Btn id="store-splice" title="Splice" onPress={() => (plain ? setTodos(t => t.slice(1)) : store.todos.splice(0, 1))} />
      <Btn id="store-length" title="Length 0" onPress={() => (plain ? setTodos([]) : (store.todos.length = 0))} />
    </Frame>
  );
}

function StoreKeys() {
  const store = useLoomStore({a: 1});
  return (
    <Frame id="state-storekeys">
      <Text testID="storekeys-keys">{Object.keys(store).join(',')}</Text>
      <Text testID="storekeys-b">{store.b === undefined ? 'none' : String(store.b)}</Text>
      <Btn id="storekeys-add" title="Add b" onPress={() => (store.b = 2)} />
      <Btn id="storekeys-delete" title="Delete b" onPress={() => delete store.b} />
      <Btn id="storekeys-reset" title="Set b undefined" onPress={() => (store.b = undefined)} />
    </Frame>
  );
}

function StoreSnapshot() {
  const store = useLoomStore({items: [{id: 1, n: 'a'}, {id: 2, n: 'b'}], other: {x: 1}});
  const [log, setLog] = React.useState('');
  const before = React.useRef(null);
  return (
    <Frame id="state-snapshot">
      <Btn
        id="snapshot-take"
        title="Take"
        onPress={() => {
          before.current = snapshot(store);
          setLog(`items ${isStore(store.items)} snap ${isStore(before.current)}`);
        }}
      />
      <Btn
        id="snapshot-change-other"
        title="Change other"
        onPress={() => {
          store.other.x++;
          const now = snapshot(store);
          setLog(`items kept ${now.items === before.current.items} other kept ${now.other === before.current.other}`);
        }}
      />
      <Btn
        id="snapshot-change-item"
        title="Change item"
        onPress={() => {
          store.items[0].n = 'z';
          const now = snapshot(store);
          setLog(`items kept ${now.items === before.current.items} second kept ${now.items[1] === before.current.items[1]}`);
        }}
      />
      <Btn id="snapshot-plain" title="Plain value" onPress={() => setLog(`plain ${snapshot(3)} ${isStore({})}`)} />
      <Out id="snapshot-log">{log}</Out>
    </Frame>
  );
}

function StoreGlobal() {
  const app = React.useRef(createStore({count: 0, nested: {list: [1]}}, {name: 'app'})).current;
  return (
    <Frame id="state-global">
      <Text testID="global-count">{app.count}</Text>
      <Text testID="global-list">{app.nested.list.join(',')}</Text>
      <Btn id="global-inc" title="Inc" onPress={() => app.count++} />
      <Btn id="global-nested" title="Push nested" onPress={() => app.nested.list.push(app.nested.list.length + 1)} />
    </Frame>
  );
}

// ---- components -----------------------------------------------------------------------------------------------

const Price = loomComponent(({amount, label}) => (
  <Text testID="component-price">
    {label.value} {amount.value.toFixed(2)}
  </Text>
));

let bodyRuns = 0;
const Once = loomComponent(({text}) => {
  bodyRuns += 1;
  return <Text testID="once-text">{text.value}</Text>;
});

function LoomComponentProps() {
  const [amount, setAmount] = React.useState(1);
  const [label, setLabel] = React.useState('Total');
  return (
    <Frame id="state-component">
      <Price amount={amount} label={label} />
      <Btn id="component-amount" title="Amount+1" onPress={() => setAmount(a => a + 1)} />
      <Btn id="component-label" title="Label" onPress={() => setLabel(l => l + '!')} />
    </Frame>
  );
}

function BodyRunsOnce() {
  const [text, setText] = React.useState('a');
  return (
    <Frame id="state-once">
      <Once text={text} />
      <Out id="once-runs">{bodyRuns}</Out>
      <Btn id="once-change" title="Change prop" onPress={() => setText(t => t + 'a')} />
    </Frame>
  );
}

function PassingSignals() {
  const count = useLoomSignal(0);
  const Child = React.useMemo(() => loomComponent(({n}) => <Text testID="passing-child">{n.value}</Text>), []);
  return (
    <Frame id="state-passing">
      <Child n={count} />
      <Btn id="passing-inc" title="Inc" onPress={() => count.value++} />
    </Frame>
  );
}

// ---- reading modes --------------------------------------------------------------------------------------------

const shared = {session: signal(null), items: createStore({list: []})};

function ReadingBinding() {
  const count = useLoomSignal(0);
  const renders = useRenders();
  return (
    <Frame id="state-read-binding">
      <Text testID="binding-text" style={{color: count.value % 2 ? '#d94a4a' : '#4a90d9'}}>{count.value * 2} items</Text>
      <View testID="binding-view" style={{...swatch, width: 40 + count.value * 10, opacity: 1 - count.value * 0.1}} />
      <Out id="binding-renders">{renders}</Out>
      <Btn id="binding-inc" title="Inc" onPress={() => count.value++} />
    </Frame>
  );
}

function ReadingTracked() {
  const session = useLoomSignal(null);
  const renders = useRenders();
  if (session.value == null) {
    return (
      <Frame id="state-read-tracked">
        <Out id="tracked-state">signed out</Out>
        <Out id="tracked-renders">{renders}</Out>
        <Btn id="tracked-in" title="Sign in" onPress={() => (session.value = 'ada')} />
      </Frame>
    );
  }
  return (
    <Frame id="state-read-tracked">
      <Out id="tracked-state">signed in as {session.value}</Out>
      <Out id="tracked-renders">{renders}</Out>
      <Btn id="tracked-out" title="Sign out" onPress={() => (session.value = null)} />
    </Frame>
  );
}

function ReadingChoose() {
  const items = useLoomStore({list: []});
  const renders = useRenders();
  const isEmpty = useLoomComputed(() => items.list.length === 0);
  const emptyRenders = React.useRef(0);
  const Empty = React.useMemo(
    () =>
      function Empty() {
        emptyRenders.current += 1;
        return <Text testID="choose-empty">{isEmpty.value ? 'empty' : 'has items'}</Text>;
      },
    [isEmpty],
  );
  return (
    <Frame id="state-read-choose">
      <Empty />
      <Out id="choose-parent-renders">{renders}</Out>
      <Out id="choose-empty-renders">{emptyRenders.current}</Out>
      <Btn id="choose-add" title="Add" onPress={() => items.list.push(items.list.length)} />
      <Btn id="choose-clear" title="Clear" onPress={() => (items.list.length = 0)} />
    </Frame>
  );
}

function ReadingHandler() {
  const form = useLoomState({email: 'a@b.c', password: 'x'});
  const [out, setOut] = React.useState('');
  const renders = useRenders();
  return (
    <Frame id="state-read-handler">
      <Btn id="handler-submit" title="Submit" onPress={() => setOut(`${form.email.value}|${form.password.value}`)} />
      <Btn id="handler-edit" title="Edit" onPress={() => (form.email.value = 'new@b.c')} />
      <Out id="handler-out">{out}</Out>
      <Out id="handler-renders">{renders}</Out>
    </Frame>
  );
}

function ReadingDependency() {
  const a = useLoomSignal(1);
  const log = useLoomSignal('');
  const double = useLoomComputed(() => a.value * 2);
  useLoomEffect(() => {
    const v = double.value;
    untracked(() => (log.value += `${v} `));
  });
  return (
    <Frame id="state-read-dependency">
      <Text testID="dependency-double">{double.value}</Text>
      <Text testID="dependency-log">{log.value}</Text>
      <Btn id="dependency-inc" title="Inc" onPress={() => a.value++} />
    </Frame>
  );
}

// ---- native ---------------------------------------------------------------------------------------------------

const NATIVE_PROPS = {
  opacity: s => <View testID="native-target" style={{...swatch, opacity: s.value}} />,
  width: s => <View testID="native-target" style={{...swatch, width: 20 + s.value * 80}} />,
  color: s => <Text testID="native-target" style={{color: s.value > 0.5 ? '#d94a4a' : '#4a90d9'}}>color</Text>,
  text: s => <Text testID="native-target">{Math.round(s.value * 100)}</Text>,
  background: s => <View testID="native-target" style={{...swatch, backgroundColor: s.value > 0.5 ? '#d94a4a' : '#4a90d9'}} />,
  transform: s => <View testID="native-target" style={{...swatch, transform: [{translateX: s.value * 60}]}} />,
};

function NativeSignal({prop, native}) {
  const s = useLoomSignal(0.25, {native});
  const renders = useRenders();
  return (
    <Frame id="state-native">
      {NATIVE_PROPS[prop](s)}
      <Out id="native-renders">{renders}</Out>
      <Btn id="native-write" title="Write" onPress={() => (s.value = 0.75)} />
      <Btn id="native-reset" title="Reset" onPress={() => (s.value = 0.25)} />
    </Frame>
  );
}

function NativeFallback() {
  const fn = useLoomSignal(() => 1, {native: true});
  const platform = useLoomSignal(null, {native: true});
  const renders = useRenders();
  return (
    <Frame id="state-native-fallback">
      <View testID="fallback-target" style={swatch} accessibilityLabel={String(typeof fn.value)} />
      <Out id="fallback-renders">{renders}</Out>
      <Btn id="fallback-write" title="Write function" onPress={() => (fn.value = () => 2)} />
      <Btn id="fallback-null" title="Write null" onPress={() => (platform.value = null)} />
    </Frame>
  );
}

function NativeInRead() {
  const s = useLoomSignal(1, {native: true});
  const renders = useRenders();
  return (
    <Frame id="state-native-read">
      <Out id="nativeread-body">{s.value}</Out>
      <Out id="nativeread-renders">{renders}</Out>
      <Btn id="nativeread-write" title="Write" onPress={() => s.value++} />
    </Frame>
  );
}

// ---- inputs ---------------------------------------------------------------------------------------------------

function InputFollowsSignal() {
  const text = useLoomSignal('hello');
  const renders = useRenders();
  return (
    <Frame id="state-input">
      <TextInput testID="input-field" value={text} onChangeText={t => (text.value = t)} style={{borderWidth: 1, padding: 4}} />
      <Text testID="input-mirror">{text.value}</Text>
      <Out id="input-renders">{renders}</Out>
      <Btn id="input-clear" title="Clear" onPress={() => (text.value = '')} />
      <Btn id="input-upper" title="Upper" onPress={() => (text.value = text.peek().toUpperCase())} />
    </Frame>
  );
}

function FilteringWhatsTyped() {
  const text = useLoomSignal('');
  return (
    <Frame id="state-filter">
      <TextInput
        testID="filter-field"
        value={text}
        onChangeText={t => (text.value = t.replace(/[^0-9]/g, ''))}
        style={{borderWidth: 1, padding: 4}}
      />
      <Text testID="filter-mirror">{text.value}</Text>
    </Frame>
  );
}

// ---- patterns -------------------------------------------------------------------------------------------------

const screenStore = createStore({tab: 'a', form: {email: '', agree: false}});

function PatternGlobal() {
  return (
    <Frame id="state-pattern-global">
      <Text testID="pg-tab">{screenStore.tab}</Text>
      <Btn id="pg-b" title="Tab b" onPress={() => (screenStore.tab = 'b')} />
      <Btn id="pg-a" title="Tab a" onPress={() => (screenStore.tab = 'a')} />
    </Frame>
  );
}

function PatternScreen() {
  const screen = useLoomStore({step: 1, done: false});
  return (
    <Frame id="state-pattern-screen">
      <Text testID="ps-step">{screen.step}</Text>
      <Text testID="ps-done">{String(screen.done)}</Text>
      <Btn id="ps-next" title="Next" onPress={() => { screen.step++; screen.done = screen.step > 2; }} />
    </Frame>
  );
}

function PatternForm() {
  const form = useLoomState({email: '', password: ''});
  const valid = useLoomComputed(() => form.email.value.includes('@') && form.password.value.length >= 4);
  return (
    <Frame id="state-pattern-form">
      <TextInput testID="pf-email" value={form.email} onChangeText={t => (form.email.value = t)} style={{borderWidth: 1}} />
      <TextInput testID="pf-password" value={form.password} onChangeText={t => (form.password.value = t)} style={{borderWidth: 1}} />
      <Text testID="pf-valid">{valid.value ? 'valid' : 'invalid'}</Text>
    </Frame>
  );
}

function PatternFrequent() {
  const ticks = useLoomSignal(0, {native: true});
  const renders = useRenders();
  const timer = React.useRef(null);
  return (
    <Frame id="state-pattern-frequent">
      <Text testID="pfreq-ticks">{ticks.value}</Text>
      <Out id="pfreq-renders">{renders}</Out>
      <Btn
        id="pfreq-run"
        title="60 writes"
        onPress={() => {
          let n = 0;
          clearInterval(timer.current);
          timer.current = setInterval(() => {
            ticks.value = ++n;
            if (n === 60) clearInterval(timer.current);
          }, 4);
        }}
      />
    </Frame>
  );
}

const ThemeContext = React.createContext('light');

function PatternContext() {
  const theme = useLoomSignal('light');
  const Reader = React.useMemo(
    () =>
      function Reader() {
        const t = React.useContext(ThemeContext);
        return <Text testID="pctx-theme">{t.value}</Text>;
      },
    [],
  );
  return (
    <ThemeContext.Provider value={theme}>
      <Frame id="state-pattern-context">
        <Reader />
        <Btn id="pctx-flip" title="Flip" onPress={() => (theme.value = theme.value === 'light' ? 'dark' : 'light')} />
      </Frame>
    </ThemeContext.Provider>
  );
}

function PatternPersist() {
  const saved = React.useRef({});
  const store = useLoomStore({n: 1});
  const [restored, setRestored] = React.useState('');
  return (
    <Frame id="state-pattern-persist">
      <Btn id="ppersist-save" title="Save" onPress={() => (saved.current = JSON.parse(JSON.stringify(snapshot(store))))} />
      <Btn id="ppersist-change" title="Change" onPress={() => (store.n = 99)} />
      <Btn id="ppersist-restore" title="Restore" onPress={() => { Object.assign(store, saved.current); setRestored(String(store.n)); }} />
      <Out id="ppersist-out">{restored}</Out>
    </Frame>
  );
}

function PatternHidden() {
  const count = useLoomSignal(0);
  const [visible, setVisible] = React.useState(true);
  return (
    <Frame id="state-pattern-hidden">
      <View style={{display: visible ? 'flex' : 'none'}}>
        <Text testID="phidden-count">{count.value}</Text>
      </View>
      <Btn id="phidden-inc" title="Inc while hidden" onPress={() => count.value++} />
      <Btn id="phidden-toggle" title="Toggle" onPress={() => setVisible(v => !v)} />
    </Frame>
  );
}

function PatternList() {
  const rows = useLoomStore({items: [1, 2, 3]});
  return (
    <Frame id="state-pattern-list">
      {rows.items.map((n, i) => (
        <Text key={i} testID={`plist-${i}`}>{n}</Text>
      ))}
      <Btn id="plist-add" title="Add" onPress={() => rows.items.push(rows.items.length + 1)} />
      <Btn id="plist-reverse" title="Reverse" onPress={() => rows.items.reverse()} />
    </Frame>
  );
}

function PatternAnimation() {
  const x = useLoomSignal(0, {native: true});
  return (
    <Frame id="state-pattern-animation">
      <View testID="panim-target" style={{...swatch, transform: [{translateX: x.value}]}} />
      <Btn id="panim-move" title="Move" onPress={() => (x.value = 100)} />
      <Btn id="panim-back" title="Back" onPress={() => (x.value = 0)} />
    </Frame>
  );
}

// ---- compiler -------------------------------------------------------------------------------------------------

function CompilerSurfaces() {
  const count = useLoomSignal(2);
  const label = useLoomSignal('n');
  const renders = useRenders();
  return (
    <Frame id="state-compiler">
      <Text testID="compiler-template">{`${label.value}=${count.value}`}</Text>
      <Text testID="compiler-condition">{count.value > 2 ? 'big' : 'small'}</Text>
      <Text testID="compiler-plain">{`${show({a: 1})}`}</Text>
      <Out id="compiler-renders">{renders}</Out>
      <Btn id="compiler-inc" title="Inc" onPress={() => count.value++} />
    </Frame>
  );
}

function CompilerRow() {
  const rows = useLoomStore({items: [{id: 1, title: 'a', done: false}, {id: 2, title: 'b', done: true}]});
  return (
    <Frame id="state-compiler-row">
      {rows.items.map(item => (
        <Pressable key={item.id} testID={`crow-${item.id}`} onPress={() => (item.done = !item.done)}>
          <Text testID={`crow-text-${item.id}`}>{item.title}: {item.done ? 'done' : 'open'}</Text>
        </Pressable>
      ))}
    </Frame>
  );
}

function CompilerMissed() {
  const s = useLoomSignal(1);
  const frozen = s.peek();
  return (
    <Frame id="state-compiler-missed">
      <Text testID="missed-peek">peeked {frozen}</Text>
      <Btn id="missed-inc" title="Inc" onPress={() => s.value++} />
      <Text testID="missed-note">A read the compiler cannot bind is a warning in development.</Text>
    </Frame>
  );
}

// ---- migration ------------------------------------------------------------------------------------------------

function MigratePlain() {
  const [coupon, setCoupon] = React.useState('');
  const [items, setItems] = React.useState([{id: 1, qty: 1, price: 5}, {id: 2, qty: 2, price: 3}]);
  const total = items.reduce((s, i) => s + i.qty * i.price, 0) * (coupon === 'HALF' ? 0.5 : 1);
  const renders = useRenders();
  return (
    <Frame id="state-migrate-plain">
      <TextInput testID="mp-coupon" value={coupon} onChangeText={setCoupon} style={{borderWidth: 1}} />
      <Text testID="mp-total">{total.toFixed(2)}</Text>
      <Out id="mp-renders">{renders}</Out>
      <Btn id="mp-add" title="Qty+1 on first" onPress={() => setItems(list => list.map((i, k) => (k ? i : {...i, qty: i.qty + 1})))} />
    </Frame>
  );
}

function MigrateLoom() {
  const coupon = useLoomSignal('');
  const cart = useLoomStore({items: [{id: 1, qty: 1, price: 5}, {id: 2, qty: 2, price: 3}]});
  const total = useLoomComputed(() => cart.items.reduce((s, i) => s + i.qty * i.price, 0) * (coupon.value === 'HALF' ? 0.5 : 1));
  const renders = useRenders();
  return (
    <Frame id="state-migrate-loom">
      <TextInput testID="ml-coupon" value={coupon} onChangeText={t => (coupon.value = t)} style={{borderWidth: 1}} />
      <Text testID="ml-total">{total.value.toFixed(2)}</Text>
      <Out id="ml-renders">{renders}</Out>
      <Btn id="ml-add" title="Qty+1 on first" onPress={() => cart.items[0].qty++} />
    </Frame>
  );
}

// ---- contexts -------------------------------------------------------------------------------------------------

function InScroll({children}) {
  return (
    <ScrollView testID="state-scroll" style={{maxHeight: 180}}>
      {children}
    </ScrollView>
  );
}

function InModal() {
  const [open, setOpen] = React.useState(false);
  const s = useLoomSignal(0);
  return (
    <Frame id="state-modal">
      <Btn id="modal-open" title="Open" onPress={() => setOpen(true)} />
      <Modal visible={open} transparent onRequestClose={() => setOpen(false)}>
        <View style={{marginTop: 120, backgroundColor: '#fff', padding: 16}}>
          <Text testID="modal-value">{s.value}</Text>
          <Btn id="modal-inc" title="Inc" onPress={() => s.value++} />
          <Btn id="modal-close" title="Close" onPress={() => setOpen(false)} />
        </View>
      </Modal>
    </Frame>
  );
}

function InNestedText() {
  const s = useLoomSignal(1);
  return (
    <Frame id="state-nested">
      <Text testID="nested-outer">
        outer <Text testID="nested-inner" style={{fontWeight: 'bold'}}>{s.value}</Text> end
      </Text>
      <Btn id="nested-inc" title="Inc" onPress={() => s.value++} />
    </Frame>
  );
}

function InRtl() {
  const s = useLoomSignal(1);
  return (
    <View style={{direction: 'rtl'}} testID="state-rtl">
      <Text testID="rtl-value">{s.value}</Text>
      <Btn id="rtl-inc" title="Inc" onPress={() => s.value++} />
      <Out id="rtl-forced">{String(I18nManager.isRTL)}</Out>
    </View>
  );
}

function InFontScale() {
  const s = useLoomSignal(1);
  return (
    <Frame id="state-fontscale">
      <Text testID="fontscale-value" allowFontScaling={false} style={{fontSize: 24}}>{s.value}</Text>
      <Text testID="fontscale-scaled" style={{fontSize: 24}}>{s.value}</Text>
      <Btn id="fontscale-inc" title="Inc" onPress={() => s.value++} />
    </Frame>
  );
}

function InTransform() {
  const s = useLoomSignal(0);
  return (
    <Frame id="state-transform">
      <View style={{transform: [{rotate: '10deg'}, {scale: 1.1}]}}>
        <Text testID="transform-value">{s.value}</Text>
      </View>
      <Btn id="transform-inc" title="Inc" onPress={() => s.value++} />
    </Frame>
  );
}

function InDisplay() {
  const s = useLoomSignal(0);
  const [mode, setMode] = React.useState('flex');
  return (
    <Frame id="state-display">
      <View style={{display: mode}}>
        <Text testID="display-value">{s.value}</Text>
      </View>
      <Btn id="display-inc" title="Inc" onPress={() => s.value++} />
      <Btn id="display-none" title="none" onPress={() => setMode('none')} />
      <Btn id="display-contents" title="contents" onPress={() => setMode('contents')} />
      <Btn id="display-flex" title="flex" onPress={() => setMode('flex')} />
    </Frame>
  );
}

// ---- combinations ---------------------------------------------------------------------------------------------

function CombinationSignalsDrivePaintAndText() {
  const progress = useLoomSignal(0, {native: true});
  return (
    <Frame id="state-combo">
      <View testID="combo-bar" style={{height: 10, backgroundColor: '#ddd'}}>
        <View style={{height: 10, width: progress.value * 200, backgroundColor: '#4a90d9'}} />
      </View>
      <Text testID="combo-text">{Math.round(progress.value * 100)}%</Text>
      <Btn id="combo-half" title="50%" onPress={() => (progress.value = 0.5)} />
      <Btn id="combo-full" title="100%" onPress={() => (progress.value = 1)} />
    </Frame>
  );
}

function CombinationStoreAndSignalAndState() {
  const s = useLoomSignal(0);
  const store = useLoomStore({n: 0});
  const [r, setR] = React.useState(0);
  const total = useLoomComputed(() => s.value + store.n + r);
  return (
    <Frame id="state-combo-mixed">
      <Text testID="mixed-total">{total.value}</Text>
      <Btn id="mixed-signal" title="Signal" onPress={() => s.value++} />
      <Btn id="mixed-store" title="Store" onPress={() => store.n++} />
      <Btn id="mixed-react" title="React" onPress={() => setR(v => v + 1)} />
    </Frame>
  );
}

// ---- signals reach any View or Text, whichever renderer runs ---------------------------------------------------

function FallbackLabel({text}) {
  return <Text testID="propsig-value">{text}</Text>;
}
function FallbackProp() {
  const count = useLoomSignal(1);
  return (
    <Frame id="state-fallback-prop">
      <FallbackLabel text={count} />
      <Btn id="propsig-set" title="Set" onPress={() => count.value++} />
    </Frame>
  );
}

const FallbackContext = React.createContext(null);
function FallbackContextLabel() {
  const sig = React.useContext(FallbackContext);
  return <Text testID="ctxsig-value">{sig}</Text>;
}
function FallbackInContext() {
  const count = useLoomSignal(1);
  return (
    <Frame id="state-fallback-context">
      <FallbackContext.Provider value={count}>
        <FallbackContextLabel />
      </FallbackContext.Provider>
      <Btn id="ctxsig-set" title="Set" onPress={() => count.value++} />
    </Frame>
  );
}

function useFallbackCounter() {
  const sig = useLoomSignal(1);
  return [sig, () => sig.value++];
}
function FallbackFromHook() {
  const [sig, bump] = useFallbackCounter();
  return (
    <Frame id="state-fallback-hook">
      <Text testID="hooksig-value">{sig}</Text>
      <Btn id="hooksig-set" title="Set" onPress={bump} />
    </Frame>
  );
}

function FallbackStorePath() {
  const store = useLoomStore({user: {name: 'Ada'}});
  return (
    <Frame id="state-fallback-store">
      <Text testID="storepath-value">{store.user.name}</Text>
      <Btn id="storepath-set" title="Set" onPress={() => (store.user.name = 'Bob')} />
    </Frame>
  );
}

function FallbackStyleArray() {
  const width = useLoomSignal(40);
  const [measured, setMeasured] = React.useState(0);
  return (
    <Frame id="state-fallback-style">
      <View testID="stylearray-box" onLayout={event => setMeasured(Math.round(event.nativeEvent.layout.width))} style={[{height: 20, backgroundColor: '#4a90d9'}, {width}]} />
      <Out id="stylearray-value">{`width ${measured}`}</Out>
      <Btn id="stylearray-set" title="Set" onPress={() => (width.value = 80)} />
    </Frame>
  );
}

const plainOrLoom = (name, title, render) => [
  {name, title: `LOOM: ${title}`, render: () => render(false)},
  {name: `${name}-plain`, title: `LOOM: ${title} (useState twin)`, render: () => render(true)},
];

const examples = [
  ...plainOrLoom('signal-default', 'signal default and write', plain => <SignalDefaultAndWrite plain={plain} />),
  ...Object.entries(EDGE).flatMap(([key, [first, second]]) => plainOrLoom(`signal-edge-${key}`, `signal edge value ${key}`, plain => <SignalEdge first={first} second={second} plain={plain} />)),
  {name: 'signal-peek-subscribe', title: 'LOOM: peek, subscribe and unsubscribe', render: SignalPeekSubscribe},
  {name: 'signal-outside', title: 'LOOM: a signal outside a component', render: SignalOutsideComponent},
  {name: 'signal-rapid', title: 'LOOM: 100 rapid writes', render: () => <RapidToggle batched={false} />},
  {name: 'signal-rapid-batched', title: 'LOOM: 100 rapid writes in a batch', render: () => <RapidToggle batched />},
  {name: 'signal-remount', title: 'LOOM: mount, unmount and remount', render: MountRemount},
  {name: 'signal-initializer', title: 'LOOM: useLoomSignal initializer runs once', render: SignalInitializer},
  {name: 'signal-markers', title: 'LOOM: isSignal, IS_SIGNAL and isSignalsUsed', render: SignalMarkers},
  {name: 'signal-as-primitive', title: 'LOOM: a signal used as a primitive throws', render: SignalAsPrimitive},
  ...plainOrLoom('computed-basic', 'computed from two signals', plain => <ComputedBasic plain={plain} />),
  {name: 'computed-chain', title: 'LOOM: computed chain', render: ComputedChain},
  {name: 'computed-diamond', title: 'LOOM: computed diamond runs once per write', render: ComputedDiamond},
  {name: 'computed-conditional', title: 'LOOM: computed with conditional dependencies', render: ComputedConditional},
  ...plainOrLoom('computed-closure', 'useLoomComputed sees the latest closure', plain => <ComputedLatestClosure plain={plain} />),
  {name: 'effect-cleanup', title: 'LOOM: effect cleanup before the next run', render: EffectCleanup},
  {name: 'effect-dispose', title: 'LOOM: effect and its dispose function', render: EffectDispose},
  {name: 'effect-layout-order', title: 'LOOM: layout effect before effect', render: LayoutEffectOrder},
  {name: 'mount-cleanup', title: 'LOOM: useLoomMount and its cleanup', render: MountCleanup},
  {name: 'batch-untracked', title: 'LOOM: batch, nested batch and untracked', render: BatchAndUntracked},
  {name: 'state-keys', title: 'LOOM: useLoomState, one signal per key', render: UseLoomStateKeys},
  ...plainOrLoom('store-basic', 'store read, write, push, pop, splice, length', plain => <StoreBasic plain={plain} />),
  {name: 'store-keys', title: 'LOOM: store keys added, deleted and set undefined', render: StoreKeys},
  {name: 'store-snapshot', title: 'LOOM: snapshot identity and isStore', render: StoreSnapshot},
  {name: 'store-global', title: 'LOOM: createStore at module scope with a name', render: StoreGlobal},
  {name: 'component-props', title: 'LOOM: loomComponent props arrive as signals', render: LoomComponentProps},
  {name: 'component-runs-once', title: 'LOOM: loomComponent body runs once', render: BodyRunsOnce},
  {name: 'propsig', title: 'LOOM: a signal passed as a prop to a Text', render: FallbackProp},
  {name: 'ctxsig', title: 'LOOM: a signal read from context into a Text', render: FallbackInContext},
  {name: 'hooksig', title: 'LOOM: a signal returned by a custom hook into a Text', render: FallbackFromHook},
  {name: 'storepath', title: 'LOOM: a store member path in a Text', render: FallbackStorePath},
  {name: 'stylearray', title: 'LOOM: a signal as a style array leaf', render: FallbackStyleArray},
  {name: 'component-passing-signals', title: 'LOOM: passing a signal to a child', render: PassingSignals},
  {name: 'reading-binding', title: 'LOOM: a read in a View or Text is a binding', render: ReadingBinding},
  {name: 'reading-tracked', title: 'LOOM: a read in the body is a tracked render', render: ReadingTracked},
  {name: 'reading-choose', title: 'LOOM: read a computed instead of a hot value', render: ReadingChoose},
  {name: 'reading-handler', title: 'LOOM: a read in a handler is just a value', render: ReadingHandler},
  {name: 'reading-dependency', title: 'LOOM: a read in a computed or effect is a dependency', render: ReadingDependency},
  ...Object.keys(NATIVE_PROPS).flatMap(prop => [
    {name: `native-${prop}`, title: `LOOM: native signal drives ${prop}`, render: () => <NativeSignal prop={prop} native />},
    {name: `native-${prop}-js`, title: `LOOM: JS-bound signal drives ${prop}`, render: () => <NativeSignal prop={prop} native={false} />},
  ]),
  {name: 'native-fallback', title: 'LOOM: values native cannot hold fall back to a binding', render: NativeFallback},
  {name: 'native-body-read', title: 'LOOM: a native signal read in the body renders', render: NativeInRead},
  {name: 'input-follows-signal', title: 'LOOM: TextInput value follows a signal', render: InputFollowsSignal},
  {name: 'pattern-filtering', title: "LOOM: filtering what's typed", render: FilteringWhatsTyped},
  {name: 'pattern-global', title: 'LOOM: global state', render: PatternGlobal},
  {name: 'pattern-screen', title: 'LOOM: state for one screen', render: PatternScreen},
  {name: 'pattern-form', title: 'LOOM: a form', render: PatternForm},
  {name: 'pattern-list', title: 'LOOM: a list in a store', render: PatternList},
  {name: 'pattern-frequent', title: 'LOOM: frequent updates', render: PatternFrequent},
  {name: 'pattern-animation', title: 'LOOM: animation by a native signal', render: PatternAnimation},
  {name: 'pattern-context', title: 'LOOM: a signal through Context', render: PatternContext},
  {name: 'pattern-persist', title: 'LOOM: persisting state through a snapshot', render: PatternPersist},
  {name: 'pattern-hidden', title: 'LOOM: a hidden screen keeps updating', render: PatternHidden},
  {name: 'compiler-surfaces', title: 'LOOM: compiler: bindings in templates and conditions', render: CompilerSurfaces},
  {name: 'compiler-row', title: 'LOOM: compiler: reads in a list row', render: CompilerRow},
  {name: 'compiler-missed', title: 'LOOM: compiler: a missed read', render: CompilerMissed},
  {name: 'migrate-plain', title: 'LOOM: migrating a screen, the useState starting point', render: MigratePlain},
  {name: 'migrate-loom', title: 'LOOM: migrating a screen, the Loom result', render: MigrateLoom},
  {name: 'context-scroll', title: 'LOOM: signals inside a ScrollView', render: () => <InScroll><ReadingBinding /></InScroll>},
  {name: 'context-modal', title: 'LOOM: signals inside a Modal', render: InModal},
  {name: 'context-nested-text', title: 'LOOM: a signal in nested Text', render: InNestedText},
  {name: 'context-rtl', title: 'LOOM: signals in RTL', render: InRtl},
  {name: 'context-font-scale', title: 'LOOM: signals with a font scale', render: InFontScale},
  {name: 'context-transform', title: 'LOOM: signals under a transform', render: InTransform},
  {name: 'context-display', title: 'LOOM: signals under display none and contents', render: InDisplay},
  {name: 'combo-native-progress', title: 'LOOM: a native signal drives width and text', render: CombinationSignalsDrivePaintAndText},
  {name: 'combo-mixed', title: 'LOOM: signal, store and useState in one computed', render: CombinationStoreAndSignalAndState},
];

export default {
  moduleKey: 'LoomState',
  title: 'LOOM State',
  description: 'Signals, computed values, effects, stores, components, reading modes, native updates, patterns and migration.',
  category: 'Loom',
  examples,
};
