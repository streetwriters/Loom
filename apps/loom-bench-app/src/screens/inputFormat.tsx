// input-format: a controlled TextInput that reformats every keystroke (digits grouped with '.', a ' €'
// suffix), the "send money" field from the flicker comparison. Stock React Native draws the raw edit
// first and the formatted value a few frames later; this screen measures how many frames that takes.
import React, {useState} from 'react';
import {KeyboardAvoidingView, Pressable, SafeAreaView, ScrollView, StyleSheet, Text, TextInput, View} from 'react-native';
import {useLoomSignal} from 'react-native-loom';
import {Screen, useScreenReady} from '../components/common';
import {tc, themeColors, themedSheet} from '../theme';

export function formatAmount(text: string): string {
  const digits = text.replace(/\D/g, '').replace(/^0+(?=\d)/, '');
  if (digits.length === 0) {
    return '';
  }
  return digits.replace(/\B(?=(\d{3})+(?!\d))/g, '.') + ' €';
}

export function InputFormatScreen({multiline = false}: {multiline?: boolean}) {
  const [value, setValue] = useState('');
  useScreenReady(multiline ? 'input-format-multiline' : 'input-format', true);
  return (
    <Screen style={styles.root}>
      <Text style={styles.label}>Amount</Text>
      <TextInput
        testID="input-format-field"
        autoFocus
        value={value}
        onChangeText={text => setValue(formatAmount(text))}
        keyboardType="number-pad"
        multiline={multiline}
        placeholder="0 €"
        placeholderTextColor={themeColors().sub}
        style={styles.field}
      />
      {/* Tap test: the pressed state is a React state change (not Pressable's own style), so it
          needs a JS round trip; native logs the first draw whose label says pressed. */}
      <TapTarget />
    </Screen>
  );
}

const styles = themedSheet(c => StyleSheet.create({
  root: {padding: 24},
  label: {fontSize: 14, color: c.sub, marginBottom: 8},
  field: {fontSize: 32, fontWeight: '600', paddingVertical: 8, color: c.text},
  tap: {marginTop: 32, height: 120, borderRadius: 12, backgroundColor: c.card},
  tapPressed: {backgroundColor: c.primary, opacity: 0.5},
}));

function TapTarget() {
  const [pressed, setPressed] = useState(false);
  return (
    <Pressable onPressIn={() => setPressed(true)} onPressOut={() => setPressed(false)}>
      <View accessibilityLabel="tap-target" collapsable={false} style={[styles.tap, pressed && styles.tapPressed]} />
    </Pressable>
  );
}

// The same screen with Loom state: the amount is a signal (the TextInput sends each formatted keystroke to native
// with no render) and the tap target is a Pressable whose function style is bound to its pressed state.
export function InputFormatSignalScreen({multiline = false}: {multiline?: boolean}) {
  const amount = useLoomSignal('');
  useScreenReady(multiline ? 'input-format-signal-multiline' : 'input-format-signal', true);
  return (
    <Screen style={styles.root}>
      <Text style={styles.label}>Amount</Text>
      <TextInput
        testID="input-format-field"
        autoFocus
        value={amount.value}
        onChangeText={text => (amount.value = formatAmount(text))}
        keyboardType="number-pad"
        multiline={multiline}
        placeholder="0 €"
        placeholderTextColor={themeColors().sub}
        style={styles.field}
      />
      <Pressable accessibilityLabel="tap-target" style={({pressed}) => [styles.tap, pressed && styles.tapPressed]} />
    </Screen>
  );
}

// The multiline variants: the same fields backed by UITextView on iOS.
export const InputFormatMultilineScreen = () => <InputFormatScreen multiline />;
export const InputFormatSignalMultilineScreen = () => <InputFormatSignalScreen multiline />;

// input-upper: a signal TextInput that upper-cases what is typed, for checking that text written in place
// keeps emoji, modifier sequences, combining marks and newlines intact.
function InputUpperScreen({multiline}: {multiline: boolean}) {
  const text = useLoomSignal('');
  useScreenReady(multiline ? 'input-upper-multiline' : 'input-upper', true);
  return (
    <Screen style={styles.root}>
      <TextInput
        testID="input-format-field"
        autoFocus
        value={text.value}
        onChangeText={t => (text.value = t.toUpperCase())}
        autoCorrect={false}
        spellCheck={false}
        autoCapitalize="none"
        multiline={multiline}
        style={styles.field}
      />
    </Screen>
  );
}
export const InputUpperSingleScreen = () => <InputUpperScreen multiline={false} />;

// input-upper-native: the same result with the native filter (`textCase`, `allowedCharacters`): no keystroke is
// rewritten by JS, so nothing is undone on screen.
function InputUpperNativeScreen({multiline}: {multiline: boolean}) {
  const text = useLoomSignal('');
  useScreenReady(multiline ? 'input-upper-native-multiline' : 'input-upper-native', true);
  return (
    <Screen style={styles.root}>
      <TextInput
        testID="input-format-field"
        autoFocus
        value={text.value}
        onChangeText={t => (text.value = t)}
        textCase="upper"
        allowedCharacters="alphanumeric"
        autoCorrect={false}
        spellCheck={false}
        autoCapitalize="none"
        multiline={multiline}
        style={styles.field}
      />
    </Screen>
  );
}
export const InputUpperNativeSingleScreen = () => <InputUpperNativeScreen multiline={false} />;
export const InputUpperNativeMultilineScreen = () => <InputUpperNativeScreen multiline />;
export const InputUpperMultilineScreen = () => <InputUpperScreen multiline />;

// input-upper-state: the same upper-casing with React state, so stock React Native runs it too (IME composition
// and in-place writes compared against stock).
function InputUpperStateScreen({multiline}: {multiline: boolean}) {
  const [text, setText] = useState('');
  useScreenReady(multiline ? 'input-upper-state-multiline' : 'input-upper-state', true);
  return (
    <Screen style={styles.root}>
      <TextInput
        testID="input-format-field"
        autoFocus
        value={text}
        onChangeText={t => setText(t.toUpperCase())}
        autoCorrect={false}
        spellCheck={false}
        autoCapitalize="none"
        multiline={multiline}
        style={styles.field}
      />
    </Screen>
  );
}
export const InputUpperStateSingleScreen = () => <InputUpperStateScreen multiline={false} />;
export const InputUpperStateMultilineScreen = () => <InputUpperStateScreen multiline />;

// input-typing: a controlled field held in React state with a live character count, as a form field types.
export function InputTypingScreen() {
  const [text, setText] = useState('');
  useScreenReady('input-typing', true);
  return (
    <Screen style={styles.root}>
      <Text style={styles.label}>Message</Text>
      <TextInput
        testID="input-typing-field"
        autoFocus
        value={text}
        onChangeText={setText}
        autoCorrect={false}
        spellCheck={false}
        autoCapitalize="none"
        placeholder="Type here"
        placeholderTextColor={themeColors().sub}
        style={styles.field}
      />
      <Text style={styles.label}>{text.length} characters</Text>
    </Screen>
  );
}

const LARGE_TEXT = Array.from({length: 60}, (_, i) =>
  `Line ${i + 1}: a paragraph of notes long enough to wrap across the width of the field on a phone.`,
).join('\n');

// input-typing-large: the same controlled field, multiline, growing with a long text in a scroll view, typed into at its end.
export function InputTypingLargeScreen() {
  const [text, setText] = useState(LARGE_TEXT);
  useScreenReady('input-typing-large', true);
  return (
    <Screen>
      <ScrollView contentContainerStyle={styles.root} keyboardShouldPersistTaps="handled">
        <Text style={styles.label}>{text.length} characters</Text>
        <TextInput
          testID="input-typing-large-field"
          autoFocus
          multiline
          scrollEnabled={false}
          value={text}
          onChangeText={setText}
          autoCorrect={false}
          spellCheck={false}
          autoCapitalize="none"
          style={{fontSize: 16, color: themeColors().text, textAlignVertical: 'top'}}
        />
      </ScrollView>
    </Screen>
  );
}

// input-grow: multiline fields without a fixed height; each reports its laid-out height, which grows with the lines typed.
export function InputGrowScreen() {
  const [uncontrolledHeight, setUncontrolledHeight] = useState(0);
  const [controlledHeight, setControlledHeight] = useState(0);
  const [text, setText] = useState('');
  useScreenReady('input-grow', true);
  return (
    <Screen>
      <View style={styles.root}>
        <Text testID="input-grow-uncontrolled-height" style={styles.label}>{`uncontrolled h=${Math.round(uncontrolledHeight)}`}</Text>
        <TextInput
          testID="input-grow-uncontrolled"
          autoFocus
          multiline
          onLayout={e => setUncontrolledHeight(e.nativeEvent.layout.height)}
          autoCorrect={false}
          spellCheck={false}
          autoCapitalize="none"
          style={{fontSize: 16, color: themeColors().text, textAlignVertical: 'top', borderWidth: 1}}
        />
        <Text testID="input-grow-controlled-height" style={styles.label}>{`controlled h=${Math.round(controlledHeight)}`}</Text>
        <TextInput
          testID="input-grow-controlled"
          multiline
          value={text}
          onChangeText={setText}
          onLayout={e => setControlledHeight(e.nativeEvent.layout.height)}
          autoCorrect={false}
          spellCheck={false}
          autoCapitalize="none"
          style={{fontSize: 16, color: themeColors().text, textAlignVertical: 'top', borderWidth: 1}}
        />
      </View>
    </Screen>
  );
}

// pressable-theme: a Pressable whose style depends on a theme its own press toggles; each frame after the press shows the right colours.
export function PressableThemeScreen() {
  const [dark, setDark] = useState(false);
  useScreenReady('pressable-theme', true);
  return (
    <Screen>
      <View style={{flex: 1, backgroundColor: dark ? '#001' : '#fff'}}>
        <Pressable
          testID="pressable-theme-button"
          onPress={() => setDark(v => !v)}
          style={({pressed}) => ({
            margin: 24,
            height: 300,
            justifyContent: 'center',
            alignItems: 'center',
            backgroundColor: dark ? (pressed ? '#00f' : '#000') : pressed ? '#f00' : '#0f0',
          })}>
          <Text style={{color: dark ? '#fff' : '#000'}}>{dark ? 'dark' : 'light'}</Text>
        </Pressable>
        <Pressable
          testID="pressable-theme-native"
          onPress={() => setDark(v => !v)}
          style={{
            margin: 24,
            height: 200,
            backgroundColor: dark ? '#000' : '#0f0',
            ':pressed': {backgroundColor: dark ? '#00f' : '#f00'},
          } as any}
        />
      </View>
    </Screen>
  );
}

// kav: a bottom bar inside KeyboardAvoidingView; the bar must move once, straight to its place, when the keyboard opens.
export function KavScreen() {
  useScreenReady('kav', true);
  return (
    <Screen>
      <KeyboardAvoidingView behavior="padding" style={{flex: 1}}>
        <View style={{flex: 1}} />
        <View testID="kav-bar" style={{padding: 12, backgroundColor: '#ddd'}}>
          <TextInput testID="kav-input" placeholder="message" style={{height: 40, borderWidth: 1}} />
        </View>
      </KeyboardAvoidingView>
    </Screen>
  );
}

// safe-area: React Native's SafeAreaView pads its content by the device insets (iOS state.padding).
export function SafeAreaScreen() {
  useScreenReady('safe-area', true);
  return (
    <View style={{flex: 1}}>
      <SafeAreaView style={{flex: 1, backgroundColor: '#fdd'}}>
        <View testID="safe-inner" style={{height: 40, backgroundColor: '#080'}} />
      </SafeAreaView>
    </View>
  );
}
