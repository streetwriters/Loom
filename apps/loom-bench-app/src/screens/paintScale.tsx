import React, {useEffect, useRef} from 'react';
import {Animated, PanResponder, View} from 'react-native';
import {circle, line, paint, roundRect} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

const detail = paint(({w, h}) => {
  const out: any[] = [roundRect({w, h, radius: 10, fill: '#fff', stroke: {color: '#222', width: 1}})];
  for (let i = 0; i < 8; i++) out.push(line({x0: 8, y0: 10 + i * 6, x1: 92, y1: 10 + i * 6, stroke: {color: '#0a84ff', width: 0.5}}));
  out.push(circle({x: 50, y: 35, radius: 14, stroke: {color: '#ff3b30', width: 1}}));
  return out;
});

const AnimatedView = Animated.createAnimatedComponent(View);

export const PaintScaleScreen = () => {
  useScreenReady('paint-scale', true);
  const scale = useRef(new Animated.Value(1)).current;
  const pan = useRef(new Animated.ValueXY()).current;
  const base = useRef({scale: 1, dist: 0, x: 0, y: 0}).current;
  const responder = useRef(
    PanResponder.create({
      onStartShouldSetPanResponder: () => true,
      onPanResponderMove: (e, g) => {
        const t = e.nativeEvent.touches;
        if (t.length >= 2) {
          const d = Math.hypot(t[0].pageX - t[1].pageX, t[0].pageY - t[1].pageY);
          if (!base.dist) base.dist = d / base.scale;
          scale.setValue(Math.min(8, Math.max(0.5, d / base.dist)));
          (scale as any).__getValue && (base.scale = (scale as any).__getValue());
        } else {
          base.dist = 0;
          pan.setValue({x: base.x + g.dx, y: base.y + g.dy});
        }
      },
      onPanResponderRelease: (e, g) => { base.x += g.dx; base.y += g.dy; base.dist = 0; },
    }),
  ).current;
  return (
    <View {...(responder as any).panHandlers} style={{flex: 1, backgroundColor: '#eee', alignItems: 'center', justifyContent: 'center'}}>
      <AnimatedView paint={detail} style={{width: 100, height: 70, transform: [{translateX: pan.x}, {translateY: pan.y}, {scale}]}} />
    </View>
  );
};
