import React from 'react';
import {View} from 'react-native';
import {circle, paint, roundRect} from '@react-native-loom/paint';
import {useScreenReady} from '../components/common';
import {log} from '../bench/probe';

const N = 300;
const SIZE = 36;

const shared = paint(({w, h}) => [
  roundRect({w, h, radius: 8, fill: '#34c759'}),
  circle({x: w.div(2), y: h.div(2), radius: 8, fill: '#ffffff'}),
  roundRect({x: 4, y: 4, w: 10, h: 6, radius: 2, fill: '#0a84ff'}),
]);

const tiny = paint(({w, h}) => [roundRect({w, h, radius: 8, fill: '#34c759'})]);

const distinct = Array.from({length: N}, (_, i) =>
  paint(({w, h}) => [
    roundRect({w, h, radius: 8, fill: `hsl(${(i * 7) % 360}, 70%, 55%)`}),
    circle({x: w.div(2), y: h.div(2), radius: 8 + (i % 3), fill: '#ffffff'}),
    roundRect({x: 4, y: 4, w: 10, h: 6, radius: 2, fill: '#0a84ff'}),
  ]),
);

type Mode = 'none' | 'plain' | 'shared' | 'tiny' | 'distinct';
const SEQUENCE: Mode[] = ['plain', 'plain', 'shared', 'tiny', 'distinct', 'plain', 'shared', 'tiny', 'distinct'];

export function MountCostScreen() {
  const [mode, setMode] = React.useState<Mode>('none');
  const [step, setStep] = React.useState(-1);
  const t0 = React.useRef(0);
  const done = React.useRef(0);
  useScreenReady('mount-cost', true);

  React.useEffect(() => {
    if (step < 0) {
      const id = setTimeout(() => setStep(0), 1500);
      return () => clearTimeout(id);
    }
    if (step >= SEQUENCE.length * 2) {
      log('[mount] done');
      return;
    }
    if (step % 2 === 1) {
      const last = step === SEQUENCE.length * 2 - 1;
      const id = setTimeout(() => {
        if (!last) {
          setMode('none');
        }
        setStep(step + 1);
      }, last ? 100 : 2000);
      return () => clearTimeout(id);
    }
    done.current = 0;
    t0.current = performance.now();
    setMode(SEQUENCE[step / 2]);
  }, [step]);

  React.useLayoutEffect(() => {
    if (mode !== 'none') {
      log(`[mount] commit ${mode} ${(performance.now() - t0.current).toFixed(1)}ms`);
    }
  }, [mode]);

  const onLayout = () => {
    if (mode === 'none') {
      return;
    }
    done.current++;
    if (done.current === N) {
      const ms = performance.now() - t0.current;
      log(`[mount] ${step / 2} ${mode} ${N} views ${ms.toFixed(1)}ms`);
      setStep(step + 1);
    }
  };

  return (
    <View style={{flex: 1, flexDirection: 'row', flexWrap: 'wrap', padding: 4}}>
      {mode === 'none'
        ? null
        : Array.from({length: N}, (_, i) => (
            <View
              key={`${step}-${i}`}
              onLayout={onLayout}
              paint={mode === 'shared' ? shared : mode === 'tiny' ? tiny : mode === 'distinct' ? distinct[i] : undefined}
              style={{width: SIZE, height: SIZE, margin: 2, backgroundColor: mode === 'plain' ? '#34c759' : undefined, borderRadius: 8}}
            />
          ))}
    </View>
  );
}
