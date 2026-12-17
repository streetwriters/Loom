import React from 'react';
import {ScrollView, Text, View} from 'react-native';
import {Screen, Sub, Title, useScreenReady} from '../components/common';
import {useTheme} from '../theme';

/** `lineSpacing`: extra space between the lines of a paragraph, none after the last. */
export function LineSpacing() {
  const {colors} = useTheme();
  useScreenReady('line-spacing', true);
  const box = {backgroundColor: colors.card, borderRadius: 4};
  const base = {fontSize: 17, color: colors.text};
  const body =
    'The quick brown fox jumps over the lazy dog and keeps running across the field until the text wraps onto a few lines.';
  return (
    <Screen>
      <ScrollView contentContainerStyle={{padding: 16, gap: 14}}>
        <Title>Line spacing</Title>
        <Sub>none</Sub>
        <View style={box}>
          <Text style={base}>{body}</Text>
        </View>
        <Sub>lineSpacing 12 (other text)</Sub>
        <View style={box}>
          <Text style={[base, {lineSpacing: 12} as never]}>{'Different words here. ' + body}</Text>
        </View>
        <Sub>lineSpacing 12 (same text as none)</Sub>
        <View style={box}>
          <Text style={[base, {lineSpacing: 12} as never]}>{body}</Text>
        </View>
        <Sub>lineSpacing 12 with lineHeight 24</Sub>
        <View style={box}>
          <Text style={[base, {lineHeight: 24, lineSpacing: 12} as never]}>{body}</Text>
        </View>
        <Sub>nested span, lineSpacing 12 on the outer text</Sub>
        <View style={box}>
          <Text style={[base, {lineSpacing: 12} as never]}>
            {body.slice(0, 40)}
            <Text style={{color: '#C2255C'}}> {body.slice(40, 80)} </Text>
            {body.slice(80)}
          </Text>
        </View>
        <Sub>one line, lineSpacing 30 (no extra below)</Sub>
        <View style={box}>
          <Text style={[base, {lineSpacing: 30} as never]}>One line</Text>
        </View>
      </ScrollView>
    </Screen>
  );
}
