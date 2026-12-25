/**
 * Loom's native values as shared values (`toShared`). A scroll view moves three bars: one natively, one through
 * `useAnimatedStyle` and one through `useDerivedValue` as well. They are level in every frame.
 *   read       the value from the JavaScript thread
 *   once       the value in a worklet, with nothing following it
 *   springs    a native spring, followed on its way
 *   chained    a shared value that goes through a native value and back
 *   refused    writes, on both runtimes
 *   stopped    nothing is followed once nothing reads it
 */
import React, {useEffect, useRef, useState} from 'react';
import {ScrollView, View} from 'react-native';
import Animated, {useAnimatedReaction, useAnimatedStyle, useDerivedValue, useSharedValue} from 'react-native-reanimated';
import {runOnUISync} from 'react-native-worklets';
import {useScrollSource} from 'react-native-loom';
import {fromShared, toShared} from 'react-native-loom/reanimated';
import {near, report, wait} from '../report';

const throws = (fn: () => void) => {
  try {
    fn();
    return false;
  } catch {
    return true;
  }
};

function Followers({scroll, open}: {scroll: any; open: any}) {
  const y = toShared(scroll.y);
  const spring = toShared(fromShared(open).multiply(100).spring());
  const chained = toShared(fromShared(open).multiply(2));
  const x = useDerivedValue(() => y.value * 0.2);
  const steps = useSharedValue(0);
  const last = useSharedValue(-1);
  const heard = useSharedValue(-1);
  const bar = useAnimatedStyle(() => ({transform: [{translateX: y.value * 0.2}]}));
  const derived = useAnimatedStyle(() => ({transform: [{translateX: x.value}]}));
  useAnimatedReaction(
    () => spring.value,
    value => {
      steps.value += 1;
      last.value = value;
    },
  );
  useAnimatedReaction(
    () => chained.value,
    value => {
      heard.value = value;
    },
  );
  Followers.seen = () => ({steps: steps.value, last: last.value, heard: heard.value});
  return (
    <>
      <Animated.View style={[{width: 40, height: 40, backgroundColor: '#ff0000'}, bar]} />
      <View style={{width: 40, height: 40, backgroundColor: '#0000ff', transform: [{translateX: scroll.y.multiply(0.2)}]}} />
      <Animated.View style={[{width: 40, height: 24, backgroundColor: '#00ffff'}, derived]} />
    </>
  );
}
Followers.seen = () => ({steps: 0, last: 0, heard: 0});

export default function NativeShared() {
  const scroll = useScrollSource();
  const open = useSharedValue(0);
  const list = useRef<React.ComponentRef<typeof ScrollView>>(null);
  const [shown, setShown] = useState(true);

  useEffect(() => {
    (async () => {
      await wait(400);
      for (let i = 0; i < 4; i++) {
        list.current?.scrollTo({y: i % 2 ? 0 : 1400, animated: true});
        await wait(700);
      }
      list.current?.scrollTo({y: 700, animated: false});
      await wait(200);
      open.value = 1;
      await wait(1200);
      const seen = Followers.seen();
      const y = toShared(scroll.y);
      const plus = toShared(scroll.y.add(5));
      const past = toShared<boolean>(scroll.y.isAbove(100));
      const color = toShared<string>(scroll.y.interpolate([0, 1400], ['#000000', '#ffffff']));
      const once = runOnUISync(() => {
        'worklet';
        return [plus.value, past.value, color.value, plus.get()];
      });
      const refusedUI = runOnUISync(() => {
        'worklet';
        try {
          (y as any).value = 3;
          return false;
        } catch {
          return true;
        }
      });
      const followed = () => runOnUISync(() => {
        'worklet';
        return (globalThis as any).__loomFollowed.size;
      });
      const following = followed();
      setShown(false);
      await wait(400);
      const left = followed();
      setShown(true);
      await wait(400);
      report('react-native-loom toShared', {
        read: near(y.value, 700, 0.5) && past.value === true,
        same: toShared(scroll.y) === y && fromShared(y as any) === scroll.y,
        once: JSON.stringify(once),
        reads: near(once[0] as number, 705, 0.5) && once[1] === true && String(once[2]).startsWith('rgba(12') && once[3] === once[0],
        ...seen,
        springs: seen.steps > 10 && near(seen.last, 100, 0.001),
        chained: seen.heard === 2,
        refused: throws(() => ((y as any).value = 3)) && refusedUI,
        following,
        follows: following === 3,
        stopped: left === 0,
        restarted: followed() === 3,
      });
    })();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  return (
    <View style={{flex: 1, padding: 16, paddingTop: 70, backgroundColor: '#fff'}}>
      <View style={{height: 110}}>{shown && <Followers scroll={scroll} open={open} />}</View>
      <ScrollView ref={list} onScroll={scroll} style={{height: 400, flexGrow: 0}}>
        <View style={{height: 3000, backgroundColor: '#eee'}} />
      </ScrollView>
    </View>
  );
}
