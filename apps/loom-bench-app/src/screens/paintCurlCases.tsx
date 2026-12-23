import React, {useEffect, useState} from 'react';
import {ScrollView, Text, View} from 'react-native';
import {usePanSource} from 'react-native-loom';
import {circle, clock, linear, paint, roundRect, text, warp} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

const W = 130;
const H = 70;
const face = (label: string) =>
  paint(() => [
    roundRect({x: 0, y: 0, w: W, h: H, radius: 12, fill: linear([0, 0], [W, H], ['#ff9f43', '#ee5a24'])}),
    roundRect({x: 6, y: 6, w: 22, h: 22, radius: 5, fill: '#fff'}),
    text({text: label, x: W / 2 + 8, y: H / 2 + 8, size: 22, weight: 700, align: 'center', fill: '#fff'}),
  ]);
const moving = paint(() => [
  roundRect({x: 0, y: 0, w: W, h: H, radius: 12, fill: '#10ac84'}),
  circle({x: clock.loop(1500).lerp(16, W - 16), y: H / 2, radius: 12, fill: '#fff'}),
]);

const Cell = ({label, fold, angle = 0, radius = 14, content, shadow = 1}: any) => (
  <View style={{width: W, height: H, margin: 28}}>
    <View paint={content ?? face(label)} warp={warp.curl({fold, angle, radius, shadow})} style={{width: W, height: H}} />
  </View>
);

export const PaintCasesAScreen = () => {
  useScreenReady('paint-cases-a', true);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', flexDirection: 'row', flexWrap: 'wrap', justifyContent: 'center', paddingTop: 30}}>
      <Cell label="0°" fold={80} angle={0} />
      <Cell label="90°" fold={36} angle={90} />
      <Cell label="180°" fold={60} angle={180} />
      <Cell label="270°" fold={34} angle={270} />
      <Cell label="45°" fold={90} angle={45} />
      <Cell label="flat" fold={W} />
    </View>
  );
};

export const PaintCasesBScreen = () => {
  useScreenReady('paint-cases-b', true);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', flexDirection: 'row', flexWrap: 'wrap', justifyContent: 'center', paddingTop: 30}}>
      <Cell label="gone" fold={0} radius={4} />
      <Cell label="r3" fold={70} radius={3} />
      <Cell label="live" fold={70} content={moving} />
    </View>
  );
};

export const PaintCasesCScreen = () => {
  useScreenReady('paint-cases-c', true);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', alignItems: 'center', paddingTop: 60}}>
      <View style={{width: W, height: H}}>
        <ScrollView horizontal warp={warp.curl({fold: 70, radius: 12})} style={{width: W, height: H, backgroundColor: '#ffeaa7', borderRadius: 12}}>
          {Array.from({length: 8}, (_, i) => (
            <Text key={i} style={{width: 60, fontSize: 24, textAlignVertical: 'center', padding: 12}}>H{i}</Text>
          ))}
        </ScrollView>
      </View>
    </View>
  );
};

export const PaintCasesDScreen = () => {
  useScreenReady('paint-cases-d', true);
  const pan = usePanSource({release: 'spring'});
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', alignItems: 'center', paddingTop: 60}}>
      <View
        onTouchStart={pan}
        paint={face('3D')}
        style={{width: W, height: H, transform: [{perspective: 500}, {rotateY: pan.x.interpolate([-200, 200], [-60, 60])}, {rotateX: pan.y.interpolate([-200, 200], [40, -40])}]}}
      />
    </View>
  );
};

export const PaintCasesGScreen = () => {
  useScreenReady('paint-cases-g', true);
  const [wide, setWide] = useState(false);
  useEffect(() => {
    const id = setInterval(() => setWide(w => !w), 1200);
    return () => clearInterval(id);
  }, []);
  const w = wide ? 200 : 110;
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff'}}>
      <View style={{height: 110, alignItems: 'center', justifyContent: 'center'}}>
        <View style={{width: w, height: H}}>
          <View paint={face('size')} warp={warp.curl({fold: w * 0.6, radius: 12})} style={{width: w, height: H}} />
        </View>
      </View>
      <ScrollView>
        {Array.from({length: 30}, (_, i) => (
          <View key={i} style={{height: 84, paddingLeft: 40}}>
            <View paint={face(String(i))} warp={warp.curl({fold: 40 + (i % 5) * 18, radius: 10})} style={{width: W, height: 70}} />
          </View>
        ))}
      </ScrollView>
    </View>
  );
};

export const PaintCasesHScreen = () => {
  useScreenReady('paint-cases-h', true);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff'}}>
      <ScrollView>
        {Array.from({length: 30}, (_, i) => (
          <View key={i} style={{height: 84, paddingLeft: 40}}>
            <View paint={face(String(i))} style={{width: W, height: 70}} />
          </View>
        ))}
      </ScrollView>
    </View>
  );
};
