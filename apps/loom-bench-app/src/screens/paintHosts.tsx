import React from 'react';
import {ScrollView, Text, TextInput, View} from 'react-native';
import {paint, roundRect} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';
import {log} from '../bench/probe';

const bg = paint(({w, h}) => [roundRect({x: 0, y: 0, w, h, radius: 12, fill: '#ff9500'})]);
const bg2 = paint(({w, h}) => [roundRect({x: 0, y: 0, w, h, radius: 12, fill: '#34c759'})]);

export function PaintHostsScreen() {
  useScreenReady('paint-hosts', true);
  return (
    <View style={{flex: 1, backgroundColor: '#fff', padding: 16, gap: 12}}>
      <View paint={bg} style={{height: 60}}><Text>view</Text></View>
      <Text {...({paint: bg2} as any)} style={{height: 60, backgroundColor: '#0003'}}>text</Text>
      <ScrollView {...({paint: bg} as any)} style={{height: 160, flexGrow: 0}}>{Array.from({length: 20}, (_, i) => <Text key={i} style={{height: 30}}>row {i}</Text>)}</ScrollView>
      <View style={{flexDirection: 'row'}}><Text {...({paint: bg} as any)} onLayout={(e: any) => log(`[hosts] HELLO ${JSON.stringify(e.nativeEvent.layout)}`)}>HELLO</Text></View>
      <TextInput {...({paint: bg2} as any)} defaultValue="input" style={{height: 50}} />
    </View>
  );
}
