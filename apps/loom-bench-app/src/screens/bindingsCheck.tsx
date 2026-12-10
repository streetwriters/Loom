// bindcheck: correctness of a signal bound to many views with no `native` option. Widths are read back from the
// committed layout (`measure`), so every case checks what the views actually show.
import React, {useEffect, useRef, useState} from 'react';

const Activity: any = (React as any).Activity ?? (React as any).unstable_Activity;
import {View} from 'react-native';
import {useLoomSignal} from 'react-native-loom';
import {Screen, useScreenReady} from '../components/common';
import {log} from '../bench/probe';

const frame = () => new Promise<void>(resolve => requestAnimationFrame(() => resolve()));
const settle = (ms: number) => new Promise<void>(resolve => setTimeout(resolve, ms));
const N = 8;

type Api = {
  set: (v: number) => void;
  bump: () => void;
  hide: (h: boolean) => void;
  mountExtra: (on: boolean) => void;
  refs: React.RefObject<any>[];
};
let api: Api | null = null;

function widths(refs: React.RefObject<any>[]): Promise<number[]> {
  return Promise.all(
    refs.map(r => new Promise<number>(resolve => (r.current ? r.current.measure((_x: number, _y: number, w: number) => resolve(Math.round(w))) : resolve(-1)))),
  );
}

let laneOption: {native: boolean} | undefined;

function Fan() {
  const w = useLoomSignal(20, laneOption);
  const col = useLoomSignal('#3366ff', laneOption);
  const [tick, setTick] = useState(0);
  const [hidden, setHidden] = useState(false);
  const [extra, setExtra] = useState(false);
  const refs = useRef(Array.from({length: N + 2}, () => React.createRef<any>())).current;
  api = {
    set: v => {
      w.value = v;
      col.value = v > 140 ? '#ff0000' : '#3366ff';
    },
    bump: () => setTick(t => t + 1),
    hide: h => setHidden(h),
    mountExtra: on => setExtra(on),
    refs,
  };
  const box = (i: number) => (
    <View key={i} ref={refs[i]} collapsable={false} style={{width: w.value, height: 10 + (tick % 2), marginBottom: 2, backgroundColor: col.value}} />
  );
  return (
    <View>
      <View style={{display: hidden ? 'none' : 'flex'}}>{Array.from({length: N}, (_, i) => box(i))}</View>
      {extra ? <View>{box(N)}{box(N + 1)}</View> : null}
    </View>
  );
}

let setActivityMode: ((m: 'visible' | 'hidden') => void) | null = null;
let setActivityWidth: ((v: number) => void) | null = null;
const activityRefs = Array.from({length: 6}, () => React.createRef<any>());

function ActivityFan() {
  const w = useLoomSignal(20);
  const [mode, setMode] = useState<'visible' | 'hidden'>('visible');
  setActivityMode = setMode;
  setActivityWidth = v => {
    w.value = v;
  };
  return (
    <Activity mode={mode}>
      <View>
        {activityRefs.map((r, i) => (
          <View key={i} ref={r} collapsable={false} style={{width: w.value, height: 4}} />
        ))}
      </View>
    </Activity>
  );
}


function BindingsCheckBody() {
  const [show, setShow] = useState(true);
  const [showActivity, setShowActivity] = useState(false);
  useEffect(() => {
    (async () => {
      await settle(1500);
      const a = () => api as Api;
      const check = async (name: string, expect: number, wait = 2) => {
        for (let i = 0; i < wait; i++) await frame();
        const ws = await widths(a().refs.slice(0, N));
        const bad = ws.filter(x => x !== expect).length;
        log(`[bench] bindcheck ${JSON.stringify({case: name, expect, ok: bad === 0, widths: ws})}`);
      };
      // same frame: the first frame after the write, before anything settles.
      a().set(41);
      await frame();
      const first = await widths(a().refs.slice(0, N));
      log(`[bench] bindcheck ${JSON.stringify({case: 'sameFrame', ok: first.every(x => x === 41), widths: first})}`);
      await settle(300);
      a().set(52);
      await check('write', 52, 3);
      // React commit that re-renders every bound view for another reason
      a().bump();
      await check('commitKeepsValue', 52, 3);
      a().set(63);
      a().bump();
      await check('writePlusCommit', 63, 3);
      // hidden subtree: written while display none, shown afterwards
      a().hide(true);
      await settle(200);
      a().set(74);
      await settle(300);
      a().hide(false);
      await check('hiddenThenShown', 74, 4);
      // views mounted after promotion join the same signal
      a().mountExtra(true);
      await settle(300);
      a().set(85);
      await settle(300);
      const ws = await widths(a().refs);
      log(`[bench] bindcheck ${JSON.stringify({case: 'mountedLater', ok: ws.every(x => x === 85), widths: ws})}`);
      a().mountExtra(false);
      await settle(300);
      a().set(150);
      await settle(1500);
      log('[bench] bindcheck hold150');
      await settle(4000);
      a().set(96);
      await check('afterUnmountExtra', 96, 3);
      if (Activity != null) {
        setShow(false);
        await settle(300);
        setShowActivity(true);
        await settle(800);
        setActivityWidth?.(30);
        await settle(300);
        setActivityMode?.('hidden');
        await settle(300);
        setActivityWidth?.(44);
        await settle(300);
        setActivityMode?.('visible');
        await settle(500);
        const aw = await widths(activityRefs);
        log(`[bench] bindcheck ${JSON.stringify({case: 'activityHiddenThenVisible', expect: 44, ok: aw.every(x => x === 44), widths: aw})}`);
      } else {
        log('[bench] bindcheck {"case":"activity","ok":null,"note":"Activity not available"}');
      }
      log('[bench] bindcheck done');
    })();
  }, []);
  return (
    <Screen>
      {show ? <Fan /> : null}
      {showActivity ? <ActivityFan /> : null}
    </Screen>
  );
}

export function BindingsCheckNativeScreen() {
  laneOption = {native: true};
  useScreenReady('bindcheckn', true);
  return <BindingsCheckBody />;
}

export function BindingsCheckScreen() {
  laneOption = undefined;
  useScreenReady('bindcheck', true);
  return <BindingsCheckBody />;
}
