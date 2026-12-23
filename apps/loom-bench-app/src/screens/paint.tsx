import React, {useState} from 'react';
import {Pressable, ScrollView, Text, View} from 'react-native';
import {noise, useLoomSignal, useScrollSource, useGestureSource} from 'react-native-loom';
import {
  above,
  arc,
  bleed,
  circle,
  clock,
  color,
  each,
  group,
  linear,
  oval,
  paint,
  path,
  radial,
  roundRect,
  svg,
  sweep,
  toImage,
  taps,
} from '@react-native-loom/paint';
import {useMotionSource} from '@react-native-loom/motion';
import {GestureDetector, usePanGesture} from 'react-native-gesture-handler';
import Animated, {useAnimatedReaction, useAnimatedStyle, useSharedValue, withRepeat, withSpring, withTiming} from 'react-native-reanimated';
import {scheduleOnRN} from 'react-native-worklets';
import {useScreenReady} from '../components/common';
import {useTheme} from '../theme';

const BLUE = '#61dafb';

function Card({width = 300, height = 180}: {width?: number; height?: number}) {
  const gesture = useGestureSource();
  const spin = clock.loop(6000);
  const card = paint(({w, h}) => [
    bleed(36),
    roundRect({w, h, radius: 20, fill: '#0f1420', shadow: {color: BLUE, blur: 28}}),
    roundRect({w, h, radius: 20, fill: linear([0, 0], [w, h], ['#1e2a4a', '#0f1420', '#2a1e4a'])}),
    roundRect({w, h, radius: 20, fill: radial([gesture.focalX, gesture.focalY], 170, [color(BLUE).alpha(gesture.pressed.mul(0.35)), 'transparent'])}),
    roundRect({
      w,
      h,
      radius: 20,
      stroke: {width: 2, color: sweep([w.div(2), h.div(2)], [BLUE, '#c084fc', '#f472b6', BLUE], spin.lerp(0, 360))},
    }),
    above([
      each(taps.life(700), tap =>
        circle({
          x: tap.x,
          y: tap.y,
          radius: tap.age.progress(700).lerp(0, 120),
          fill: color(BLUE).alpha(tap.age.progress(700).fade(0.35)),
        }),
      ),
    ]),
  ]);
  return (
    <View onTouchStart={gesture} testID="paint-card" style={{width, height, padding: 20, justifyContent: 'flex-end'}} paint={card}>
      <Text style={{color: '#fff', fontSize: 20, letterSpacing: 2}}>•••• •••• •••• 4242</Text>
      <Text style={{color: '#9aa4b2', marginTop: 6}}>Tap and drag on the card</Text>
    </View>
  );
}

function Shapes() {
  const turn = clock.loop(4000).lerp(0, 360);
  const pulse = clock;
  const gallery = paint(() => [
    roundRect({x: 10, y: 10, w: 90, h: 60, radius: [30, 4, 30, 4], fill: '#00a699', stroke: {color: '#fff', width: 3}}),
    circle({x: 150, y: 40, radius: 30, fill: linear([120, 10], [180, 70], ['#ff5a5f', '#fc642d']), opacity: 0.9}),
    oval({x: 200, y: 15, w: 90, h: 50, fill: radial([245, 40], 50, ['#fff', '#6200ee'])}),
    arc({x: 50, y: 130, radius: 36, start: -90, sweep: 250, stroke: {color: '#ff0266', width: 10, cap: 'round'}}),
    arc({x: 150, y: 130, radius: 36, start: 0, sweep: 110, center: true, fill: '#ffb300'}),
    group({rotate: turn, origin: [245, 130]}, [
      path({d: 'M245 94 L255 124 L286 124 L261 142 L270 172 L245 154 L220 172 L229 142 L204 124 L235 124 Z', fill: '#e91e63', stroke: {color: '#000', width: 2, join: 'round'}}),
    ]),
    circle({x: 40, y: 215, radius: 28, fill: '#ff0000', blend: 'plus'}),
    circle({x: 70, y: 215, radius: 28, fill: '#00ff00', blend: 'plus'}),
    circle({x: 55, y: 240, radius: 28, fill: '#0000ff', blend: 'plus'}),
    circle({x: 160, y: 225, radius: pulse.loop(1000).lerp(10, 20), fill: '#222', shadow: {color: '#61dafb', blur: 16}}),
    path({d: 'M20 285 C70 235 130 335 190 285 S270 270 290 285', stroke: {color: '#03dac5', width: 5, cap: 'round'}}),
  ]);
  return <View testID="paint-shapes" style={{width: 310, height: 310, backgroundColor: '#14171c', borderRadius: 16}} paint={gallery} />;
}

export function PaintCardScreen() {
  useScreenReady('paint-card', true);
  const {colors} = useTheme();
  const [saved, setSaved] = useState('');
  const sample = paint(({w, h}) => [bleed(12), roundRect({w, h, radius: 16, fill: linear([0, 0], [w, h], [BLUE, '#c084fc']), shadow: {color: BLUE, blur: 12}})]);
  return (
    <ScrollView style={{flex: 1, backgroundColor: colors.bg}} contentContainerStyle={{padding: 24, gap: 32, alignItems: 'center'}}>
      <Card />
      <Shapes />
      <Pressable
        testID="paint-export"
        onPress={() => toImage(sample, {width: 200, height: 120, scale: 2}).then(r => setSaved(`${r.width}x${r.height} ${r.uri.split('/').pop()}`), e => setSaved(String(e.message)))}
        style={{padding: 14, borderRadius: 12, backgroundColor: colors.card}}>
        <Text style={{color: colors.text}}>Export a paint to a PNG</Text>
      </Pressable>
      <Text testID="paint-saved" style={{color: colors.sub}}>{saved}</Text>
    </ScrollView>
  );
}

const COUNT = 800;

export function PaintStressScreen() {
  useScreenReady('paint-stress', true);
  const {colors} = useTheme();
  const [on, setOn] = useState(true);
  const list = paint(({w, h}) => {
    const items = [];
    for (let i = 0; i < COUNT; i++) {
      const phase = (i / COUNT) * 6.283;
      const fx = (i % 40) / 40;
      const fy = Math.floor(i / 40) / 20;
      items.push(
        circle({
          x: w.mul(fx).add(clock.add(phase).loop(2000).lerp(0, 14)),
          y: h.mul(fy),
          radius: 3 + (i % 5),
          fill: color(`hsl(${(i * 7) % 360}, 80%, 60%)`).alpha(0.8),
        }),
      );
    }
    return items;
  });
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16, gap: 16}}>
      <Pressable testID="paint-toggle" onPress={() => setOn(v => !v)} style={{padding: 12, borderRadius: 10, backgroundColor: colors.card, alignSelf: 'flex-start'}}>
        <Text style={{color: colors.text}}>{on ? 'Stop' : 'Start'} the {COUNT} shapes</Text>
      </Pressable>
      {on ? <View testID="paint-stress" style={{flex: 1, borderRadius: 12, backgroundColor: '#14171c'}} paint={list} /> : null}
    </View>
  );
}

export function PaintSignalsScreen() {
  useScreenReady('paint-signals', true);
  const {colors} = useTheme();
  const level = useLoomSignal(0.2);
  const label = useLoomSignal(0);
  const p = paint(({w, h}) => [
    roundRect({w, h, radius: 12, fill: '#14171c'}),
    circle({x: w.mul(level), y: h.div(2), radius: 24, fill: BLUE, shadow: {color: BLUE, blur: 14}}),
  ]);
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16, gap: 16}}>
      <View testID="paint-signal-view" style={{height: 120, borderRadius: 12}} paint={p} />
      <View
        testID="paint-blends"
        style={{height: 120, borderRadius: 12}}
        paint={paint(({w, h}) => [
          roundRect({w, h, radius: 12, fill: '#ffffff'}),
          circle({x: 60, y: 60, radius: 40, fill: '#ff0000'}),
          circle({x: 100, y: 60, radius: 40, fill: '#00ff00', blend: 'multiply'}),
          circle({x: 220, y: 60, radius: 40, fill: '#555555'}),
          circle({x: 260, y: 60, radius: 40, fill: '#aa5500', blend: 'screen'}),
        ])}
      />
      {[0.2, 0.5, 0.8].map(v => (
        <Pressable key={v} testID={`paint-signal-${v}`} onPress={() => (level.value = v)} style={{padding: 14, borderRadius: 10, backgroundColor: colors.card}}>
          <Text style={{color: colors.text}}>Set to {v}</Text>
        </Pressable>
      ))}
    </View>
  );
}

export function PaintResizeScreen() {
  useScreenReady('paint-resize', true);
  const {colors} = useTheme();
  const [t, setT] = useState(0);
  const timer = React.useRef<ReturnType<typeof setInterval> | null>(null);
  const p = paint(({w, h}) => [
    roundRect({w, h, radius: 16, stroke: {width: 6, color: '#ff0000'}}),
    circle({x: w.div(2), y: h.div(2), radius: 20, fill: BLUE}),
  ]);
  const start = () => {
    if (timer.current) clearInterval(timer.current);
    let i = 0;
    timer.current = setInterval(() => {
      i++;
      setT(i);
      if (i >= 50 && timer.current) clearInterval(timer.current);
    }, 60);
  };
  const f = Math.min(t, 50) / 50;
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16, gap: 16}}>
      <Pressable testID="paint-resize-toggle" onPress={start} style={{padding: 14, borderRadius: 10, backgroundColor: colors.card}}>
        <Text style={{color: colors.text}}>Resize</Text>
      </Pressable>
      <View testID="paint-resize-view" style={{width: 120 + 220 * f, height: 120 + 280 * f, backgroundColor: '#fff'}} paint={p} />
    </View>
  );
}

export function PaintInteropScreen() {
  useScreenReady('paint-interop', true);
  const {colors} = useTheme();
  const gesture = useGestureSource();
  const [pans, setPans] = useState(0);
  const [touches, setTouches] = useState(0);
  const level = useLoomSignal(0);
  const tx = useSharedValue(0);
  const ty = useSharedValue(0);
  const spin = useSharedValue(0);
  const sv = useSharedValue(0);
  React.useEffect(() => {
    spin.value = withRepeat(withTiming(1, {duration: 2000}), -1, true);
    sv.value = withRepeat(withTiming(1, {duration: 1500}), -1, true);
  }, [spin, sv]);
  const setLevel = React.useCallback(
    (n: number) => {
      level.value = n;
    },
    [level],
  );
  useAnimatedReaction(
    () => sv.value,
    v => scheduleOnRN(setLevel, v),
  );
  const pan = usePanGesture({
    onUpdate: e => {
      'worklet';
      tx.value = e.translationX;
      ty.value = e.translationY;
      scheduleOnRN(setPans, 1);
    },
    onFinalize: () => {
      'worklet';
      tx.value = withSpring(0);
      ty.value = withSpring(0);
    },
  });
  const dragStyle = useAnimatedStyle(() => ({transform: [{translateX: tx.value}, {translateY: ty.value}]}));
  const spinStyle = useAnimatedStyle(() => ({opacity: 0.4 + 0.6 * spin.value, transform: [{rotate: `${spin.value * 20 - 10}deg`}, {scale: 0.8 + 0.2 * spin.value}]}));
  const card = paint(({w, h}) => [
    roundRect({w, h, radius: 16, fill: '#14171c', stroke: {width: 3, color: BLUE}}),
    circle({x: gesture.focalX, y: gesture.focalY, radius: gesture.pressed.mul(30), fill: color(BLUE).alpha(0.6)}),
  ]);
  const bar = paint(({w, h}) => [
    roundRect({w, h, radius: 8, fill: '#14171c'}),
    roundRect({w: w.mul(level), h, radius: 8, fill: '#c084fc'}),
  ]);
  const spinner = paint(({w, h}) => [roundRect({w, h, radius: 20, fill: linear([0, 0], [w, h], ['#ff5a5f', '#fc642d'])}), circle({x: w.div(2), y: h.div(2), radius: 24, fill: '#fff'})]);
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16, gap: 16}} onTouchStart={() => setTouches(n => n + 1)}>
      <Text testID="paint-interop-info" style={{color: colors.text}}>{`pan:${pans} rn-touches:${touches}`}</Text>
      <GestureDetector gesture={pan}>
        <Animated.View onTouchStart={gesture} testID="paint-interop-drag" style={[{height: 140, borderRadius: 16}, dragStyle]} paint={card} />
      </GestureDetector>
      <Animated.View testID="paint-interop-spin" style={[{height: 100, width: 160, borderRadius: 20, alignSelf: 'center'}, spinStyle]} paint={spinner} />
      <View testID="paint-interop-bar" style={{height: 24, borderRadius: 8}} paint={bar} />
    </View>
  );
}

export function PaintScrollScreen() {
  useScreenReady('paint-scroll', true);
  const {colors} = useTheme();
  const gesture = useGestureSource();
  const scroll = useScrollSource();
  const card = paint(({w, h}) => [
    roundRect({w, h, radius: 16, fill: '#14171c'}),
    circle({x: gesture.focalX, y: gesture.focalY, radius: gesture.pressed.mul(30), fill: color(BLUE).alpha(0.8)}),
  ]);
  const progress = paint(({w, h}) => [
    roundRect({w, h, radius: 4, fill: '#14171c'}),
    roundRect({w: w.mul(scroll.y.div(800).clamp(0, 1)), h, radius: 4, fill: '#c084fc'}),
  ]);
  return (
    <View style={{flex: 1, backgroundColor: colors.bg}}>
      <View testID="paint-scroll-progress" style={{height: 12, margin: 16, borderRadius: 4}} paint={progress} />
      <ScrollView onScroll={scroll} scrollEventThrottle={16} style={{flex: 1}} contentContainerStyle={{padding: 16, gap: 16}}>
        <View onTouchStart={gesture} testID="paint-scroll-card" style={{height: 200, borderRadius: 16}} paint={card} />
        {Array.from({length: 20}, (_, i) => (
          <View key={i} style={{height: 80, borderRadius: 12, backgroundColor: colors.card}} />
        ))}
      </ScrollView>
    </View>
  );
}

const GEAR_SVG = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 200 120">
  <defs>
    <linearGradient id="sky" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#1e2a4a"/><stop offset="1" stop-color="#0d1117"/></linearGradient>
    <radialGradient id="hub" cx="0.5" cy="0.5" r="0.5"><stop offset="0" stop-color="#ffd166"/><stop offset="1" stop-color="#ef476f"/></radialGradient>
  </defs>
  <rect width="200" height="120" rx="12" fill="url(#sky)"/>
  <g id="wheel" transform="translate(60 60)">
    <circle r="34" fill="none" stroke="#61dafb" stroke-width="4"/>
    <circle r="8" fill="url(#hub)"/>
    <path d="M0 -34 L0 34 M-34 0 L34 0 M-24 -24 L24 24 M-24 24 L24 -24" stroke="#61dafb" stroke-width="2"/>
  </g>
  <path id="wave" d="M110 80 C 125 30, 140 110, 155 60 S 180 40, 190 70" fill="none" stroke="#06d6a0" stroke-width="4" stroke-linecap="round"/>
  <g id="needle" transform="translate(150 30)"><path d="M0 0 L0 -18" stroke="#ef476f" stroke-width="3" stroke-linecap="round"/><circle r="3" fill="#ef476f"/></g>
</svg>`;

export function PaintSvgScreen() {
  useScreenReady('paint-svg', true);
  const {colors} = useTheme();
  const motion = useMotionSource();
  const spin = clock.mul(90);
  const draw = clock.loop(2400);
  const art = paint(() => svg(GEAR_SVG, {parts: {wheel: {rotate: spin}, wave: {trim: [0, draw]}, needle: {rotate: motion.gravity.x.mul(-90)}}}));
  const marching = paint(({w, h}) => [
    path({d: [['M', 8, 20], ['L', w.subtract(8), 20]], stroke: {color: '#ffd166', width: 4, cap: 'round'}, dash: [0, 10], dashOffset: clock.mul(-30)}),
    path({d: [['M', 8, 50], ['L', w.subtract(8), 50]], stroke: {color: '#c084fc', width: 4}, dash: [14, 8], dashOffset: clock.mul(40)}),
  ]);
  const wobble = paint(({w, h}) => [
    roundRect({w, h, radius: 16, fill: '#14171c'}),
    circle({x: w.div(2).add(noise(clock.mul(0.9)).mul(w.div(3))), y: h.div(2).add(noise(clock.mul(0.9), 7).mul(30)), radius: 14, fill: BLUE}),
  ]);
  const ball = paint(({w, h}) => [
    roundRect({w, h, radius: 16, fill: '#14171c'}),
    circle({
      x: w.div(2).add(motion.gravity.x.mul(w.div(2.4))),
      y: h.div(2).subtract(motion.gravity.y.add(1).mul(0)).add(motion.gravity.z.mul(h.div(3))),
      radius: motion.shake.clamp(0, 1.5).mul(18).add(14),
      fill: '#ef476f',
    }),
  ]);
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16, gap: 12}}>
      <View testID="paint-svg-art" style={{height: 200, borderRadius: 12}} paint={art} />
      <View testID="paint-svg-dash" style={{height: 70}} paint={marching} />
      <View testID="paint-svg-noise" style={{height: 70, borderRadius: 16}} paint={wobble} />
      <View testID="paint-svg-motion" style={{height: 120, borderRadius: 16}} paint={ball} />
    </View>
  );
}
