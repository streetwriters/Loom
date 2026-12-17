import React from 'react';
import {ScrollView, Text, View} from 'react-native';
import {Screen, Sub, Title, useScreenReady} from '../components/common';
import {useTheme} from '../theme';

/** A lineHeight smaller than the font: the glyphs draw past the line box (`overflow: visible`) or are cut (`hidden`). */
export function TextOverflow() {
  const {colors} = useTheme();
  useScreenReady('text-overflow', true);
  const box = {backgroundColor: colors.card, paddingVertical: 4, borderRadius: 4};
  const small = {fontSize: 32, lineHeight: 14, color: colors.text};
  return (
    <Screen>
      <ScrollView contentContainerStyle={{padding: 16, gap: 14}}>
        <Title>Text overflow</Title>
        <Sub>overflow: visible</Sub>
        <View style={box}>
          <Text style={[small, {overflow: 'visible'}]}>gjpqy Hgy</Text>
        </View>
        <Sub>overflow: hidden</Sub>
        <View style={box}>
          <Text style={[small, {overflow: 'hidden'}]}>gjpqy Hgy</Text>
        </View>
        <Sub>default (no overflow)</Sub>
        <View style={box}>
          <Text style={small}>gjpqy Hgy</Text>
        </View>
        <Sub>numberOfLines={'{2}'}, lineHeight 14, visible</Sub>
        <View style={box}>
          <Text numberOfLines={2} style={{fontSize: 20, lineHeight: 12, color: colors.text, overflow: 'visible'}}>
            Gjpqy the quick brown fox jumps over the lazy dog and keeps running across the field until the text no
            longer fits on two lines at all.
          </Text>
        </View>
        <Sub>numberOfLines={'{2}'}, normal lineHeight</Sub>
        <View style={box}>
          <Text numberOfLines={2} style={{fontSize: 20, color: colors.text}}>
            Gjpqy the quick brown fox jumps over the lazy dog and keeps running across the field until the text no
            longer fits on two lines at all.
          </Text>
        </View>
      </ScrollView>
    </Screen>
  );
}
