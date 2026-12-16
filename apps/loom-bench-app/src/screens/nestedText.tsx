import React, {useRef, useState} from 'react';
import {Pressable, ScrollView, Text, View} from 'react-native';
import {Screen, Sub, Title, useScreenReady} from '../components/common';
import {useTheme} from '../theme';

/**
 * Nested text decoration (border, radius, padding on spans), `:pressed` / `:hovered` on a span, and a Pressable
 * measured after a native-driven move.
 */
export function NestedText() {
  const {colors} = useTheme();
  const [presses, setPresses] = useState(0);
  const [moved, setMoved] = useState(false);
  const [measured, setMeasured] = useState('');
  const [hits, setHits] = useState(0);
  const target = useRef<View>(null);
  useScreenReady('nested-text', true);

  const base = {fontSize: 17, lineHeight: 28, color: colors.text};
  const code = {
    backgroundColor: '#E8EAF0',
    color: '#C2255C',
    borderRadius: 6,
    borderWidth: 1,
    borderColor: '#9AA1B5',
    paddingHorizontal: 4,
  };

  return (
    <Screen>
      <ScrollView contentContainerStyle={{padding: 16, gap: 14}}>
        <Title>Nested text</Title>

        <Sub>Radius</Sub>
        <Text style={base}>
          Some <Text style={{backgroundColor: '#FFD43B', borderRadius: 8}}>rounded background</Text> inside a line, and a
          <Text style={{backgroundColor: '#74C0FC', borderTopLeftRadius: 12, borderBottomRightRadius: 12}}> two corner span that wraps over more than one line of text </Text>
          to check the outer corners.
        </Text>

        <Sub>Border and padding</Sub>
        <Text style={base}>
          Run <Text style={code}>npm install</Text> then <Text style={code}>npx loom materialize --force</Text> and finish with
          <Text style={{...code, paddingHorizontal: 10}}>wide padding</Text> at the end
          <Text style={code}>end</Text>
        </Text>

        <Sub>:pressed and :hovered on a span ({presses} presses)</Sub>
        <Text style={base}>
          Tap{' '}
          <Text
            onPress={() => setPresses(n => n + 1)}
            style={{
              color: '#1C7ED6',
              backgroundColor: '#E7F5FF',
              borderRadius: 6,
              ':pressed': {backgroundColor: '#1C7ED6', color: '#FFFFFF'},
              ':hovered': {backgroundColor: '#A5D8FF'},
            }}>
            this span
          </Text>{' '}
          or{' '}
          <Text
            onPress={() => setPresses(n => n + 10)}
            style={{color: '#2F9E44', ':pressed': {color: '#D9480F', textDecorationLine: 'underline'}}}>
            that one
          </Text>{' '}
          and the rest of the line stays as it was.
        </Text>

        <Sub>Pressable after a native-driven move ({hits} hits)</Sub>
        <Pressable onPress={() => setMoved(m => !m)} style={{padding: 10, backgroundColor: colors.card, borderRadius: 8}}>
          <Text style={{color: colors.text}}>Toggle move</Text>
        </Pressable>
        <View style={{height: 120}}>
          <View
            ref={target}
            style={{
              position: 'absolute',
              left: 0,
              top: 0,
              transform: [{translateY: moved ? 70 : 0}],
              transition: {duration: 300},
            }}>
            <Pressable
              onPress={() => setHits(h => h + 1)}
              style={{width: 160, height: 40, backgroundColor: '#FF922B', borderRadius: 8, justifyContent: 'center', alignItems: 'center'}}>
              <Text>Tap me</Text>
            </Pressable>
          </View>
        </View>
        <Pressable
          onPress={() => target.current?.measure((x, y, w, h, px, py) => setMeasured(`y=${y} h=${h} pageY=${py}`))}
          style={{padding: 10, backgroundColor: colors.card, borderRadius: 8}}>
          <Text style={{color: colors.text}}>Measure: {measured}</Text>
        </Pressable>
      </ScrollView>
    </Screen>
  );
}
