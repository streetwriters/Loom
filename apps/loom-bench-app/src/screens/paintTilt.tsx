import React from 'react';
import {View} from 'react-native';
import {clock, group, linear, paint, roundRect, text} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

const W = 200;
const H = 120;
const card = (label: string, fill: any, flip: any, tilt: any) =>
  group({rotateY: flip, rotateX: tilt, origin: [W / 2, H / 2]}, [
    roundRect({x: 0, y: 0, w: W, h: H, radius: 16, fill, shadow: {color: '#00000040', blur: 14, dy: 8}}),
    text({text: label, x: W / 2, y: H / 2 + 9, size: 28, weight: 700, align: 'center', fill: '#fff'}),
  ]);

const flipping = paint(() => [
  card('Front', linear([0, 0], [W, H], ['#ff7a59', '#ff3d77']), clock.mul(70), 0),
]);
const tilting = paint(() => [
  card('Tilt', linear([0, 0], [W, H], ['#4f7cff', '#2b55e6']), clock.mul(40).mod(60).sub(30), clock.mul(55).mod(60).sub(30)),
]);

export const PaintTiltScreen = () => {
  useScreenReady('paint-tilt', true);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', alignItems: 'center', justifyContent: 'space-evenly'}}>
      <View paint={flipping} style={{width: W, height: H}} />
      <View paint={tilting} style={{width: W, height: H}} />
    </View>
  );
};
