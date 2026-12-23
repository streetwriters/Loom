import React from 'react';
import {ScrollView, Text, View} from 'react-native';
import {circle, clock, paint, roundRect} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

const t = clock.loop(2000);
const make = (n: number) => paint(({w, h}) => {
  const out: any[] = [roundRect({w, h, radius: 12, fill: '#f2f2f7'})];
  for (let i = 0; i < n; i++) {
    out.push(roundRect({x: 8 + (i % 20) * 14, y: 8 + Math.floor(i / 20) * 14, w: 10, h: 10, radius: 3, fill: `hsl(${(i * 37) % 360}, 70%, 55%)`, shadow: {color: '#00000044', blur: 2, dy: 1}}));
  }
  out.push(circle({x: t.lerp(20, 300), y: 70, radius: 8, fill: '#0a84ff'}));
  return out;
});

const rows: Record<number, any> = {};
function Perf({n}: {n: number}) {
  const row = rows[n] ?? (rows[n] = make(n));
  return (
    <ScrollView style={{flex: 1, backgroundColor: '#fff'}}>
      {Array.from({length: 80}, (_, i) => (
        <View key={i} paint={row} style={{height: 100, marginHorizontal: 12, marginVertical: 4, justifyContent: 'flex-end', padding: 8}}>
          <Text>row {i}</Text>
        </View>
      ))}
    </ScrollView>
  );
}
export const PaintPerfScreen = () => { useScreenReady('paint-perf', true); return <Perf n={40} />; };
export const PaintPerf0Screen = () => { useScreenReady('paint-perf0', true); return <Perf n={0} />; };
