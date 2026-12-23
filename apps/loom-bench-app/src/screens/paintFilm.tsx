import React from 'react';
import {View} from 'react-native';
import {usePanSource} from 'react-native-loom';
import {bleed, group, linear, paint, rect, roundRect, text} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';

const W = 240;
const H = 84;
const R = H / 2;
const ROLL = 17;
const STRIPS = 22;

const sheen = linear([0, 0], [W, H], [
  [0, 'rgba(255,255,255,0.55)'],
  [0.3, 'rgba(255,255,255,0.06)'],
  [0.48, 'rgba(255,255,255,0.5)'],
  [0.62, 'rgba(255,255,255,0.04)'],
  [1, 'rgba(255,255,255,0.35)'],
]);
const filmBack = linear([0, 0], [W, 0], [
  [0, 'rgba(255,255,255,0.8)'],
  [1, 'rgba(226,232,246,0.92)'],
]);

// The film's height at distance x along it: the pill's rounded end tapers to nothing.
const taper: [number[], number[]] = (() => {
  const xs = [0, W - R];
  const hs = [H, H];
  for (let i = 1; i <= 10; i++) {
    const t = i / 10;
    const dx = R * t;
    xs.push(W - R + dx);
    hs.push(2 * Math.sqrt(Math.max(0, R * R - dx * dx)));
  }
  xs.push(W + 1, W + 80);
  hs.push(0, 0);
  return [xs, hs];
})();

// The roll: the film bends round a cylinder at the fold, lit from the upper left.
const roll = Array.from({length: STRIPS}, (_, i) => {
  const t0 = (i / STRIPS) * Math.PI;
  const t1 = ((i + 1) / STRIPS) * Math.PI;
  const mid = (t0 + t1) / 2;
  const a0 = ROLL * Math.sin(t0);
  const a1 = ROLL * Math.sin(t1);
  const front = mid < Math.PI / 2;
  const light = Math.max(0, Math.cos(mid - 0.55));
  const spec = Math.pow(light, 14);
  const alpha = front ? 0.1 + 0.28 * light + 0.65 * spec : 0.9;
  const shade = front ? 0 : 0.34 * Math.pow(Math.sin(mid), 2);
  const z = (1 - Math.cos(mid)) / 2;
  return {
    from: Math.min(a0, a1) - 0.35,
    width: Math.abs(a1 - a0) + 0.7,
    along: ROLL * mid,
    lift: 1 + 0.08 * z,
    fill: front ? `rgba(255,255,255,${alpha.toFixed(3)})` : `rgba(${Math.round(238 - shade * 190)},${Math.round(242 - shade * 180)},${Math.round(252 - shade * 120)},${alpha})`,
  };
});

const make = (pan: ReturnType<typeof usePanSource>) =>
  paint(() => {
    const p = pan.x.mul(-1 / W).clamp(0, 1);
    const xf = p.mul(-W).add(W);
    const done = p.isAbove(0.96).timing({duration: 220});
    const lifted = p.isAbove(0.002);
    const away = p.interpolate([0.9, 1], [1, 0]);
    const film = (fill: any) => roundRect({x: 0, y: 0, w: W, h: H, radius: R, fill});
    const tab = () => [
      roundRect({x: W - 4, y: H / 2 - 15, w: 20, h: 30, radius: 8, fill: '#e9edf8', stroke: {color: '#c9d1e6', width: 1}}),
      rect({x: W + 3, y: H / 2 - 7, w: 2, h: 14, fill: '#9aa6c4'}),
      rect({x: W + 8, y: H / 2 - 7, w: 2, h: 14, fill: '#9aa6c4'}),
    ];
    const flatFrom = xf.add(Math.PI * ROLL);
    return [
      bleed(40, 40, 60, W + 20),
      roundRect({x: 0, y: 0, w: W, h: H, radius: R, fill: linear([0, 0], [0, H], ['#4f7cff', '#2b55e6']), shadow: {color: '#2b55e655', blur: 22, dy: 10}}),
      text({text: 'Save', x: W / 2, y: H / 2 + 8, size: 24, weight: 700, align: 'center', fill: '#fff', opacity: p.isBelow(0.96).select(1, 0)}),
      text({text: 'Saved', x: W / 2, y: H / 2 + 8, size: 24, weight: 700, align: 'center', fill: '#fff', opacity: done}),
      // the film still stuck to the button
      group({alpha: p.isBelow(0.995).select(1, 0), clip: rect({x: 0, y: 0, w: xf, h: H})}, [film('rgba(235,240,255,0.22)'), film(sheen)]),
      // what the peeled film casts on the button
      roundRect({x: xf.mul(2).add(Math.PI * ROLL - W), y: 8, w: xf.mul(-1).add(W - Math.PI * ROLL), h: H - 4, radius: R, fill: '#00000008', shadow: {color: '#1b2a5a38', blur: 16, dy: 12}, opacity: lifted.mul(away)}),
      // the roll round the fold
      ...roll.map(s => {
        const x0 = xf.add(s.along);
        const full = x0.interpolate(taper[0], taper[1]);
        return rect({x: xf.add(s.from), y: full.mul(s.lift).mul(-0.5).add(H / 2), w: s.width, h: full.mul(s.lift), fill: s.fill, opacity: lifted.mul(away)});
      }),
      // the flat part, lifted off the button and turned over
      group({scale: [1, 1.09], origin: [0, H / 2], alpha: lifted.mul(away)}, [
        group({translate: [xf.mul(2).add(Math.PI * ROLL), 0], scale: [-1, 1], origin: [0, 0]}, [
          group({clip: rect({x: flatFrom, y: 0, w: flatFrom.mul(-1).add(W + 24), h: H})}, [film(filmBack), ...tab()]),
        ]),
      ]),
      // the tab before the first pull
      group({alpha: p.interpolate([0, 0.07], [1, 0])}, tab()),
    ];
  });

export const PaintFilmScreen = () => {
  useScreenReady('paint-film', true);
  const pan = usePanSource({release: {snapX: [-W, 0]}});
  const film = React.useMemo(() => make(pan), [pan]);
  return (
    <View style={{flex: 1, backgroundColor: '#fafbff', alignItems: 'center', justifyContent: 'center'}}>
      <View onTouchStart={pan} paint={film} style={{width: W, height: H}} />
    </View>
  );
};
