// bindings: one signal written natively or through a JS commit, for the cases that decide whether a binding
// should be native by default. The screen declares plain signals (no `native` option), so the build decides
// which lane they use. It runs every case once when it opens and prints one `[bench] bindings` line per case.
import React, {useEffect, useRef, useState} from 'react';
import {StyleSheet, Text, View} from 'react-native';
import {signal, useLoomSignal, batch} from 'react-native-loom';
import {LoomList} from '@react-native-loom/list';
import {Screen, useScreenReady} from '../components/common';
import {log, windowStart, windowStop} from '../bench/probe';

const nowMs = () => performance.now();

type Sig<T> = {value: T};

const COLORS = ['#e53935', '#8e24aa', '#3949ab', '#039be5', '#00897b', '#7cb342', '#fdd835', '#fb8c00'];
const frame = () => new Promise<void>(resolve => requestAnimationFrame(() => resolve()));
const settle = (ms: number) => new Promise<void>(resolve => setTimeout(resolve, ms));

let write: ((i: number) => void) | null = null;

const styles = StyleSheet.create({
  box: {flex: 1, padding: 8},
  swatch: {width: 120, height: 40, backgroundColor: '#3366ff'},
  sibling: {height: 6, backgroundColor: '#888'},
  small: {width: 10, height: 6, backgroundColor: '#888'},
  wrap: {flexDirection: 'row', flexWrap: 'wrap'},
  row: {height: 24, justifyContent: 'center', paddingHorizontal: 8},
  list: {height: 400},
});

function Leaf() {
  const o = useLoomSignal(1);
  write = i => {
    o.value = 0.3 + 0.7 * ((i % 10) / 10);
  };
  return <View style={[styles.swatch, {opacity: o.value}]} />;
}

function Siblings() {
  const c = useLoomSignal(COLORS[0]);
  write = i => {
    c.value = COLORS[i % COLORS.length];
  };
  return (
    <View>
      {Array.from({length: 50}, (_, i) => (
        <View key={i} style={[styles.sibling, {backgroundColor: c.value}]} />
      ))}
    </View>
  );
}

function Style() {
  const x = useLoomSignal(0);
  const w = useLoomSignal(40);
  write = i => {
    batch(() => {
      x.value = (i % 10) * 10;
      w.value = 40 + (i % 10) * 20;
    });
  };
  return <View style={[styles.swatch, {transform: [{translateX: x.value}], width: w.value}]} />;
}

function Fan({n}: {n: number}) {
  const c = useLoomSignal(COLORS[0]);
  write = i => {
    c.value = COLORS[i % COLORS.length];
  };
  return (
    <View style={styles.wrap}>
      {Array.from({length: n}, (_, i) => (
        <View key={i} style={[styles.small, {backgroundColor: c.value}]} />
      ))}
    </View>
  );
}

function Many50({batched}: {batched: boolean}) {
  const sigs = Array.from({length: 50}, () => useLoomSignal(COLORS[0]));
  write = i => {
    const run = () => {
      for (let k = 0; k < 50; k++) {
        sigs[k].value = COLORS[(i + k) % COLORS.length];
      }
    };
    if (batched) batch(run);
    else run();
  };
  return (
    <View style={styles.wrap}>
      {sigs.map((s, k) => (
        <View key={k} style={[styles.small, {backgroundColor: s.value}]} />
      ))}
    </View>
  );
}

function Many({native, spin = 0}: {native?: boolean; spin?: number}) {
  const c = useLoomSignal(COLORS[0], native === undefined ? undefined : {native});
  write = i => {
    c.value = COLORS[i % COLORS.length];
    if (spin > 0) {
      const until = performance.now() + spin;
      while (performance.now() < until) {
        // keeps the JS thread's CPU clock up, as a JS-lane write does
      }
    }
  };
  return (
    <View style={styles.wrap}>
      {Array.from({length: 300}, (_, i) => (
        <View key={i} style={[styles.small, {backgroundColor: c.value}]} />
      ))}
    </View>
  );
}

const rowSignals = new Map<string, Sig<number>>();
const ITEMS = Array.from({length: 200}, (_, i) => ({id: String(i)}));

function List() {
  write = i => {
    batch(() => {
      rowSignals.forEach(s => {
        s.value = i;
      });
    });
  };
  return (
    <LoomList
      style={styles.list}
      data={ITEMS}
      keyExtractor={item => item.id}
      estimatedItemSize={24}
      renderItem={({item}) => <ListRow id={item.id} />}
    />
  );
}

function ListRow({id}: {id: string}) {
  const n = useLoomSignal(0);
  rowSignals.set(id, n);
  return (
    <View style={styles.row}>
      <Text>{n.value}</Text>
    </View>
  );
}

function Unbound() {
  const sigs = useRef<Sig<number>[]>([]);
  if (sigs.current.length === 0) {
    sigs.current = Array.from({length: 1000}, () => signal(0));
  }
  write = i => {
    const all = sigs.current;
    for (let k = 0; k < all.length; k++) {
      all[k].value = i;
    }
  };
  return <View style={styles.swatch} />;
}

function Subtree() {
  const c = useLoomSignal(COLORS[0]);
  write = i => {
    c.value = COLORS[i % COLORS.length];
  };
  return (
    <View style={styles.wrap}>
      {Array.from({length: 100}, (_, i) => (
        <View key={i} style={[styles.small, {backgroundColor: c.value}]} />
      ))}
    </View>
  );
}

type Case = 'write300j' | 'write300n' | 'write300nb' | 'fan5' | 'fan15' | 'fan50' | 'batch50' | 'sep50' | 'leaf' | 'siblings50' | 'style' | 'list200' | 'write300' | 'unbound' | 'churn';

function CaseView({id}: {id: Case}) {
  switch (id) {
    case 'fan5':
      return <Fan n={5} />;
    case 'fan15':
      return <Fan n={15} />;
    case 'fan50':
      return <Fan n={50} />;
    case 'batch50':
      return <Many50 batched />;
    case 'sep50':
      return <Many50 batched={false} />;
    case 'leaf':
      return <Leaf />;
    case 'siblings50':
      return <Siblings />;
    case 'style':
      return <Style />;
    case 'list200':
      return <List />;
    case 'write300':
      return <Many />;
    case 'write300j':
      return <Many native={false} />;
    case 'write300n':
      return <Many native />;
    case 'write300nb':
      return <Many native spin={8} />;
    case 'unbound':
      return <Unbound />;
    default:
      return null;
  }
}

const median = (v: number[]) => [...v].sort((a, b) => a - b)[Math.floor(v.length / 2)];
const p95 = (v: number[]) => [...v].sort((a, b) => a - b)[Math.min(v.length - 1, Math.ceil(v.length * 0.95) - 1)];
const round = (n: number) => Math.round(n * 100) / 100;

export function BindingsScreen() {
  const [active, setActive] = useState<Case | null>(null);
  const [churnOn, setChurnOn] = useState(false);
  useScreenReady('bindings', true);

  useEffect(() => {
    let alive = true;
    const measure = async (id: Case, chunks: number, perChunk: number) => {
      write = null;
      setActive(id);
      await settle(900);
      const jsSync: number[] = [];
      for (let c = 0; c < chunks && alive; c++) {
        const label = `bd-${id}-${c}`;
        windowStart(label);
        for (let i = 1; i <= perChunk; i++) {
          const t0 = nowMs();
          (write as ((i: number) => void) | null)?.(c * perChunk + i);
          jsSync.push(nowMs() - t0);
          await frame();
        }
        windowStop(label);
        await settle(120);
      }
      setActive(null);
      await settle(300);
      log(
        `[bench] bindings ${JSON.stringify({
          case: id,
          writes: jsSync.length,
          writeCallMs: {median: round(median(jsSync)), p95: round(p95(jsSync))},
        })}`,
      );
    };

    const single = async (id: Case) => {
      write = null;
      setActive(id);
      await settle(1200);
      const call: number[] = [];
      const toFrame: number[] = [];
      for (let k = 1; k <= 20 && alive; k++) {
        const label = `bd-${id}-${k}`;
        await frame();
        windowStart(label);
        const t0 = nowMs();
        (write as ((i: number) => void) | null)?.(k);
        const t1 = nowMs();
        await frame();
        await frame();
        toFrame.push(nowMs() - t0);
        call.push(t1 - t0);
        windowStop(label);
        await settle(120);
      }
      setActive(null);
      await settle(300);
      log(
        `[bench] bindings ${JSON.stringify({
          case: id,
          writes: call.length,
          writeCallMs: {median: round(median(call)), p95: round(p95(call))},
          writeToSecondFrameMs: {median: round(median(toFrame)), p95: round(p95(toFrame))},
        })}`,
      );
    };

    const run = async () => {
      await settle(1500);
      await measure('fan5', 10, 30);
      await measure('fan15', 10, 30);
      await measure('fan50', 10, 30);
      await measure('batch50', 10, 30);
      await measure('sep50', 10, 30);
      await measure('leaf', 10, 30);
      await measure('siblings50', 10, 30);
      await measure('style', 10, 30);
      await measure('list200', 4, 5);
      await single('write300');
      await single('write300j');
      await single('write300n');
      await single('write300nb');
      await measure('unbound', 10, 30);
      // churn: mount and unmount a 100-view bound subtree 50 times.
      const cycle: number[] = [];
      for (let k = 0; k < 10 && alive; k++) {
        const label = `bd-churn-${k}`;
        windowStart(label);
        for (let n = 0; n < 5; n++) {
          const t0 = nowMs();
          setChurnOn(true);
          await frame();
          await frame();
          setChurnOn(false);
          await frame();
          cycle.push(nowMs() - t0);
        }
        windowStop(label);
        await settle(120);
      }
      log(
        `[bench] bindings ${JSON.stringify({
          case: 'churn',
          cycles: cycle.length,
          cycleMs: {median: round(median(cycle)), p95: round(p95(cycle))},
        })}`,
      );
      log('[bench] bindings done');
    };
    run();
    return () => {
      alive = false;
    };
  }, []);

  return (
    <Screen>
      <View style={styles.box}>
        {active ? <CaseView id={active} /> : null}
        {churnOn ? <Subtree /> : null}
      </View>
    </Screen>
  );
}
