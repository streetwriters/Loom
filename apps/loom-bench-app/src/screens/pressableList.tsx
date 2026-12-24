// pressable-list: 200 Pressables with a function style whose keys differ by primitive values. Prints medians as
// `[bench] pressable-list ...`: mount (render to passive effects), rerender (a parent render that changes an unrelated
// prop), then stays mounted so presses can be driven from outside (adb input tap) and timed on the native side.
import React, {useEffect, useLayoutEffect, useState} from 'react';
import {Pressable, StyleSheet, Text, View} from 'react-native';
import {Screen, useScreenReady} from '../components/common';
import {log} from '../bench/probe';

const N = 200;
const REPEATS = 8;
const wait = (ms: number) => new Promise<void>(resolve => setTimeout(resolve, ms));
const passive = {last: 0};
let control: {mount: (on: boolean) => void; tick: () => void} | null = null;

function median(values: number[]) {
  const sorted = [...values].sort((a, b) => a - b);
  return sorted[Math.floor(sorted.length / 2)];
}

function Host() {
  const [on, setOn] = useState(false);
  const [tick, setTick] = useState(0);
  control = {mount: setOn, tick: () => setTick(t => t + 1)};
  useLayoutEffect(() => {
    passive.last = 0;
  });
  useEffect(() => {
    passive.last = performance.now();
  });
  if (!on) {
    return null;
  }
  const rows = [];
  for (let i = 0; i < N; i++) {
    // `tick` is unrelated to the style: the parent re-render reaches every Pressable.
    rows.push(<PressableRow key={i} index={i} tick={tick} />);
  }
  return <View>{rows}</View>;
}

// Not memoized, so the re-render reaches each Pressable the way a parent render does in an app.
function PressableRow({index, tick}: {index: number; tick: number}) {
  return (
    <Pressable
      accessibilityLabel={`row ${index}`}
      testID={`row-${index}`}
      data-tick={tick}
      style={({pressed}) => [styles.row, pressed && styles.pressed]}>
      <Text>{`row ${index}`}</Text>
    </Pressable>
  );
}

export function PressableListScreen() {
  useScreenReady('pressable-list', true);
  useEffect(() => {
    (async () => {
      await wait(800);
      const mount: number[] = [];
      const rerender: number[] = [];
      for (let i = 0; i < REPEATS; i++) {
        let start = performance.now();
        control!.mount(true);
        await wait(500);
        mount.push(passive.last - start);
        start = performance.now();
        control!.tick();
        await wait(300);
        rerender.push(passive.last - start);
        if (i < REPEATS - 1) {
          control!.mount(false);
          await wait(300);
        }
      }
      log(`[bench] pressable-list n=${N} mount=${median(mount).toFixed(2)}ms rerender=${median(rerender).toFixed(2)}ms`);
      log('[bench] pressable-list done');
    })();
  }, []);
  return (
    <Screen>
      <Host />
    </Screen>
  );
}

const styles = StyleSheet.create({
  row: {height: 48, paddingHorizontal: 16, justifyContent: 'center', backgroundColor: '#fff'},
  pressed: {opacity: 0.5, backgroundColor: '#eee'},
});
