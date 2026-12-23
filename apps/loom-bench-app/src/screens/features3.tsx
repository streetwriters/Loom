// Phase 3 feature check screens: each runs its sequence by itself on a timer (for recording).
import React, {startTransition, useEffect, useMemo, useRef, useState, ViewTransition} from 'react';
import {Appearance, ScrollView, StyleSheet, Text, TextInput, View} from 'react-native';
import {FlashList} from '@shopify/flash-list';
import {LegendList} from '@legendapp/list/react-native';
import Animated, {useAnimatedStyle, useSharedValue, withSequence, withSpring} from 'react-native-reanimated';
import {Pressable} from 'react-native';
import {LoomPerformance, keyboard, useEnv, usePanSource, useScrollSource} from 'react-native-loom';
import {LoomList} from '@react-native-loom/list';
import {registerViewTransitionClass} from '@react-native-loom/transitions';
import {LoomScreenPrerender, LoomScreenSnapshot} from '@react-native-loom/startup';
import {Screen, useScreenReady} from '../components/common';
import {tc, themeColors, themedSheet} from '../theme';

function useSequence(steps: Array<[number, () => void]>) {
  useEffect(() => {
    const timers = steps.map(([ms, fn]) => setTimeout(fn, ms));
    return () => timers.forEach(clearTimeout);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);
}

function useRenders() {
  const count = useRef(0);
  count.current += 1;
  return count.current;
}

// feat-states: `:focused`, `:placeholderShown`, `:focusWithin`, `:disabled`, `when` colorScheme, and `:pressed` (tap
// the blue box: it turns orange and shrinks, animated, with no React render: the render count stays).
export function FeatStatesScreen() {
  useScreenReady('feat-states', true);
  const renders = useRenders();
  const input = useRef<any>(null);
  const [value, setValue] = useState('');
  const [disabled, setDisabled] = useState(false);
  useSequence([
    [1000, () => input.current?.focus()],
    [2000, () => setValue('abc')],
    [3000, () => input.current?.blur()],
    [3500, () => setDisabled(true)],
    [4500, () => Appearance.setColorScheme('dark')],
    [6000, () => Appearance.setColorScheme('unspecified' as any)],
  ]);
  return (
    <Screen style={s.root}>
      <Text style={s.mono}>renders {renders}</Text>
      <View style={s.press as any}>
        <Text style={s.pressText as any}>press me</Text>
      </View>
      <View style={s.within as any}>
        <TextInput ref={input} value={value} onChangeText={setValue} placeholder="type" style={s.input as any} />
      </View>
      <View accessibilityState={{disabled}} style={s.disable as any}>
        <Text style={tc()}>disabled: {String(disabled)}</Text>
      </View>
      <View style={s.scheme as any}>
        <Text style={s.schemeText as any}>color scheme</Text>
      </View>
    </Screen>
  );
}

// feat-sources: a header fading and moving with the scroll offset, a sticky title (`:stuck` turns it orange), a box
// riding on the keyboard, and a pan-dragged box. All native: no React render while scrolling.
type Parts = {header?: boolean; kb?: boolean; pan?: boolean; source?: boolean};
const ALL: Parts = {header: true, kb: true, pan: true, source: true};

export function FeatSourcesScreen() {
  return <Sources id="feat-sources" parts={ALL} />;
}
export const FeatSourcesHeaderScreen = () => <Sources id="feat-src-header" parts={{header: true, source: true}} />;
export const FeatSourcesKbScreen = () => <Sources id="feat-src-kb" parts={{kb: true}} />;
export const FeatSourcesPanScreen = () => <Sources id="feat-src-pan" parts={{pan: true}} />;
export const FeatSourcesStickyScreen = () => <Sources id="feat-src-sticky" parts={{}} />;

function Sources({id, parts}: {id: string; parts: Parts}) {
  useScreenReady(id, true);
  const renders = useRenders();
  const scroll = useScrollSource();
  const pan = usePanSource();
  const ref = useRef<any>(null);
  const input = useRef<any>(null);
  useSequence([
    [1000, () => ref.current?.scrollTo({y: 400, animated: true})],
    [2500, () => ref.current?.scrollTo({y: 900, animated: true})],
    [4000, () => ref.current?.scrollTo({y: 0, animated: true})],
    [5000, () => input.current?.focus()],
    [6500, () => input.current?.blur()],
  ]);
  return (
    <Screen style={s.root}>
      <ScrollView ref={ref} onScroll={parts.source ? scroll : undefined} style={s.flex}>
        <View style={s.spacer} />
        <View style={s.section}>
          <Text style={s.sticky as any}>sticky in section A</Text>
          {rows(14, 'A')}
        </View>
        <View style={s.section}>
          <View style={s.nested}>
            <Text style={s.sticky as any}>sticky nested in B</Text>
            {rows(14, 'B')}
          </View>
        </View>
        <View style={s.spacer} />
      </ScrollView>
      {parts.header ? <View
        pointerEvents="none"
        style={[
          s.header,
          {
            opacity: scroll.y.interpolate([0, 200], [1, 0.2]),
            backgroundColor: scroll.y.interpolate([0, 400], ['#2E86AB', '#E4572E']),
            borderRadius: scroll.y.interpolate([0, 400], [0, 24]),
            transform: [{translateY: scroll.y.multiply(-0.25).clamp(-50, 0)}],
          } as any,
        ]}>
        <Text style={s.headerText}>header renders {renders}</Text>
      </View> : null}
      <TextInput ref={input} placeholder="keyboard" style={s.kbInput} />
      {parts.kb ? <View style={[s.kbBox, {transform: [{translateY: keyboard.height.multiply(-1)}]} as any]}>
        <Text style={s.headerText}>on the keyboard</Text>
      </View> : null}
      {parts.pan ? <View onTouchStart={pan} style={[s.panBox, {transform: [{translateX: pan.x}, {translateY: pan.y}]} as any]}>
        <Text style={s.headerText}>drag</Text>
      </View> : null}
    </Screen>
  );
}

function rows(n: number, prefix: string) {
  const out = [];
  for (let i = 0; i < n; i++) {
    out.push(
      <View key={i} style={s.row}>
        <Text style={tc()}>
          {prefix}
          {i}
        </Text>
      </View>,
    );
  }
  return out;
}

// feat-sticky-list: a sticky title inside each tall FlashList cell pins while its cell scrolls past.
export function FeatStickyListScreen() {
  useScreenReady('feat-sticky-list', true);
  const ref = useRef<any>(null);
  const data = Array.from({length: 20}, (_, i) => i);
  // A finger-like drag: small steps every frame, so list commits interleave with scroll frames.
  useSequence([
    [800, () => {
      const start = Date.now();
      const step = () => {
        const t = Date.now() - start;
        ref.current?.scrollToOffset({offset: t < 4000 ? t * 0.6 : Math.max(0, 2400 - (t - 4000) * 0.6), animated: false});
        if (t < 8000) {
          requestAnimationFrame(step);
        }
      };
      requestAnimationFrame(step);
    }],
  ]);
  return (
    <Screen style={s.root}>
      <FlashList
        ref={ref}
        data={data}
        renderItem={({item}) => (
          <View style={s.cell}>
            <Text style={s.sticky as any}>cell {item}</Text>
            <Text style={s.cellBody}>body of {item}</Text>
          </View>
        )}
      />
    </Screen>
  );
}

// feat-counters: memory counters before mounting 300 views, with them, and after they unmount.
export function FeatCountersScreen() {
  useScreenReady('feat-counters', true);
  const [many, setMany] = useState(false);
  const [log, setLog] = useState<string[]>([]);
  const take = (label: string) => {
    const c = LoomPerformance.memoryCounters();
    setLog(l => [...l, `${label}: views ${c.views} pooled ${c.pooledViews} nodes ${c.nodes} attrs ${c.textAttributes} snaps ${c.snapshotFiles}/${c.snapshotBytes}`]);
  };
  useSequence([
    [800, () => take('before')],
    [1000, () => setMany(true)],
    [1800, () => take('mounted')],
    [2000, () => setMany(false)],
    [2800, () => take('unmounted')],
  ]);
  return (
    <Screen style={s.root}>
      {log.map((line, i) => (
        <Text key={i} style={s.mono}>
          {line}
        </Text>
      ))}
      <View style={s.grid}>{many ? Array.from({length: 300}, (_, i) => <View key={i} style={s.dot} />) : null}</View>
    </Screen>
  );
}

const s = themedSheet(c => StyleSheet.create({
  reaRow: {flexDirection: 'row', alignItems: 'center', height: 64, paddingHorizontal: 16, borderBottomWidth: 1, borderBottomColor: c.border, backgroundColor: c.bg},
  reaBadge: {width: 28, height: 28, borderRadius: 14, backgroundColor: c.accent, marginRight: 14},
  reaTitle: {fontSize: 16, fontWeight: '600', color: c.text},
  reaSub: {fontSize: 13, color: c.sub},
  hBar: {height: 12, width: '100%', backgroundColor: c.primary, transformOrigin: 'left'},
  hScroll: {flexGrow: 0, marginTop: 20},
  hCard: {width: 140, height: 120, margin: 8, borderRadius: 12, backgroundColor: c.card, alignItems: 'center', justifyContent: 'center'},
  churnText: {fontSize: 9, lineHeight: 11},
  springCard: {alignSelf: 'center', width: 120, height: 160, borderRadius: 20, backgroundColor: c.primary},
  vtListRow: {height: 56, marginHorizontal: 12, marginVertical: 4, borderRadius: 10},
  vtRow: {flexDirection: 'row', flexWrap: 'wrap', padding: 12, gap: 8},
  vtChip: {width: 72, height: 72, borderRadius: 12},
  vtCard: {marginHorizontal: 12, height: 80, borderRadius: 16, backgroundColor: c.primary},
  vtCardOpen: {height: 220},
  vtHeroSmall: {margin: 12, width: 64, height: 64, borderRadius: 32, backgroundColor: c.accent},
  vtHeroBig: {margin: 12, alignSelf: 'stretch', height: 200, borderRadius: 24, backgroundColor: c.accent},
  envBadge: {position: 'absolute', top: 0, right: 12, width: 24, height: 24, borderRadius: 12, backgroundColor: c.accent, zIndex: 2},
  chatRow: {paddingHorizontal: 16, paddingVertical: 12, borderBottomWidth: StyleSheet.hairlineWidth, borderColor: c.border},
  formInput: {height: 56, marginHorizontal: 16, marginVertical: 6, paddingHorizontal: 12, borderWidth: 1, borderColor: c.border, borderRadius: 8},
  root: {flex: 1, backgroundColor: c.bg, padding: 16, gap: 10},
  flex: {flex: 1},
  mono: {fontFamily: 'Menlo', fontSize: 11, color: c.sub},
  press: {
    height: 70,
    borderRadius: 12,
    backgroundColor: c.primary,
    alignItems: 'center',
    justifyContent: 'center',
    transition: [{properties: ['backgroundColor'], duration: 150}, {properties: ['transform'], duration: 250}],
    ':pressed': {backgroundColor: '#F9A826', transform: [{scale: 0.95}]},
  } as any,
  pressText: {color: c.onPrimary, fontWeight: '700', ':pressed': {color: '#112D4E'}} as any,
  within: {padding: 6, borderWidth: 2, borderColor: 'transparent', borderRadius: 8, ':focusWithin': {borderColor: '#2ecc71'}} as any,
  input: {
    height: 44,
    borderWidth: 1,
    borderColor: c.border,
    color: c.text,
    borderRadius: 6,
    paddingHorizontal: 8,
    transition: 200,
    ':focused': {borderColor: c.primary, borderWidth: 3},
    ':placeholderShown': {backgroundColor: c.brandSoft},
  } as any,
  disable: {padding: 12, backgroundColor: c.card, ':disabled': {opacity: 0.3}} as any,
  scheme: {
    padding: 16,
    backgroundColor: '#eeeeee',
    transition: 300,
    when: [{colorScheme: 'dark', style: {backgroundColor: '#222222'}}],
  } as any,
  schemeText: {color: '#000', when: [{colorScheme: 'dark', style: {color: '#ffffff'}}]} as any,
  spacer: {height: 260},
  section: {backgroundColor: c.card, marginVertical: 12},
  nested: {padding: 8, backgroundColor: c.brandSoft},
  sticky: {
    position: 'sticky',
    top: 0,
    zIndex: 1,
    padding: 10,
    backgroundColor: c.primary,
    color: c.onPrimary,
    fontWeight: '700',
    transition: 200,
    ':stuck': {backgroundColor: '#F9A826'},
  } as any,
  row: {height: 44, justifyContent: 'center', paddingHorizontal: 12, borderBottomWidth: StyleSheet.hairlineWidth},
  header: {position: 'absolute', top: 16, left: 16, right: 16, height: 60, backgroundColor: c.primary, justifyContent: 'center', paddingHorizontal: 12},
  headerText: {color: c.onPrimary, fontWeight: '700'},
  kbInput: {height: 40, borderWidth: 1, color: c.text, borderColor: c.border, paddingHorizontal: 8},
  kbBox: {position: 'absolute', bottom: 0, left: 0, right: 0, height: 40, backgroundColor: '#2ecc71', justifyContent: 'center', paddingHorizontal: 12},
  panBox: {position: 'absolute', right: 24, bottom: 120, width: 80, height: 80, borderRadius: 40, backgroundColor: c.accent, alignItems: 'center', justifyContent: 'center'},
  cell: {height: 320, backgroundColor: c.card, marginBottom: 8},
  cellBody: {padding: 12},
  grid: {flexDirection: 'row', flexWrap: 'wrap'},
  dot: {width: 10, height: 10, margin: 1, backgroundColor: c.primary},
  envRoot: {flex: 1, backgroundColor: c.bg, paddingTop: 16, gap: 8},
  envBox: {height: 40, backgroundColor: c.primary, justifyContent: 'center', paddingHorizontal: 8},
  composer: {backgroundColor: c.card, paddingHorizontal: 12, paddingTop: 8},
}));

// feat-env: style math and env(): a composer kept above the keyboard and the home indicator by
// `max(env(keyboard-inset-height), env(safe-area-inset-bottom))`, and boxes sized by the viewport. No React render.
const CHAT = Array.from({length: 40}, (_, i) => ({id: String(i), text: `message ${i}`}));

/** A chat: the list holds its end while the composer rides the keyboard; a badge sits under the status bar by useEnv. */
export function FeatEnvChatScreen() {
  useScreenReady('feat-env-chat', true);
  const input = useRef<any>(null);
  const safeTop = useEnv('safe-area-inset-top');
  useSequence([
    [1200, () => input.current?.focus()],
    [3400, () => input.current?.blur()],
  ]);
  return (
    <View style={s.envRoot}>
      <View style={[s.envBadge, {transform: [{translateY: safeTop.multiply(0.25)}]} as any]} />
      <LoomList
        style={s.flex}
        data={CHAT}
        keyExtractor={(item: {id: string}) => item.id}
        renderItem={({item}: {item: {id: string; text?: string}}) => (
          <View style={s.chatRow}>
            <Text style={tc()}>{item.text}</Text>
          </View>
        )}
        estimatedItemSize={44}
        alignItemsAtEnd
        initialScrollIndex={CHAT.length - 1}
        maintainScrollAtEnd
      />
      <View style={[s.composer, {paddingBottom: 'max(env(keyboard-inset-height), env(safe-area-inset-bottom))'} as any]}>
        <TextInput ref={input} placeholder="message" style={s.kbInput} />
      </View>
    </View>
  );
}

/** `inverted`: newest message (index 0) at the bottom; scrolling up shows older ones; an insert at 0 lands at the bottom. */
export function FeatInvertedScreen() {
  useScreenReady('feat-inverted', true);
  const [items, setItems] = useState(() => Array.from({length: 60}, (_, i) => ({id: `m${i}`, text: `message ${i}`})));
  useSequence([[1500, () => setItems(list => [{id: 'new', text: 'NEW message'}, ...list])]]);
  return (
    <LoomList
      style={s.flex}
      inverted
      data={items}
      keyExtractor={item => item.id}
      ListHeaderComponent={<Text style={{padding: 8, fontWeight: '700'}}>header (bottom)</Text>}
      renderItem={({item}) => (
        <View style={s.chatRow}>
          <Text style={tc()}>{item.text}</Text>
        </View>
      )}
      estimatedItemSize={44}
    />
  );
}

/** A form: the scroll view shrinks above the keyboard and the focused input scrolls into view. */
export function FeatEnvFormScreen() {
  useScreenReady('feat-env-form', true);
  const low = useRef<any>(null);
  const lower = useRef<any>(null);
  useSequence([
    [1200, () => low.current?.focus()],
    [3000, () => lower.current?.focus()],
    [4800, () => lower.current?.blur()],
  ]);
  return (
    <View style={[s.envRoot, {paddingBottom: 'env(keyboard-inset-height)'} as any]}>
      <ScrollView style={s.flex}>
        {Array.from({length: 14}, (_, i) => (
          <TextInput
            key={i}
            ref={i === 9 ? low : i === 13 ? lower : undefined}
            placeholder={`field ${i}`}
            style={s.formInput}
          />
        ))}
      </ScrollView>
    </View>
  );
}

registerViewTransitionClass('slow', {duration: 1200, easing: 'linear'});

const VT_ROWS = ['#e0457b', '#3d7be0', '#36b37e', '#f5a623', '#8e5be0', '#00a3bf', '#e05d3d', '#5f6b7a'];

/** `<ViewTransition>`: a filtered list, an expanding card and a shared element, each driven by startTransition. */
export function FeatViewTransitionScreen() {
  useScreenReady('feat-vt', true);
  const [even, setEven] = useState(false);
  const [open, setOpen] = useState(false);
  const [detail, setDetail] = useState(false);
  useSequence([
    [1000, () => startTransition(() => setEven(true))],
    [2200, () => startTransition(() => setEven(false))],
    [3400, () => startTransition(() => setOpen(true))],
    [4600, () => startTransition(() => setOpen(false))],
    [5800, () => startTransition(() => setDetail(true))],
    [7000, () => startTransition(() => setDetail(false))],
  ]);
  const rows = VT_ROWS.filter((_, i) => !even || i % 2 === 0);
  return (
    <View style={s.envRoot}>
      <View style={s.vtRow}>
        {rows.map(color => (
          <ViewTransition key={color}>
            <View style={[s.vtChip, {backgroundColor: color}]} />
          </ViewTransition>
        ))}
      </View>
      <ViewTransition name="card" update="slow">
        <View style={[s.vtCard, open ? s.vtCardOpen : null]} />
      </ViewTransition>
      {detail ? (
        <ViewTransition name="hero">
          <View style={s.vtHeroBig} />
        </ViewTransition>
      ) : (
        <ViewTransition name="hero">
          <View style={s.vtHeroSmall} />
        </ViewTransition>
      )}
    </View>
  );
}

const VT_ITEMS = Array.from({length: 12}, (_, i) => ({id: `r${i}`, color: VT_ROWS[i % VT_ROWS.length]}));

function vtListScreen(id: string, kind: 'flash' | 'legend') {
  return function VtListScreen() {
    useScreenReady(id, true);
    const [items, setItems] = useState(VT_ITEMS);
    useSequence([
      [1000, () => startTransition(() => setItems(list => list.filter((_, i) => i !== 1)))],
      [2200, () => startTransition(() => setItems(list => [list[0], {id: 'new', color: '#222'}, ...list.slice(1)]))],
      [3400, () => startTransition(() => setItems(list => [...list].reverse()))],
    ]);
    const renderItem = ({item}: {item: {id: string; color: string}}) => (
      <ViewTransition name={`row-${item.id}`}>
        <View style={[s.vtListRow, {backgroundColor: item.color}]} />
      </ViewTransition>
    );
    return kind === 'flash' ? (
      <FlashList data={items} renderItem={renderItem} keyExtractor={item => item.id} />
    ) : (
      <LegendList data={items} renderItem={renderItem} keyExtractor={(item: {id: string; color: string}) => item.id} estimatedItemSize={64} recycleItems />
    );
  };
}
export const FeatVtFlashScreen = vtListScreen('feat-vt-flash', 'flash');
export const FeatVtLegendScreen = vtListScreen('feat-vt-legend', 'legend');

const LAUNCH_STAMP = String(Date.now() % 1000);

function SlowScreen() {
  const until = Date.now() + 700;
  while (Date.now() < until) {}
  return (
    <View>
      {VT_ROWS.map((color, i) => (
        <View key={i} style={[s.vtListRow, {backgroundColor: color}]}>
          <Text style={s.headerText}>{`row ${i} launch ${LAUNCH_STAMP}`}</Text>
        </View>
      ))}
    </View>
  );
}

/** A slow screen (700 ms render) that opens from its snapshot on the second visit. */
export function FeatScreenSnapshotScreen() {
  useScreenReady('feat-screen-snap', true);
  return (
    <LoomScreenSnapshot id="feat-slow" style={s.flex}>
      <SlowScreen />
    </LoomScreenSnapshot>
  );
}

const PRERENDERED = [{id: 'feat-pre', render: () => <SlowScreen />}];

/** Prerenders the slow screen in the background; the status shows when it is stored. */
export function FeatPrerenderScreen() {
  useScreenReady('feat-prerender', true);
  const [stored, setStored] = useState(false);
  useEffect(() => {
    const id = setInterval(() => setStored((globalThis as any).nativeFabricUIManager?.loomScreenSnapshotHas?.('feat-pre') === true), 250);
    return () => clearInterval(id);
  }, []);
  return (
    <View style={s.envRoot}>
      <Text style={s.mono}>feat-pre snapshot {stored ? 'stored' : 'missing'}</Text>
      <LoomScreenPrerender screens={PRERENDERED} />
    </View>
  );
}

/** The prerendered screen's first visit: it opens from the stored snapshot. */
export function FeatPrerenderOpenScreen() {
  useScreenReady('feat-pre-open', true);
  return (
    <LoomScreenSnapshot id="feat-pre" style={s.flex}>
      <SlowScreen />
    </LoomScreenSnapshot>
  );
}

/** Drag the card: on release it springs from the finger's speed to the left, middle or right slot. */
export function FeatSpringScreen() {
  useScreenReady('feat-spring', true);
  const renders = useRenders();
  const pan = usePanSource({release: {snapX: [-120, 0, 120]}});
  return (
    <View style={s.envRoot}>
      <Text style={s.mono}>renders {renders}</Text>
      <View style={s.flex} />
      <View onTouchStart={pan} style={[s.springCard, {transform: [{translateX: pan.x}, {translateY: pan.y}]}] as any} />
      <View style={s.flex} />
    </View>
  );
}

/** 80 labels whose text changes every 50 ms at a fixed size: the draw phase async text moves off the main thread. */
export function FeatTextChurnScreen() {
  useScreenReady('feat-text-churn', true);
  const [tick, setTick] = useState(0);
  useEffect(() => {
    const id = setInterval(() => setTick(t => t + 1), 50);
    return () => clearInterval(id);
  }, []);
  const rows = [];
  for (let i = 0; i < 80; i++) {
    rows.push(
      <Text key={i} style={s.churnText}>
        {`label ${i} value ${(tick * 7919 + i * 104729) % 100000} — the quick brown fox`}
      </Text>,
    );
  }
  return <View style={s.envRoot}>{rows}</View>;
}

export function FeatEnvScreen() {
  useScreenReady('feat-env', true);
  const renders = useRenders();
  const input = useRef<any>(null);
  useSequence([
    [1200, () => input.current?.focus()],
    [3200, () => input.current?.blur()],
  ]);
  return (
    <View style={s.envRoot}>
      <Text style={s.mono}>renders {renders}</Text>
      <View style={[s.envBox, {width: '50vw'} as any]}>
        <Text style={s.headerText}>50vw</Text>
      </View>
      <View style={[s.envBox, {width: 'clamp(120, 80%, 260)'} as any]}>
        <Text style={s.headerText}>clamp(120, 80%, 260)</Text>
      </View>
      <View style={[s.envBox, {width: 'calc((100vw - 48) / 3)', height: 'calc(10vh - 20)'} as any]}>
        <Text style={s.headerText}>calc</Text>
      </View>
      <View style={s.flex} />
      <View style={[s.composer, {paddingBottom: 'max(env(keyboard-inset-height), env(safe-area-inset-bottom))'} as any]}>
        <TextInput ref={input} placeholder="message" style={s.kbInput} />
      </View>
    </View>
  );
}

export function FeatSourceHorizontalScreen() {
  useScreenReady('feat-src-hscroll', true);
  const renders = useRenders();
  const scroll = useScrollSource();
  const ref = useRef<any>(null);
  useSequence([
    [1000, () => ref.current?.scrollTo({x: 600, animated: true})],
    [2500, () => ref.current?.scrollTo({x: 0, animated: true})],
  ]);
  return (
    <Screen style={s.root}>
      <View style={[s.hBar, {transform: [{scaleX: scroll.x.interpolate([0, 600], [0.05, 1])}]} as any]} />
      <Text style={tc()}>renders {renders}</Text>
      <ScrollView ref={ref} horizontal onScroll={scroll} style={s.hScroll}>
        {Array.from({length: 12}, (_, i) => (
          <View key={i} style={s.hCard}>
            <Text style={tc()}>card {i}</Text>
          </View>
        ))}
      </ScrollView>
    </Screen>
  );
}


const REV_ITEMS = Array.from({length: 12}, (_, i) => ({id: `r${i}`, color: VT_ROWS[i % VT_ROWS.length]}));

/** FlashList data reversed inside startTransition (plain rows, no ViewTransition). */
export function FeatFlashReverseScreen() {
  useScreenReady('feat-flash-reverse', true);
  const [items, setItems] = useState(REV_ITEMS);
  const [info, setInfo] = useState('');
  useSequence([[1200, () => startTransition(() => setItems(list => [...list].reverse()))]]);
  return (
    <View style={s.flex}>
    <Text style={s.mono}>{info}</Text>
    <FlashList
      onScroll={e => setInfo(`y ${Math.round(e.nativeEvent.contentOffset.y)} h ${Math.round(e.nativeEvent.contentSize.height)} vh ${Math.round(e.nativeEvent.layoutMeasurement.height)}`)}
      data={items}
      keyExtractor={item => item.id}
      renderItem={({item}) => (
        <View style={[s.vtListRow, {backgroundColor: item.color}]}>
          <Text style={s.headerText}>{item.id}</Text>
        </View>
      )}
    />
    </View>
  );
}

/** Preloads a native-stack route (react-native-screens `<Screen>` not yet presented); its LoomScreenSnapshot
 * captures it there, then the route is pushed. */
export function FeatPreloadNavScreen({navigation}: {navigation: any}) {
  useScreenReady('feat-pre-nav', true);
  const [stored, setStored] = useState(false);
  useEffect(() => {
    navigation.preload('feat-pre-nav-target', {from: 'preload'});
    const id = setInterval(() => setStored((globalThis as any).nativeFabricUIManager?.loomScreenSnapshotHas?.('feat-pre-nav-target') === true), 250);
    return () => clearInterval(id);
  }, [navigation]);
  useSequence([[4500, () => navigation.navigate('feat-pre-nav-target', {from: 'preload'})]]);
  return (
    <View style={s.envRoot}>
      <Text style={s.mono}>feat-pre-nav-target snapshot {stored ? 'stored' : 'missing'}</Text>
    </View>
  );
}

export function FeatPreloadNavTargetScreen({route}: {route: any}) {
  return (
    <LoomScreenSnapshot id="feat-pre-nav-target" style={s.flex}>
      <Text style={s.mono}>{`params ${route.params?.from ?? '-'}`}</Text>
      <SlowScreen />
    </LoomScreenSnapshot>
  );
}

// feat-values-feed: the bench PostCard in LoomList (values-mode rows: a Reanimated style and nitro-image), scrolled by itself so cells recycle.
export function FeatValuesFeedScreen() {
  useScreenReady('feat-values-feed', true);
  const {PostCard} = require('../components/PostCard');
  const [posts, setPosts] = useState<any[]>([]);
  const ref = useRef<any>(null);
  useEffect(() => {
    require('../api').api('/feed?limit=20&cursor=0').then((r: any) => setPosts(r.items));
  }, []);
  useSequence([2500, 3100, 3700, 4300, 4900, 5500, 6100].map((ms, i) => [ms, () => ref.current?.scrollToOffset({offset: (i + 1) * 600, animated: true})] as [number, () => void]));
  return (
    <LoomList
      ref={ref}
      data={posts}
      keyExtractor={(p: any) => String(p.id)}
      estimatedItemSize={260}
      getItemType={(p: any) => (p.video ? 'video' : p.images.length ? `img${Math.min(p.images.length, 2)}` : p.link ? 'link' : 'text')}
      renderItem={({item}: any) => <PostCard post={item} />}
    />
  );
}

// feat-rea-row: a LoomList row with Reanimated (a shared value, an animated style, Animated.View chosen at runtime)
// binds natively; a tap springs the row's badge. Scrolls by itself so cells recycle.
const REA_ROWS = Array.from({length: 400}, (_, i) => ({key: String(i), title: `Row ${i}`, sub: `item ${i} · ${(i * 37) % 100} likes`}));
const REA_VIEWABILITY = {itemVisiblePercentThreshold: 50, minimumViewTime: 300};
function ReaRow({item}: {item: {key: string; title: string; sub: string}}) {
  const scale = useSharedValue(1);
  const badge = useAnimatedStyle(() => ({transform: [{scale: scale.value}]}));
  const Wrapper: any = item.key === '-1' ? Animated.View : View;
  return (
    <Wrapper style={s.reaRow}>
      <Pressable onPress={() => (scale.value = withSequence(withSpring(1.6, {duration: 150}), withSpring(1, {duration: 250})))}>
        <Animated.View style={[s.reaBadge, badge]} />
      </Pressable>
      <View style={s.flex}>
        <Text style={s.reaTitle}>{item.title}</Text>
        <Text style={s.reaSub}>{item.sub}</Text>
      </View>
    </Wrapper>
  );
}
export function FeatReaRowScreen() {
  useScreenReady('feat-rea-row', true);
  const ref = useRef<any>(null);
  useSequence([2500, 3100, 3700, 4300].map((ms, i) => [ms, () => ref.current?.scrollToOffset({offset: (i + 1) * 900, animated: true})] as [number, () => void]));
  return (
    <LoomList
      ref={ref}
      data={REA_ROWS}
      keyExtractor={r => r.key}
      estimatedItemSize={64}
      renderItem={({item}) => <ReaRow item={item} />}
      viewabilityConfig={REA_VIEWABILITY}
      onViewableItemsChanged={() => {}}
    />
  );
}

// feat-list-scroll-source: a LoomList scrolled by itself; a bar and a badge follow its offset natively, with no JavaScript.
export function FeatListScrollSourceScreen() {
  useScreenReady('feat-list-scroll-source', true);
  const scroll = useScrollSource();
  const ref = useRef<any>(null);
  const rows = useMemo(() => Array.from({length: 300}, (_, i) => ({key: String(i), title: `Row ${i}`})), []);
  useSequence([1000, 2200, 3400, 4600].map((ms, i) => [ms, () => ref.current?.scrollToOffset({offset: (i + 1) * 900, animated: true})] as [number, () => void]));
  return (
    <View style={{flex: 1}}>
      <LoomList
        ref={ref}
        data={rows}
        onScroll={scroll}
        keyExtractor={(r: any) => r.key}
        estimatedItemSize={56}
        renderItem={({item}: any) => <Text style={{height: 56, padding: 16, fontSize: 16}}>{item.title}</Text>}
      />
      <View
        pointerEvents="none"
        style={{position: 'absolute', top: 0, left: 0, height: 8, width: 360, backgroundColor: '#e11', transform: [{translateX: scroll.y.multiply(-0.05).add(-360)}]}}
      />
      <View
        pointerEvents="none"
        style={{position: 'absolute', right: 16, top: 80, width: 48, height: 48, borderRadius: 24, backgroundColor: '#16c', opacity: scroll.y.interpolate([0, 1500], [1, 0.1]), transform: [{translateY: scroll.y.multiply(0.1)}]}}
      />
    </View>
  );
}
