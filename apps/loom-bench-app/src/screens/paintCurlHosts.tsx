import React from 'react';
import {ScrollView, Text, TextInput, View} from 'react-native';
import {clock, warp} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

const W = 300;
const H = 90;
const curl = warp.curl({fold: clock.loop(3000).interpolate([0, 0.5, 1], [W, 40, W]), radius: 14});
const box = {width: W, height: H, backgroundColor: '#fff3d6', borderRadius: 12, padding: 10, overflow: 'hidden' as const};

export const PaintCurlHostsScreen = () => {
  useScreenReady('paint-curl-hosts', true);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', alignItems: 'center', justifyContent: 'space-evenly'}}>
      <Text warp={curl} style={{...box, fontSize: 20, fontWeight: '700'}}>Text curls</Text>
      <ScrollView warp={curl} style={box}>
        {Array.from({length: 6}, (_, i) => (
          <Text key={i} style={{fontSize: 16}}>scroll row {i}</Text>
        ))}
      </ScrollView>
      <TextInput warp={curl} defaultValue="Input curls" style={{...box, fontSize: 20}} />
    </View>
  );
};
