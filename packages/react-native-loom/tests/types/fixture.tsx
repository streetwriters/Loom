import {ScrollView, Text, TextInput, View} from 'react-native';
import {
  Loom,
  defineProp,
  useScrollSource,
  usePanSource,
  useGestureSource,
  usePointerSource,
  keyboard,
  LoomPerformance,
  useLayout,
  measureText,
  LoomShell,
  LoomDevOverlay,
  LoomDevtools,
  batch,
  computed,
  createStore,
  isStore,
  snapshot,
  setKey,
  deleteKey,
  effect,
  isSignal,
  loomComponent,
  signal,
  untracked,
  useLoomComputed,
  useLoomEffect,
  useLoomMount,
  useLoomLayoutEffect,
  useLoomSignal,
  useLoomStore,
  type Computed,
  type Snapshot,
  type ReadonlySignal,
  type Signal,
} from 'react-native-loom';
import {LoomList} from '@react-native-loom/list';
import {taps, paint, bleed, above, group, each, roundRect, circle, path, linear, radial, sweep, color, clock, toImage} from '@react-native-loom/paint';
import {useMotionSource} from '@react-native-loom/motion';
import {LoomSnapshot, LoomSnapshotSplash} from '@react-native-loom/startup';
import * as alias from 'react-native/Libraries/Loom';

// Signals.
const count: Signal<number> = signal(0);
count.value = count.value + 1;
const double: Computed<number> = computed(() => count.value * 2);
const name = signal('loom');
const dispose: () => void = effect(() => {
  void double.value;
  return () => {};
});
dispose();
const sum: number = batch(() => count.peek() + 1);
const read: string = untracked(() => name.peek());
const unsubscribe: () => void = count.subscribe(next => {
  const n: number = next;
  void n;
});
unsubscribe();
const guarded: unknown = count;
if (isSignal(guarded)) {
  const maybe: ReadonlySignal<unknown> = guarded;
  void maybe;
}
void sum;
void read;

// Hooks. A view reads `.value`: a plain value to TypeScript, a binding once the plugin compiles it.
function Counter() {
  const opacity = useLoomSignal(1, {name: 'opacity', native: true});
  const label = useLoomSignal('hello');
  const items = useLoomSignal<string[]>([], {native: false});
  const pointer = useLoomSignal<'none' | 'auto'>('auto');
  const doubled = useLoomComputed(() => opacity.value * 2);
  useLoomEffect(() => {
    void label.value;
    return () => {};
  });
  useLoomLayoutEffect(() => {
    void opacity.value;
  });
  useLoomMount(() => {
    opacity.value = opacity.peek() / 2;
    label.value = 'bye';
    items.value = [...items.peek(), 'a'];
  });
  const shown: boolean = doubled.value > 0; // a body read (the plugin re-renders on it)
  return (
    <View style={[{flex: 1}, {opacity: opacity.value, backgroundColor: label.value}]} pointerEvents={pointer.value}>
      <Text style={{opacity: doubled.value}} numberOfLines={1}>{label.value}</Text>
      <Text>{count.value}</Text>
      <Text>{count.value * 2}</Text>
      <LoomShell id="list" ready={shown} style={{opacity: opacity.value}} color="#eee">
        <Text>{name.value}</Text>
      </LoomShell>
      <View style={{transform: [{scale: opacity.value}]}} />
    </View>
  );
}

// Stores: plain objects with every field reactive.
const app = createStore({user: {name: 'Ann', age: 3}, todos: [] as {title: string; done: boolean}[]}, {name: 'app'});
app.user.name = 'Bo';
app.todos.push({title: 'a', done: false});
const firstDone: boolean | undefined = app.todos[0]?.done;
const frozen: Snapshot<typeof app.todos> = snapshot(app.todos);
const storeCheck: boolean = isStore(app.user);
setKey(app.user, 'age', 4);
deleteKey(app.todos, 0);
void firstDone;
void storeCheck;
function Profile() {
  const local = useLoomStore(() => ({draft: ''}));
  local.draft = 'x';
  return <Text>{app.user.name}</Text>;
}
void Profile;
// @ts-expect-error a snapshot is read-only
frozen[0].done = true;

// loomComponent: props arrive as signals.
const Row = loomComponent<{title: string; opacity: number; onPress?: () => void}>(props$ => (
  <View style={{opacity: props$.opacity.value}}>
    <Text>{props$.title.value}</Text>
  </View>
));
const row = <Row title="a" opacity={1} />;
void row;

// Snapshots and settings.
LoomSnapshot.capture('home', {sensitive: false, maxAgeMs: 1000});
LoomSnapshot.disable('home');
const snapshotElement = <LoomSnapshot route="home" delay={300} sensitive={false} maxAgeMs={1000}><LoomShell id="a" /></LoomSnapshot>;
LoomSnapshot.clearAll();
LoomSnapshot.setVariant('dark');
LoomSnapshot.invalidate('logout');
const snapshotStatus = LoomSnapshot.status();
const snapshotRoutesCount: number = snapshotStatus ? snapshotStatus.routes.length + snapshotStatus.bundled : 0;
const replayed: boolean = LoomSnapshot.isReplayed() || LoomSnapshot.isHydrating();
Loom.snapshot = replayed;
void Counter;
void alias.signal;

// Rejected: a signal is an honest object, not its value.
// @ts-expect-error a number signal has no number methods
count.toFixed();
// @ts-expect-error a view takes the value: read `.value`
const bad = <View style={{opacity: count}} />;
void bad;
// @ts-expect-error a string is not a number
const wrongType = <View style={{opacity: name.value}} />;
void wrongType;
// @ts-expect-error a component that is not a View or Text gets the signal object, so its own prop types hold
const own = <Row title="a" opacity={count} />;
void own;
// @ts-expect-error a wrong value type is still an error
const wrong = <Text numberOfLines={name.value} />;
void wrong;
// @ts-expect-error read-only signals have no setter
double.value = 2;
// @ts-expect-error an object signal is not a text child
const objectChild = <Text>{signal({a: 1})}</Text>;
void objectChild;

// Devtools.
function Devtools() {
  const events: number = LoomDevtools?.getEvents().length ?? 0;
  void events;
  return <LoomDevOverlay bottom={40} />;
}
void Devtools;

// LoomList.
type Post = {id: string; title: string};
function Feed({posts}: {posts: Post[]}) {
  return (
    <LoomList
      data={posts}
      keyExtractor={p => p.id}
      renderItem={({item, previous}) => <Text>{item.title + (previous ? '' : ' (first)')}</Text>}
      numColumns={2}
      maintainScrollAtEnd={{threshold: 0.2}}
      onItemsShown={keys => void keys.length}
    />
  );
}
void Feed;

function Splash() {
  return (
    <LoomSnapshotSplash
      play
      hold={400}
      animation={LoomSnapshotSplash.presets.zoom({logo: 'mark', duration: 400})}
      onFinish={() => undefined}>
      <LoomSnapshotSplash.Target id="mark" style={{width: 80}}>
        <Text>Loom</Text>
      </LoomSnapshotSplash.Target>
    </LoomSnapshotSplash>
  );
}
void Splash;

export function Phase1Features() {
  const m = measureText('hi', {fontSize: 12}, {width: 100, numberOfLines: 2});
  const t: boolean = m.truncated;
  LoomPerformance.start({budgetMs: 32});
  const {frames} = LoomPerformance.takeLongFrames();
  const js: number = frames[0].phases.javascript;
  return <View style={{opacity: 1, transition: {duration: 200, easing: 'ease-out', properties: ['opacity', 'layout']}}}><Text>{String(t) + js}</Text></View>;
}

export function Phase2Features() {
  const [layout, onLayout] = useLayout();
  const w: number = layout.value.width;
  return (
    <View onLayout={onLayout} style={{flexDirection: 'row', when: [{maxWidth: 400, style: {flexDirection: 'column'}}]}}>
      <Text style={{fontSize: 14, when: [{minWidth: 600, style: {fontSize: 18}}]}}>{w}</Text>
    </View>
  );
}

export const codeInput = <TextInput textCase="upper" allowedCharacters="alphanumeric" maxLength={6} />;

export function Phase3Features() {
  const scroll = useScrollSource();
  const pan = usePanSource({release: 'stay'});
  const zoom = useGestureSource({release: 'stay'});
  const pointer = usePointerSource();
  void [pan.vx, pan.fingers, zoom.fingers, pointer.inside];
  const fade = scroll.y.isAbove(50).select(1, 0).timing({duration: 200, easing: 'easeOut'});
  const tint = scroll.y.isBetween(0, 100).and(keyboard.height.isAbove(0).not()).select('#fff', '#000').spring({damping: 20});
  const eased = scroll.y.interpolate([0, 150], [200, 60], {easing: [0.2, 0.8, 0.2, 1]});
  const now: number | boolean | string = fade.get();
  const subscription = scroll.y.isAbove(50).addListener(value => console.log(value));
  subscription.remove();
  void tint;
  void eased;
  void now;
  const counters = LoomPerformance.memoryCounters();
  const views: number = counters.views + counters.pooledViews;
  return (
    <ScrollView onScroll={scroll.with(e => console.log(e.nativeEvent))}>
      <View
        onTouchStart={pan}
        style={{
          backgroundColor: 'white',
          transition: [{properties: ['backgroundColor'], duration: 120}, {properties: ['transform'], duration: 200}],
          ':pressed': {backgroundColor: 'gray', transition: 0},
          ':hovered': {opacity: 0.9},
          ':focusWithin': {borderColor: 'blue'},
          ':disabled': {opacity: 0.4},
          when: [{colorScheme: 'dark', style: {backgroundColor: 'black'}}, {reduceMotion: true, style: {transition: 0}}],
        }}>
        <Text style={{color: 'black', ':pressed': {color: 'white'}}}>{views}</Text>
      </View>
      <TextInput style={{':focused': {borderColor: 'blue'}, ':placeholderShown': {opacity: 0.6}}} />
      {void scroll.y.interpolate([0, 100], [1, 0], {extrapolate: 'clamp'}).add(pan.x).multiply(keyboard.progress)}
    </ScrollView>
  );
}

export function PaintFixture() {
  const gesture = useGestureSource();
  const glow = signal(0.5);
  const card = paint(({w, h}) => [
    bleed(24),
    roundRect({w, h, radius: 16, fill: linear([0, 0], [w, h], ['#1e2a4a', [0.6, '#0f1420']]), shadow: {color: '#61dafb', blur: glow.value}}),
    group({alpha: 0.9, rotate: clock.progress(2000).lerp(0, 360), origin: [w.div(2), h.div(2)], clip: circle({x: 10, y: 10, radius: 8})}, [
      path({d: 'M0 0 L10 10 Z', fill: radial([gesture.focalX, gesture.focalY], 40, [color('#fff').alpha(0.4), 'transparent']), stroke: {color: sweep([0, 0], ['red', 'blue'], 90), width: 2}}),
    ]),
    above([each(taps.life(600), tap => circle({x: tap.x, y: tap.y, radius: tap.age.progress(600).lerp(0, 40), fill: color('#fff').alpha(tap.age.progress(600).fade(0.3))}))]),
  ]);
  void toImage(card, {width: 200, height: 100, scale: 2}).then(image => image.uri);
  return <View paint={card} />;
}

const Card = 'card' as unknown as React.FC<import('react-native').ViewProps & {css?: string}>;
defineProp('css', {on: 'card', expand: (css: string) => ({padding: css.length}), precedence: 'above'});

export function ElementFixture() {
  return <Card css="a" style={{margin: 4}} onLayout={e => e.nativeEvent.layout.width} />;
}

export function Tilt() {
  const motion = useMotionSource();
  return <View paint={paint(({w}) => [circle({x: motion.gravity.x.mul(20).add(w.div(2)), y: 10, radius: motion.shake.add(4), fill: '#fff'})])} />;
}
