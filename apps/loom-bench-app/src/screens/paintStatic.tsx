import React from 'react';
import {ScrollView, View} from 'react-native';
import {circle, clock, paint, roundRect} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';
import {useTheme} from '../theme';

const t = clock.loop(2000);
const program = paint(() => {
  const out: any[] = [circle({x: t.lerp(20, 300), y: 40, radius: 8, fill: '#0a84ff'})];
  for (let i = 0; i < 200; i++) {
    out.push(
      roundRect({
        x: (i % 20) * 16 + 4,
        y: Math.floor(i / 20) * 16 + 4,
        w: 12,
        h: 12,
        radius: 4,
        fill: `hsl(${(i * 37) % 360}, 70%, 55%)`,
        shadow: {color: '#00000055', blur: 3, dy: 1},
      }),
    );
  }
  out.push(circle({x: t.lerp(20, 300), y: 90, radius: 14, fill: '#ff3b30'}));
  return out;
});

export function PaintStaticScreen() {
  useScreenReady('paint-static', true);
  const {colors} = useTheme();
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16}}>
      <View paint={program} style={{width: 340, height: 180}} />
    </View>
  );
}
// 1796538464
// 1796538554
// 1796538627
// 1796538711
// 1796538787

const small = paint(({w, h}) => [circle({x: w.div(2), y: h.div(2), radius: t.lerp(6, 24), fill: '#34c759'})]);
export function PaintListScreen() {
  useScreenReady('paint-list', true);
  const {colors} = useTheme();
  const [hidden, setHidden] = React.useState(false);
  React.useEffect(() => {
    const a = setTimeout(() => setHidden(true), 5000);
    const b = setTimeout(() => setHidden(false), 12000);
    return () => {
      clearTimeout(a);
      clearTimeout(b);
    };
  }, []);
  return (
    <ScrollView testID="paint-list" style={{flex: 1, backgroundColor: colors.bg}}>
      {Array.from({length: 60}, (_, i) => (
        <View key={i} paint={small} style={{height: 120, marginVertical: 4, marginHorizontal: 16, backgroundColor: '#0001', opacity: hidden ? 0 : 1, display: hidden ? 'none' : 'flex'}} />
      ))}
    </ScrollView>
  );
}
