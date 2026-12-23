import React, {useMemo, useState} from 'react';
import {Text, View} from 'react-native';
import {circle, group, paint, path, roundRect} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';
import {useTheme} from '../theme';

export function PaintHitScreen() {
  useScreenReady('paint-hit', true);
  const {colors} = useTheme();
  const [log, setLog] = useState<string[]>([]);
  const say = (text: string) => setLog(list => [...list.slice(-5), text]);
  const program = useMemo(
    () =>
      paint(() => [
        roundRect({x: 0, y: 0, w: 300, h: 300, radius: 16, fill: '#223'}),
        circle({x: 70, y: 70, radius: 40, fill: '#f5a623', onPress: () => say('circle'), onPressIn: () => say('circle in'), onPressOut: () => say('circle out')}),
        path({d: 'M180 40 L260 40 L220 120 Z', fill: '#7ed321', onPress: () => say('triangle')}),
        group({translate: [150, 200], onPress: () => say('group')}, [
          roundRect({x: -80, y: -30, w: 160, h: 60, radius: 12, fill: '#4a90e2'}),
          circle({x: 0, y: 0, radius: 18, fill: '#fff', onPress: () => say('dot')}),
        ]),
      ]),
    [],
  );
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16, gap: 12}}>
      <View testID="hit-view" style={{width: 300, height: 300}} paint={program} />
      <Text testID="hit-log">{log.join(' | ')}</Text>
    </View>
  );
}
