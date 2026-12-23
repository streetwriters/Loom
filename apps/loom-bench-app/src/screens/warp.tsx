import React, {useMemo} from 'react';
import {Image, ScrollView, Text, View} from 'react-native';
import {circle, clock, group, paint, text, warp} from '@react-native-loom/paint';
import {useGestureSource} from 'react-native-loom';
import {useScreenReady} from '../components/common';
import {useTheme} from '../theme';

function Card({title, effect, onTouchStart}: {title: string; effect: any; onTouchStart?: any}) {
  return (
    <View testID={`warp-${title}`} onTouchStart={onTouchStart} warp={effect} style={{width: 160, height: 120, margin: 6, borderRadius: 12, backgroundColor: '#1f3a5f', padding: 10, overflow: 'hidden'}}>
      <Text style={{color: '#fff', fontSize: 18, fontWeight: '700'}}>{title}</Text>
      <Text style={{color: '#cde', marginTop: 4}}>Loom warp distorts children too</Text>
      <View style={{flexDirection: 'row', gap: 6, marginTop: 8}}>
        {['#ff5e62', '#ffd200', '#7ed321', '#4a90e2'].map(c => (
          <View key={c} style={{width: 26, height: 26, borderRadius: 13, backgroundColor: c}} />
        ))}
      </View>
    </View>
  );
}

export function WarpScreen() {
  useScreenReady('warp', true);
  const {colors} = useTheme();
  const gesture = useGestureSource();
  return (
    <ScrollView style={{flex: 1, backgroundColor: colors.bg}} contentContainerStyle={{flexDirection: 'row', flexWrap: 'wrap', padding: 8}}>
      <Card title="ripple" effect={warp.ripple({amplitude: 5, wavelength: 30})} />
      <Card title="wave" effect={warp.wave({amplitude: 5, wavelength: 40})} />
      <Card title="pinch" onTouchStart={gesture} effect={warp.pinch({center: [gesture.focalX, gesture.focalY], radius: 70, strength: 0.8})} />
      <Card title="swirl" effect={warp.swirl({radius: 90, angle: 120})} />
      <Card title="shift" effect={warp.shift({dx: 4, dy: 0})} />
      <Card title="pixelate" effect={warp.pixelate({size: 6})} />
      <View testID="warp-paint" warp={warp.wave({amplitude: 6, wavelength: 50})} paint={useMemo(() => paint(() => [group({translate: [80, 60]}, [circle({x: 0, y: 0, radius: 46, fill: '#f5a623'}), text({x: 0, y: 6, text: 'paint', size: 20, align: 'center', fill: '#fff'})])]), [])} style={{width: 160, height: 120, margin: 6, borderRadius: 12, backgroundColor: '#223'}} />
    </ScrollView>
  );
}

// The same cards with a ripple clock-driven `paint`-less no-op: a view that animates nothing, for comparison.
export function WarpOffScreen() {
  useScreenReady('warp-off', true);
  const {colors} = useTheme();
  return (
    <ScrollView style={{flex: 1, backgroundColor: colors.bg}} contentContainerStyle={{flexDirection: 'row', flexWrap: 'wrap', padding: 8}}>
      {['ripple', 'wave', 'pinch', 'swirl', 'shift', 'pixelate'].map(t => (
        <Card key={t} title={t} effect={undefined} />
      ))}
    </ScrollView>
  );
}

function Ticker() {
  const [n, setN] = React.useState(0);
  React.useEffect(() => {
    const id = setInterval(() => setN(v => v + 1), 700);
    return () => clearInterval(id);
  }, []);
  return <Text style={{color: '#fff', fontSize: 28, fontWeight: '700'}}>tick {n}</Text>;
}

// A warp with fixed numbers around a child that changes: it must follow the child, and cost nothing between changes.
export function WarpLiveScreen() {
  useScreenReady('warp-live', true);
  const {colors} = useTheme();
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16, gap: 16}}>
      <View testID="live-static" warp={warp.swirl({radius: 90, angle: 60})} style={{width: 200, height: 120, backgroundColor: '#1f3a5f', borderRadius: 12, padding: 12}}>
        <Ticker />
      </View>
      <View testID="live-idle" warp={warp.pixelate({size: 5})} style={{width: 200, height: 120, backgroundColor: '#5f1f3a', borderRadius: 12, padding: 12}}>
        <Text style={{color: '#fff', fontSize: 20}}>static, nothing changes</Text>
      </View>
    </View>
  );
}

// Eight animating warps down a long list, only the first on screen, and a slow one: the others must cost nothing.
export function WarpListScreen() {
  useScreenReady('warp-list', true);
  const {colors} = useTheme();
  const rows = Array.from({length: 24}, (_, i) => i);
  return (
    <ScrollView style={{flex: 1, backgroundColor: colors.bg}} contentContainerStyle={{padding: 8}}>
      {rows.map(i => (
        <Card key={i} title={i === 0 ? 'ripple 30fps' : `row ${i}`} effect={warp.ripple({amplitude: 4, wavelength: 30, fps: i === 0 ? 30 : undefined})} />
      ))}
    </ScrollView>
  );
}

const kidPaint = paint(({w, h}) => [circle({x: w.div(2), y: h.div(2), radius: clock.loop(1500).lerp(10, 40), fill: '#ff9f0a'})]);

// A warped view with a painted child: the child's paint is part of the warp.
export function WarpKidScreen() {
  useScreenReady('warp-kid', true);
  const {colors} = useTheme();
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16}}>
      <View warp={warp.wave({amplitude: 5, wavelength: 40})} style={{width: 220, height: 160, backgroundColor: '#1f3a5f', borderRadius: 12, padding: 12}}>
        <Text style={{color: '#fff', fontSize: 20}}>child paint inside</Text>
        <View paint={kidPaint} style={{width: 120, height: 90, backgroundColor: '#ffffff22'}} />
      </View>
    </View>
  );
}
