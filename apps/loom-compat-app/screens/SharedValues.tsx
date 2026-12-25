/**
 * Shared values as Loom native values (`react-native-loom/reanimated`). The two bars run side by side, one through
 * `useAnimatedStyle` and one through `fromShared`: they are level in every frame.
 *   first      the value a view mounts with
 *   followed   the value after `withTiming` on the UI thread, as native has it
 *   layout     a height driven by the value, laid out natively
 *   heard      a listener on a derived condition
 *   late       a view mounted after the value moved gets the current one
 *   dropped    the value with no view following it any more
 *   stopped    no listener is left then
 *   sync       a write on the UI runtime from the JavaScript thread
 */
import React, {useEffect, useRef, useState} from 'react';
import {Text, View} from 'react-native';
import Animated, {Easing, ReduceMotion, useAnimatedStyle, useSharedValue, withRepeat, withTiming} from 'react-native-reanimated';
import {runOnUISync} from 'react-native-worklets';
import {fromShared} from 'react-native-loom/reanimated';
import {near, report, wait} from '../report';

const CELLS = Array.from({length: 100}, (_, i) => i);

export default function SharedValues() {
  const progress = useSharedValue(0.25);
  const open = useSharedValue(false);
  const loop = useSharedValue(0);
  const p = fromShared(progress);
  const isOpen = fromShared(open);
  const x = fromShared(loop);
  const [shown, setShown] = useState(true);
  const [late, setLate] = useState(false);
  const height = useRef(-1);
  const lateHeight = useRef(-1);
  const bar = useAnimatedStyle(() => ({transform: [{translateX: loop.value * 280}]}));
  // The same prop from both: the native value wins.
  const still = useAnimatedStyle(() => ({transform: [{translateX: 100 + loop.value}]}));
  // Set while the shared value has Loom's listener.
  const listening = () => (p as any).tree.link.handle.value !== undefined;

  useEffect(() => {
    (async () => {
      const first = p.get() as number;
      const same = fromShared(progress) === p;
      const flips: unknown[] = [];
      const sub = p.isAbove(0.5).addListener(v => flips.push(v));
      loop.value = withRepeat(withTiming(1, {duration: 1500, easing: Easing.linear, reduceMotion: ReduceMotion.Never}), -1, true, undefined, ReduceMotion.Never);
      await wait(500);
      const heightBefore = height.current;
      progress.value = withTiming(1, {duration: 300, reduceMotion: ReduceMotion.Never});
      open.value = true;
      await wait(700);
      const followed = p.get() as number;
      const heightAfter = height.current;
      setLate(true);
      await wait(300);
      const lateAt = lateHeight.current;
      runOnUISync(() => {
        'worklet';
        progress.value = 0.75;
      });
      await wait(200);
      const synced = p.get() as number;
      const syncedHeight = height.current;
      sub.remove();
      setShown(false);
      setLate(false);
      await wait(300);
      const stopped = !listening();
      progress.value = 0.4;
      await wait(200);
      const dropped = p.get() as number;
      setShown(true);
      await wait(400);
      report('react-native-loom fromShared', {
        first,
        firstRead: near(first, 0.25, 0.001),
        same,
        followed,
        follows: near(followed, 1, 0.001),
        heightBefore,
        heightAfter,
        layoutStart: near(heightBefore, 30),
        layoutEnd: near(heightAfter, 60),
        heard: JSON.stringify(flips),
        listens: flips[0] === true,
        lateAt,
        lateMount: near(lateAt, 60),
        synced,
        syncedHeight,
        sync: near(synced, 0.75, 0.001) && near(syncedHeight, 50),
        dropped,
        unfollowed: near(dropped, 0.4, 0.001),
        stopped,
        restarted: listening(),
        remounted: near(height.current, 36),
        open: isOpen.get() === 1,
      });
    })();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  return (
    <View style={{flex: 1, padding: 16, paddingTop: 70, backgroundColor: '#fff'}}>
      <Animated.View style={[{width: 40, height: 40, backgroundColor: '#ff0000'}, bar]} />
      <View style={{width: 40, height: 40, backgroundColor: '#0000ff', transform: [{translateX: x.multiply(280)}]}} />
      <Animated.View style={[{width: 40, height: 24, backgroundColor: '#00ffff', transform: [{translateX: x.multiply(280)}]}, still]} />
      {shown && (
        <View
          onLayout={e => (height.current = e.nativeEvent.layout.height)}
          style={{height: p.interpolate([0, 1], [20, 60]), backgroundColor: p.interpolate([0, 1], ['#ffff00', '#00aa00'])}}
        />
      )}
      {late && (
        <View
          onLayout={e => (lateHeight.current = e.nativeEvent.layout.height)}
          style={{height: p.multiply(60), backgroundColor: '#ff00ff'}}
        />
      )}
      <Text>one shared value, 100 views</Text>
      <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>
        {CELLS.map(i => (
          <View
            key={i}
            style={{
              width: 24,
              height: 24,
              margin: 2,
              backgroundColor: '#08f',
              opacity: x.multiply(100).subtract(i).clamp(0.15, 1),
              transform: [{scale: isOpen.select(1, 0.3)}, {rotate: x.multiply(90)}],
            }}
          />
        ))}
      </View>
    </View>
  );
}
