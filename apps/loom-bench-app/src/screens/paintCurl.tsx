import React from 'react';
import {View} from 'react-native';
import {usePanSource} from 'react-native-loom';
import {bleed, linear, paint, roundRect, rect, text, warp} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

const W = 240;
const H = 84;

const sheen = linear([0, 0], [W, H], [
  [0, 'rgba(255,255,255,0.6)'],
  [0.3, 'rgba(255,255,255,0.08)'],
  [0.48, 'rgba(255,255,255,0.55)'],
  [0.62, 'rgba(255,255,255,0.05)'],
  [1, 'rgba(255,255,255,0.4)'],
]);

const filmPaint = paint(() => [
  roundRect({x: 0, y: 0, w: W, h: H, radius: H / 2, fill: 'rgba(226,235,255,0.2)'}),
  roundRect({x: 0.75, y: 0.75, w: W - 1.5, h: H - 1.5, radius: H / 2, stroke: {color: 'rgba(255,255,255,0.85)', width: 1.5}}),
  roundRect({x: 0, y: 0, w: W, h: H, radius: H / 2, fill: sheen}),
  roundRect({x: W - 30, y: H / 2 - 15, w: 22, h: 30, radius: 8, fill: 'rgba(255,255,255,0.7)', stroke: {color: 'rgba(160,172,205,0.9)', width: 1}}),
  rect({x: W - 23, y: H / 2 - 7, w: 2, h: 14, fill: '#8e9bbd'}),
  rect({x: W - 18, y: H / 2 - 7, w: 2, h: 14, fill: '#8e9bbd'}),
]);

export const PaintCurlScreen = () => {
  useScreenReady('paint-curl', true);
  const pan = usePanSource({release: {snapX: [-W, 0]}});
  const buttonPaint = React.useMemo(
    () =>
      paint(() => [
        bleed(30),
        roundRect({x: 0, y: 0, w: W, h: H, radius: H / 2, fill: linear([0, 0], [0, H], ['#4f7cff', '#2b55e6']), shadow: {color: '#2b55e655', blur: 22, dy: 10}}),
        text({text: 'Save', x: W / 2, y: H / 2 + 8, size: 24, weight: 700, align: 'center', fill: '#fff', opacity: pan.x.isAbove(-W * 0.96).select(1, 0)}),
        text({text: 'Saved', x: W / 2, y: H / 2 + 8, size: 24, weight: 700, align: 'center', fill: '#fff', opacity: pan.x.isAbove(-W * 0.96).select(0, 1).timing({duration: 200})}),
      ]),
    [pan],
  );
  const curl = React.useMemo(() => warp.curl({fold: pan.x.add(W).clamp(0, W), radius: 18, angle: 0}), [pan]);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', alignItems: 'center', justifyContent: 'center'}}>
      <View paint={buttonPaint} style={{width: W, height: H}}>
        <View onTouchStart={pan} paint={filmPaint} warp={curl} style={{position: 'absolute', left: 0, top: 0, width: W, height: H, opacity: pan.x.interpolate([-W, -W * 0.85], [0, 1])}} />
      </View>
    </View>
  );
};
