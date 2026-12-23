import React, {useMemo} from 'react';
import {View} from 'react-native';
import {clock, group, linear, line, paint, roundRect, size, text} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';
import {useTheme} from '../theme';

export function PaintTextScreen() {
  useScreenReady('paint-text', true);
  const {colors} = useTheme();
  const program = useMemo(
    () =>
      paint(() => [
        roundRect({x: 0, y: 0, w: size.w, h: size.h, radius: 16, fill: '#112'}),
        line({x0: 150, y0: 0, x1: 150, y1: 300, stroke: {color: '#555', width: 1}}),
        text({x: 150, y: 34, text: 'Centered 123', size: 22, align: 'center', fill: '#fff'}),
        text({x: 150, y: 64, text: 'Right aligned', size: 16, align: 'right', fill: '#9cf'}),
        text({x: 150, y: 90, text: 'Left aligned', size: 16, fill: '#fc9'}),
        text({x: 12, y: 130, text: 'Bold 900', size: 30, weight: 900, fill: '#fff'}),
        text({x: 160, y: 130, text: 'Thin 100', size: 30, weight: 100, fill: '#fff'}),
        text({x: 12, y: 175, text: 'Gradient', size: 40, weight: 700, fill: linear([0, 0], [140, 0], [[0, '#ff5e62'], [1, '#ffd200']])}),
        text({x: 160, y: 175, text: 'Stroke', size: 40, weight: 700, stroke: {color: '#7ed321', width: 1.5}}),
        text({x: 12, y: 215, text: 'Shadow', size: 28, fill: '#fff', shadow: {color: '#0008', blur: 6, dx: 2, dy: 3}}),
        text({x: 150, y: 215, text: 'héllo ✓ 😀 日本', size: 20, fill: '#fff'}),
        text({x: 12, y: 250, text: 'Serif / mono', size: 18, family: 'Georgia', fill: '#fff'}),
        group({translate: [225, 275], rotate: clock.mul(40)}, [text({x: 0, y: 0, text: 'spin', size: 18, align: 'center', fill: '#f5a623'})]),
      ]),
    [],
  );
  return (
    <View style={{flex: 1, backgroundColor: colors.bg, padding: 16}}>
      <View testID="text-view" style={{width: 300, height: 300}} paint={program} />
    </View>
  );
}
