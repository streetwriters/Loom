// Screens for the paint, warp and 3D post: small app screens made of real React Native views over paint drawings,
// with touch effects that run on the UI thread. Only React Native, React and Loom.
// post-wallet: tilting card with moving light, a scrubbable chart, quick actions and a liquid tab bar.
// post-wallet-js: the same screen with JavaScript blocked for 1.5 s every 4 s. post-player: a record, a visualizer and a
// waveform scrubber (post-player-js: JavaScript blocked). post-home: a rotary dial, drag switches and a peel-to-reveal
// card. post-shop: a watch card flipped in 3D, a colour slider and a slide-to-add button.
import React, {useEffect, useMemo, useState} from 'react';
import {ScrollView, StyleSheet, Text, View} from 'react-native';
import {
  above,
  bleed,
  circle,
  clock,
  color,
  each,
  group,
  line,
  linear,
  noise,
  paint,
  path,
  radial,
  rect,
  roundRect,
  sweep,
  text,
  useTouchSource,
  usePanSource,
  warp,
  arc,
} from 'react-native-loom';
import {useScreenReady} from '../components/common';

const BG = '#f3f5fa';
const INK = '#0f172a';
const SUB = '#64748b';
const INDIGO = '#4f46e5';
const SKY = '#0ea5e9';
const PINK = '#ec4899';
const VIOLET = '#8b5cf6';
const AMBER = '#f59e0b';
const LINE = '#d9dfec';

const W = 328;

// ------------------------------------------------------------------ wallet
const CARD_H = 176;
const blob = (cx: number, cy: number, r: number, c: string, seed: number, ox: number, oy: number) =>
  group({translate: [noise(clock.mul(0.35).add(seed)).mul(ox), noise(clock.mul(0.3).add(seed + 9)).mul(oy)]}, [
    circle({x: cx, y: cy, radius: r, fill: radial([cx, cy], r, [c, 'rgba(255,255,255,0)'])}),
  ]);

function BalanceCard() {
  const pan = usePanSource({release: 'spring'});
  const touch = useTouchSource();
  const art = useMemo(
    () =>
      paint(() => [
        bleed(26),
        roundRect({w: W, h: CARD_H, radius: 24, fill: linear([0, 0], [W, CARD_H], ['#4f46e5', '#0ea5e9']), shadow: {color: 'rgba(79,70,229,0.4)', blur: 26, dy: 14}}),
        group({clip: roundRect({w: W, h: CARD_H, radius: 24})}, [
          blob(60, 40, 120, 'rgba(236,72,153,0.85)', 1, 40, 24),
          blob(270, 150, 130, 'rgba(250,204,21,0.55)', 4, 36, 30),
          blob(200, 20, 90, 'rgba(255,255,255,0.55)', 7, 50, 20),
          group({translate: [pan.x.mul(1.1), pan.y.mul(0.4)], rotate: 24, origin: [W / 2, CARD_H / 2]}, [
            rect({x: -30, y: -80, w: 60, h: CARD_H + 160, fill: linear([0, 0], [60, 0], [[0, 'rgba(255,255,255,0)'], [0.5, 'rgba(255,255,255,0.35)'], [1, 'rgba(255,255,255,0)']])}),
          ]),
          each(touch.taps.life(800).max(4), tap =>
            circle({x: tap.x, y: tap.y, radius: tap.age.progress(800).lerp(0, 190), fill: color('#ffffff').alpha(tap.age.progress(800).fade(0.4))}),
          ),
        ]),
      ]),
    [pan, touch],
  );
  return (
    <View
      onTouchStart={pan}
      paint={art}
      style={{
        width: W,
        height: CARD_H,
        padding: 22,
        justifyContent: 'space-between',
        transform: [{perspective: 800}, {rotateY: pan.x.interpolate([-160, 160], [-14, 14])}, {rotateX: pan.y.interpolate([-120, 120], [10, -10])}],
      }}>
      <Text style={s.cardSmall}>Total balance</Text>
      <Text style={s.cardBig}>$12,480.20</Text>
      <Text style={s.cardSmall}>+2.4% this week · Drag me</Text>
    </View>
  );
}

const CH = 132;
const DATA = [34, 38, 36, 44, 41, 52, 49, 58, 55, 63, 60, 71, 66, 74, 70, 82, 78, 76, 88, 84, 92, 89, 97, 104];
const PTS = DATA.map((v, i) => [(i / (DATA.length - 1)) * W, CH - 26 - (v / 110) * (CH - 44)]);
const smooth = PTS.map((p, i) => {
  if (i === 0) return `M ${p[0]} ${p[1]}`;
  const prev = PTS[i - 1];
  const mx = (prev[0] + p[0]) / 2;
  const my = (prev[1] + p[1]) / 2;
  return `Q ${prev[0]} ${prev[1]} ${mx} ${my}${i === PTS.length - 1 ? ` T ${p[0]} ${p[1]}` : ''}`;
}).join(' ');
const AREA = `${smooth} L ${W} ${CH} L 0 ${CH} Z`;

function Chart() {
  const touch = useTouchSource();
  const art = useMemo(() => {
    const px = touch.down.select(touch.x.clamp(0, W), W);
    const py = px.interpolate(PTS.map(p => p[0]), PTS.map(p => p[1]));
    const on = touch.down.timing({duration: 120});
    return paint(() => [
      bleed(10),
      path({d: smooth, stroke: {color: '#cfd6e6', width: 3, cap: 'round'}}),
      group({clip: rect({x: 0, y: 0, w: px, h: CH})}, [
        path({d: AREA, fill: linear([0, 0], [0, CH], ['rgba(79,70,229,0.28)', 'rgba(79,70,229,0)'])}),
        path({d: smooth, stroke: {color: INDIGO, width: 3.5, cap: 'round'}, shadow: {color: 'rgba(79,70,229,0.5)', blur: 10}}),
      ]),
      line({x0: px, y0: 6, x1: px, y1: CH - 22, stroke: {color: 'rgba(79,70,229,0.35)', width: 1.5}, opacity: on}),
      circle({x: px, y: py, radius: 7, fill: '#fff', stroke: {color: INDIGO, width: 3.5}, shadow: {color: 'rgba(79,70,229,0.6)', blur: 14}, opacity: on}),
      ...['Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat', 'Sun'].map((d, i) => text({text: d, x: 14 + i * 50, y: CH - 4, size: 11, fill: '#94a3b8'})),
    ]);
  }, [touch]);
  return <View paint={art} style={s.chart} />;
}

const ACTIONS = [
  {label: 'Send', fill: '#e0e7ff', ink: INDIGO, d: 'M6 18 L18 6 M9 6 H18 V15'},
  {label: 'Receive', fill: '#fce7f3', ink: PINK, d: 'M18 6 L6 18 M15 18 H6 V9'},
  {label: 'Top up', fill: '#e0f2fe', ink: SKY, d: 'M12 5 V19 M5 12 H19'},
  {label: 'Scan', fill: '#fef3c7', ink: AMBER, d: 'M5 9 V5 H9 M15 5 H19 V9 M19 15 V19 H15 M9 19 H5 V15'},
];

function Actions() {
  const touch = useTouchSource();
  const art = useMemo(
    () =>
      paint(() => [
        ...ACTIONS.flatMap((a, i) => {
          const cx = 41 + i * 82;
          return [
            circle({x: cx, y: 30, radius: 28, fill: a.fill}),
            group({translate: [cx - 12, 18]}, [path({d: a.d, stroke: {color: a.ink, width: 2.4, cap: 'round', join: 'round'}})]),
            text({text: a.label, x: cx, y: 76, size: 12, weight: 600, align: 'center', fill: SUB}),
          ];
        }),
        each(touch.taps.life(600).max(3), tap =>
          circle({x: tap.x, y: tap.y, radius: tap.age.progress(600).lerp(0, 60), fill: color(INDIGO).alpha(tap.age.progress(600).fade(0.28))}),
        ),
      ]),
    [touch],
  );
  return <View paint={art} style={{width: W, height: 86}} />;
}

const TAB_X = [44, 124, 204, 284];
const ICONS = [
  'M3 11 L12 3 L21 11 M5 10 V20 H19 V10',
  'M5 20 V11 M12 20 V4 M19 20 V14',
  'M4 8 H19 M15 4 L19 8 L15 12 M20 16 H5 M9 12 L5 16 L9 20',
  'M5 21 C5 15 19 15 19 21 M12 3 a0 0 0 0 0 0 0',
];
const icon = (i: number, ink: string) =>
  group({translate: [TAB_X[i] - 12, 20]}, [
    path({d: ICONS[i], stroke: {color: ink, width: 2.2, cap: 'round', join: 'round'}}),
    ...(i === 3 ? [circle({x: 12, y: 7, radius: 4, stroke: {color: ink, width: 2.2}})] : []),
  ]);

function TabBar() {
  const pan = usePanSource({release: {snapX: [0, 80, 160, 240], stiffness: 200, damping: 18}});
  const art = useMemo(() => {
    const lead = pan.x.clamp(0, 240).add(44);
    const lag = pan.x.clamp(0, 240).spring({stiffness: 110, damping: 11}).add(44);
    return paint(() => [
      bleed(24),
      roundRect({w: W, h: 64, radius: 32, fill: '#ffffff', shadow: {color: 'rgba(15,23,42,0.14)', blur: 24, dy: 8}}),
      ...[0, 1, 2, 3].map(i => icon(i, '#94a3b8')),
      rect({x: lag.min(lead), y: 12, w: lead.max(lag).sub(lead.min(lag)), h: 40, fill: INDIGO}),
      circle({x: lag, y: 32, radius: 20, fill: INDIGO}),
      circle({x: lead, y: 32, radius: 20, fill: linear([0, 0], [W, 0], [INDIGO, VIOLET]), shadow: {color: 'rgba(79,70,229,0.5)', blur: 16, dy: 6}}),
      group({clip: circle({x: lead, y: 32, radius: 20})}, [...[0, 1, 2, 3].map(i => icon(i, '#ffffff'))]),
    ]);
  }, [pan]);
  return <View onTouchStart={pan} paint={art} style={{width: W, height: 64}} />;
}

function useJsBlock(enabled: boolean) {
  const [ticks, setTicks] = useState(0);
  useEffect(() => {
    if (!enabled) return;
    const id = setInterval(() => setTicks(t => t + 1), 50);
    const block = () => {
      const until = Date.now() + 1500;
      while (Date.now() < until) {}
    };
    const blocker = setInterval(block, 4000);
    return () => {
      clearInterval(id);
      clearInterval(blocker);
    };
  }, [enabled]);
  return ticks;
}

function TxRow({title, sub, amount, fill}: {title: string; sub: string; amount: string; fill: string}) {
  const touch = useTouchSource();
  const art = useMemo(
    () =>
      paint(({w, h}) => [
        group({clip: roundRect({w, h, radius: 16})}, [
          each(touch.taps.life(700).max(3), tap =>
            circle({x: tap.x, y: tap.y, radius: tap.age.progress(700).lerp(0, 220), fill: color(INDIGO).alpha(tap.age.progress(700).fade(0.16))}),
          ),
        ]),
      ]),
    [touch],
  );
  return (
    <View paint={art} style={s.tx}>
      <View style={[s.txDot, {backgroundColor: fill}]} />
      <View style={{flex: 1}}>
        <Text style={s.rowTitle}>{title}</Text>
        <Text style={s.rowSub}>{sub}</Text>
      </View>
      <Text style={s.txAmount}>{amount}</Text>
    </View>
  );
}

function Wallet({js}: {js: boolean}) {
  const ticks = useJsBlock(js);
  return (
    <View style={s.screen}>
      <View style={s.head}>
        <View>
          <Text style={s.hello}>Good evening</Text>
          <Text style={s.name}>Ada Lovelace</Text>
        </View>
        {js ? (
          <View style={s.tickBox}>
            <Text style={s.tickLabel}>JS tick</Text>
            <Text style={s.tick}>{String(ticks).padStart(5, '0')}</Text>
          </View>
        ) : (
          <View style={s.avatar} />
        )}
      </View>
      <BalanceCard />
      <Chart />
      <Actions />
      <TxRow title="Coffee & books" sub="Today, 9:41" amount="-$18.40" fill="#fde68a" />
      <TxRow title="Salary" sub="Yesterday" amount="+$3,200.00" fill="#bbf7d0" />
      <View style={{flex: 1}} />
      <TabBar />
    </View>
  );
}

export function PostWalletScreen() {
  useScreenReady('post-wallet', true);
  return <Wallet js={false} />;
}
export function PostWalletJsScreen() {
  useScreenReady('post-wallet-js', true);
  return <Wallet js />;
}

// ------------------------------------------------------------------ player
const SZ = 300;
const CX = SZ / 2;
const bars: any[] = [];
for (let i = 0; i < 64; i++) {
  const a = (i / 64) * Math.PI * 2;
  const c = Math.cos(a);
  const sn = Math.sin(a);
  const L = noise(clock.mul(1.5).add(i * 0.37)).mul(12).add(18);
  bars.push(
    line({
      x0: CX + c * 94,
      y0: CX + sn * 94,
      x1: L.mul(c).add(CX + c * 94),
      y1: L.mul(sn).add(CX + sn * 94),
      stroke: {color: `hsl(${200 + (i / 64) * 150}, 85%, 58%)`, width: 3.2, cap: 'round'},
    }),
  );
}
const grooves: any[] = [];
for (let r = 30; r < 82; r += 7) grooves.push(circle({x: CX, y: CX, radius: r, stroke: {color: 'rgba(255,255,255,0.14)', width: 1}}));
const record = paint(() => [
  bleed(10),
  ...bars,
  circle({x: CX, y: CX, radius: 84, fill: radial([CX, CX], 84, ['#2a2f4a', '#0f1224']), shadow: {color: 'rgba(15,18,36,0.45)', blur: 24, dy: 12}}),
  ...grooves,
  group({rotate: clock.mul(40), origin: [CX, CX]}, [
    circle({x: CX, y: CX, radius: 82, fill: sweep([CX, CX], [[0, 'rgba(255,255,255,0)'], [0.08, 'rgba(255,255,255,0.28)'], [0.16, 'rgba(255,255,255,0)'], [0.5, 'rgba(255,255,255,0)'], [0.58, 'rgba(255,255,255,0.2)'], [0.66, 'rgba(255,255,255,0)'], [1, 'rgba(255,255,255,0)']])}),
    circle({x: CX, y: CX, radius: 26, fill: linear([CX - 26, CX - 26], [CX + 26, CX + 26], [PINK, VIOLET])}),
    circle({x: CX + 14, y: CX, radius: 3, fill: 'rgba(255,255,255,0.8)'}),
  ]),
  circle({x: CX, y: CX, radius: 4, fill: '#f3f5fa'}),
]);

const WAVE = Array.from({length: 56}, (_, i) => 9 + 28 * Math.abs(Math.sin(i * 0.71) * Math.cos(i * 0.23 + 1)));
const waveBars = (fill: any) =>
  WAVE.map((h, i) => roundRect({x: 1 + i * 5.86, y: 36 - h / 2, w: 3.6, h, radius: 1.8, fill}));

function Scrubber() {
  const touch = useTouchSource();
  const art = useMemo(() => {
    const px = touch.down.select(touch.x.clamp(0, W), clock.loop(26000).mul(W).add(W * 0.3).mod(W));
    return paint(() => [
      bleed(8),
      ...waveBars('#d3d9e8'),
      group({clip: rect({x: 0, y: 0, w: px, h: 72})}, waveBars(linear([0, 0], [W, 0], [INDIGO, PINK]))),
      line({x0: px, y0: 6, x1: px, y1: 66, stroke: {color: INDIGO, width: 2}}),
      circle({x: px, y: 36, radius: 8, fill: '#fff', stroke: {color: INDIGO, width: 3.5}, shadow: {color: 'rgba(79,70,229,0.5)', blur: 12}}),
    ]);
  }, [touch]);
  return <View paint={art} style={{width: W, height: 72}} />;
}

function Transport() {
  const touch = useTouchSource();
  const art = useMemo(
    () =>
      paint(() => [
        bleed(20),
        group({translate: [60, 38]}, [path({d: 'M12 -12 L-4 0 L12 12 Z M-8 -12 V12', stroke: {color: INK, width: 2.6, cap: 'round', join: 'round'}, fill: INK})]),
        circle({x: 164, y: 38, radius: 34, fill: linear([130, 4], [198, 72], [INDIGO, PINK]), shadow: {color: 'rgba(79,70,229,0.45)', blur: 22, dy: 10}}),
        group({translate: [164, 38]}, [path({d: 'M-7 -11 L11 0 L-7 11 Z', fill: '#fff', stroke: {color: '#fff', width: 3, join: 'round'}})]),
        group({translate: [268, 38]}, [path({d: 'M-12 -12 L4 0 L-12 12 Z M8 -12 V12', stroke: {color: INK, width: 2.6, cap: 'round', join: 'round'}, fill: INK})]),
        each(touch.taps.life(650).max(3), tap =>
          circle({x: tap.x, y: tap.y, radius: tap.age.progress(650).lerp(0, 70), fill: color(INDIGO).alpha(tap.age.progress(650).fade(0.3))}),
        ),
      ]),
    [touch],
  );
  return <View paint={art} style={{width: W, height: 76}} />;
}

function TrackRow({title, artist}: {title: string; artist: string}) {
  const touch = useTouchSource();
  const art = useMemo(
    () =>
      paint(({w, h}) => [
        group({clip: roundRect({w, h, radius: 16})}, [
          each(touch.taps.life(700).max(3), tap =>
            circle({x: tap.x, y: tap.y, radius: tap.age.progress(700).lerp(0, 220), fill: color(INDIGO).alpha(tap.age.progress(700).fade(0.16))}),
          ),
        ]),
      ]),
    [touch],
  );
  return (
    <View paint={art} style={s.row}>
      <View style={s.thumb} />
      <View style={{flex: 1}}>
        <Text style={s.rowTitle}>{title}</Text>
        <Text style={s.rowSub}>{artist}</Text>
      </View>
      <Text style={s.rowTime}>3:42</Text>
    </View>
  );
}

function Player({js}: {js: boolean}) {
  const ticks = useJsBlock(js);
  return (
    <View style={[s.screen, {alignItems: 'center', gap: 6}]}>
      {js ? (
        <View style={[s.tickBox, {position: 'absolute', top: 12, right: 16, zIndex: 2}]}>
          <Text style={s.tickLabel}>JS tick</Text>
          <Text style={s.tick}>{String(ticks).padStart(5, '0')}</Text>
        </View>
      ) : null}
      <View paint={record} style={{width: SZ, height: SZ}} />
      <Text style={s.track}>Night Drive</Text>
      <Text style={s.artist}>Lovelace · Loom Sessions</Text>
      <Scrubber />
      <Transport />
      <TrackRow title="Afterglow" artist="Analog Dreams" />
      <TrackRow title="Signal Bloom" artist="Kite & Co" />
    </View>
  );
}

export function PostPlayerScreen() {
  useScreenReady('post-player', true);
  return <Player js={false} />;
}
export function PostPlayerJsScreen() {
  useScreenReady('post-player-js', true);
  return <Player js />;
}

// ------------------------------------------------------------------ home
const DC = 150;
const R = 108;
const dialTicks = (S: any) =>
  Array.from({length: 55}, (_, i) => {
    const a = ((135 + i * 5) * Math.PI) / 180;
    return line({
      x0: DC + Math.cos(a) * 128,
      y0: DC + Math.sin(a) * 128,
      x1: DC + Math.cos(a) * (i % 5 === 0 ? 142 : 137),
      y1: DC + Math.sin(a) * (i % 5 === 0 ? 142 : 137),
      stroke: {color: S.isAbove(i * 5).select('#6366f1', '#cfd6e6'), width: i % 5 === 0 ? 2.4 : 1.6, cap: 'round'},
    });
  });

function Dial() {
  const pan = usePanSource({release: 'stay'});
  const touch = useTouchSource();
  const art = useMemo(() => {
    const S = pan.x.clamp(-120, 120).interpolate([-120, 120], [8, 262]);
    const hot = S.interpolate([8, 135, 262], ['#3b82f6', '#a855f7', '#f97316']);
    return paint(() => [
      bleed(20),
      ...dialTicks(S),
      arc({x: DC, y: DC, radius: R, start: 135, sweep: 270, stroke: {color: '#e3e8f3', width: 16, cap: 'round'}}),
      arc({x: DC, y: DC, radius: R, start: 135, sweep: S, stroke: {color: hot, width: 16, cap: 'round'}, shadow: {color: 'rgba(99,102,241,0.45)', blur: 14}}),
      circle({x: DC, y: DC, radius: 70, fill: radial([DC, DC], 70, [hot, 'rgba(255,255,255,0)'])}),
      group({rotate: S, origin: [DC, DC]}, [
        circle({x: DC + R * Math.cos((135 * Math.PI) / 180), y: DC + R * Math.sin((135 * Math.PI) / 180), radius: 16, fill: '#fff', stroke: {color: hot, width: 4.5}, shadow: {color: 'rgba(15,23,42,0.3)', blur: 10, dy: 3}}),
      ]),
      each(touch.taps.life(650).max(3), tap =>
        circle({x: tap.x, y: tap.y, radius: tap.age.progress(650).lerp(0, 90), fill: color('#6366f1').alpha(tap.age.progress(650).fade(0.22))}),
      ),
    ]);
  }, [pan, touch]);
  return (
    <View onTouchStart={pan} paint={art} style={{width: 300, height: 300, alignItems: 'center', justifyContent: 'center'}}>
      <Text style={s.dialSmall}>Living room</Text>
      <Text style={s.dialBig}>Thermostat</Text>
      <Text style={s.dialSmall}>Drag the dial</Text>
    </View>
  );
}

function Switch({label}: {label: string}) {
  const pan = usePanSource({release: {snapX: [0, 30], stiffness: 220, damping: 16}});
  const art = useMemo(() => {
    const lead = pan.x.clamp(0, 30).add(20);
    const lag = pan.x.clamp(0, 30).spring({stiffness: 120, damping: 12}).add(20);
    return paint(() => [
      bleed(10),
      roundRect({w: 70, h: 40, radius: 20, fill: pan.x.clamp(0, 30).interpolate([0, 30], ['#dfe3ee', '#6366f1'])}),
      rect({x: lag.min(lead), y: 6, w: lead.max(lag).sub(lead.min(lag)), h: 28, fill: '#fff'}),
      circle({x: lag, y: 20, radius: 14, fill: '#fff'}),
      circle({x: lead, y: 20, radius: 14, fill: '#fff', shadow: {color: 'rgba(15,23,42,0.28)', blur: 8, dy: 3}}),
    ]);
  }, [pan]);
  return (
    <View style={s.switchRow}>
      <Text style={s.switchLabel}>{label}</Text>
      <View onTouchStart={pan} paint={art} style={{width: 70, height: 40}} />
    </View>
  );
}

const PW = W;
const PH = 92;
const film = paint(() => [
  roundRect({w: PW, h: PH, radius: 20, fill: 'rgba(214,222,250,0.97)'}),
  roundRect({x: 0.75, y: 0.75, w: PW - 1.5, h: PH - 1.5, radius: 20, stroke: {color: 'rgba(255,255,255,0.95)', width: 1.5}}),
  roundRect({w: PW, h: PH, radius: 20, fill: linear([0, 0], [PW, PH], [[0, 'rgba(255,255,255,0.7)'], [0.3, 'rgba(255,255,255,0.12)'], [0.5, 'rgba(255,255,255,0.65)'], [0.7, 'rgba(255,255,255,0.1)'], [1, 'rgba(255,255,255,0.5)']])}),
  text({text: 'Peel to reveal', x: PW / 2, y: PH / 2 + 6, size: 17, weight: 700, align: 'center', fill: 'rgba(51,65,105,0.75)'}),
]);

function Peel() {
  const pan = usePanSource({release: {snapX: [-PW, 0]}});
  const curl = useMemo(() => warp.curl({fold: pan.x.add(PW).clamp(0, PW), radius: 20, angle: 0}), [pan]);
  return (
    <View style={s.peel}>
      <Text style={s.peelSmall}>GUEST WI-FI</Text>
      <Text style={s.peelBig}>loom-5g · LOOM-2024</Text>
      <View
        onTouchStart={pan}
        paint={film}
        warp={curl}
        style={{position: 'absolute', left: 0, top: 0, width: PW, height: PH, opacity: pan.x.interpolate([-PW, -PW * 0.85], [0, 1])}}
      />
    </View>
  );
}

export function PostHomeScreen() {
  useScreenReady('post-home', true);
  return (
    <ScrollView contentContainerStyle={[s.screen, {alignItems: 'center', gap: 6, flexGrow: 1}]} scrollEnabled={false}>
      <Dial />
      <Switch label="Lights" />
      <Switch label="Fan" />
      <Switch label="Door lock" />
      <View style={{height: 8}} />
      <Peel />
    </ScrollView>
  );
}

// ------------------------------------------------------------------ shop
const COLORS = ['#6366f1', '#06b6d4', '#f59e0b', '#ec4899'];
const SH = 232;
const FX = W / 2;
const FY = 112;
const faceTicks = Array.from({length: 60}, (_, i) => {
  const a = (i * 6 * Math.PI) / 180;
  const r1 = i % 5 === 0 ? 76 : 82;
  return line({
    x0: FX + Math.sin(a) * r1,
    y0: FY - Math.cos(a) * r1,
    x1: FX + Math.sin(a) * 90,
    y1: FY - Math.cos(a) * 90,
    stroke: {color: i % 5 === 0 ? '#e2e8f0' : 'rgba(226,232,240,0.4)', width: i % 5 === 0 ? 2.2 : 1.2, cap: 'round'},
  });
});

function WatchFace({colorValue}: {colorValue: any}) {
  const art = useMemo(
    () =>
      paint(() => [
        bleed(12),
        roundRect({w: W, h: SH, radius: 24, fill: linear([0, 0], [0, SH], ['#1e293b', '#0f172a']), shadow: {color: 'rgba(15,23,42,0.35)', blur: 22, dy: 12}}),
        circle({x: FX, y: FY, radius: 98, stroke: {color: colorValue, width: 6}, shadow: {color: 'rgba(99,102,241,0.5)', blur: 16}}),
        circle({x: FX, y: FY, radius: 92, fill: radial([FX, FY], 92, ['#202c48', '#0b1220'])}),
        ...faceTicks,
        group({rotate: 304, origin: [FX, FY]}, [line({x0: FX, y0: FY, x1: FX, y1: FY - 44, stroke: {color: '#ffffff', width: 5, cap: 'round'}})]),
        group({rotate: 48, origin: [FX, FY]}, [line({x0: FX, y0: FY, x1: FX, y1: FY - 66, stroke: {color: '#ffffff', width: 3.5, cap: 'round'}})]),
        group({rotate: clock.mul(6), origin: [FX, FY]}, [line({x0: FX, y0: FY + 16, x1: FX, y1: FY - 78, stroke: {color: colorValue, width: 2, cap: 'round'}})]),
        circle({x: FX, y: FY, radius: 5, fill: colorValue}),
      ]),
    [colorValue],
  );
  return (
    <View paint={art} style={{width: W, height: SH, padding: 18, justifyContent: 'flex-end'}}>
      <Text style={s.watchHint}>Drag to flip</Text>
    </View>
  );
}

function WatchCard({colorValue}: {colorValue: any}) {
  const pan = usePanSource({release: {snapX: [-200, 0], stiffness: 200, damping: 20}});
  return (
    <View style={{width: W, height: SH, transform: [{perspective: 900}, {rotateY: pan.x.interpolate([-200, 0], [180, 0])}]}}>
      <View style={[StyleSheet.absoluteFill, {opacity: pan.x.isAbove(-100).select(1, 0)}]}>
        <WatchFace colorValue={colorValue} />
      </View>
      <View style={[StyleSheet.absoluteFill, s.watchBack, {transform: [{rotateY: '180deg'}], opacity: pan.x.isAbove(-100).select(0, 1)}]}>
        <Text style={s.backTitle}>Specs</Text>
        <Text style={s.backLine}>Always-on display</Text>
        <Text style={s.backLine}>5 day battery</Text>
        <Text style={s.backLine}>50 m water resistant</Text>
      </View>
      <View collapsable={false} onTouchStart={pan} style={StyleSheet.absoluteFill} />
    </View>
  );
}

function ColorSlider({pan}: {pan: any}) {
  const art = useMemo(() => {
    const x = pan.x.clamp(0, 284).add(22);
    return paint(() => [
      bleed(12),
      roundRect({x: 0, y: 14, w: W, h: 16, radius: 8, fill: linear([0, 0], [W, 0], COLORS)}),
      circle({x, y: 22, radius: 15, fill: '#ffffff', stroke: {color: 'rgba(15,23,42,0.12)', width: 1}, shadow: {color: 'rgba(15,23,42,0.35)', blur: 10, dy: 3}}),
      circle({x, y: 22, radius: 8, fill: pan.x.clamp(0, 284).interpolate([0, 95, 190, 284], COLORS)}),
    ]);
  }, [pan]);
  return <View onTouchStart={pan} paint={art} style={{width: W, height: 44}} />;
}

function SlideToAdd() {
  const pan = usePanSource({release: {snapX: [0, 264], stiffness: 220, damping: 20}});
  const art = useMemo(() => {
    const x = pan.x.clamp(0, 264);
    const done = x.isAbove(240).timing({duration: 180});
    return paint(() => [
      bleed(14),
      roundRect({w: W, h: 64, radius: 32, fill: '#e6e9f4'}),
      roundRect({x: 0, y: 0, w: x.add(64), h: 64, radius: 32, fill: linear([0, 0], [W, 0], [INDIGO, VIOLET])}),
      text({text: 'Slide to add to cart', x: W / 2 + 22, y: 38, size: 16, weight: 700, align: 'center', fill: '#64748b', opacity: x.interpolate([0, 140], [1, 0])}),
      text({text: 'Added to cart', x: W / 2, y: 38, size: 17, weight: 800, align: 'center', fill: '#ffffff', opacity: done}),
      circle({x: x.add(32), y: 32, radius: 26, fill: '#ffffff', shadow: {color: 'rgba(15,23,42,0.3)', blur: 10, dy: 3}}),
      group({translate: [x.add(32), 32]}, [path({d: 'M-5 -9 L6 0 L-5 9', stroke: {color: INDIGO, width: 3, cap: 'round', join: 'round'}})]),
    ]);
  }, [pan]);
  return <View onTouchStart={pan} paint={art} style={{width: W, height: 64}} />;
}

export function PostShopScreen() {
  useScreenReady('post-shop', true);
  const colorPan = usePanSource({release: 'stay'});
  const colorValue = useMemo(() => colorPan.x.clamp(0, 284).interpolate([0, 95, 190, 284], COLORS), [colorPan]);
  return (
    <View style={[s.screen, {gap: 12}]}>
      <View style={s.head}>
        <View>
          <Text style={s.hello}>Wearables</Text>
          <Text style={s.name}>Pulse Watch</Text>
        </View>
        <Text style={s.price}>$249</Text>
      </View>
      <WatchCard colorValue={colorValue} />
      <Text style={s.sectionLabel}>Case colour</Text>
      <ColorSlider pan={colorPan} />
      <Text style={s.watchSub}>Real Text, layout and touches sit on top of the drawing.</Text>
      <View style={{flex: 1}} />
      <SlideToAdd />
    </View>
  );
}

// ------------------------------------------------------------------ orbit
const OH = 440;
const OX = W / 2;
const OY = OH / 2;
const dust = Array.from({length: 70}, (_, i) => {
  const x = (Math.sin(i * 12.9898) * 43758.5453) % 1;
  const y = (Math.sin(i * 78.233) * 12543.531) % 1;
  return circle({
    x: Math.abs(x) * W,
    y: Math.abs(y) * OH,
    radius: 1 + (i % 3) * 0.55,
    fill: color(i % 2 ? '#8b5cf6' : '#06b6d4').alpha(noise(clock.mul(0.7).add(i * 1.7)).mul(0.3).add(0.5)),
  });
});
const planetGroup = (R: number, speed: number, tilt: number, ink: string, size: number, phase: number) =>
  group({rotate: tilt, origin: [OX, OY]}, [
    group({rotateX: 70, origin: [OX, OY]}, [
      circle({x: OX, y: OY, radius: R, stroke: {color: 'rgba(99,102,241,0.28)', width: 1.4}}),
      group({rotate: clock.mul(speed).add(phase), origin: [OX, OY]}, [
        circle({x: OX + R, y: OY, radius: size, fill: ink, shadow: {color: ink, blur: 12}}),
      ]),
    ]),
  ]);

function OrbitScene() {
  const pan = usePanSource({release: 'spring'});
  const touch = useTouchSource();
  const art = useMemo(
    () =>
      paint(() => [
        bleed(40),
        circle({x: OX, y: OY, radius: 210, fill: radial([OX, OY], 210, ['rgba(139,92,246,0.2)', 'rgba(255,255,255,0)'])}),
        circle({x: OX - 70, y: OY - 120, radius: 120, fill: radial([OX - 70, OY - 120], 120, ['rgba(6,182,212,0.16)', 'rgba(255,255,255,0)'])}),
        ...dust,
        planetGroup(158, -14, 0, PINK, 9, 40),
        planetGroup(124, 22, 58, SKY, 7, 200),
        planetGroup(88, -34, -58, AMBER, 6, 120),
        group({translate: [pan.x.mul(0.12), pan.y.mul(0.1)]}, [
          circle({x: OX, y: OY, radius: 66, fill: '#ffffff', shadow: {color: 'rgba(99,102,241,0.5)', blur: 34, dy: 18}}),
          group({rotate: clock.mul(18), origin: [OX, OY]}, [
            circle({
              x: OX,
              y: OY,
              radius: 64,
              fill: sweep([OX, OY], [[0, '#f9a8d4'], [0.25, '#a78bfa'], [0.5, '#67e8f9'], [0.75, '#86efac'], [1, '#f9a8d4']]),
            }),
          ]),
          circle({x: OX - 20, y: OY - 24, radius: 52, fill: radial([OX - 20, OY - 24], 52, ['rgba(255,255,255,0.95)', 'rgba(255,255,255,0)'])}),
          circle({x: OX, y: OY, radius: 64, stroke: {color: 'rgba(255,255,255,0.7)', width: 1.5}}),
        ]),
        each(touch.trail.life(900).max(36), p =>
          circle({x: p.x, y: p.y, radius: p.age.progress(900).lerp(9, 1), fill: color('#8b5cf6').alpha(p.age.progress(900).fade(0.6))}),
        ),
        each(touch.taps.life(1100).max(4), t =>
          circle({x: t.x, y: t.y, radius: t.age.progress(1100).lerp(0, 210), stroke: {color: color('#06b6d4').alpha(t.age.progress(1100).fade(0.8)), width: 3}}),
        ),
      ]),
    [pan, touch],
  );
  return (
    <View
      onTouchStart={pan}
      paint={art}
      style={{
        width: W,
        height: OH,
        transform: [{perspective: 900}, {rotateY: pan.x.interpolate([-160, 160], [-16, 16])}, {rotateX: pan.y.interpolate([-160, 160], [14, -14])}],
      }}
    />
  );
}

export function PostOrbitScreen() {
  useScreenReady('post-orbit', true);
  return (
    <View style={[s.screen, {gap: 10}]}>
      <View>
        <Text style={s.hello}>Drag to tilt. Tap to send a pulse.</Text>
        <Text style={s.name}>Orbit</Text>
      </View>
      <OrbitScene />
      <View style={s.stats}>
        {[['Signal', '98%'], ['Drift', '0.2°'], ['Pulse', '72']].map(([k, v]) => (
          <View key={k} style={s.stat}>
            <Text style={s.statV}>{v}</Text>
            <Text style={s.statK}>{k}</Text>
          </View>
        ))}
      </View>
    </View>
  );
}

const s = StyleSheet.create({
  screen: {flex: 1, backgroundColor: BG, padding: 16, gap: 12},
  head: {flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between'},
  hello: {color: SUB, fontSize: 13},
  name: {color: INK, fontSize: 22, fontWeight: '800'},
  avatar: {width: 40, height: 40, borderRadius: 20, backgroundColor: '#c7d2fe'},
  tickBox: {alignItems: 'flex-end'},
  tickLabel: {color: SUB, fontSize: 11},
  tick: {color: INDIGO, fontSize: 22, fontWeight: '800', fontVariant: ['tabular-nums']},
  cardSmall: {color: 'rgba(255,255,255,0.85)', fontSize: 13, fontWeight: '600'},
  cardBig: {color: '#fff', fontSize: 38, fontWeight: '800', letterSpacing: -0.5},
  chart: {width: W, height: CH, backgroundColor: '#fff', borderRadius: 20},
  track: {color: INK, fontSize: 22, fontWeight: '800', marginTop: 2},
  artist: {color: SUB, fontSize: 14},
  row: {width: W, flexDirection: 'row', alignItems: 'center', gap: 12, padding: 12, backgroundColor: '#fff', borderRadius: 16},
  thumb: {width: 40, height: 40, borderRadius: 10, backgroundColor: '#e0e7ff'},
  rowTitle: {color: INK, fontSize: 15, fontWeight: '700'},
  rowSub: {color: SUB, fontSize: 12},
  rowTime: {color: SUB, fontSize: 12},
  tx: {width: W, flexDirection: 'row', alignItems: 'center', gap: 12, padding: 10, backgroundColor: '#fff', borderRadius: 16},
  txDot: {width: 34, height: 34, borderRadius: 17},
  txAmount: {color: INK, fontSize: 14, fontWeight: '700'},
  dialSmall: {color: SUB, fontSize: 13},
  dialBig: {color: INK, fontSize: 24, fontWeight: '800'},
  switchRow: {width: W, flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', backgroundColor: '#fff', borderRadius: 16, paddingVertical: 6, paddingHorizontal: 18},
  switchLabel: {color: INK, fontSize: 16, fontWeight: '700'},
  peel: {width: PW, height: PH, borderRadius: 20, backgroundColor: '#0f172a', padding: 18, justifyContent: 'center'},
  peelSmall: {color: '#94a3b8', fontSize: 11, letterSpacing: 1.4},
  peelBig: {color: '#fff', fontSize: 20, fontWeight: '800', marginTop: 4},
  price: {color: INK, fontSize: 24, fontWeight: '800'},
  sectionLabel: {color: SUB, fontSize: 13, fontWeight: '600', marginTop: 4},
  watchName: {color: '#fff', fontSize: 20, fontWeight: '800'},
  watchHint: {color: 'rgba(226,232,240,0.7)', fontSize: 12},
  watchBack: {backgroundColor: '#1e293b', borderRadius: 24, padding: 24, justifyContent: 'center', gap: 6},
  backTitle: {color: '#fff', fontSize: 26, fontWeight: '800', marginBottom: 6},
  backLine: {color: 'rgba(226,232,240,0.85)', fontSize: 16},
  watchSub: {color: SUB, fontSize: 13},
  stats: {width: W, flexDirection: 'row', backgroundColor: '#fff', borderRadius: 20, paddingVertical: 14},
  stat: {flex: 1, alignItems: 'center'},
  statV: {color: INK, fontSize: 22, fontWeight: '800'},
  statK: {color: SUB, fontSize: 12},
});
