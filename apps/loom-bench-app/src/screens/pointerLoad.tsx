// pointer-load: a view with onPointerMove over a screen that re-renders 300 rows every 50 ms. Swipes across the view (adb)
// send pointer moves; the handler's lag is how far behind the native event clock the handler runs: for the i-th move,
// (handler time - first handler time) - (event time - first event time). Reported once the moves stop.
import React, {useEffect, useState} from 'react';
import {Text, View} from 'react-native';
import {Screen, useScreenReady} from '../components/common';
import {log, result} from '../bench/probe';

const ROWS = 300;
const state = {first: null as null | {handler: number; event: number}, lags: [] as number[], last: 0};

function onMove(event: {timeStamp: number}) {
  const now = performance.now();
  if (state.first === null) {
    state.first = {handler: now, event: event.timeStamp};
  }
  state.lags.push(now - state.first.handler - (event.timeStamp - state.first.event));
  state.last = now;
}

function report() {
  const lags = state.lags.slice().sort((a, b) => a - b);
  if (lags.length === 0) {
    return;
  }
  const at = (q: number) => lags[Math.min(lags.length - 1, Math.floor(lags.length * q))];
  const summary = {moves: lags.length, medianMs: +at(0.5).toFixed(2), p95Ms: +at(0.95).toFixed(2), maxMs: +lags[lags.length - 1].toFixed(2)};
  log(`[bench] pointer-load ${JSON.stringify(summary)}`);
  result({pointerLoad: summary});
  state.first = null;
  state.lags = [];
}

export function PointerLoadScreen() {
  useScreenReady('pointer-load', true);
  const [tick, setTick] = useState(0);
  useEffect(() => {
    const load = setInterval(() => setTick(t => t + 1), 50);
    const idle = setInterval(() => {
      if (state.lags.length > 0 && performance.now() - state.last > 1500) {
        report();
      }
    }, 500);
    return () => {
      clearInterval(load);
      clearInterval(idle);
    };
  }, []);
  const rows = [];
  for (let i = 0; i < ROWS; i++) {
    rows.push(
      <View key={i} style={{height: 6, backgroundColor: (i + tick) % 3 === 0 ? '#ccd' : '#eef'}}>
        <Text style={{fontSize: 1}}>{tick + i}</Text>
      </View>,
    );
  }
  return (
    <Screen>
      <View testID="ptr" collapsable={false} onPointerMove={onMove} style={{height: 160, margin: 16, backgroundColor: '#fa0'}} />
      {rows}
    </Screen>
  );
}
