// bindcut: one signal bound to n views on the JavaScript lane or the native lane, n = 2, 5, 10, 15, run A B A B.
// Each case prints its write-call time; the probe's `cpu` line per window gives main and JS thread time.
import React, {useEffect, useState} from 'react';
import {StyleSheet, View} from 'react-native';
import {useLoomSignal} from 'react-native-loom';
import {Screen, useScreenReady} from '../components/common';
import {log, windowStart, windowStop} from '../bench/probe';

const COLORS = ['#e53935', '#8e24aa', '#3949ab', '#039be5', '#00897b', '#7cb342', '#fdd835', '#fb8c00'];
const frame = () => new Promise<void>(resolve => requestAnimationFrame(() => resolve()));
const settle = (ms: number) => new Promise<void>(resolve => setTimeout(resolve, ms));
const median = (v: number[]) => [...v].sort((a, b) => a - b)[Math.floor(v.length / 2)];

let write: ((i: number) => void) | null = null;

const styles = StyleSheet.create({
  wrap: {flexDirection: 'row', flexWrap: 'wrap', padding: 8},
  small: {width: 20, height: 20, margin: 2},
});

function Fan({n, native}: {n: number; native: boolean}) {
  const c = useLoomSignal(COLORS[0], {native});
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

export function BindingsCutoffScreen() {
  const [active, setActive] = useState<{n: number; native: boolean} | null>(null);
  useScreenReady('bindcut', true);
  useEffect(() => {
    (async () => {
      await settle(1500);
      for (const n of [2, 5, 10, 15]) {
        for (const native of [false, true, false, true]) {
          write = null;
          setActive({n, native});
          await settle(900);
          const label = `bc-${n}-${native ? 'n' : 'j'}`;
          const call: number[] = [];
          windowStart(label);
          for (let i = 1; i <= 120; i++) {
            const t0 = performance.now();
            (write as any)?.(i);
            call.push(performance.now() - t0);
            await frame();
          }
          windowStop(label);
          setActive(null);
          await settle(300);
          log(`[bench] bindcut ${JSON.stringify({n, lane: native ? 'native' : 'js', callMs: Math.round(median(call) * 100) / 100})}`);
        }
      }
      log('[bench] bindcut done');
    })();
  }, []);
  return <Screen>{active ? <Fan n={active.n} native={active.native} /> : null}</Screen>;
}
