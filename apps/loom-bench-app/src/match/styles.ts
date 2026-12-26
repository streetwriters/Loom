import {Appearance, StyleSheet} from 'react-native';

export const colors =
  Appearance.getColorScheme() === 'dark'
    ? {background: '#1b1b1f', surface: '#26262b', line: '#3a3a40', text: '#e3e3e8', sub: '#a1a1aa', link: '#56b8da'}
    : {background: '#ffffff', surface: '#f6f6f7', line: '#e2e2e3', text: '#3c3c43', sub: '#67676c', link: '#0a7ea4'};

export const text = StyleSheet.create({
  title: {color: colors.text, fontSize: 17, fontWeight: '600'},
  title14: {color: colors.text, fontSize: 14, fontWeight: '600'},
  body: {color: colors.text, fontSize: 15, lineHeight: 21},
  sub: {color: colors.sub, fontSize: 13},
});
