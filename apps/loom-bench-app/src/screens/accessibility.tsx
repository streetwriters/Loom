import React, {useState} from 'react';
import {Pressable, Text, View} from 'react-native';
import {LoomShell} from 'react-native-loom';
import {LoomList} from '@react-native-loom/list';
import {paint, roundRect, warp} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

// Screen-reader check: a painted view, a warped view, a LoomShell region and a LoomList whose rows change with the data.
// Each carries an accessibility label; nothing here is a benchmark.

const make = (shift: number) => Array.from({length: 60}, (_, i) => ({id: String(i), title: 'Title ' + String((i + shift) % 60)}));
const card = paint(({w, h}) => [roundRect({w, h, radius: 16, fill: '#4f7cff'})]);

export function AccessibilityScreen() {
  useScreenReady('a11y', true);
  const [shift, setShift] = useState(0);
  return (
    <View style={{flex: 1, paddingTop: 8}}>
      <View accessible accessibilityLabel="Painted card" accessibilityRole="image" style={{height: 48, margin: 8}} paint={card} />
      <View accessible accessibilityLabel="Warped card" warp={warp.ripple({amplitude: 3, wavelength: 40})} style={{height: 48, margin: 8, backgroundColor: '#fc8'}}>
        <Text>Warped text</Text>
      </View>
      <LoomShell id="a11y-shell" ready={false} style={{height: 48, margin: 8}}>
        <View accessible accessibilityLabel="Shell content" style={{flex: 1, backgroundColor: '#cde'}}>
          <Text>Shell content</Text>
        </View>
      </LoomShell>
      <Pressable accessibilityRole="button" accessibilityLabel="Shift titles" onPress={() => setShift(s => s + 7)} style={{height: 44, margin: 8, backgroundColor: '#ddd', justifyContent: 'center'}}>
        <Text>Shift titles</Text>
      </Pressable>
      <LoomList
        data={make(shift)}
        keyExtractor={(r: any) => r.id}
        estimatedItemSize={56}
        renderItem={({item}: any) => (
          <View accessible accessibilityLabel={'Item ' + item.id + ', ' + item.title} style={{height: 56, justifyContent: 'center', paddingHorizontal: 16}}>
            <Text>{'Item ' + item.id + ', ' + item.title}</Text>
          </View>
        )}
      />
    </View>
  );
}
