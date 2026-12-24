// Specialized per-commit benchmarks (see bench/commits.js): each scenario is scripted from JS, with
// no touch input, so every step produces the same commits on both renderers. The phase recorder
// (src/bench/phase.ts, profiling builds) records every commit; the controller emits the rows.
import React, {memo, useCallback, useEffect, useLayoutEffect, useRef, useState} from 'react';
import {FlatList, Pressable, ScrollView, StyleSheet, Text, View} from 'react-native';
import {LegendList, type LegendListRef} from '@legendapp/list/react-native';
import {RemoteImage, ReadyMark, Screen, useScreenReady} from '../components/common';
import {registerController} from '../bench/bridge';
import {arm, log, mark} from '../bench/probe';
import {takeCommitLines, takeFiberLine} from '../bench/phase';

type Phase = {setStep(step: number): void; clear(): void};
const phase = () => (globalThis as {__loomPhase?: Phase}).__loomPhase;

const COLORS = ['#1d9bf0', '#7856ff', '#f4511e', '#0b8043', '#e67c73', '#8e24aa', '#fbbc04'];
const WORDS = ['alpha', 'bravo', 'charlie', 'delta', 'echo', 'foxtrot', 'golf', 'hotel', 'india', 'juliet', 'kilo', 'lima'];
const text = (i: number, n: number) => Array.from({length: n}, (_, k) => WORDS[(i * 7 + k * 3) % WORDS.length]).join(' ');
const noop = () => {};
const ROW_HEIGHT = 88;

const styles = StyleSheet.create({
  row: {flexDirection: 'row', alignItems: 'center', padding: 8, height: ROW_HEIGHT, borderBottomWidth: StyleSheet.hairlineWidth, borderColor: '#8883'},
  avatar: {width: 48, height: 48, borderRadius: 24, overflow: 'hidden'},
  col: {flex: 1, marginHorizontal: 10},
  title: {fontSize: 15, fontWeight: '600', color: '#111'},
  body: {fontSize: 13, color: '#444', marginTop: 2},
  bodyAlt: {color: '#06c'},
  meta: {flexDirection: 'row', alignItems: 'center', marginTop: 4},
  dot: {height: 8, borderRadius: 4, marginRight: 6},
  small: {fontSize: 12, color: '#666'},
  button: {paddingHorizontal: 12, paddingVertical: 6, borderRadius: 14, borderWidth: 1, borderColor: '#8885'},
  heavy: {padding: 8},
  card: {borderLeftWidth: 4, backgroundColor: '#fafafa', padding: 8, marginBottom: 8, borderRadius: 6},
  cardHead: {flexDirection: 'row', alignItems: 'center'},
  cardBody: {flexDirection: 'row', marginVertical: 6},
  stat: {flex: 1, padding: 6, marginRight: 6, borderRadius: 4},
  statText: {fontSize: 14, color: '#fff'},
  bar: {height: 4, backgroundColor: '#fff5', marginTop: 4},
  barFill: {height: 4, backgroundColor: '#fff'},
  wrap1k: {flexDirection: 'row', flexWrap: 'wrap'},
  mark1k: {width: 1, height: 1},
  cell1k: {width: 40, height: 20, margin: 1, backgroundColor: '#8886'},
  cell1kText: {fontSize: 10, color: '#111'},
  measuredCell: {width: 160, padding: 4, margin: 1, backgroundColor: '#8886'},
  measuredText: {fontSize: 12, color: '#111'},
});

// A realistic row: avatar image, title and body text, nested views, a pressable.
const Row = memo(function Row({i, tick = 0}: {i: number; tick?: number}) {
  return (
    <View style={styles.row}>
      <RemoteImage url={`/img/row${i % 60}/`} size={128} style={styles.avatar} />
      <View style={styles.col}>
        <Text style={styles.title} numberOfLines={1}>{`#${i} ${text(i, 4)}`}</Text>
        <Text style={[styles.body, tick % 2 ? styles.bodyAlt : null]} numberOfLines={2}>{text(i + 1, 14)}</Text>
        <View style={styles.meta}>
          <View style={[styles.dot, {backgroundColor: COLORS[(i + tick) % COLORS.length], width: 8 + (tick % 4)}]} />
          <Text style={styles.small}>{`${i * 3 + tick} likes`}</Text>
        </View>
      </View>
      <Pressable onPress={noop} style={styles.button}>
        <Text style={styles.small}>Like</Text>
      </Pressable>
    </View>
  );
});

const ROWS = 400;
const DATA = Array.from({length: ROWS}, (_, i) => ({id: String(i), i}));


/** Shapes for the W1 differential check: what the host config creates must not depend on the elisions. */
/** Renders nothing on its first pass and a view after an effect: a hole whose host children appear later (like ReadyMark). */
function Late() {
  const [ready, setReady] = useState(false);
  useEffect(() => {
    setReady(true);
  }, []);
  return ready ? <View style={{height: 3}} /> : null;
}

/** Refs used by the differential shapes: after a mount each must be set, after the unmount cleared. */
const DIFF_REFS: {current: unknown}[] = [{current: null}, {current: null}, {current: null}];
const DIFF_CALLS: string[] = [];

const TEXT_DIFF_STYLE = {color: 'red', fontSize: 14};
const TEXT_DIFF_CASES: Array<() => React.ReactElement> = [
  () => <Text>plain</Text>,
  () => <Text style={TEXT_DIFF_STYLE} numberOfLines={2}>styled</Text>,
  () => <Text>{'a'}{'b'}</Text>,
  () => <Text>{1}</Text>,
  () => <Text allowFontScaling={false} ellipsizeMode="middle">flags</Text>,
  () => <Text style={{fontWeight: 700}}>weight</Text>,
  () => <Text style={[{color: 'red'}, null, {fontSize: 12}]}>style array</Text>,
  () => (
    <Text>
      <Text>nested</Text> tail
    </Text>
  ),
  () => <Text onPress={noop}>press</Text>,
  () => <Text accessibilityLabel="label">a11y</Text>,
  () => <Text testID="t1">testID</Text>,
  () => <Text numberOfLines={-1}>lines</Text>,
  () => <Text selectable>select</Text>,
  () => <Text style={{userSelect: 'none'}}>userSelect</Text>,
  () => <Text style={{verticalAlign: 'middle'}}>vertical</Text>,
  () => <Text>{null}</Text>,
  () => <Text>{undefined}</Text>,
  () => (
    <View style={{flex: 1}}>
      <Text>in view</Text>
    </View>
  ),
  () => <View aria-label="x" />,
  () => <View testID="v" onLayout={noop} />,
  () => <View id="vid" />,
  () => <View accessibilityState={{disabled: true}} />,
  () => <View style={[{margin: 1}, {padding: 2}]} />,
  () => (
    <Text>
      <View style={{width: 5}}>
        <Text>deep</Text>
      </View>
    </Text>
  ),
  () => <View pointerEvents="none" collapsable={false} nativeID="n" />,
  () => <Text id="tid">id</Text>,
  () => <Text nativeID="nid">nativeID</Text>,
  () => <Text role="heading">role</Text>,
  () => <Text>{'a'}{'b'}{'c'}{'d'}{'e'}</Text>,
  () => <View aria-hidden />,
  () => <View aria-hidden={false} aria-label="lbl" aria-labelledby="a, b" />,
  () => <View aria-busy aria-checked={false} aria-expanded aria-selected />,
  () => <View accessibilityState={{busy: true}} aria-disabled />,
  () => <View tabIndex={0} aria-modal aria-live="off" />,
  () => <View accessibilityValue={{now: 1, min: 0}} aria-valuemax={5} aria-valuetext="t" />,
  () => <View id="vid2" tabIndex={-1} style={{flex: 1}} />,
  () => (
    <View style={{flex: 1}}>
      <View>
        <Text>a</Text>
      </View>
      <Text>b</Text>
    </View>
  ),
  () => (
    <View>
      <Text>{'x'}{'y'}</Text>
      <Text numberOfLines={1} style={TEXT_DIFF_STYLE}>{`n${1}`}</Text>
    </View>
  ),
  () => (
    <View>
      <Text>
        outer <Text>inner</Text> tail
      </Text>
    </View>
  ),
  () => (
    <View accessibilityState={{selected: true}} testID="root">
      <View aria-hidden>
        <Text role="heading">h</Text>
      </View>
      <View id="x" tabIndex={0}>
        <Text>{7}</Text>
      </View>
    </View>
  ),
  () => (
    <View>
      {false && <View />}
      <View style={[{margin: 1}, null]}>
        <Text>cond</Text>
      </View>
      {null}
    </View>
  ),
  () => (
    <View>
      <Pressable onPress={noop} style={{padding: 2}}>
        <Text>press child</Text>
      </Pressable>
      <View>
        <Text>after hole</Text>
      </View>
    </View>
  ),
  () => (
    <View>
      <View onLayout={noop}>
        <Text>fn prop child</Text>
      </View>
      <Text>sibling</Text>
    </View>
  ),
  () => (
    <View>
      {[1, 2].map(n => (
        <Text key={n}>{n}</Text>
      ))}
      <View>
        <Text>list sibling</Text>
      </View>
    </View>
  ),
  () => (
    <View>
      <Late />
      <Text>after late</Text>
      <Late />
    </View>
  ),
  () => (
    <View style={{width: 5}}>
      <View style={{height: 2}}>
        <View style={{margin: 1}}>
          <Text>deep a</Text>
          <Text>deep b</Text>
        </View>
      </View>
    </View>
  ),
  () => (
    <View>
      <View onTouchStart={noop} testID="handler">
        <Text>handler</Text>
      </View>
      <Text>sibling</Text>
    </View>
  ),
  () => (
    <View>
      <View ref={DIFF_REFS[0] as never} testID="ref0">
        <Text>ref object</Text>
      </View>
    </View>
  ),
  () => (
    <View ref={DIFF_REFS[1] as never} testID="rootref">
      <View>
        <Text>root ref</Text>
      </View>
    </View>
  ),
  () => (
    <View>
      <View
        ref={(el: unknown) => {
          DIFF_CALLS.push(el ? 'set' : 'clear');
        }}
        onLayout={noop}
      />
      <Text>callback ref</Text>
    </View>
  ),
  () => (
    <View>
      <View onLayout={() => DIFF_CALLS.push('inner layout')} style={{height: 10}}>
        <Text>inner layout</Text>
      </View>
      <Text>after</Text>
    </View>
  ),
  () => (
    <View onLayout={() => DIFF_CALLS.push('root layout')} style={{height: 20}}>
      <View>
        <Text>root layout</Text>
      </View>
    </View>
  ),
];

/** Shapes for the W1 differential check: what the host config creates must not depend on the elisions. */
function TextDiff({only, to}: {only: number; to: number}) {
  return (
    <View testID="td-root">
      {TEXT_DIFF_CASES.slice(only, to).map((make, i) => React.cloneElement(make(), {key: only + i}))}
    </View>
  );
}

/** A big dashboard-like screen: a couple of thousand host nodes with inline and StyleSheet styles mixed. */
function Heavy() {
  const cards = Array.from({length: 60}, (_, i) => i);
  return (
    <View style={styles.heavy}>
      {cards.map(i => (
        <View key={i} style={[styles.card, {borderLeftColor: COLORS[i % COLORS.length], marginTop: i % 3}]}>
          <View style={styles.cardHead}>
            <RemoteImage url={`/img/card${i % 40}/`} size={128} style={styles.avatar} />
            <View style={styles.col}>
              <Text style={styles.title}>{`Card ${i}`}</Text>
              <Text style={styles.small}>{text(i, 3)}</Text>
            </View>
          </View>
          <View style={styles.cardBody}>
            {[0, 1, 2].map(k => (
              <View key={k} style={[styles.stat, {backgroundColor: COLORS[(i + k) % COLORS.length], opacity: 0.6 + k * 0.1}]}>
                <Text style={styles.statText}>{`${i * 11 + k}`}</Text>
                <View style={styles.bar}>
                  <View style={[styles.barFill, {width: 20 + ((i * 7 + k * 13) % 60)}]} />
                </View>
              </View>
            ))}
          </View>
          <Pressable onPress={noop} style={styles.button}>
            <Text style={styles.small}>Open</Text>
          </Pressable>
        </View>
      ))}
    </View>
  );
}

type Mode = 'idle' | 'legend' | 'flat' | 'burst' | 'heavy' | 'textdiff' | 'mount1k' | 'update1k' | 'measure';



const settle = (ms = 120) => new Promise<void>(r => setTimeout(r, ms));

// Synthetic per-commit scenarios: the last cell (or the last measure) stamps `__synthDone`, and the
// controller waits for that stamp, so the JS step duration is the real time of the work.
const synthDone = (): {__synthDone?: number} => globalThis as {__synthDone?: number};
const waitSynth = async (label: string, timeoutMs = 30000) => {
  const start = performance.now();
  while (synthDone().__synthDone === undefined) {
    if (performance.now() - start > timeoutMs) {
      log(`[synth] ${label} timed out`);
      break;
    }
    await new Promise<void>(r => setTimeout(r, 2));
  }
  synthDone().__synthDone = undefined;
};
const N_CELLS = 1000;
type Kind1k = 'view' | 'text' | 'props' | 'text-unique' | 'resize';

/** One cell of the 1,000-cell scenarios; the last one stamps the commit time. */
const Cell1k = memo(function Cell1k({i, kind, tick, last}: {i: number; kind: Kind1k; tick: number; last: boolean}) {
  useEffect(() => {
    if (last) synthDone().__synthDone = performance.now();
  }, [last, tick, kind]);
  if (kind === 'view') {
    return <View style={styles.cell1k} />;
  }
  if (kind === 'text') {
    return <Text style={styles.cell1kText}>{`${i}`}</Text>;
  }
  if (kind === 'props') {
    return <View style={[styles.cell1k, {backgroundColor: COLORS[(i + tick) % COLORS.length], opacity: 0.5 + (tick % 5) * 0.1}]} />;
  }
  if (kind === 'text-unique') {
    // Every cell shows text no other cell shows, and every step changes it: no measure cache hits.
    return <Text style={styles.cell1kText}>{`${(tick * N_CELLS + i) % 100000}:${i}`}</Text>;
  }
  // resize: the same text, a different width each step, so every cell re-lays out.
  return <Text style={[styles.cell1kText, {width: 40 + ((i + tick) % 7) * 12, textAlign: 'center'}]}>{`${i}x`}</Text>;
});

/** Measures itself in a layout effect, like a library that reads its bounding rect while mounting. */
function Measured({i, count}: {i: number; count: number}) {
  const ref = useRef<React.ElementRef<typeof View>>(null);
  useLayoutEffect(() => {
    ref.current?.measure(() => {
      if (i === count - 1) synthDone().__synthDone = performance.now();
    });
  }, [i, count]);
  // Wrapped text in every cell, so the commit has real text layout to do (as a feed row does).
  return (
    <View ref={ref} style={styles.measuredCell}>
      <Text style={styles.measuredText}>{text(i, 12)}</Text>
    </View>
  );
}

export function CommitsScreen() {
  const [mode, setMode] = useState<Mode>('idle');
  const [tick, setTick] = useState(0);
  const [textDiffTo, setTextDiffTo] = useState(0);
  const [kind1k, setKind1k] = useState<Kind1k>('view');
  const [cells1k, setCells1k] = useState(N_CELLS);
  const [measureCount, setMeasureCount] = useState(0);
  const legend = useRef<LegendListRef>(null);
  const flat = useRef<FlatList>(null);
  const modeRef = useRef<Mode>('idle');
  useScreenReady('commits', true);

  const show = useCallback(async (next: Mode) => {
    modeRef.current = next;
    setMode(next);
    await settle(700);
  }, []);
  // Switches without settling: the caller waits for the stamp instead.
  const enter = useCallback((next: Mode) => {
    modeRef.current = next;
    setMode(next);
  }, []);

  useEffect(
    () =>
      registerController('commits', {
        /** Step-scrolls a list: each step jumps by `stepPx` and lets the recycling commits settle. */
        scroll: async (kind: 'legend' | 'flat', steps: number, stepPx: number) => {
          await show(kind);
          phase()?.clear();
          for (let s = 1; s <= steps; s++) {
            phase()?.setStep(s);
            const offset = s * stepPx;
            if (kind === 'legend') {
              legend.current?.scrollToOffset({offset, animated: false});
            } else {
              flat.current?.scrollToOffset({offset, animated: false});
            }
            await settle();
          }
          takeCommitLines(`${kind}-scroll`).forEach(line => log(line));
          await show('idle');
        },
        /** Updates a burst of rows: each step changes a couple of props and a style on every row. */
        burst: async (steps: number, hold?: boolean) => {
          await show('burst');
          phase()?.clear();
          for (let s = 1; s <= steps; s++) {
            phase()?.setStep(s);
            setTick(s);
            await settle();
          }
          takeCommitLines(`update-burst`).forEach(line => log(line));
          if (!hold) {
            await show('idle');
          }
        },
        /** Mounts the shapes of the W1 differential check once; the host config dumps what it creates. */
        textdiff: async (from?: number, to?: number) => {
          // `from`/`to`: mount that range of shapes together once; no arguments: one shape at a time.
          const ranges = to === undefined ? TEXT_DIFF_CASES.map((_, i) => [i, i + 1]) : [[from ?? 0, to]];
          for (const [lo, hi] of ranges) {
            (globalThis as {__loomDumpHost?: boolean}).__loomDumpHost = true;
            log(`[hostdump] case ${lo}-${hi}`);
            setTick(lo);
            setTextDiffTo(hi);
            await show('textdiff');
            (globalThis as {__loomDumpHost?: boolean}).__loomDumpHost = false;
            log(`[hostdump] refs-mounted ${lo} ${JSON.stringify(DIFF_REFS.map(r => r.current != null))} calls ${JSON.stringify(DIFF_CALLS)}`);
            await show('idle');
            log(`[hostdump] refs-unmounted ${lo} ${JSON.stringify(DIFF_REFS.map(r => r.current != null))} calls ${JSON.stringify(DIFF_CALLS)}`);
            DIFF_CALLS.length = 0;
          }
          log('[hostdump] end');
        },
        /** Clears the synthetic list (unmeasured setup step). */
        reset1k: async (ms = 400) => {
          enter('idle');
          await settle(ms);
        },
        /**
         * Mounts 1,000 views or text nodes; the step time is mount to the last cell's effect. The views reach the screen
         * after that when they are mounted from another thread: `nav.mount1k.*` is the native time to the frame that has them.
         */
        mount1k: async (kind: Kind1k, perCommit = N_CELLS) => {
          setKind1k(kind);
          setTick(0);
          if (perCommit === N_CELLS) {
            arm('mount1k');
            mark('nav_start', 'mount1k');
          }
          for (let n = perCommit; n <= N_CELLS; n += perCommit) {
            synthDone().__synthDone = undefined;
            setCells1k(n);
            enter('mount1k');
            await waitSynth(`mount1k-${kind}`);
          }
        },
        /** Mounts the 1,000 cells for an update (unmeasured setup step). */
        prepare1k: async (kind: Kind1k) => {
          setKind1k(kind);
          setCells1k(N_CELLS);
          setTick(0);
          synthDone().__synthDone = undefined;
          enter('update1k');
          await waitSynth(`prepare1k-${kind}`);
        },
        /** Updates the mounted 1,000 cells over `steps` steps; each step waits for the last cell. */
        update1k: async (steps: number) => {
          phase()?.clear();
          for (let s = 1; s <= steps; s++) {
            phase()?.setStep(s);
            synthDone().__synthDone = undefined;
            setTick(s);
            await waitSynth('update1k');
          }
        },
        /** Mounts `count` measuring cells; each measures itself in a layout effect. */
        measureEffect: async (count: number) => {
          phase()?.clear();
          synthDone().__synthDone = undefined;
          setMeasureCount(count);
          enter('measure');
          await waitSynth('measure-effect');
        },
        /** Mounts the heavy screen from nothing, `times` times: the first is cold, the rest are warm. */
        heavy: async (times: number) => {
          for (let t = 0; t < times; t++) {
            await show('idle');
            phase()?.clear();
            phase()?.setStep(t);
            modeRef.current = 'heavy';
            setMode('heavy');
            await settle(900);
            takeCommitLines(`${t === 0 ? 'heavy-cold' : 'heavy-warm'}`).forEach(line => log(line));
            log(takeFiberLine(`${t === 0 ? 'heavy-cold' : 'heavy-warm'}`));
          }
          await show('idle');
        },
      }),
    [show],
  );

  return (
    <Screen>
      {mode === 'legend' ? (
        <LegendList
          ref={legend}
          data={DATA}
          estimatedItemSize={ROW_HEIGHT}
          recycleItems
          keyExtractor={item => item.id}
          renderItem={({item}) => <Row i={item.i} />}
        />
      ) : null}
      {mode === 'flat' ? (
        <FlatList
          ref={flat}
          data={DATA}
          getItemLayout={(_, index) => ({length: ROW_HEIGHT, offset: ROW_HEIGHT * index, index})}
          keyExtractor={item => item.id}
          renderItem={({item}) => <Row i={item.i} />}
        />
      ) : null}
      {mode === 'textdiff' ? <TextDiff only={tick} to={textDiffTo} /> : null}
      {mode === 'burst' ? (
        <ScrollView>
          {DATA.slice(0, 100).map(item => (
            <Row key={item.id} i={item.i} tick={tick} />
          ))}
        </ScrollView>
      ) : null}
      {mode === 'mount1k' || mode === 'update1k' ? (
        <ScrollView>
          <View style={styles.wrap1k}>
            {Array.from({length: cells1k}, (_, i) => (
              <Cell1k key={i} i={i} kind={kind1k} tick={tick} last={i === cells1k - 1} />
            ))}
            {mode === 'mount1k' ? <View nativeID="bench-ready:mount1k" collapsable={false} style={styles.mark1k} /> : null}
          </View>
        </ScrollView>
      ) : null}
      {mode === 'measure' ? (
        <ScrollView>
          <View style={styles.wrap1k}>
            {Array.from({length: measureCount}, (_, i) => (
              <Measured key={i} i={i} count={measureCount} />
            ))}
          </View>
        </ScrollView>
      ) : null}
      {mode === 'heavy' ? (
        <ScrollView>
          <Heavy />
        </ScrollView>
      ) : null}
      <ReadyMark id="commits" />
    </Screen>
  );
}

