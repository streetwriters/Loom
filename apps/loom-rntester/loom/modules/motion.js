import * as React from 'react';
import {Animated, Button, LayoutAnimation, Platform, Pressable, ScrollView, Text, TextInput, View} from 'react-native';
import {ViewTransition, startTransition} from 'react';
import {
  Loom,
  createGestureSource,
  createPanSource,
  createPointerSource,
  createScrollSource,
  createSource,
  defineSourceKind,
  isNativeValue,
  keyboard,
  toSpec,
  asProp,
  useEnv,
  useGestureSource,
  usePanSource,
  usePointerSource,
  useScrollSource,
  useSource,
} from 'react-native-loom';
import {registerViewTransitionClass} from '@react-native-loom/transitions';

// Target: 150 examples, written: 159 (RNTester's AnimatedExample, LayoutAnimationExample and TransformExample together have about 50;
// motion has far more props and operators). Timed results are asserted at their end state, after the animation settles.

const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const box = {width: 60, height: 40, backgroundColor: '#4a90d9'};
const safe = (fn, fallback = 'n/a') => {
  try {
    const v = fn();
    return v === undefined ? fallback : v;
  } catch (e) {
    return fallback;
  }
};
const read = value => safe(() => (typeof value?.get === 'function' ? value.get() : 'n/a'));
const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});

// ---- style transitions ----------------------------------------------------------------------------------------

const TRANSITION_PROPS = {
  opacity: [{opacity: 1}, {opacity: 0.2}],
  backgroundColor: [{backgroundColor: '#4a90d9'}, {backgroundColor: '#d94a4a'}],
  borderRadius: [{borderRadius: 0}, {borderRadius: 20}],
  borderColor: [{borderWidth: 4, borderColor: '#4a90d9'}, {borderWidth: 4, borderColor: '#d94a4a'}],
  transform: [{transform: [{translateX: 0}]}, {transform: [{translateX: 80}, {rotate: '15deg'}]}],
  width: [{width: 60}, {width: 160}],
  height: [{height: 40}, {height: 100}],
  position: [{marginLeft: 0}, {marginLeft: 100}],
};

function TransitionCase({id, transition, prop = 'opacity', rapid = false, endText}) {
  const [on, setOn] = React.useState(false);
  const [a, b] = TRANSITION_PROPS[prop];
  const renders = React.useRef(0);
  renders.current += 1;
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-target`} style={{...box, ...(on ? b : a), transition}} />
      <T id={`${id}-state`}>{on ? 'B' : 'A'}</T>
      <T id={`${id}-renders`}>{renders.current}</T>
      <Btn id={`${id}-toggle`} title="Toggle" onPress={() => setOn(v => !v)} />
      <Btn
        id={`${id}-rapid`}
        title="Toggle x5"
        onPress={() => { for (let i = 0; i < 5; i++) setTimeout(() => setOn(v => !v), i * 30); }}
      />
      {endText ? <T id={`${id}-note`}>{endText}</T> : null}
    </View>
  );
}
for (const prop of Object.keys(TRANSITION_PROPS)) {
  add(`transition-${prop}`, `transition: ${prop} animates`, () => <TransitionCase id={`transition-${prop}`} prop={prop} transition={300} />);
  add(`transition-${prop}-none`, `transition: ${prop} with 0 applies at once`, () => <TransitionCase id={`transition-${prop}-none`} prop={prop} transition={0} />);
  add(`transition-${prop}-unset`, `transition: ${prop} without a transition`, () => <TransitionCase id={`transition-${prop}-unset`} prop={prop} transition={undefined} />);
}
for (const duration of [1, 150, 1000, 5000]) add(`transition-duration-${duration}`, `transition duration ${duration}`, () => <TransitionCase id={`transition-duration-${duration}`} prop="backgroundColor" transition={{duration}} />);
for (const delay of [0, 200, 1000]) add(`transition-delay-${delay}`, `transition delay ${delay}`, () => <TransitionCase id={`transition-delay-${delay}`} prop="opacity" transition={{duration: 200, delay}} />);
for (const easing of ['linear', 'ease', 'ease-in', 'ease-out', 'ease-in-out', [0.1, 0.9, 0.2, 1]]) {
  const name = Array.isArray(easing) ? 'bezier' : easing;
  add(`transition-easing-${name}`, `transition easing ${name}`, () => <TransitionCase id={`transition-easing-${name}`} prop="transform" transition={{duration: 400, easing}} />);
}
for (const props of [['opacity'], ['backgroundColor'], ['layout'], ['transform'], ['borderRadius'], ['borderColor'], ['all'], ['opacity', 'transform']]) {
  const name = props.join('-');
  add(`transition-properties-${name}`, `transition properties ${name}`, () => <TransitionCase id={`transition-properties-${name}`} prop={props[0] === 'layout' ? 'width' : props[0] === 'all' ? 'opacity' : props[0]} transition={{duration: 300, properties: props}} />);
}
add('transition-array', 'transition: an array times properties separately', () => (
  <TransitionCase id="transition-array" prop="transform" transition={[{properties: ['backgroundColor'], duration: 120}, {properties: ['transform'], duration: 600}]} />
));
add('transition-interrupt', 'transition: a change mid-animation continues from the value on screen', () => <TransitionCase id="transition-interrupt" prop="transform" transition={{duration: 1000}} />);

function AutoHeight() {
  const [open, setOpen] = React.useState(false);
  return (
    <View testID="transition-auto-root">
      <View testID="transition-auto-target" style={{height: open ? 'auto' : 0, overflow: 'hidden', transition: 300, backgroundColor: '#eee'}}>
        <Text>first</Text>
        <Text>second</Text>
        <Text>third</Text>
      </View>
      <Btn id="transition-auto-toggle" title="Toggle" onPress={() => setOpen(o => !o)} />
    </View>
  );
}
add('transition-height-auto', 'transition: height auto', () => <AutoHeight />);

function TextColor() {
  const [on, setOn] = React.useState(false);
  return (
    <View testID="transition-color-root">
      <Text testID="transition-color-target" style={{color: on ? '#d94a4a' : '#4a90d9', fontSize: 24, transition: 300}}>color</Text>
      <Btn id="transition-color-toggle" title="Toggle" onPress={() => setOn(o => !o)} />
    </View>
  );
}
add('transition-text-color', 'transition: a Text color', () => <TextColor />);

function RemountTransition() {
  const [shown, setShown] = React.useState(true);
  const [on, setOn] = React.useState(false);
  return (
    <View testID="transition-remount-root">
      {shown ? <View testID="transition-remount-target" style={{...box, opacity: on ? 0.3 : 1, transition: 200}} /> : null}
      <Btn id="transition-remount-toggle" title="Toggle value" onPress={() => setOn(v => !v)} />
      <Btn id="transition-remount-mount" title="Unmount/mount" onPress={() => setShown(s => !s)} />
    </View>
  );
}
add('transition-remount', 'transition: mount, unmount and remount', () => <RemountTransition />);

// ---- interaction states ---------------------------------------------------------------------------------------

function StateExample({state, element}) {
  return <View testID={`state-${state}-root`}>{element}</View>;
}
function Pressed() {
  const [count, setCount] = React.useState(0);
  const renders = React.useRef(0);
  renders.current += 1;
  return (
    <View testID="state-pressed-root">
      <Pressable testID="state-pressed-target" onPress={() => setCount(c => c + 1)} style={{...box, width: 120, ':pressed': {backgroundColor: '#d94a4a', opacity: 0.6}, transition: 120}}>
        <Text>press</Text>
      </Pressable>
      <T id="state-pressed-count">{count}</T>
      <T id="state-pressed-renders">{renders.current}</T>
    </View>
  );
}
add('state-pressed', "state ':pressed'", () => <Pressed />);
add('state-pressed-immediate', "state ':pressed' with transition 0 inside", () => (
  <View testID="state-pressed-immediate-root">
    <Pressable testID="state-pressed-immediate-target" style={{...box, width: 120, ':pressed': {opacity: 0.4, transition: 0}, transition: 400}}><Text>press</Text></Pressable>
  </View>
));
add('state-pressed-child', "state ':pressed' on touch of a child", () => (
  <View testID="state-pressed-child-root">
    <View testID="state-pressed-child-target" style={{...box, width: 120, ':pressed': {backgroundColor: '#d94a4a'}}}>
      <Pressable testID="state-pressed-child-inner" style={{width: 40, height: 20, backgroundColor: '#fff'}}><Text>in</Text></Pressable>
    </View>
  </View>
));
function Focused() {
  return (
    <View testID="state-focused-root">
      <TextInput testID="state-focused-target" placeholder="focus me" style={{borderWidth: 2, borderColor: '#ccc', padding: 6, ':focused': {borderColor: '#4a90d9', backgroundColor: '#eef'}, transition: 150}} />
      <View testID="state-focus-within" style={{padding: 8, backgroundColor: '#eee', ':focusWithin': {backgroundColor: '#cfc'}}}>
        <TextInput testID="state-focus-within-input" placeholder="inside" style={{borderWidth: 1, padding: 4}} />
      </View>
    </View>
  );
}
add('state-focused', "states ':focused' and ':focusWithin'", () => <Focused />);
add('state-hovered', "state ':hovered'", () => (
  <View testID="state-hovered-root">
    <View testID="state-hovered-target" style={{...box, width: 120, ':hovered': {backgroundColor: '#4ad94a'}, transition: 100}} />
    <Text>Hover with a pointer; on a touch device this stays at rest.</Text>
  </View>
));
function Disabled() {
  const [disabled, setDisabled] = React.useState(true);
  return (
    <View testID="state-disabled-root">
      <Pressable testID="state-disabled-target" accessibilityState={{disabled}} disabled={disabled} style={{...box, width: 120, ':disabled': {opacity: 0.3}}}><Text>button</Text></Pressable>
      <TextInput testID="state-disabled-input" editable={!disabled} placeholder="input" style={{borderWidth: 1, padding: 4, ':disabled': {backgroundColor: '#ddd'}}} />
      <Btn id="state-disabled-toggle" title="Toggle disabled" onPress={() => setDisabled(d => !d)} />
    </View>
  );
}
add('state-disabled', "state ':disabled'", () => <Disabled />);
function Selected() {
  const [selected, setSelected] = React.useState(false);
  const [checked, setChecked] = React.useState(false);
  return (
    <View testID="state-selected-root">
      <View testID="state-selected-target" accessibilityState={{selected}} style={{...box, width: 120, ':selected': {backgroundColor: '#d9a84a'}, transition: 100}} />
      <View testID="state-aria-selected-target" aria-selected={selected} style={{...box, width: 120, ':selected': {backgroundColor: '#d9a84a'}}} />
      <View testID="state-checked-target" accessibilityState={{checked}} style={{...box, width: 120, ':checked': {backgroundColor: '#4ad94a'}}} />
      <View testID="state-aria-checked-target" aria-checked={checked} style={{...box, width: 120, ':checked': {backgroundColor: '#4ad94a'}}} />
      <Btn id="state-selected-toggle" title="Toggle selected" onPress={() => setSelected(s => !s)} />
      <Btn id="state-checked-toggle" title="Toggle checked" onPress={() => setChecked(c => !c)} />
    </View>
  );
}
add('state-selected-checked', "states ':selected' and ':checked'", () => <Selected />);
function Placeholder() {
  const [value, setValue] = React.useState('');
  return (
    <View testID="state-placeholder-root">
      <TextInput testID="state-placeholder-target" value={value} onChangeText={setValue} placeholder="type" style={{borderWidth: 2, borderColor: '#4a90d9', padding: 6, ':placeholderShown': {borderColor: '#d94a4a'}}} />
      <Btn id="state-placeholder-clear" title="Clear" onPress={() => setValue('')} />
      <Btn id="state-placeholder-fill" title="Fill" onPress={() => setValue('text')} />
    </View>
  );
}
add('state-placeholder-shown', "state ':placeholderShown'", () => <Placeholder />);
add('state-stuck', "state ':stuck' on a sticky view", () => (
  <ScrollView testID="state-stuck-scroll" style={{height: 240}}>
    <View testID="state-stuck-target" style={{position: 'sticky', top: 0, padding: 8, backgroundColor: '#eee', ':stuck': {backgroundColor: '#d9a84a'}}}><Text>sticky header</Text></View>
    {Array.from({length: 30}, (_, i) => <Text key={i} style={{padding: 12}}>row {i}</Text>)}
  </ScrollView>
));
add('state-nested-text', 'states in nested Text', () => (
  <View testID="state-nested-text-root">
    <Text testID="state-nested-text-outer" style={{padding: 8}}>
      outer <Text testID="state-nested-text-inner" style={{':pressed': {color: '#d94a4a'}}} onPress={() => {}}>pressable inner</Text> end
    </Text>
  </View>
));
add('state-device-conditions', 'when with colorScheme and reduceMotion conditions', () => (
  <View testID="state-device-root">
    <View testID="state-device-target" style={{...box, when: [{colorScheme: 'dark', style: {backgroundColor: '#111'}}, {reduceMotion: true, style: {transition: 0}}]}} />
  </View>
));
add('state-reset', 'state style set, changed and reset', () => {
  const Reset = () => {
    const [styleIndex, setStyleIndex] = React.useState(0);
    const variants = [{':pressed': {opacity: 0.3}}, {':pressed': {opacity: 0.8, backgroundColor: '#d94a4a'}}, {}];
    return (
      <View testID="state-reset-root">
        <Pressable testID="state-reset-target" style={{...box, width: 120, ...variants[styleIndex]}}><Text>press</Text></Pressable>
        <Btn id="state-reset-next" title="Next variant" onPress={() => setStyleIndex(i => (i + 1) % 3)} />
      </View>
    );
  };
  return <Reset />;
});

// ---- view transitions -----------------------------------------------------------------------------------------

function VT({id, enter, exit, update, share, name}) {
  const [shown, setShown] = React.useState(true);
  const [wide, setWide] = React.useState(false);
  return (
    <View testID={`${id}-root`}>
      {shown ? (
        <ViewTransition name={name} enter={enter} exit={exit} update={update} share={share}>
          <View testID={`${id}-target`} style={{...box, width: wide ? 160 : 60}} />
        </ViewTransition>
      ) : null}
      <Btn id={`${id}-toggle`} title="Enter / exit" onPress={() => startTransition(() => setShown(s => !s))} />
      <Btn id={`${id}-resize`} title="Update" onPress={() => startTransition(() => setWide(w => !w))} />
    </View>
  );
}
safe(() => {
  registerViewTransitionClass('loomSlow', {duration: 600, easing: 'ease-in-out'});
  registerViewTransitionClass('loomLate', {delay: 150});
});
add('view-transition-default', 'ViewTransition: enter, exit and update', () => <VT id="view-transition-default" />);
add('view-transition-none', 'ViewTransition: none turns each kind off', () => <VT id="view-transition-none" enter="none" exit="none" update="none" />);
add('view-transition-class-slow', 'ViewTransition: a registered class', () => <VT id="view-transition-class-slow" update="loomSlow" enter="loomLate" exit="loomSlow" />);
function Shared() {
  const [first, setFirst] = React.useState(true);
  return (
    <View testID="view-transition-share-root">
      {first ? (
        <ViewTransition name="shared-card" share="loomSlow"><View testID="view-transition-share-a" style={{...box, backgroundColor: '#4a90d9'}} /></ViewTransition>
      ) : (
        <ViewTransition name="shared-card" share="loomSlow"><View testID="view-transition-share-b" style={{...box, width: 200, height: 100, backgroundColor: '#d94a4a'}} /></ViewTransition>
      )}
      <Btn id="view-transition-share-toggle" title="Swap" onPress={() => startTransition(() => setFirst(f => !f))} />
    </View>
  );
}
add('view-transition-share', 'ViewTransition: shared elements by name', () => <Shared />);
function ClassErrors() {
  const [out, setOut] = React.useState([]);
  return (
    <View testID="view-transition-errors-root">
      <Btn
        id="view-transition-errors-run"
        title="Register invalid"
        onPress={() => {
          const results = [];
          for (const [name, timing] of [['none', {}], ['auto', {}], ['two words', {}], ['ok', {duration: -1}], ['ok2', {easing: 'nope'}]]) {
            try { registerViewTransitionClass(name, timing); results.push('ok'); } catch (e) { results.push(e instanceof TypeError ? 'TypeError' : 'other'); }
          }
          setOut(results);
        }}
      />
      <T id="view-transition-errors-out">{out.join(',')}</T>
    </View>
  );
}
add('view-transition-class-errors', 'registerViewTransitionClass: invalid names and timings throw TypeError', () => <ClassErrors />);
add('view-transition-list-row', 'ViewTransition around list rows', () => {
  const Rows = () => {
    const [items, setItems] = React.useState([1, 2, 3, 4]);
    return (
      <View testID="view-transition-rows-root">
        {items.map(i => <ViewTransition key={i}><View testID={`view-transition-row-${i}`} style={{...box, width: 200, marginVertical: 2}}><Text>{i}</Text></View></ViewTransition>)}
        <Btn id="view-transition-rows-insert" title="Insert" onPress={() => startTransition(() => setItems(l => [l[0] - 1, ...l]))} />
        <Btn id="view-transition-rows-remove" title="Remove" onPress={() => startTransition(() => setItems(l => l.slice(1)))} />
      </View>
    );
  };
  return <Rows />;
});

// ---- LayoutAnimation ------------------------------------------------------------------------------------------

function LayoutAnim({id, config, kind}) {
  const [items, setItems] = React.useState([1, 2, 3]);
  const [wide, setWide] = React.useState(false);
  const [log, setLog] = React.useState('');
  const run = fn => {
    LayoutAnimation.configureNext(config, () => setLog(l => `${l}end;`));
    fn();
  };
  return (
    <View testID={`${id}-root`}>
      {items.map(i => <View key={i} testID={`${id}-item-${i}`} style={{...box, width: wide ? 160 : 60, marginVertical: 2}}><Text>{i}</Text></View>)}
      <Btn id={`${id}-create`} title="Create" onPress={() => run(() => setItems(l => [...l, l.length + 1]))} />
      <Btn id={`${id}-delete`} title="Delete" onPress={() => run(() => setItems(l => l.slice(0, -1)))} />
      <Btn id={`${id}-update`} title="Update" onPress={() => run(() => setWide(w => !w))} />
      <T id={`${id}-log`}>{log}</T>
      <T id={`${id}-kind`}>{kind}</T>
    </View>
  );
}
const LA = LayoutAnimation;
for (const [key, preset] of [['ease-in-ease-out', LA.Presets.easeInEaseOut], ['linear', LA.Presets.linear], ['spring', LA.Presets.spring]]) {
  add(`layout-animation-${key}`, `LayoutAnimation preset ${key}`, () => <LayoutAnim id={`layout-animation-${key}`} config={preset} kind={key} />);
}
add('layout-animation-custom', 'LayoutAnimation: custom create, update and delete', () => (
  <LayoutAnim
    id="layout-animation-custom"
    kind="custom"
    config={{duration: 400, create: {type: 'easeIn', property: 'opacity'}, update: {type: 'spring', springDamping: 0.6}, delete: {type: 'easeOut', property: 'scaleXY'}}}
  />
));
add('layout-animation-zero', 'LayoutAnimation: duration 0', () => <LayoutAnim id="layout-animation-zero" config={{duration: 0, create: {type: 'linear', property: 'opacity'}, update: {type: 'linear'}, delete: {type: 'linear', property: 'opacity'}}} kind="zero" />);
add('layout-animation-android-enable', 'LayoutAnimation: Android enablement', () => <LayoutAnim id="layout-animation-android-enable" config={LA.Presets.easeInEaseOut} kind={Platform.OS} />, 'android');

// ---- Animated -------------------------------------------------------------------------------------------------

function AnimatedCase({id, prop, native}) {
  const value = React.useRef(new Animated.Value(0)).current;
  const [done, setDone] = React.useState('');
  const [current, setCurrent] = React.useState('');
  const styleFor = {
    opacity: {opacity: value.interpolate({inputRange: [0, 1], outputRange: [0.2, 1]})},
    translateX: {transform: [{translateX: value.interpolate({inputRange: [0, 1], outputRange: [0, 100]})}]},
    scale: {transform: [{scale: value.interpolate({inputRange: [0, 1], outputRange: [1, 1.5]})}]},
    rotate: {transform: [{rotate: value.interpolate({inputRange: [0, 1], outputRange: ['0deg', '90deg']})}]},
    backgroundColor: {backgroundColor: value.interpolate({inputRange: [0, 1], outputRange: ['#4a90d9', '#d94a4a']})},
    width: {width: value.interpolate({inputRange: [0, 1], outputRange: [60, 180]})},
  }[prop];
  const useNativeDriver = native && !['backgroundColor', 'width'].includes(prop);
  React.useEffect(() => { const id2 = value.addListener(({value: v}) => setCurrent(String(Math.round(v * 100) / 100))); return () => value.removeListener(id2); }, [value]);
  return (
    <View testID={`${id}-root`}>
      <Animated.View testID={`${id}-target`} style={[box, styleFor]} />
      <Btn id={`${id}-timing`} title="timing 1" onPress={() => Animated.timing(value, {toValue: 1, duration: 300, useNativeDriver}).start(r => setDone(`timing ${r.finished}`))} />
      <Btn id={`${id}-spring`} title="spring 0" onPress={() => Animated.spring(value, {toValue: 0, useNativeDriver}).start(r => setDone(`spring ${r.finished}`))} />
      <Btn id={`${id}-loop`} title="loop" onPress={() => Animated.loop(Animated.sequence([Animated.timing(value, {toValue: 1, duration: 200, useNativeDriver}), Animated.timing(value, {toValue: 0, duration: 200, useNativeDriver})]), {iterations: 2}).start(r => setDone(`loop ${r.finished}`))} />
      <Btn id={`${id}-set`} title="setValue 0.5" onPress={() => value.setValue(0.5)} />
      <Btn id={`${id}-stop`} title="stop" onPress={() => value.stopAnimation(v => setCurrent(`stopped ${Math.round(v * 100) / 100}`))} />
      <T id={`${id}-done`}>{done}</T>
      <T id={`${id}-value`}>{current}</T>
    </View>
  );
}
for (const prop of ['opacity', 'translateX', 'scale', 'rotate', 'backgroundColor', 'width']) {
  add(`animated-${prop}-native`, `Animated ${prop}, native driver`, () => <AnimatedCase id={`animated-${prop}-native`} prop={prop} native />);
  add(`animated-${prop}-js`, `Animated ${prop}, JS driver`, () => <AnimatedCase id={`animated-${prop}-js`} prop={prop} native={false} />);
}
add('animated-any-view', 'Animated native driver on a view with a ScrollView child', () => {
  const Scroll = () => {
    const y = React.useRef(new Animated.Value(0)).current;
    return (
      <View testID="animated-scroll-root">
        <Animated.View testID="animated-scroll-target" style={[box, {opacity: y.interpolate({inputRange: [0, 200], outputRange: [1, 0.1], extrapolate: 'clamp'})}]} />
        <Animated.ScrollView testID="animated-scroll" style={{height: 200}} scrollEventThrottle={16} onScroll={Animated.event([{nativeEvent: {contentOffset: {y}}}], {useNativeDriver: true})}>
          {Array.from({length: 30}, (_, i) => <Text key={i} style={{padding: 12}}>row {i}</Text>)}
        </Animated.ScrollView>
      </View>
    );
  };
  return <Scroll />;
});

// ---- Reanimated (optional dependency) -------------------------------------------------------------------------

let Reanimated = null;
try {
  Reanimated = require('react-native-reanimated');
} catch (e) {
  Reanimated = null;
}
function NeedsReanimated({id, children}) {
  return Reanimated ? children(Reanimated) : <T id={`${id}-missing`}>react-native-reanimated is not installed in this app</T>;
}
function ReaShared() {
  return (
    <NeedsReanimated id="reanimated-shared">
      {R => {
        const Comp = () => {
          const x = R.useSharedValue(0);
          const style = R.useAnimatedStyle(() => ({transform: [{translateX: x.value}]}));
          return (
            <View testID="reanimated-shared-root">
              <R.default.View testID="reanimated-shared-target" style={[box, style]} />
              <Btn id="reanimated-shared-move" title="Move" onPress={() => (x.value = R.withTiming(100, {duration: 300}))} />
              <Btn id="reanimated-shared-back" title="Back" onPress={() => (x.value = R.withSpring(0))} />
            </View>
          );
        };
        return <Comp />;
      }}
    </NeedsReanimated>
  );
}
add('reanimated-animated-style', 'Reanimated: animated style and shared values', () => <ReaShared />);
add('reanimated-layout', 'Reanimated: entering, exiting and layout animations', () => (
  <NeedsReanimated id="reanimated-layout">
    {R => {
      const Comp = () => {
        const [items, setItems] = React.useState([1, 2]);
        return (
          <View testID="reanimated-layout-root">
            {items.map(i => <R.default.View key={i} testID={`reanimated-layout-item-${i}`} entering={R.FadeIn} exiting={R.FadeOut} layout={R.LinearTransition} style={{...box, marginVertical: 2}} />)}
            <Btn id="reanimated-layout-add" title="Add" onPress={() => setItems(l => [...l, l.length + 1])} />
            <Btn id="reanimated-layout-remove" title="Remove" onPress={() => setItems(l => l.slice(1))} />
          </View>
        );
      };
      return <Comp />;
    }}
  </NeedsReanimated>
));
add('reanimated-animated-text', 'Reanimated: animated text', () => (
  <NeedsReanimated id="reanimated-text">
    {R => {
      const Comp = () => {
        const n = R.useSharedValue(0);
        const props = R.useAnimatedProps(() => ({text: String(Math.round(n.value))}));
        return (
          <View testID="reanimated-text-root">
            <R.default.Text testID="reanimated-text-target" animatedProps={props} />
            <Btn id="reanimated-text-run" title="Count" onPress={() => (n.value = R.withTiming(100, {duration: 300}))} />
          </View>
        );
      };
      return <Comp />;
    }}
  </NeedsReanimated>
));
add('reanimated-with-loom-signal', 'Reanimated beside a Loom native value', () => (
  <NeedsReanimated id="reanimated-signal">
    {R => {
      const Comp = () => {
        const scroll = useScrollSource();
        const x = R.useSharedValue(0);
        const style = R.useAnimatedStyle(() => ({transform: [{translateX: x.value}]}));
        return (
          <View testID="reanimated-signal-root">
            <R.default.View testID="reanimated-signal-rea" style={[box, style]} />
            <View testID="reanimated-signal-loom" style={{...box, opacity: scroll.y.interpolate([0, 200], [1, 0.2])}} />
            <ScrollView testID="reanimated-signal-scroll" style={{height: 160}} onScroll={scroll}>
              {Array.from({length: 20}, (_, i) => <Text key={i} style={{padding: 12}}>{i}</Text>)}
            </ScrollView>
            <Btn id="reanimated-signal-move" title="Move" onPress={() => (x.value = R.withTiming(80))} />
          </View>
        );
      };
      return <Comp />;
    }}
  </NeedsReanimated>
));

// ---- native values: operators ----------------------------------------------------------------------------------

// Each row: name, builder over the source's channel `v`, the value to set, and the documented result.
const OPERATORS = [
  ['interpolate', v => v.interpolate([0, 10], [0, 100]), 5, 50],
  ['interpolate-clamp', v => v.interpolate([0, 10], [0, 100], {extrapolate: 'clamp'}), 20, 100],
  ['interpolate-extend', v => v.interpolate([0, 10], [0, 100], {extrapolate: 'extend'}), 20, 200],
  ['interpolate-multi', v => v.interpolate([0, 5, 10], [0, 100, 50]), 7.5, 75],
  ['interpolate-easing', v => v.interpolate([0, 10], [0, 100], {easing: 'linear'}), 5, 50],
  ['add', v => v.add(3), 2, 5],
  ['subtract', v => v.subtract(3), 2, -1],
  ['multiply', v => v.multiply(3), 2, 6],
  ['divide', v => v.divide(2), 3, 1.5],
  ['divide-zero', v => v.divide(0), 3, null],
  ['mod', v => v.mod(3), 7, 1],
  ['mod-negative', v => v.mod(3), -1, 2],
  ['lerp', v => v.lerp(10, 20), 0.5, 15],
  ['loop', v => v.loop(1000), 1.25, 0.25],
  ['progress', v => v.progress(1000), 0.5, 0.5],
  ['progress-end', v => v.progress(1000), 2, 1],
  ['fade', v => v.fade(), 0.25, 0.75],
  ['fade-from', v => v.fade(2), 0.5, 1],
  ['min', v => v.min(3), 5, 3],
  ['max', v => v.max(3), 1, 3],
  ['clamp-high', v => v.clamp(0, 1), 5, 1],
  ['clamp-low', v => v.clamp(0, 1), -5, 0],
  ['is-above', v => v.isAbove(3), 5, true],
  ['is-above-not', v => v.isAbove(3), 1, false],
  ['is-below', v => v.isBelow(3), 1, true],
  ['is-between', v => v.isBetween(1, 3), 2, true],
  ['is-between-reversed', v => v.isBetween(3, 1), 2, true],
  ['and', v => v.isAbove(1).and(v.isBelow(5)), 3, true],
  ['or', v => v.isAbove(5).or(v.isBelow(1)), 0, true],
  ['not', v => v.isAbove(3).not(), 1, true],
  ['select-number', v => v.isAbove(0).select(10, 20), 1, 10],
  ['select-number-false', v => v.isAbove(0).select(10, 20), 0, 20],
  ['select-color', v => v.isAbove(0).select('#ff0000', '#0000ff'), 1, null],
  ['chain', v => v.add(1).multiply(2).clamp(0, 10), 3, 8],
  ['operand-signal', v => v.add(5), 1, 6],
  ['short-names', v => v.mul(2).sub(1).div(1), 3, 5],
];
function Operator({name, build, set, expected, index}) {
  const id = `operator-${name}`;
  const source = React.useMemo(() => createSource(`loom.rntester.op.${name}`, ['v']), [name]);
  const value = React.useMemo(() => safe(() => build(source.v), null), [source, build]);
  const [got, setGot] = React.useState('');
  const run = () => {
    safe(() => source.set('v', set));
    setTimeout(() => setGot(String(read(value))), 80);
  };
  const ok = expected === null ? 'unchecked' : String(got) === String(expected) || Math.abs(Number(got) - Number(expected)) < 1e-6 ? 'match' : got === '' ? 'pending' : 'mismatch';
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-target`} style={{width: 20, height: 20, backgroundColor: '#4a90d9', opacity: isNativeValue(value) ? 1 : 1}} />
      <T id={`${id}-native`}>{String(isNativeValue(value))}</T>
      <T id={`${id}-expected`}>{String(expected)}</T>
      <T id={`${id}-got`}>{got}</T>
      <T id={`${id}-result`}>{ok}</T>
      <Btn id={`${id}-run`} title={`set ${set}`} onPress={run} />
    </View>
  );
}
for (const [name, build, set, expected] of OPERATORS) add(`operator-${name}`, `native value operator ${name}`, () => <Operator name={name} build={build} set={set} expected={expected} />);

function Smoothing({kind}) {
  const source = React.useMemo(() => createSource(`loom.rntester.smooth.${kind}`, ['v']), [kind]);
  const smooth = React.useMemo(() => safe(() => (kind === 'timing' ? source.v.timing({duration: 200}) : source.v.spring({stiffness: 200, damping: 20, mass: 1})), null), [source, kind]);
  const [seen, setSeen] = React.useState('');
  return (
    <View testID={`smooth-${kind}-root`}>
      <View testID={`smooth-${kind}-target`} style={{...box, opacity: smooth ?? 1}} />
      <Btn id={`smooth-${kind}-set`} title="Set 1" onPress={() => { safe(() => source.set('v', 1)); setTimeout(() => setSeen(String(read(smooth))), 1200); }} />
      <Btn id={`smooth-${kind}-reset`} title="Set 0" onPress={() => safe(() => source.set('v', 0))} />
      <T id={`smooth-${kind}-settled`}>{seen}</T>
    </View>
  );
}
add('smoothing-timing', 'native value timing smooths to the target', () => <Smoothing kind="timing" />);
add('smoothing-spring', 'native value spring smooths to the target', () => <Smoothing kind="spring" />);
add('smoothing-spring-defaults', 'native value spring with its defaults', () => {
  const S = () => {
    const source = React.useMemo(() => createSource('loom.rntester.smooth.defaults', ['v']), []);
    const [seen, setSeen] = React.useState('');
    return (
      <View testID="smooth-defaults-root">
        <Btn id="smooth-defaults-set" title="Set 1" onPress={() => { safe(() => source.set('v', 1)); setTimeout(() => setSeen(String(read(safe(() => source.v.spring(), null)))), 1500); }} />
        <T id="smooth-defaults-settled">{seen}</T>
      </View>
    );
  };
  return <S />;
});
function ReadListen() {
  const source = React.useMemo(() => createSource('loom.rntester.readlisten', ['v']), []);
  const [events, setEvents] = React.useState([]);
  const sub = React.useRef(null);
  return (
    <View testID="readlisten-root">
      <Btn id="readlisten-listen" title="Listen" onPress={() => { sub.current = safe(() => source.v.addListener(v => setEvents(e => [...e, String(v)])), null); }} />
      <Btn id="readlisten-write" title="Write" onPress={() => safe(() => source.set('v', (read(source.v) || 0) + 1))} />
      <Btn id="readlisten-remove" title="Remove" onPress={() => sub.current?.remove()} />
      <T id="readlisten-events">{events.join(',')}</T>
      <T id="readlisten-get">{String(read(source.v))}</T>
    </View>
  );
}
add('read-and-listen', 'native value get and addListener', () => <ReadListen />);
add('condition-listener', 'a condition listener fires on each flip', () => {
  const C = () => {
    const source = React.useMemo(() => createSource('loom.rntester.condition', ['v']), []);
    const [flips, setFlips] = React.useState('');
    React.useEffect(() => { const s = safe(() => source.v.isAbove(5).addListener(v => setFlips(f => `${f}${v},`)), null); return () => s?.remove(); }, [source]);
    return (
      <View testID="condition-root">
        <Btn id="condition-up" title="Set 10" onPress={() => safe(() => source.set('v', 10))} />
        <Btn id="condition-down" title="Set 0" onPress={() => safe(() => source.set('v', 0))} />
        <T id="condition-flips">{flips}</T>
      </View>
    );
  };
  return <C />;
});

// ---- native values: sources -----------------------------------------------------------------------------------

function ScrollSourceCase({create}) {
  const scroll = create ? React.useMemo(() => createScrollSource(), []) : useScrollSource();
  const [text, setText] = React.useState('');
  return (
    <View testID={`source-scroll-${create ? 'create' : 'use'}-root`}>
      <View testID={`source-scroll-${create ? 'create' : 'use'}-target`} style={{...box, opacity: scroll.y.interpolate([0, 200], [1, 0.1]), transform: [{translateY: scroll.y.multiply(0.2)}]}} />
      <ScrollView testID={`source-scroll-${create ? 'create' : 'use'}-scroll`} style={{height: 200}} onScroll={scroll} scrollEventThrottle={16}>
        {Array.from({length: 40}, (_, i) => <Text key={i} style={{padding: 12}}>row {i}</Text>)}
      </ScrollView>
      <Btn id={`source-scroll-${create ? 'create' : 'use'}-read`} title="Read" onPress={() => setText(String(Math.round(Number(read(scroll.y)) || 0)))} />
      <T id={`source-scroll-${create ? 'create' : 'use'}-y`}>{text}</T>
    </View>
  );
}
add('source-scroll-use', 'useScrollSource', () => <ScrollSourceCase create={false} />);
add('source-scroll-create', 'createScrollSource', () => <ScrollSourceCase create />);
function ScrollHorizontal() {
  const scroll = useScrollSource();
  return (
    <View testID="source-scroll-x-root">
      <View testID="source-scroll-x-target" style={{...box, transform: [{translateX: scroll.x.multiply(0.3)}]}} />
      <ScrollView testID="source-scroll-x-scroll" horizontal style={{height: 60}} onScroll={scroll} scrollEventThrottle={16}>
        {Array.from({length: 30}, (_, i) => <Text key={i} style={{padding: 12}}>{i}</Text>)}
      </ScrollView>
    </View>
  );
}
add('source-scroll-x', 'scroll source, horizontal channel', () => <ScrollHorizontal />);

function PanCase({id, options, create}) {
  const pan = create ? React.useMemo(() => createPanSource(options), []) : usePanSource(options);
  const [text, setText] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-pad`} onTouchStart={pan} style={{height: 160, backgroundColor: '#eee'}}>
        <View testID={`${id}-target`} style={{...box, transform: [{translateX: pan.x}, {translateY: pan.y}], opacity: pan.active.select(0.6, 1)}} />
      </View>
      <Btn id={`${id}-read`} title="Read" onPress={() => setText(`${Math.round(Number(read(pan.x)) || 0)},${Math.round(Number(read(pan.y)) || 0)} active ${String(read(pan.active))} fingers ${String(read(pan.fingers))}`)} />
      <T id={`${id}-out`}>{text}</T>
    </View>
  );
}
add('source-pan-snap', 'usePanSource release snap', () => <PanCase id="source-pan-snap" options={{release: 'snap'}} />);
add('source-pan-stay', 'usePanSource release stay', () => <PanCase id="source-pan-stay" options={{release: 'stay'}} />);
add('source-pan-spring', 'usePanSource release spring', () => <PanCase id="source-pan-spring" options={{release: 'spring'}} />);
add('source-pan-config', 'usePanSource release stiffness, damping and mass', () => <PanCase id="source-pan-config" options={{release: {stiffness: 300, damping: 15, mass: 2}}} />);
add('source-pan-snap-points', 'usePanSource release snapX and snapY', () => <PanCase id="source-pan-snap-points" options={{release: {snapX: [0, 120], snapY: [0, 80]}}} />);
add('source-pan-default', 'usePanSource without options', () => <PanCase id="source-pan-default" />);
add('source-pan-create', 'createPanSource', () => <PanCase id="source-pan-create" create options={{release: 'stay'}} />);

function GestureCase({create, release}) {
  const id = `source-gesture-${create ? 'create' : 'use'}${release ? `-${release}` : ''}`;
  const g = create ? React.useMemo(() => createGestureSource(release ? {release} : undefined), []) : useGestureSource(release ? {release} : undefined);
  const [text, setText] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-pad`} onTouchStart={g} style={{height: 200, backgroundColor: '#eee', alignItems: 'center', justifyContent: 'center'}}>
        <View testID={`${id}-target`} style={{...box, transform: [{scale: g.scale}, {rotate: g.rotation.multiply(1).add(0)}]}} />
      </View>
      <Btn id={`${id}-read`} title="Read" onPress={() => setText(`scale ${String(read(g.scale))} fingers ${String(read(g.fingers))} pressed ${String(read(g.pressed))}`)} />
      <T id={`${id}-out`}>{text}</T>
    </View>
  );
}
add('source-gesture-use', 'useGestureSource', () => <GestureCase />);
add('source-gesture-stay', 'useGestureSource release stay', () => <GestureCase release="stay" />);
add('source-gesture-create', 'createGestureSource', () => <GestureCase create />);
function PointerCase({create}) {
  const id = `source-pointer-${create ? 'create' : 'use'}`;
  const p = create ? React.useMemo(() => createPointerSource(), []) : usePointerSource();
  const [text, setText] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-pad`} onPointerMove={p} style={{height: 120, backgroundColor: '#eee'}}>
        <View testID={`${id}-target`} style={{...box, width: 20, height: 20, transform: [{translateX: p.x}, {translateY: p.y}], opacity: p.inside.select(1, 0.3)}} />
      </View>
      <Btn id={`${id}-read`} title="Read" onPress={() => setText(`inside ${String(read(p.inside))}`)} />
      <T id={`${id}-out`}>{text}</T>
    </View>
  );
}
add('source-pointer-use', 'usePointerSource', () => <PointerCase />);
add('source-pointer-create', 'createPointerSource', () => <PointerCase create />);
add('source-combine-with', 'combining sources with .with()', () => {
  const C = () => {
    const pan = usePanSource();
    const gesture = useGestureSource();
    const [custom, setCustom] = React.useState(0);
    const handler = pan.with(gesture, () => setCustom(c => c + 1));
    return (
      <View testID="source-with-root">
        <View testID="source-with-pad" onTouchStart={handler} style={{height: 140, backgroundColor: '#eee'}}>
          <View style={{...box, transform: [{translateX: pan.x}, {scale: gesture.scale}]}} />
        </View>
        <T id="source-with-custom">{custom}</T>
      </View>
    );
  };
  return <C />;
});
function CustomSources() {
  const source = useSource('loom.rntester.custom', ['speed', 'angle']);
  const kind = React.useMemo(() => safe(() => defineSourceKind('loom.rntester.kind', {channels: ['level'], prop: 'loomKindSource'}), null), []);
  const kinded = kind ? kind.create() : null;
  const [out, setOut] = React.useState('');
  return (
    <View testID="source-custom-root">
      <View testID="source-custom-target" style={{...box, opacity: source.speed.multiply(0.5).add(0.2)}} />
      <Btn id="source-custom-set" title="Set" onPress={() => { safe(() => source.set({speed: 1, angle: 2})); setOut(`speed ${read(source.speed)} read ${safe(() => source.read('speed'))} angle ${safe(() => source.read(1))}`); }} />
      <Btn id="source-custom-settle" title="Settle to 0" onPress={() => safe(() => source.settle('speed', {to: 0, stiffness: 200, damping: 20}))} />
      <Btn id="source-custom-snap" title="Settle to snap" onPress={() => safe(() => source.settle('speed', {snap: [0, 1, 5], velocity: 3}))} />
      <Btn id="source-custom-halt" title="Halt" onPress={() => safe(() => source.halt('speed'))} />
      <T id="source-custom-out">{out}</T>
      <T id="source-custom-kind">{kind ? `${kind.name}:${kind.channels.join(',')}:${kind.prop}:${typeof kinded}` : 'n/a'}</T>
    </View>
  );
}
add('source-custom', 'createSource, useSource, settle, halt and defineSourceKind', () => <CustomSources />);
add('source-utilities', 'isNativeValue, toSpec and asProp', () => {
  const U = () => {
    const source = React.useMemo(() => createSource('loom.rntester.utils', ['v']), []);
    const v = source.v.multiply(2);
    const [out, setOut] = React.useState('');
    return (
      <View testID="source-utils-root">
        <Btn id="source-utils-run" title="Run" onPress={() => {
          let spec = 'throws';
          try { spec = JSON.stringify(toSpec(v)).slice(0, 40); } catch (e) { spec = 'throws'; }
          let plain = 'none';
          try { toSpec(3); } catch (e) { plain = 'TypeError'; }
          setOut(`native ${isNativeValue(v)} plain ${isNativeValue(3)} spec ${spec} plainSpec ${plain} asProp ${isNativeValue(asProp(v))}`);
        }} />
        <T id="source-utils-out">{out}</T>
      </View>
    );
  };
  return <U />;
});
function EnvCase({name}) {
  const value = useEnv(name);
  const [out, setOut] = React.useState('');
  return (
    <View testID={`env-${name}-root`}>
      <View testID={`env-${name}-target`} style={{...box, opacity: 1, height: value.add(20)}} />
      <Btn id={`env-${name}-read`} title="Read" onPress={() => setOut(String(read(value)))} />
      <T id={`env-${name}-out`}>{out}</T>
    </View>
  );
}
for (const name of ['safe-area-inset-top', 'safe-area-inset-right', 'safe-area-inset-bottom', 'safe-area-inset-left', 'keyboard-inset-height']) {
  add(`env-${name}`, `useEnv ${name}`, () => <EnvCase name={name} />);
}
add('keyboard-values', 'keyboard height and progress follow the keyboard', () => (
  <View testID="keyboard-root">
    <View testID="keyboard-target" style={{...box, transform: [{translateY: keyboard.height.multiply(-0.2)}], opacity: keyboard.progress.fade(1).add(0.2)}} />
    <TextInput testID="keyboard-input" placeholder="focus to show the keyboard" style={{borderWidth: 1, padding: 6}} />
  </View>
));
add('native-3d-transforms', 'native values in 3D transforms', () => {
  const D = () => {
    const pan = usePanSource({release: 'snap'});
    return (
      <View testID="transform3d-root">
        <View testID="transform3d-pad" onTouchStart={pan} style={{height: 160, backgroundColor: '#eee', alignItems: 'center', justifyContent: 'center'}}>
          <View testID="transform3d-target" style={{...box, transform: [{perspective: 600}, {rotateY: pan.x.multiply(0.5).add(0)}, {rotateX: pan.y.multiply(-0.5).add(0)}]}} />
        </View>
      </View>
    );
  };
  return <D />;
});
add('native-drives-layout', 'a native value drives a layout length and a color', () => {
  const L = () => {
    const scroll = useScrollSource();
    return (
      <View testID="drives-layout-root">
        <View testID="drives-layout-target" style={{height: scroll.y.interpolate([0, 200], [40, 120]), backgroundColor: scroll.y.interpolate([0, 200], ['#4a90d9', '#d94a4a']), width: 100, borderRadius: scroll.y.interpolate([0, 200], [0, 30])}} />
        <ScrollView testID="drives-layout-scroll" style={{height: 160}} onScroll={scroll} scrollEventThrottle={16}>
          {Array.from({length: 30}, (_, i) => <Text key={i} style={{padding: 12}}>{i}</Text>)}
        </ScrollView>
      </View>
    );
  };
  return <L />;
});
add('native-in-gesture-physics', 'release physics: stiffness, damping and mass differ', () => {
  const P = () => {
    const soft = usePanSource({release: {stiffness: 60, damping: 8, mass: 1}});
    const stiff = usePanSource({release: {stiffness: 400, damping: 40, mass: 1}});
    return (
      <View testID="physics-root">
        <View testID="physics-soft" onTouchStart={soft} style={{height: 80, backgroundColor: '#eee'}}><View style={{...box, transform: [{translateX: soft.x}]}} /></View>
        <View testID="physics-stiff" onTouchStart={stiff} style={{height: 80, backgroundColor: '#ddd', marginTop: 4}}><View style={{...box, transform: [{translateX: stiff.x}]}} /></View>
      </View>
    );
  };
  return <P />;
});

// ---- Animated twins of the transition cases, for the parity rule --------------------------------------------------------------
function AnimatedTwin({id, prop}) {
  const value = React.useRef(new Animated.Value(0)).current;
  const [on, setOn] = React.useState(false);
  const [done, setDone] = React.useState('');
  const range = {opacity: [1, 0.2], backgroundColor: ['#4a90d9', '#d94a4a'], translateX: [0, 80]}[prop];
  const out = value.interpolate({inputRange: [0, 1], outputRange: range});
  const style = prop === 'opacity' ? {opacity: out} : prop === 'backgroundColor' ? {backgroundColor: out} : {transform: [{translateX: out}]};
  return (
    <View testID={`${id}-root`}>
      <Animated.View testID={`${id}-target`} style={[box, style]} />
      <T id={`${id}-state`}>{on ? 'B' : 'A'}</T>
      <T id={`${id}-done`}>{done}</T>
      <Btn id={`${id}-toggle`} title="Toggle" onPress={() => { const next = !on; setOn(next); Animated.timing(value, {toValue: next ? 1 : 0, duration: 300, useNativeDriver: prop !== 'backgroundColor'}).start(r => setDone(`finished ${r.finished}`)); }} />
    </View>
  );
}
add('transition-opacity-twin', 'transition opacity, Animated twin', () => <AnimatedTwin id="transition-opacity-twin" prop="opacity" />);
add('transition-backgroundColor-twin', 'transition backgroundColor, Animated twin', () => <AnimatedTwin id="transition-backgroundColor-twin" prop="backgroundColor" />);
add('transition-transform-twin', 'transition transform, Animated twin', () => <AnimatedTwin id="transition-transform-twin" prop="translateX" />);

export default {
  moduleKey: 'LoomMotion',
  title: 'LOOM Motion',
  description: 'Style transitions, interaction states, view transitions, LayoutAnimation, Animated, Reanimated, native values and their sources.',
  category: 'Loom',
  examples,
};
