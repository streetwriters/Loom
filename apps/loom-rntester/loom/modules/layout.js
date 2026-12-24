import * as React from 'react';
import {Button, I18nManager, Image, Keyboard, ScrollView, Switch, Text, TextInput, View} from 'react-native';
import {measureText, useEnv, useLayout, useLoomComputed, useLoomSignal} from 'react-native-loom';

// Target: 110 examples, written: 106 (RNTester's TextExample and TextInputExample have about 80; layout adds when, units, env and measureText).
// Stock builds resolve react-native-loom to inert code: a Loom-only style key is ignored, so each case still renders and reports the value it read.

const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});
const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const attempt = (fn, fallback) => {
  try {
    return fn();
  } catch (e) {
    return fallback;
  }
};
const fill = {backgroundColor: '#4a90d9'};

// A resizable parent shows the size the child reads: the parent's content width, and the child's measured frame.
function Sized({id, child, widths = [300, 150, 520], height = 120, parentStyle}) {
  const [i, setI] = React.useState(0);
  const [layout, setLayout] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-parent`} style={[{width: widths[i], height, backgroundColor: '#eee'}, parentStyle]}>
        {child(e => setLayout(`${Math.round(e.nativeEvent.layout.width)}x${Math.round(e.nativeEvent.layout.height)}`))}
      </View>
      <T id={`${id}-parent-width`}>{widths[i]}</T>
      <T id={`${id}-layout`}>{layout}</T>
      <Btn id={`${id}-next`} title="Resize parent" onPress={() => setI(x => (x + 1) % widths.length)} />
    </View>
  );
}

// ---- when ---------------------------------------------------------------------------------------------------------
const W = (name, title, when, base = {}, widths) => add(name, title, () => (
  <Sized id={name} widths={widths} child={onLayout => <View testID={`${name}-target`} onLayout={onLayout} style={{...fill, ...base, when}}><Text>{name}</Text></View>} />
));
W('when-max-width', 'when maxWidth', [{maxWidth: 400, style: {flexDirection: 'column', height: 90}}], {flexDirection: 'row', height: 40});
W('when-min-width', 'when minWidth', [{minWidth: 400, style: {padding: 32}}], {padding: 4});
W('when-max-height', 'when maxHeight', [{maxHeight: 100, style: {backgroundColor: '#d94a4a'}}], {}, [300]);
W('when-min-height', 'when minHeight', [{minHeight: 100, style: {backgroundColor: '#d94a4a'}}], {}, [300]);
W('when-range', 'when with minWidth and maxWidth together', [{minWidth: 200, maxWidth: 350, style: {backgroundColor: '#4ad94a'}}], {});
W('when-later-wins', 'when: a later entry wins for the same key', [{maxWidth: 400, style: {height: 50}}, {maxWidth: 200, style: {height: 90}}], {height: 20});
W('when-reset', 'when: a key goes back to the view value when no entry sets it', [{maxWidth: 200, style: {opacity: 0.3}}], {opacity: 1});
W('when-layout-key', 'when sets layout keys', [{maxWidth: 200, style: {marginLeft: 40, width: 80}}], {marginLeft: 0, width: 120});
W('when-stylesheet', 'when style takes a style array', [{maxWidth: 200, style: [{height: 70}, {backgroundColor: '#d9a84a'}]}], {height: 30});
add('when-first-frame', 'when is right on the first frame', () => {
  const [mounted, setMounted] = React.useState(true);
  const [seen, setSeen] = React.useState('');
  return (
    <View testID="when-first-root">
      <View style={{width: 150}}>
        {mounted ? <View testID="when-first-target" onLayout={e => setSeen(String(Math.round(e.nativeEvent.layout.height)))} style={{...fill, height: 20, when: [{maxWidth: 200, style: {height: 80}}]}} /> : null}
      </View>
      <T id="when-first-height">{seen}</T>
      <Btn id="when-first-remount" title="Remount" onPress={() => { setMounted(false); setTimeout(() => setMounted(true), 50); }} />
    </View>
  );
});
add('when-text-image', 'when on Text and Image', () => (
  <View testID="when-text-image-root" style={{width: 180}}>
    <Text testID="when-text-target" style={{fontSize: 14, when: [{maxWidth: 200, style: {fontSize: 24, color: '#d94a4a'}}]}}>Text by space</Text>
    <Image testID="when-image-target" source={{uri: 'data:image/gif;base64,R0lGODlhAQABAIAAAAUEBAAAACwAAAAAAQABAAACAkQBADs='}} style={{width: 20, height: 20, when: [{maxWidth: 200, style: {width: 80, height: 40}}]}} />
  </View>
));
add('when-transition', 'when combined with transition', () => (
  <Sized id="when-transition" child={onLayout => <View testID="when-transition-target" onLayout={onLayout} style={{...fill, height: 30, transition: 300, when: [{maxWidth: 200, style: {height: 90, backgroundColor: '#d94a4a'}}]}} />} />
));
add('when-color-scheme', 'when colorScheme', () => <View testID="when-color-scheme-target" style={{...fill, height: 40, when: [{colorScheme: 'dark', style: {backgroundColor: '#111'}}, {colorScheme: 'light', style: {backgroundColor: '#f6f6f6'}}]}} />);
add('when-reduce-motion', 'when reduceMotion', () => <View testID="when-reduce-motion-target" style={{...fill, height: 40, transition: 400, when: [{reduceMotion: true, style: {transition: 0}}]}} />);
add('when-mistakes', 'when with invalid entries is ignored and logged in development', () => (
  <View testID="when-mistakes-root" style={{width: 200}}>
    <View testID="when-mistakes-target" style={{...fill, height: 30, when: [{maxWidth: 'wide', style: {height: 90}}, {maxWidth: 400}, {maxWidth: 400, style: {height: 50}}]}} />
  </View>
));
add('when-nested', 'when inside when parents', () => (
  <View style={{width: 300}}>
    <View style={{width: '60%', when: [{maxWidth: 200, style: {backgroundColor: '#fdd'}}]}}>
      <View testID="when-nested-target" style={{...fill, height: 30, when: [{maxWidth: 180, style: {height: 70}}]}} />
    </View>
  </View>
));
add('when-in-list', 'when in scrolling rows', () => (
  <ScrollView testID="when-in-list-scroll" style={{height: 200, width: 220}}>
    {Array.from({length: 10}, (_, i) => <View key={i} testID={`when-in-list-row-${i}`} style={{height: 30, margin: 2, backgroundColor: '#ccd', when: [{maxWidth: 250, style: {height: 50}}]}} />)}
  </ScrollView>
));

// ---- useLayout --------------------------------------------------------------------------------------------------------
function UseLayoutCase() {
  const [layout, onLayout] = useLayout();
  const label = useLoomComputed(() => `${Math.round(layout.value.width)} pt wide`);
  const [wide, setWide] = React.useState(false);
  const renders = React.useRef(0);
  renders.current += 1;
  return (
    <View testID="use-layout-root">
      <View testID="use-layout-target" onLayout={onLayout} style={{...fill, width: wide ? 260 : 140, height: 40}}>
        <Text>{label}</Text>
      </View>
      <T id="use-layout-renders">{renders.current}</T>
      <Btn id="use-layout-toggle" title="Resize" onPress={() => setWide(w => !w)} />
    </View>
  );
}
add('use-layout', 'useLayout updates the label without a render', () => <UseLayoutCase />);
add('use-layout-zero', 'useLayout is zeros until the first layout', () => {
  const C = () => {
    const [layout] = useLayout();
    return <T id="use-layout-zero-value">{`${layout.value.width},${layout.value.height}`}</T>;
  };
  return <C />;
});
add('use-layout-position', 'useLayout x, y, width and height', () => {
  const C = () => {
    const [layout, onLayout] = useLayout();
    const text = useLoomComputed(() => `${Math.round(layout.value.x)},${Math.round(layout.value.y)} ${Math.round(layout.value.width)}x${Math.round(layout.value.height)}`);
    return (
      <View testID="use-layout-position-root">
        <View style={{marginLeft: 20, marginTop: 10}}><View testID="use-layout-position-target" onLayout={onLayout} style={{...fill, width: 90, height: 30}} /></View>
        <Text testID="use-layout-position-value">{text}</Text>
      </View>
    );
  };
  return <C />;
});

// ---- units and env ------------------------------------------------------------------------------------------------------
const U = (name, title, style, note) => add(name, title, () => (
  <View testID={`${name}-root`} style={{width: 300}}>
    <View style={{width: 240, height: 60, backgroundColor: '#eee'}}>
      <View testID={`${name}-target`} style={{...fill, height: 20, ...style}} onLayout={() => {}} />
    </View>
    {note ? <Text style={{fontSize: 11}}>{note}</Text> : null}
  </View>
));
for (const unit of ['vw', 'vh', 'vmin', 'vmax']) U(`unit-${unit}`, `unit ${unit}`, {width: `50${unit}`}, `width: 50${unit}`);
U('unit-px', 'unit px', {width: '120px'});
U('unit-calc', 'calc with vh', {width: 'calc(100vw - 120)'});
U('unit-calc-multiply', 'calc multiply and divide', {width: 'calc(10 * 8 + 80 / 2)'});
U('unit-calc-spaces', 'calc: + and - need spaces', {width: 'calc(200 - 20)'});
U('unit-min', 'min()', {width: 'min(200, 50vw)'});
U('unit-max', 'max()', {width: 'max(100, 10vw)'});
U('unit-clamp', 'clamp()', {width: 'clamp(100, 80%, 200)'});
U('unit-clamp-percent', 'clamp with a percentage in the middle', {width: 'clamp(60, 50%, 150)'});
U('unit-percent-min', 'min of a percentage and a length', {width: 'min(100%, 180)'});
U('unit-height', 'height with a unit', {height: 'calc(10vh - 4)'});
U('unit-margin', 'margins with units', {width: 100, marginLeft: '10vw', marginTop: 'calc(2vh)'});
U('unit-padding', 'padding with units', {width: 100, padding: '2vw'});
U('unit-position', 'top and left with units', {width: 40, position: 'absolute', top: '5vh', left: '10vw'});
U('unit-gap', 'gap with a unit', {width: 100, gap: '2vw'});
U('unit-flex-basis', 'flexBasis with a unit', {flexBasis: '40vw'});
U('unit-min-max', 'minWidth and maxWidth with units', {width: '90vw', maxWidth: '40vw', minWidth: 20});
U('unit-calc-percent-refused', 'calc with a percentage is refused', {width: 'calc(50% - 10)'}, 'refused: the width is left unset');
U('unit-bad-unit', 'a bad unit is logged and left unset', {width: '10vq'}, 'width: 10vq');
U('unit-bad-clamp', 'clamp with two arguments is logged and left unset', {width: 'clamp(1, 2)'}, 'width: clamp(1, 2)');
for (const side of ['top', 'right', 'bottom', 'left']) U(`env-safe-area-${side}`, `env safe-area-inset-${side}`, side === 'left' || side === 'right' ? {width: 100, [side === 'left' ? 'marginLeft' : 'marginRight']: `env(safe-area-inset-${side})`} : {width: 100, [side === 'top' ? 'marginTop' : 'marginBottom']: `env(safe-area-inset-${side})`});
function KeyboardEnv() {
  return (
    <ScrollView testID="env-keyboard-scroll" style={{height: 320}} keyboardShouldPersistTaps="handled">
      <View style={{height: 200, backgroundColor: '#eee'}} />
      <View testID="env-keyboard-bar" style={{paddingBottom: 'max(env(keyboard-inset-height), env(safe-area-inset-bottom))', backgroundColor: '#ddf'}}>
        <TextInput testID="env-keyboard-input" placeholder="focus to open the keyboard" style={{borderWidth: 1, padding: 8, margin: 8}} />
      </View>
      <Btn id="env-keyboard-dismiss" title="Dismiss" onPress={() => Keyboard.dismiss()} />
    </ScrollView>
  );
}
add('env-keyboard-inset', 'env keyboard-inset-height makes room for the keyboard', () => <KeyboardEnv />);
add('env-keyboard-scroll-into-view', 'a ScrollView scrolls the focused input into view', () => (
  <ScrollView testID="env-keyboard-scroll2" style={{height: 260, paddingBottom: 'env(keyboard-inset-height)'}}>
    {Array.from({length: 12}, (_, i) => <TextInput key={i} testID={`env-keyboard-field-${i}`} placeholder={`field ${i}`} style={{borderWidth: 1, margin: 4, padding: 6}} />)}
  </ScrollView>
));
function UseEnvCase({name}) {
  const value = useEnv(name);
  const [out, setOut] = React.useState('');
  return (
    <View testID={`use-env-${name}-root`}>
      <View testID={`use-env-${name}-target`} style={{...fill, width: 60, height: 20, transform: [{translateY: value.multiply(0.5)}]}} />
      <Btn id={`use-env-${name}-read`} title="Read" onPress={() => setOut(String(attempt(() => value.get(), 'n/a')))} />
      <T id={`use-env-${name}-out`}>{out}</T>
    </View>
  );
}
for (const name of ['safe-area-inset-top', 'safe-area-inset-bottom']) add(`use-env-${name}`, `useEnv ${name} in a transform`, () => <UseEnvCase name={name} />);
add('units-rotate', 'units follow a window size change', () => (
  <View testID="units-rotate-root"><View testID="units-rotate-target" style={{...fill, width: '50vw', height: '10vh'}} /><Text>Rotate the device to change vw and vh.</Text></View>
));

// ---- measureText ------------------------------------------------------------------------------------------------------
function Measure({id, text, style, options, expect}) {
  const [out, setOut] = React.useState('');
  const [mounted, setMounted] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      <Text testID={`${id}-text`} style={[style, options?.width ? {width: options.width} : null]} numberOfLines={options?.numberOfLines} onLayout={e => setMounted(`${Math.round(e.nativeEvent.layout.width)}x${Math.round(e.nativeEvent.layout.height)}`)}>{text}</Text>
      <Btn id={`${id}-run`} title="Measure" onPress={() => { try { const m = measureText(text, style, options); setOut(`${Math.round(m.width)}x${Math.round(m.height)} ${m.truncated}`); } catch (e) { setOut(`${e.name}: ${String(e.message).slice(0, 70)}`); } }} />
      <T id={`${id}-measured`}>{out}</T>
      <T id={`${id}-mounted`}>{mounted}</T>
      {expect ? <T id={`${id}-expect`}>{expect}</T> : null}
    </View>
  );
}
const M = (name, title, text, style, options, expect) => add(name, title, () => <Measure id={name} text={text} style={style} options={options} expect={expect} />);
M('measure-single', 'measureText one line', 'Hello world', {fontSize: 16});
M('measure-wrap', 'measureText wrapped at a width', 'The quick brown fox jumps over the lazy dog', {fontSize: 16}, {width: 120});
M('measure-lines', 'measureText with numberOfLines', 'The quick brown fox jumps over the lazy dog and keeps going far away', {fontSize: 16}, {width: 120, numberOfLines: 2});
M('measure-zero-lines', 'measureText numberOfLines 0 is unlimited', 'The quick brown fox jumps over the lazy dog', {fontSize: 16}, {width: 100, numberOfLines: 0});
M('measure-font-size', 'measureText font size', 'Large', {fontSize: 40});
M('measure-weight', 'measureText font weight', 'Bold words', {fontSize: 20, fontWeight: '900'});
M('measure-line-height', 'measureText line height', 'Two\nlines', {fontSize: 16, lineHeight: 30});
M('measure-letter-spacing', 'measureText letter spacing', 'Spaced', {fontSize: 16, letterSpacing: 4});
M('measure-newline', 'measureText with a newline', 'one\ntwo\nthree', {fontSize: 16});
M('measure-empty', 'measureText empty string', '', {fontSize: 16});
M('measure-emoji', 'measureText emoji', 'Hi 😀 there', {fontSize: 16});
M('measure-rtl', 'measureText Arabic', 'مرحبا بالعالم', {fontSize: 18}, {width: 100});
M('measure-no-style', 'measureText without a style', 'Default style');
M('measure-array-style', 'measureText with a style array', 'Array style', [{fontSize: 14}, {fontSize: 22}]);
M('measure-bad-width', 'measureText with an invalid width throws TypeError', 'x', {fontSize: 16}, {width: -5});
M('measure-bad-lines', 'measureText with invalid numberOfLines throws TypeError', 'x', {fontSize: 16}, {numberOfLines: 1.5});
M('measure-bad-text', 'measureText with a non-string throws TypeError', 42, {fontSize: 16});
add('measure-before-render', 'measureText sizes a box before it renders', () => {
  const C = () => {
    const m = React.useMemo(() => attempt(() => measureText('Sized before render', {fontSize: 20}), null), []);
    return (
      <View testID="measure-before-root">
        <View testID="measure-before-box" style={{...fill, width: m ? m.width : 100, height: m ? m.height : 20}} />
        <T id="measure-before-size">{m ? `${Math.round(m.width)}x${Math.round(m.height)}` : 'n/a'}</T>
        <Text testID="measure-before-text" style={{fontSize: 20}}>Sized before render</Text>
      </View>
    );
  };
  return <C />;
});

// ---- TextInput ----------------------------------------------------------------------------------------------------------
function Filter({id, props, initial = '', pasted}) {
  const [value, setValue] = React.useState(initial);
  const [changes, setChanges] = React.useState(0);
  return (
    <View testID={`${id}-root`}>
      <TextInput testID={`${id}-input`} value={value} onChangeText={t => { setValue(t); setChanges(c => c + 1); }} style={{borderWidth: 1, padding: 8}} {...props} />
      <T id={`${id}-value`}>{value}</T>
      <T id={`${id}-changes`}>{changes}</T>
      <Btn id={`${id}-set`} title="Set from JS: Ab1 c2-3" onPress={() => setValue('Ab1 c2-3')} />
      {pasted ? <Btn id={`${id}-paste`} title={`Set ${pasted}`} onPress={() => setValue(pasted)} /> : null}
    </View>
  );
}
for (const textCase of ['upper', 'lower']) add(`text-case-${textCase}`, `textCase ${textCase}`, () => <Filter id={`text-case-${textCase}`} props={{textCase}} />);
for (const chars of ['digits', 'letters', 'alphanumeric']) add(`allowed-${chars}`, `allowedCharacters ${chars}`, () => <Filter id={`allowed-${chars}`} props={{allowedCharacters: chars}} />);
add('filter-combined', 'textCase and allowedCharacters with maxLength', () => <Filter id="filter-combined" props={{textCase: 'upper', allowedCharacters: 'alphanumeric', maxLength: 6}} />);
add('filter-invalid', 'an invalid textCase and allowedCharacters are ignored', () => <Filter id="filter-invalid" props={{textCase: 'title', allowedCharacters: 'emoji'}} />);
add('filter-uncontrolled', 'textCase on an uncontrolled field', () => <TextInput testID="filter-uncontrolled-input" textCase="upper" allowedCharacters="letters" placeholder="type" style={{borderWidth: 1, padding: 8}} />);
add('filter-multiline', 'filters on a multiline field', () => <Filter id="filter-multiline" props={{multiline: true, textCase: 'lower', allowedCharacters: 'alphanumeric', numberOfLines: 3}} />);
add('filter-change', 'filter props changed and removed', () => {
  const C = () => {
    const [step, setStep] = React.useState(0);
    const sets = [{textCase: 'upper'}, {allowedCharacters: 'digits'}, {}];
    return (
      <View testID="filter-change-root">
        <Filter id="filter-change" props={sets[step]} />
        <T id="filter-change-step">{step}</T>
        <Btn id="filter-change-next" title="Next" onPress={() => setStep(s => (s + 1) % 3)} />
      </View>
    );
  };
  return <C />;
});
function SignalField({id, multiline}) {
  const text = useLoomSignal('');
  const count = useLoomComputed(() => `${text.value.length} characters`);
  const renders = React.useRef(0);
  renders.current += 1;
  return (
    <View testID={`${id}-root`}>
      <TextInput testID={`${id}-input`} value={text.value} onChangeText={t => (text.value = t)} multiline={multiline} style={{borderWidth: 1, padding: 8}} />
      <Text testID={`${id}-count`}>{count}</Text>
      <T id={`${id}-renders`}>{renders.current}</T>
      <Btn id={`${id}-reset`} title="Reset" onPress={() => (text.value = '')} />
      <Btn id={`${id}-fill`} title="Fill" onPress={() => (text.value = 'from a button')} />
    </View>
  );
}
add('input-signal', 'TextInput value from a signal: no render per keystroke', () => <SignalField id="input-signal" />);
add('input-signal-multiline', 'multiline TextInput value from a signal', () => <SignalField id="input-signal-multiline" multiline />);
add('input-signal-switch', 'Switch value from a signal', () => {
  const C = () => {
    const on = useLoomSignal(false);
    const label = useLoomComputed(() => (on.value ? 'on' : 'off'));
    return (
      <View testID="input-signal-switch-root">
        <Switch testID="input-signal-switch" value={on.value} onValueChange={v => (on.value = v)} />
        <Text testID="input-signal-switch-label">{label}</Text>
        <Btn id="input-signal-switch-toggle" title="Toggle from JS" onPress={() => (on.value = !on.value)} />
      </View>
    );
  };
  return <C />;
});
add('input-selection', 'TextInput selection from a signal', () => {
  const C = () => {
    const text = useLoomSignal('hello world');
    const selection = useLoomSignal({start: 0, end: 0});
    const shown = useLoomComputed(() => `${selection.value.start}-${selection.value.end}`);
    return (
      <View testID="input-selection-root">
        <TextInput testID="input-selection-input" value={text.value} onChangeText={t => (text.value = t)} selection={selection.value} onSelectionChange={e => (selection.value = e.nativeEvent.selection)} style={{borderWidth: 1, padding: 8}} />
        <Text testID="input-selection-value">{shown}</Text>
        <Btn id="input-selection-end" title="Cursor to end" onPress={() => (selection.value = {start: 11, end: 11})} />
        <Btn id="input-selection-range" title="Select 0-5" onPress={() => (selection.value = {start: 0, end: 5})} />
        <Btn id="input-selection-insert" title="Insert and move past it" onPress={() => { text.value = 'hello @Ann world'; selection.value = {start: 11, end: 11}; }} />
      </View>
    );
  };
  return <C />;
});
add('input-other-props-render', 'other TextInput props are read at render', () => {
  const C = () => {
    const hint = useLoomSignal('first hint');
    return (
      <View testID="input-other-root">
        <TextInput testID="input-other-input" placeholder={hint.value} style={{borderWidth: 1, padding: 8}} />
        <Btn id="input-other-change" title="Change placeholder" onPress={() => (hint.value = 'second hint')} />
      </View>
    );
  };
  return <C />;
});

// ---- text: lineSpacing, nesting, async ---------------------------------------------------------------------------------
const LS = (spacing, lines = 'one\ntwo\nthree') => add(`line-spacing-${spacing}`, `lineSpacing ${spacing}`, () => (
  <View testID={`line-spacing-${spacing}-root`}><Text testID={`line-spacing-${spacing}-target`} style={{fontSize: 16, lineSpacing: spacing}}>{lines}</Text></View>
));
for (const s of [0, 4, 12, 40]) LS(s);
add('line-spacing-wrapped', 'lineSpacing on wrapped text', () => <View style={{width: 140}}><Text testID="line-spacing-wrapped-target" style={{fontSize: 16, lineSpacing: 8}}>The quick brown fox jumps over the lazy dog</Text></View>);
add('line-spacing-line-height', 'lineSpacing with lineHeight', () => <Text testID="line-spacing-lh-target" style={{fontSize: 16, lineHeight: 28, lineSpacing: 6}}>{'a\nb\nc'}</Text>);
add('line-spacing-scales', 'lineSpacing scales with the font size', () => (
  <View testID="line-spacing-scale-root">
    {[12, 24].map(size => <Text key={size} testID={`line-spacing-scale-${size}`} style={{fontSize: size, lineSpacing: 0.5 * size}}>{'x\ny'}</Text>)}
  </View>
));
add('line-spacing-single-line', 'lineSpacing is not added after the last line', () => <Text testID="line-spacing-single-target" style={{fontSize: 16, lineSpacing: 30}}>one line</Text>);
add('nested-text', 'nested Text with different styles', () => (
  <Text testID="nested-text-target" style={{fontSize: 16}}>
    plain <Text style={{fontWeight: 'bold'}}>bold <Text style={{fontStyle: 'italic', color: '#d94a4a'}}>bold italic red</Text></Text> and <Text style={{fontSize: 24}}>large</Text> end
  </Text>
));
add('nested-text-press', 'nested Text press', () => {
  const C = () => {
    const [n, setN] = React.useState(0);
    return (
      <View testID="nested-text-press-root">
        <Text testID="nested-text-press-outer">before <Text testID="nested-text-press-inner" onPress={() => setN(c => c + 1)} style={{color: '#4a90d9'}}>press me</Text> after</Text>
        <T id="nested-text-press-count">{n}</T>
      </View>
    );
  };
  return <C />;
});
add('text-in-view-in-text', 'a View inside Text', () => (
  <Text testID="text-inline-view-target">before <View testID="text-inline-view-box" style={{width: 24, height: 24, backgroundColor: '#d94a4a'}} /> after</Text>
));
add('text-inline-image', 'an Image inside Text', () => (
  <Text testID="text-inline-image-target">icon <Image testID="text-inline-image-img" source={{uri: 'data:image/gif;base64,R0lGODlhAQABAIAAAAUEBAAAACwAAAAAAQABAAACAkQBADs='}} style={{width: 20, height: 20}} /> icon</Text>
));
add('text-number-of-lines', 'numberOfLines and ellipsizeMode', () => (
  <View testID="text-lines-root" style={{width: 180}}>
    {['head', 'middle', 'tail', 'clip'].map(mode => <Text key={mode} testID={`text-lines-${mode}`} numberOfLines={1} ellipsizeMode={mode}>The quick brown fox jumps over the lazy dog</Text>)}
  </View>
));
add('text-adjusts-font', 'adjustsFontSizeToFit', () => <View style={{width: 120, height: 30}}><Text testID="text-adjusts-target" numberOfLines={1} adjustsFontSizeToFit style={{fontSize: 30}}>A long line that must shrink</Text></View>);
add('text-selectable', 'selectable text', () => <Text testID="text-selectable-target" selectable>Press and hold to select</Text>);
add('text-update', 'text content changing size', () => {
  const C = () => {
    const [long, setLong] = React.useState(false);
    const [h, setH] = React.useState('');
    return (
      <View testID="text-update-root" style={{width: 160}}>
        <Text testID="text-update-target" onLayout={e => setH(String(Math.round(e.nativeEvent.layout.height)))} style={{fontSize: 16}}>{long ? 'A much longer sentence that has to wrap onto a number of lines' : 'Short'}</Text>
        <T id="text-update-height">{h}</T>
        <Btn id="text-update-toggle" title="Toggle" onPress={() => setLong(l => !l)} />
      </View>
    );
  };
  return <C />;
});
add('text-many', 'two hundred Text views', () => (
  <ScrollView testID="text-many-scroll" style={{height: 240}}>
    {Array.from({length: 200}, (_, i) => <Text key={i} testID={`text-many-${i}`} style={{fontSize: 14 + (i % 4)}}>{`Row ${i} with some text that sometimes wraps onto a second line when it is long enough ${i % 7 === 0 ? 'and more words to force it' : ''}`}</Text>)}
  </ScrollView>
));
add('text-font-scale', 'allowFontScaling and maxFontSizeMultiplier', () => (
  <View testID="text-font-scale-root">
    <Text testID="text-font-scale-on" style={{fontSize: 18}}>Scales</Text>
    <Text testID="text-font-scale-off" allowFontScaling={false} style={{fontSize: 18}}>Does not scale</Text>
    <Text testID="text-font-scale-max" maxFontSizeMultiplier={1.2} style={{fontSize: 18}}>Capped</Text>
  </View>
));
add('text-rtl', 'text and layout direction', () => (
  <View testID="text-rtl-root" style={{direction: 'rtl', width: 240}}>
    <Text testID="text-rtl-arabic" style={{fontSize: 18}}>مرحبا بالعالم</Text>
    <View style={{flexDirection: 'row'}}><View testID="text-rtl-a" style={{...fill, width: 40, height: 20}} /><View testID="text-rtl-b" style={{backgroundColor: '#d94a4a', width: 40, height: 20}} /></View>
    <T id="text-rtl-flag">{String(I18nManager.isRTL)}</T>
  </View>
));
add('text-baseline-align', 'alignItems baseline with text of different sizes', () => (
  <View testID="text-baseline-root" style={{flexDirection: 'row', alignItems: 'baseline'}}>
    <Text testID="text-baseline-small" style={{fontSize: 12}}>small</Text><Text testID="text-baseline-large" style={{fontSize: 36}}>Large</Text><Text testID="text-baseline-mid" style={{fontSize: 20}}>mid</Text>
  </View>
));
add('text-input-autogrow', 'multiline TextInput grows with its text', () => {
  const C = () => {
    const [v, setV] = React.useState('');
    const [h, setH] = React.useState('');
    return (
      <View testID="text-grow-root" style={{width: 200}}>
        <TextInput testID="text-grow-input" multiline value={v} onChangeText={setV} onLayout={e => setH(String(Math.round(e.nativeEvent.layout.height)))} placeholder="type lines" style={{borderWidth: 1, padding: 6}} />
        <T id="text-grow-height">{h}</T>
        <Btn id="text-grow-fill" title="Five lines" onPress={() => setV('a\nb\nc\nd\ne')} />
        <Btn id="text-grow-clear" title="Clear" onPress={() => setV('')} />
      </View>
    );
  };
  return <C />;
});

// ---- plain React Native twins, for the parity rule -------------------------------------------------------------------------
// The parent's width read with onLayout and kept in state: what `when` does with no extra pass.
function WhenTwin({id, rows, base}) {
  const [i, setI] = React.useState(0);
  const [parent, setParent] = React.useState(0);
  const [layout, setLayout] = React.useState('');
  const widths = [300, 150, 520];
  const style = {...fill, ...base};
  for (const [bounds, extra] of rows) {
    if ((bounds.minWidth == null || parent >= bounds.minWidth) && (bounds.maxWidth == null || parent <= bounds.maxWidth)) Object.assign(style, extra);
  }
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-parent`} onLayout={e => setParent(e.nativeEvent.layout.width)} style={{width: widths[i], height: 120, backgroundColor: '#eee'}}>
        <View testID={`${id}-target`} onLayout={e => setLayout(`${Math.round(e.nativeEvent.layout.width)}x${Math.round(e.nativeEvent.layout.height)}`)} style={style}><Text>{id}</Text></View>
      </View>
      <T id={`${id}-parent-width`}>{widths[i]}</T>
      <T id={`${id}-layout`}>{layout}</T>
      <Btn id={`${id}-next`} title="Resize parent" onPress={() => setI(x => (x + 1) % widths.length)} />
    </View>
  );
}
add('when-max-width-twin', 'when maxWidth, plain onLayout twin', () => <WhenTwin id="when-max-width-twin" base={{flexDirection: 'row', height: 40}} rows={[[{maxWidth: 400}, {flexDirection: 'column', height: 90}]]} />);
add('when-min-width-twin', 'when minWidth, plain onLayout twin', () => <WhenTwin id="when-min-width-twin" base={{padding: 4}} rows={[[{minWidth: 400}, {padding: 32}]]} />);
add('when-range-twin', 'when with minWidth and maxWidth, plain twin', () => <WhenTwin id="when-range-twin" base={{}} rows={[[{minWidth: 200, maxWidth: 350}, {backgroundColor: '#4ad94a'}]]} />);

function MeasureTwin({id, text, style, width}) {
  const [out, setOut] = React.useState('');
  const [mounted, setMounted] = React.useState('');
  return (
    <View testID={`${id}-root`}>
      <Text testID={`${id}-text`} style={[style, width ? {width} : null]} onTextLayout={e => { const lines = e.nativeEvent.lines; const w = Math.max(0, ...lines.map(l => l.width)); const h = lines.reduce((a, l) => a + l.height, 0); setOut(`${Math.round(w)}x${Math.round(h)} ${lines.length}`); }} onLayout={e => setMounted(`${Math.round(e.nativeEvent.layout.width)}x${Math.round(e.nativeEvent.layout.height)}`)}>{text}</Text>
      <T id={`${id}-measured`}>{out}</T>
      <T id={`${id}-mounted`}>{mounted}</T>
    </View>
  );
}
add('measure-single-twin', 'measureText one line, onTextLayout twin', () => <MeasureTwin id="measure-single-twin" text="Hello world" style={{fontSize: 16}} />);
add('measure-wrap-twin', 'measureText wrapped, onTextLayout twin', () => <MeasureTwin id="measure-wrap-twin" text="The quick brown fox jumps over the lazy dog" style={{fontSize: 16}} width={120} />);
add('input-signal-twin', 'TextInput value from React state, plain twin', () => {
  const C = () => {
    const [text, setText] = React.useState('');
    const renders = React.useRef(0);
    renders.current += 1;
    return (
      <View testID="input-signal-twin-root">
        <TextInput testID="input-signal-twin-input" value={text} onChangeText={setText} style={{borderWidth: 1, padding: 8}} />
        <Text testID="input-signal-twin-count">{`${text.length} characters`}</Text>
        <T id="input-signal-twin-renders">{renders.current}</T>
        <Btn id="input-signal-twin-reset" title="Reset" onPress={() => setText('')} />
        <Btn id="input-signal-twin-fill" title="Fill" onPress={() => setText('from a button')} />
      </View>
    );
  };
  return <C />;
});

export default {
  moduleKey: 'LoomLayout',
  title: 'LOOM Layout and Text',
  description: 'Styles by available space, useLayout, length units and env, measureText, TextInput filters and signals, text spacing and nesting.',
  category: 'Loom',
  examples,
};
