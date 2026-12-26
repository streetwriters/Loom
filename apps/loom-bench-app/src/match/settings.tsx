import React, {useState} from 'react';
import {ScrollView, StyleSheet, Switch, Text, View} from 'react-native';
import Slider from '@react-native-community/slider';
import {colors} from './styles';

const SECTIONS = ['Account', 'Notifications', 'Privacy', 'Appearance', 'Storage', 'About'];

function Toggle({title, strong}: {title: string; strong?: boolean}) {
  const [on, setOn] = useState(false);
  return (
    <View style={styles.setting}>
      <Text style={[styles.label, strong && styles.strong]}>{title}</Text>
      <Switch value={on} onValueChange={setOn} />
    </View>
  );
}

function Option({title, index}: {title: string; index: number}) {
  if (index % 5 === 4) {
    return (
      <View style={styles.setting}>
        <Text style={[styles.label, styles.narrow]}>{title}</Text>
        <Slider value={50} minimumValue={0} maximumValue={100} style={styles.slider} />
      </View>
    );
  }
  if (index % 7 === 6) {
    return (
      <View style={styles.setting}>
        <Text style={styles.label}>{title}</Text>
        <Text style={styles.link}>Thu Oct 09 2025</Text>
      </View>
    );
  }
  return <Toggle title={title} />;
}

export function Settings() {
  return (
    <ScrollView nativeID="bench-list" style={styles.screen}>
      <Toggle title="Dark mode" strong />
      {SECTIONS.map(section => (
        <React.Fragment key={section}>
          <Text style={styles.header}>{section.toUpperCase()}</Text>
          {Array.from({length: 13}, (_, i) => (
            <Option key={i} title={`${section} option ${i + 1}`} index={i} />
          ))}
        </React.Fragment>
      ))}
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  screen: {flex: 1, backgroundColor: colors.background},
  setting: {flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', backgroundColor: colors.surface, borderBottomWidth: 1, borderBottomColor: colors.line, minHeight: 52, paddingVertical: 10, paddingHorizontal: 16},
  label: {color: colors.text, fontSize: 16},
  strong: {fontSize: 17, fontWeight: '600'},
  narrow: {width: 110},
  slider: {flex: 1},
  link: {color: colors.link, fontSize: 14},
  header: {color: colors.sub, fontSize: 12, fontWeight: '600', paddingTop: 20, paddingHorizontal: 16, paddingBottom: 6},
});
