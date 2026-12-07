// Screens for the animations post: each runs its own loop (for recording) and uses only React Native and React.
// post-block: the same Animated code on stock and Loom while JavaScript is blocked for 1.5 s every 4 s.
// post-any: an Animated value on a plain View and an Image. post-style: the `transition` style. post-vt: <ViewTransition>.
import React, {startTransition, useEffect, useRef, useState, ViewTransition} from 'react';
import {Animated, Easing, Image, Pressable, StyleSheet, Text, View} from 'react-native';
import {useScreenReady} from '../components/common';

const BG = '#fcfcfc';
const CARD = '#eef0f3';
const CYAN = '#0b87a8';
const ORANGE = '#f0883e';
const PURPLE = '#7c5cdb';
const TEXT = '#1b1b1f';
const SUB = '#6b6b73';

function useLoop(steps: Array<[number, () => void]>, period: number) {
  useEffect(() => {
    let timers: ReturnType<typeof setTimeout>[] = [];
    const run = () => {
      timers = steps.map(([ms, fn]) => setTimeout(fn, ms));
      timers.push(setTimeout(run, period));
    };
    run();
    return () => timers.forEach(clearTimeout);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);
}

function loop(value: Animated.Value, duration: number) {
  return Animated.loop(Animated.timing(value, {toValue: 1, duration, easing: Easing.inOut(Easing.quad), useNativeDriver: false}));
}

export function PostBlockScreen() {
  useScreenReady('post-block', true);
  const width = useRef(new Animated.Value(0)).current;
  const spin = useRef(new Animated.Value(0)).current;
  const slide = useRef(new Animated.Value(0)).current;
  const [ticks, setTicks] = useState(0);
  useEffect(() => {
    const a = loop(width, 1500);
    const b = Animated.loop(Animated.timing(spin, {toValue: 1, duration: 1400, easing: Easing.linear, useNativeDriver: false}));
    const c = loop(slide, 1100);
    a.start();
    b.start();
    c.start();
    const clock = setInterval(() => setTicks(t => t + 1), 50);
    const block = () => {
      const until = Date.now() + 1500;
      while (Date.now() < until) {}
    };
    const blocker = setInterval(block, 4000);
    return () => {
      a.stop();
      b.stop();
      c.stop();
      clearInterval(clock);
      clearInterval(blocker);
    };
  }, [width, spin, slide]);
  return (
    <View style={s.root}>
      <Text style={s.label}>JS thread, a tick every 50 ms</Text>
      <Text style={s.clock}>{String(ticks).padStart(5, '0')}</Text>
      <Text style={s.label}>width, useNativeDriver: false</Text>
      <View style={s.track}>
        <Animated.View style={[s.bar, {width: width.interpolate({inputRange: [0, 1], outputRange: [24, 320]})}]} />
      </View>
      <Text style={s.label}>translateX, useNativeDriver: false</Text>
      <View style={s.track}>
        <Animated.View style={[s.dot, {transform: [{translateX: slide.interpolate({inputRange: [0, 1], outputRange: [0, 260]})}]}]} />
      </View>
      <Text style={s.label}>rotate, useNativeDriver: false</Text>
      <Animated.View style={[s.square, {transform: [{rotate: spin.interpolate({inputRange: [0, 1], outputRange: ['0deg', '360deg']})}]}]} />
    </View>
  );
}

const LOGO = require('../../assets/bootsplash/logo.png');

function useCycle() {
  const t = useRef(new Animated.Value(0)).current;
  useEffect(() => {
    const a = Animated.loop(Animated.timing(t, {toValue: 1, duration: 2400, easing: Easing.inOut(Easing.cubic), useNativeDriver: false}));
    a.start();
    return () => a.stop();
  }, [t]);
  return t;
}

// A: transform on a plain View. B: opacity and translateX on an Image. C: width and backgroundColor on a plain View.
export function PostAnyAScreen() {
  useScreenReady('post-any-a', true);
  const t = useCycle();
  const rotate = t.interpolate({inputRange: [0, 1], outputRange: ['0deg', '360deg']});
  const scale = t.interpolate({inputRange: [0, 0.5, 1], outputRange: [1, 1.4, 1]});
  return (
    <View style={s.root}>
      <Text style={s.label}>{'<View style={{transform: [{rotate}, {scale}]}} />'}</Text>
      <View style={s.stage}>
        <View style={[s.square, {transform: [{rotate}, {scale}]}]} />
      </View>
      <Text style={s.label}>{'<View style={{width, backgroundColor}} />'}</Text>
      <View style={s.track}>
        <View style={[s.bar, {width: t.interpolate({inputRange: [0, 1], outputRange: [32, 320]}), backgroundColor: t.interpolate({inputRange: [0, 1], outputRange: [CYAN, PURPLE]})}]} />
      </View>
    </View>
  );
}

export function PostAnyBScreen() {
  useScreenReady('post-any-b', true);
  const t = useCycle();
  const slide = t.interpolate({inputRange: [0, 0.5, 1], outputRange: [-90, 90, -90]});
  const fade = t.interpolate({inputRange: [0, 0.5, 1], outputRange: [1, 0.25, 1]});
  return (
    <View style={s.root}>
      <Text style={s.label}>{'<Image style={{opacity, transform: [{translateX}]}} />'}</Text>
      <View style={s.stage}>
        <Image source={LOGO} resizeMode="contain" style={[s.logo, {opacity: fade, transform: [{translateX: slide}]}]} />
      </View>
    </View>
  );
}

export function PostAnyCScreen() {
  useScreenReady('post-any-c', true);
  const t = useCycle();
  return (
    <View style={s.root}>
      <Text style={s.label}>{'<View style={{width, backgroundColor}} />'}</Text>
      <View style={s.track}>
        <View style={[s.bar, {width: t.interpolate({inputRange: [0, 1], outputRange: [32, 320]}), backgroundColor: t.interpolate({inputRange: [0, 1], outputRange: [CYAN, PURPLE]})}]} />
      </View>
    </View>
  );
}

const FAQ = [
  {q: 'Does it run on the JS thread?', a: 'No. Loom moves the style on the UI thread, frame by frame.'},
  {q: 'Do I need a library?', a: 'No. It is a style prop, nothing to import.'},
  {q: 'What about height: auto?', a: 'It animates to the height the content needs.'},
];

export function PostStyleScreen() {
  useScreenReady('post-style', true);
  const [open, setOpen] = useState(-1);
  const [on, setOn] = useState(false);
  useLoop(
    [
      [700, () => setOpen(0)],
      [2400, () => setOpen(1)],
      [4100, () => setOpen(2)],
      [5800, () => setOpen(-1)],
      [1200, () => setOn(true)],
      [4600, () => setOn(false)],
    ],
    7400,
  );
  return (
    <View style={s.root}>
      <Pressable onPress={() => setOn(v => !v)}>
        <View
          style={[
            s.pill,
            {
              backgroundColor: on ? ORANGE : PURPLE,
              borderRadius: on ? 28 : 8,
              width: on ? 280 : 160,
              opacity: on ? 1 : 0.7,
              transform: [{rotate: on ? '4deg' : '0deg'}],
              transition: {duration: 500, easing: 'ease-in-out'},
            } as never,
          ]}>
          <Text style={s.pillText}>{on ? 'Done' : 'Tap me'}</Text>
        </View>
      </Pressable>
      <View style={s.faq}>
        {FAQ.map((item, i) => (
          <Pressable key={item.q} onPress={() => setOpen(o => (o === i ? -1 : i))} style={s.faqItem}>
            <Text style={[s.q, {color: open === i ? CYAN : TEXT, transition: 400} as never]}>{item.q}</Text>
            <View style={{height: open === i ? 'auto' : 0, overflow: 'hidden', transition: {duration: 400, easing: 'ease-out'}} as never}>
              <Text style={s.a}>{item.a}</Text>
            </View>
          </Pressable>
        ))}
        <Text style={s.footer}>Everything below follows as it opens</Text>
      </View>
    </View>
  );
}

const TILES = [
  {id: 'a', color: '#e4572e', title: 'Sunrise'},
  {id: 'b', color: '#2e86ab', title: 'Harbour'},
  {id: 'c', color: '#76b041', title: 'Meadow'},
  {id: 'd', color: '#f3a712', title: 'Dunes'},
  {id: 'e', color: '#a8577e', title: 'Orchard'},
  {id: 'f', color: '#4a5859', title: 'Fjord'},
];

export function PostVtScreen() {
  useScreenReady('post-vt', true);
  const [filter, setFilter] = useState(false);
  const [open, setOpen] = useState<string | null>(null);
  const [order, setOrder] = useState(TILES);
  const tx = (fn: () => void) => startTransition(fn);
  useLoop(
    [
      [900, () => tx(() => setFilter(true))],
      [2400, () => tx(() => setFilter(false))],
      [3900, () => tx(() => setOpen('b'))],
      [5900, () => tx(() => setOpen(null))],
      [7300, () => tx(() => setOrder(o => [...o].reverse()))],
      [8800, () => tx(() => setOrder(TILES))],
    ],
    10400,
  );
  const shown = order.filter((t, i) => !filter || i % 2 === 0);
  const tile = TILES.find(t => t.id === open);
  return (
    <View style={s.root}>
      {tile ? (
        <ViewTransition name={`tile-${tile.id}`}>
          <View style={[s.hero, {backgroundColor: tile.color}]}>
            <Text style={s.heroText}>{tile.title}</Text>
          </View>
        </ViewTransition>
      ) : (
        <View style={s.grid}>
          {shown.map(t => (
            <ViewTransition key={t.id} name={`tile-${t.id}`}>
              <Pressable onPress={() => tx(() => setOpen(t.id))} style={[s.tile, {backgroundColor: t.color}]}>
                <Text style={s.tileText}>{t.title}</Text>
              </Pressable>
            </ViewTransition>
          ))}
        </View>
      )}
    </View>
  );
}

const s = StyleSheet.create({
  root: {flex: 1, backgroundColor: BG, padding: 20, gap: 10},
  label: {color: SUB, fontSize: 14, marginTop: 6},
  clock: {color: CYAN, fontSize: 56, fontWeight: '800', fontVariant: ['tabular-nums']},
  track: {height: 36, borderRadius: 10, backgroundColor: CARD, justifyContent: 'center'},
  bar: {height: 36, borderRadius: 10, backgroundColor: CYAN},
  dot: {width: 36, height: 36, borderRadius: 18, backgroundColor: ORANGE},
  square: {width: 72, height: 72, borderRadius: 14, backgroundColor: PURPLE, alignSelf: 'center'},
  stage: {height: 120, borderRadius: 14, backgroundColor: CARD, alignItems: 'center', justifyContent: 'center'},
  logo: {width: 90, height: 90},
  pill: {height: 56, alignSelf: 'center', alignItems: 'center', justifyContent: 'center', marginTop: 8},
  pillText: {color: '#fff', fontSize: 18, fontWeight: '700'},
  faq: {marginTop: 18, borderRadius: 16, backgroundColor: CARD, padding: 14},
  faqItem: {paddingVertical: 10, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: '#d4d7dc'},
  q: {fontSize: 17, fontWeight: '700'},
  a: {color: SUB, fontSize: 15, paddingTop: 8, lineHeight: 21},
  footer: {color: SUB, fontSize: 14, paddingTop: 14},
  grid: {flexDirection: 'row', flexWrap: 'wrap', gap: 12},
  tile: {width: 150, height: 150, borderRadius: 18, padding: 14, justifyContent: 'flex-end'},
  tileText: {color: '#fff', fontSize: 18, fontWeight: '700'},
  hero: {width: '100%', height: 360, borderRadius: 24, padding: 20, justifyContent: 'flex-end'},
  heroText: {color: '#fff', fontSize: 34, fontWeight: '800'},
});
