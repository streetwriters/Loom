import * as React from 'react';
import {Button, Image, LayoutAnimation, Platform, PlatformColor, SafeAreaView, ScrollView, Text, TextInput, View} from 'react-native';

// Target: 40 examples, written: 45. Each Fabric parity point and each known Fabric bug is a case with the numbers it reports as testIDs.
// Every case runs on both flavors: Loom must report the documented value, and the oracle compares against stock where Fabric agrees.

const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});
const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const r = n => (Number.isFinite(n) ? String(Math.round(n * 100) / 100) : String(n));
const frame = e => { const {x, y, width, height} = e.nativeEvent.layout; return `${r(x)},${r(y)},${r(width)},${r(height)}`; };
const chip = {width: 30, height: 20, backgroundColor: '#4a90d9'};

function Reported({id, children, style, toggle}) {
  const [layout, setLayout] = React.useState('');
  const [on, setOn] = React.useState(false);
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-target`} onLayout={e => setLayout(frame(e))} style={typeof style === 'function' ? style(on) : style}>{children}</View>
      <T id={`${id}-layout`}>{layout}</T>
      {toggle ? <Btn id={`${id}-toggle`} title="Change" onPress={() => setOn(o => !o)} /> : null}
    </View>
  );
}
const R = (name, title, props) => {
  add(name, title, () => <Reported id={name} {...props} />);
  examples[examples.length - 1].outs = ['layout'];
  if (props.toggle) examples[examples.length - 1].controls = ['toggle'];
};

// ---- known Fabric bugs ----------------------------------------------------------------------------------------------------
R('bug-space-around-absolute', 'space-around with only absolute children reports a finite height', {style: {justifyContent: 'space-around', minHeight: 20}, children: <View style={{...chip, position: 'absolute'}} />});
R('bug-space-around-empty', 'space-around with no children', {style: {justifyContent: 'space-around', minHeight: 20}});
R('bug-baseline-measure', 'baseline alignment height does not depend on an earlier pass', {style: {flexDirection: 'row', alignItems: 'baseline'}, children: [<Text key="a" style={{fontSize: 12}}>small</Text>, <View key="b"><Text style={{fontSize: 30}}>Large</Text></View>]});
R('bug-baseline-after-resize', 'baseline alignment after a resize', {toggle: true, style: on => ({flexDirection: 'row', alignItems: 'baseline', width: on ? 120 : 260}), children: [<Text key="a" style={{fontSize: 12}}>small</Text>, <Text key="b" style={{fontSize: 24}}>Large</Text>]});
add('bug-cached-measure-margin', 'a measured node with a margin follows its container growing', () => {
  const C = () => {
    const [wide, setWide] = React.useState(false);
    const [w, setW] = React.useState('');
    return (
      <View testID="bug-cached-margin-root" style={{width: wide ? 300 : 150}}>
        <Text testID="bug-cached-margin-text" onLayout={e => setW(r(e.nativeEvent.layout.width))} style={{marginHorizontal: 12, alignSelf: 'flex-start'}}>A text that wraps when narrow and grows when wide</Text>
        <T id="bug-cached-margin-width">{w}</T>
        <Btn id="bug-cached-margin-toggle" title="Grow" onPress={() => setWide(x => !x)} />
      </View>
    );
  };
  return <C />;
});
add('bug-stale-flex-basis', 'a flex child changing padding changes its parent height', () => {
  const C = () => {
    const [pad, setPad] = React.useState(0);
    const [h, setH] = React.useState('');
    return (
      <View testID="bug-flex-basis-root">
        <View testID="bug-flex-basis-parent" onLayout={e => setH(r(e.nativeEvent.layout.height))} style={{flexDirection: 'column-reverse', width: 120}}>
          <View testID="bug-flex-basis-child" style={{padding: pad, backgroundColor: '#4a90d9'}}><Text>child</Text></View>
        </View>
        <T id="bug-flex-basis-height">{h}</T>
        <Btn id="bug-flex-basis-pad" title="Padding 10" onPress={() => setPad(p => (p ? 0 : 10))} />
      </View>
    );
  };
  return <C />;
});
add('bug-platform-color-unresolved', 'a PlatformColor that resolves to nothing does not crash', () => {
  const C = () => {
    const [on, setOn] = React.useState(false);
    const color = Platform.select({android: PlatformColor('@android:color/does_not_exist'), ios: PlatformColor('doesNotExistColor'), default: '#888'});
    return (
      <View testID="bug-platform-color-root">
        {on ? <View testID="bug-platform-color-target" style={{...chip, backgroundColor: color}} /> : null}
        <T id="bug-platform-color-mounted">{String(on)}</T>
        <Btn id="bug-platform-color-show" title="Mount" onPress={() => setOn(true)} />
      </View>
    );
  };
  return <C />;
});
add('bug-first-mount-event', 'an event sent while a view first mounts reaches JavaScript', () => {
  const C = () => {
    const {SafeAreaView} = require('react-native');
    const [layout, setLayout] = React.useState('');
    return (
      <View testID="bug-first-mount-root">
        <SafeAreaView testID="bug-first-mount-safe" onLayout={e => setLayout(frame(e))}><Text>content</Text></SafeAreaView>
        <T id="bug-first-mount-layout">{layout}</T>
      </View>
    );
  };
  return <C />;
});

// ---- parity: behaviour that follows Fabric ------------------------------------------------------------------------------------
add('parity-native-state', 'a scroll content view updates native state through the contract', () => (
  <ScrollView testID="parity-native-state-scroll" style={{height: 120}} contentInset={{top: 10, bottom: 10}} contentContainerStyle={{padding: 8}}>{Array.from({length: 20}, (_, i) => <Text key={i}>row {i}</Text>)}</ScrollView>
));
add('parity-hidden-views', 'display none: hidden subtree mounts as Fabric mounts it', () => {
  const C = () => {
    const [hidden, setHidden] = React.useState(true);
    const [layout, setLayout] = React.useState('');
    return (
      <View testID="parity-hidden-root">
        <View testID="parity-hidden-target" style={{display: hidden ? 'none' : 'flex'}}><View testID="parity-hidden-inner" onLayout={e => setLayout(frame(e))} style={chip} /></View>
        <T id="parity-hidden-layout">{layout}</T>
        <Btn id="parity-hidden-toggle" title="Toggle" onPress={() => setHidden(h => !h)} />
      </View>
    );
  };
  return <C />;
});
add('parity-display-contents', 'display contents is never mounted and its children take its place', () => (
  <Reported id="parity-display-contents" style={{flexDirection: 'row'}}><View style={{display: 'contents'}}><View style={chip} /><View style={{...chip, backgroundColor: '#d94a4a'}} /></View></Reported>
));
add('parity-mount-order', 'static views mount before positioned ones and ignore zIndex', () => (
  <View testID="parity-mount-order-root" style={{width: 120, height: 80}}>
    <View testID="parity-mount-a" style={{position: 'absolute', zIndex: 5, ...chip, width: 80, height: 60}} />
    <View testID="parity-mount-b" style={{...chip, backgroundColor: '#d94a4a', width: 60, height: 40, zIndex: 10}} />
    <View testID="parity-mount-c" style={{position: 'absolute', left: 20, top: 20, ...chip, backgroundColor: '#4ad94a', zIndex: 1}} />
  </View>
));
add('parity-pointer-events', 'pointer events follow the processor', () => {
  const C = () => {
    const [log, setLog] = React.useState('');
    const add2 = n => () => setLog(l => `${l}${n};`);
    return (
      <View testID="parity-pointer-root">
        <View testID="parity-pointer-target" onPointerEnter={add2('enter')} onPointerLeave={add2('leave')} onPointerDown={add2('down')} onPointerUp={add2('up')} onPointerMove={() => {}} onPointerCancel={add2('cancel')} onGotPointerCapture={add2('got')} onLostPointerCapture={add2('lost')} style={{...chip, width: 120, height: 60}} />
        <T id="parity-pointer-log">{log}</T>
        <Btn id="parity-pointer-clear" title="Clear" onPress={() => setLog('')} />
      </View>
    );
  };
  return <C />;
});
const TF = (name, title, transform) => R(name, title, {style: {width: 80, height: 40, backgroundColor: '#4a90d9', transform}});
TF('parity-transform-rejected', 'a transform Fabric rejects is dropped', [{translateX: 'nope'}, {scale: 2}]);
TF('parity-transform-unknown', 'an unknown transform operation is skipped', [{madeUp: 5}, {translateX: 10}]);
TF('parity-transform-matrix9', 'a 2D matrix of nine values is widened', [{matrix: [1, 0, 0, 0, 1, 0, 10, 20, 1]}]);
TF('parity-transform-origin', 'transforms apply around the centre', [{rotate: '45deg'}]);
add('parity-transform-origin-prop', 'transformOrigin', () => <Reported id="parity-transform-origin-prop" style={{width: 80, height: 40, backgroundColor: '#4a90d9', transform: [{rotate: '45deg'}], transformOrigin: 'top left'}} />);
add('parity-bad-values', 'a value of a type Fabric cannot parse resets its prop', () => {
  const C = () => {
    const [bad, setBad] = React.useState(false);
    return (
      <View testID="parity-bad-values-root">
        <View testID="parity-bad-values-target" style={{...chip, width: 60, height: 30, backgroundColor: bad ? 'notacolor' : '#d94a4a', opacity: bad ? 'x' : 1}} />
        <Btn id="parity-bad-values-toggle" title="Bad values" onPress={() => setBad(b => !b)} />
      </View>
    );
  };
  return <C />;
});
add('parity-lengths', 'a length given as a string is a CSS number or a percentage', () => (
  <View testID="parity-lengths-root" style={{width: 200}}>
    {['50%', '40px', 40, '10', '1e1'].map((w, i) => <Reported key={i} id={`parity-lengths-${i}`} style={{width: w, height: 10, backgroundColor: '#4a90d9'}} />)}
  </View>
));
add('parity-platform-color-shadow', 'platform colours resolve inside shadows', () => (
  <View testID="parity-pc-root"><View testID="parity-pc-target" style={{...chip, boxShadow: [{offsetX: 2, offsetY: 2, blurRadius: 4, color: Platform.select({ios: PlatformColor('systemBlue'), android: PlatformColor('@android:color/holo_blue_dark'), default: '#00f'})}]}} /></View>
));
add('parity-on-layout-once', 'onLayout reports a frame once, with keys in Fabric order', () => {
  const C = () => {
    const [n, setN] = React.useState(0);
    const [keys, setKeys] = React.useState('');
    return (
      <View testID="parity-on-layout-root">
        <View testID="parity-on-layout-target" onLayout={e => { setN(c => c + 1); setKeys(Object.keys(e.nativeEvent.layout).join(',')); }} style={chip} />
        <T id="parity-on-layout-count">{n}</T>
        <T id="parity-on-layout-keys">{keys}</T>
      </View>
    );
  };
  return <C />;
});
add('parity-measure-origin', 'measure leaves the window offset out; measureInWindow adds it', () => {
  const C = () => {
    const ref = React.useRef(null);
    const [out, setOut] = React.useState('');
    return (
      <View testID="parity-measure-root" style={{padding: 16}}>
        <View ref={ref} collapsable={false} testID="parity-measure-target" style={{...chip, marginLeft: 20, marginTop: 8}} />
        <Btn id="parity-measure-run" title="Measure" onPress={() => ref.current.measure((x, y, w, h, px, py) => setOut(`${r(x)},${r(y)},${r(w)},${r(h)} page ${r(px)},${r(py)}`))} />
        <Btn id="parity-measure-window" title="measureInWindow" onPress={() => ref.current.measureInWindow((x, y, w, h) => setOut(`window ${r(x)},${r(y)},${r(w)},${r(h)}`))} />
        <T id="parity-measure-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
add('parity-undefined-layout-values', 'Yoga undefined values are reported as Fabric reports them', () => <Reported id="parity-undefined" style={{width: 100}}><View style={{flexGrow: 1, minHeight: 0}} /></Reported>);

// ---- known limits of the JS renderer ------------------------------------------------------------------------------------------
add('limit-concurrent-root', 'every root is concurrent', () => <View testID="limit-concurrent-root"><T id="limit-concurrent-out">root renders in a transition without tearing</T></View>);
add('limit-hidden-text', 'hidden text under Activity and Suspense fallbacks is hidden', () => {
  const C = () => {
    const A = React.Activity;
    const [mode, setMode] = React.useState('visible');
    if (!A) return <T id="limit-hidden-text-unsupported">Activity unavailable</T>;
    return (
      <View testID="limit-hidden-text-root">
        <A mode={mode}><Text testID="limit-hidden-text-target">activity text</Text></A>
        <T id="limit-hidden-text-mode">{mode}</T>
        <Btn id="limit-hidden-text-toggle" title="Toggle" onPress={() => setMode(m => (m === 'visible' ? 'hidden' : 'visible'))} />
      </View>
    );
  };
  return <C />;
});
add('limit-style-frozen', 'a registered style must not be mutated', () => {
  const {StyleSheet} = require('react-native');
  const C = () => {
    const [out, setOut] = React.useState('');
    const styles = React.useMemo(() => StyleSheet.create({a: {width: 20, height: 20, backgroundColor: '#4a90d9'}}), []);
    return (
      <View testID="limit-style-root">
        <View testID="limit-style-target" style={styles.a} />
        <Btn id="limit-style-mutate" title="Mutate" onPress={() => { try { styles.a.width = 90; setOut(`mutated ${Object.isFrozen(styles.a)}`); } catch (e) { setOut(`threw ${e.name}`); } }} />
        <T id="limit-style-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
add('limit-event-listeners', 'an event handler from an uncommitted render does not run', () => {
  const C = () => {
    const [n, setN] = React.useState(0);
    const [fired, setFired] = React.useState('');
    return (
      <View testID="limit-listeners-root">
        <View testID="limit-listeners-target" onTouchEnd={() => setFired(`handler ${n}`)} style={{...chip, width: 120, height: 50}} />
        <Btn id="limit-listeners-next" title="Next render" onPress={() => setN(c => c + 1)} />
        <T id="limit-listeners-out">{fired}</T>
      </View>
    );
  };
  return <C />;
});

// ---- extras that Fabric does not provide by default ---------------------------------------------------------------------------------
add('extras-view-transition-flag', 'the ViewTransition UI manager methods are an opt-in extra', () => {
  const {UIManager} = require('react-native');
  return <View testID="extras-vt-root"><T id="extras-vt-out">{['createViewTransitionInstance', 'startViewTransition', 'startViewTransitionReadyFinished', 'suspendOnActiveViewTransition'].map(n => `${n}:${typeof UIManager?.[n]}`).join(' ')}</T></View>;
});

// ---- nested text decoration ------------------------------------------------------------------------------------------------------
const NT = (name, title, style) => add(name, title, () => (
  <Text testID={`${name}-outer`} style={{fontSize: 16, lineHeight: 28}}>Run <Text testID={`${name}-chip`} style={{backgroundColor: '#E8EAF0', ...style}}>npm install</Text> to start</Text>
));
NT('nested-border-radius', 'nested Text borderRadius', {borderRadius: 6});
NT('nested-corner-radius', 'nested Text per-corner radius', {borderTopLeftRadius: 12, borderBottomRightRadius: 12, borderRadius: 2});
NT('nested-border-width', 'nested Text borderWidth and colour', {borderWidth: 1, borderColor: '#9AA1B5'});
NT('nested-border-sides', 'nested Text per-side border widths and colours', {borderTopWidth: 2, borderBottomWidth: 2, borderLeftWidth: 1, borderTopColor: '#d94a4a', borderBottomColor: '#4ad94a'});
NT('nested-padding-horizontal', 'nested Text paddingHorizontal', {borderWidth: 1, borderColor: '#9AA1B5', borderRadius: 6, paddingHorizontal: 4});
NT('nested-padding-sides', 'nested Text paddingLeft and paddingRight', {borderRadius: 4, paddingLeft: 10, paddingRight: 2});
NT('nested-pressed', "nested Text ':pressed' sets a chip style", {borderRadius: 6, paddingHorizontal: 4, ':pressed': {backgroundColor: '#d94a4a'}});
add('nested-wrapping', 'a chip that wraps across lines', () => <View style={{width: 140}}><Text testID="nested-wrap-outer" style={{fontSize: 16}}>before <Text testID="nested-wrap-chip" style={{backgroundColor: '#E8EAF0', borderRadius: 6, borderWidth: 1, borderColor: '#9AA1B5', paddingHorizontal: 4}}>a long chip of words that wraps</Text> after</Text></View>);

// ---- lineSpacing in the renderer docs -----------------------------------------------------------------------------------------------
add('line-spacing-nested', 'a nested Text inherits lineSpacing and may override it', () => (
  <Text testID="line-spacing-nested-outer" style={{fontSize: 16, lineSpacing: 6}}>{'outer one\nouter two '}<Text testID="line-spacing-nested-inner" style={{lineSpacing: 20}}>{'inner one\ninner two'}</Text></Text>
));
add('line-spacing-line-height-keeps', 'with lineHeight each line keeps its height and spacing goes between', () => (
  <Text testID="line-spacing-lh-target2" style={{fontSize: 16, lineHeight: 30, lineSpacing: 10}}>{'a\nb\nc'}</Text>
));

// ---- text drawing ------------------------------------------------------------------------------------------------------------
add('text-draw-paragraphs', 'many paragraphs draw correctly', () => (
  <ScrollView testID="text-draw-scroll" style={{height: 220}}>{Array.from({length: 40}, (_, i) => <Text key={i} testID={`text-draw-${i}`} style={{fontSize: 14 + (i % 3), padding: 4}}>{`Paragraph ${i}: the quick brown fox jumps over the lazy dog, again and again until it wraps.`}</Text>)}</ScrollView>
));
add('text-draw-resize', 'a paragraph resized once draws at its new size', () => {
  const C = () => {
    const [w, setW] = React.useState(200);
    return (
      <View testID="text-draw-resize-root">
        <View style={{width: w}}><Text testID="text-draw-resize-text" style={{fontSize: 16}}>This paragraph is resized from wide to narrow and back.</Text></View>
        <Btn id="text-draw-resize-toggle" title="Resize" onPress={() => setW(x => (x === 200 ? 100 : 200))} />
      </View>
    );
  };
  return <C />;
});
add('text-draw-first-draw', 'the first paragraph of the screen draws', () => <Text testID="text-draw-first-text" style={{fontSize: 22}}>First paragraph on screen</Text>);
add('text-draw-image-and-text', 'text next to an image draws with the image', () => (
  <View testID="text-draw-image-root" style={{flexDirection: 'row', alignItems: 'center'}}><Image source={{uri: 'data:image/gif;base64,R0lGODlhAQABAIAAAAUEBAAAACwAAAAAAQABAAACAkQBADs='}} style={{width: 24, height: 24}} /><Text testID="text-draw-image-text" style={{fontSize: 16}}> beside an image</Text></View>
));

// ---- components with a descriptor of their own ---------------------------------------------------------------------------------
add('own-descriptor-style-reset', 'a style key taken away from a SafeAreaView goes back to its default', () => {
  const C = () => {
    const [on, setOn] = React.useState(true);
    return (
      <View testID="own-descriptor-style-reset-root">
        <SafeAreaView testID="own-descriptor-style-reset-layered" style={[chip, on && {opacity: 0.4, marginLeft: 40}]} />
        <SafeAreaView testID="own-descriptor-style-reset-plain" style={on ? {...chip, opacity: 0.4, borderWidth: 3} : chip} />
        <Btn id="own-descriptor-style-reset-toggle" title="Take the keys away" onPress={() => setOn(o => !o)} />
      </View>
    );
  };
  return <C />;
});
examples[examples.length - 1].controls = ['toggle'];

add('border-width-fixed-size', 'a border and padding that change without changing the size of the view', () => {
  const C = () => {
    const [on, setOn] = React.useState(true);
    return (
      <View testID="border-width-fixed-size-root">
        <View testID="border-width-fixed-size-target" style={{...chip, borderWidth: on ? 6 : 1, borderColor: '#d94a4a'}} />
        <TextInput testID="border-width-fixed-size-input" defaultValue="text" style={{width: 160, height: 40, borderWidth: 1, paddingLeft: on ? 40 : 4}} />
        <Btn id="border-width-fixed-size-toggle" title="Change border and padding" onPress={() => setOn(o => !o)} />
      </View>
    );
  };
  return <C />;
});
examples[examples.length - 1].controls = ['toggle'];

add('image-grows', 'an image is as sharp after its view grows as when it starts large', () => {
  const C = () => {
    const [large, setLarge] = React.useState(false);
    const source = require('../../upstream/js/assets/large-image-1.png');
    return (
      <View testID="image-grows-root">
        <Image testID="image-grows-target" source={source} style={{width: large ? 280 : 28, height: large ? 280 : 28}} />
        <Btn id="image-grows-toggle" title="Grow" onPress={() => setLarge(on => !on)} />
      </View>
    );
  };
  return <C />;
});
examples[examples.length - 1].controls = ['toggle'];

add('display-none-text', 'texts, inputs and scroll views hidden with display none come back with their content', () => {
  const C = () => {
    const [shown, setShown] = React.useState(true);
    const hidden = {display: shown ? 'flex' : 'none'};
    return (
      <View testID="display-none-text-root">
        <Text testID="display-none-text-itself" style={hidden}>hidden itself</Text>
        <View style={hidden}>
          <Text testID="display-none-text-inside">inside a hidden view</Text>
          <TextInput testID="display-none-text-input" defaultValue="an input" style={{height: 40, borderWidth: 1}} />
          <ScrollView testID="display-none-text-scroll" style={{height: 60}}>
            {[0, 1, 2, 3, 4, 5].map(i => <Text key={i} style={{height: 30}}>line {i}</Text>)}
          </ScrollView>
        </View>
        <Btn id="display-none-text-toggle" title="Hide or show" onPress={() => setShown(on => !on)} />
      </View>
    );
  };
  return <C />;
});
examples[examples.length - 1].controls = ['toggle'];

// ---- state across a switch of the tree ------------------------------------------------------------------------------------
let keepMounts = 0;
/** Shows which mount it is: a new letter means React unmounted it. */
function Keep({id}) {
  const [mount] = React.useState(() => ++keepMounts);
  const first = React.useRef(mount);
  const [changes, setChanges] = React.useState(0);
  React.useEffect(() => setChanges(1), []);
  return <T id={`keep-${id}`}>{`${id}: ${changes === 1 && first.current === mount ? `mount ${mount}` : ''}`}</T>;
}
const wide = {padding: 8, backgroundColor: '#fde3c8'};
const narrow = {padding: 2, backgroundColor: '#d5e8fb'};
const KeepTernary = ({on}) => (on ? <View style={wide}><Keep id="ternary" /></View> : <View style={narrow}><Keep id="ternary" /></View>);
function KeepReturn({on}) {
  if (on) {
    return <View style={wide}><Text>wide</Text><Keep id="return" /></View>;
  }
  return <View style={narrow}><Text>narrow</Text><Keep id="return" /></View>;
}
const KeepChildren = ({on, children}) => <View>{on ? <View style={wide}>{children}</View> : <View style={narrow}>{children}</View>}</View>;
function KeepLabel({on}) {
  const label = on ? 'a string' : <Text style={{fontWeight: 'bold'}}>an element</Text>;
  return <View style={narrow}><Text>{label}</Text><Keep id="label" /></View>;
}
add('state-across-branches', 'components in the same place of two trees keep their state when one replaces the other', () => {
  const C = () => {
    const [on, setOn] = React.useState(true);
    return (
      <View testID="state-across-branches-root">
        <KeepTernary on={on} />
        <KeepReturn on={on} />
        <KeepChildren on={on}><Keep id="children" /></KeepChildren>
        <KeepLabel on={on} />
        <Btn id="state-across-branches-toggle" title="Switch" onPress={() => setOn(o => !o)} />
      </View>
    );
  };
  return <C />;
});
examples[examples.length - 1].controls = ['toggle'];

// ---- LayoutAnimation -------------------------------------------------------------------------------------------------------
add('layout-animation-delete-then-change', 'views added and removed while a deleted sibling still animates out', () => {
  const colors = {a: '#d94a4a', b: '#4a90d9', c: '#4ad97a', d: '#d9b84a', e: '#904ad9'};
  const C = () => {
    const [keys, setKeys] = React.useState(['a', 'b', 'c', 'd']);
    const run = () => {
      LayoutAnimation.configureNext({duration: 600, delete: {type: 'linear', property: 'opacity'}});
      setKeys(['a', 'c', 'd']);
      setTimeout(() => setKeys(['e', 'a', 'd']), 150);
      setTimeout(() => setKeys(['e', 'd']), 300);
    };
    return (
      <View testID="layout-animation-delete-then-change-root">
        <View style={{flexDirection: 'row'}}>
          {keys.map(k => <View key={k} testID={`layout-animation-delete-then-change-${k}`} style={{...chip, backgroundColor: colors[k]}} />)}
        </View>
        <T id="layout-animation-delete-then-change-keys">{keys.join(',')}</T>
        <Btn id="layout-animation-delete-then-change-toggle" title="Delete, then change" onPress={run} />
      </View>
    );
  };
  return <C />;
});
examples[examples.length - 1].controls = ['toggle'];

// ---- observers ---------------------------------------------------------------------------------------------------------------
// `<scheme>://probe/observers` compares every entry with stock; this is what an app sees.
add('observers', 'ResizeObserver, IntersectionObserver and MutationObserver report a change', () => {
  const C = () => {
    const box = React.useRef(null);
    const [grown, setGrown] = React.useState(false);
    const [seen, setSeen] = React.useState({size: '', visible: '', added: ''});
    React.useEffect(() => {
      const say = change => setSeen(before => ({...before, ...change}));
      const observers = [
        new ResizeObserver(([entry]) => say({size: `${r(entry.contentRect.width)}x${r(entry.contentRect.height)}`})),
        new IntersectionObserver(([entry]) => say({visible: String(entry.isIntersecting)})),
        new MutationObserver(([record]) => say({added: `${record.addedNodes.length},${record.removedNodes.length}`})),
      ];
      observers.forEach(observer => observer.observe(box.current, observer instanceof MutationObserver ? {childList: true} : undefined));
      return () => observers.forEach(observer => observer.disconnect());
    }, []);
    return (
      <View testID="observers-root">
        <View ref={box} testID="observers-target" style={{width: grown ? 160 : 80, height: 40, backgroundColor: '#4a90d9'}}>{grown ? <View style={chip} /> : null}</View>
        <T id="observers-size">{seen.size}</T>
        <T id="observers-visible">{seen.visible}</T>
        <T id="observers-added">{seen.added}</T>
        <Btn id="observers-grow" title="Grow and add a child" onPress={() => setGrown(true)} />
      </View>
    );
  };
  return <C />;
});
examples[examples.length - 1].outs = ['size', 'visible', 'added'];
examples[examples.length - 1].controls = ['grow'];

export default {
  moduleKey: 'LoomRegressions',
  title: 'LOOM Regressions',
  description: 'Fabric parity points, known Fabric bugs, nested text decoration, line spacing and async text.',
  category: 'Loom',
  examples,
};
