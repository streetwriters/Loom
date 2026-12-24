import React, {useLayoutEffect, useRef, useState} from 'react';
import {Pressable, ScrollView, Text, TextInput, View} from 'react-native';
import {useReanimatedKeyboardAnimation} from 'react-native-keyboard-controller';
import Animated, {useAnimatedStyle} from 'react-native-reanimated';
import {Screen, Title, useScreenReady} from '../components/common';
import {log} from '../bench/probe';
import {useTheme} from '../theme';

function LayoutEffectTitle() {
  const [label, setLabel] = useState('placeholder');
  useLayoutEffect(() => setLabel('Final title'), []);
  if (label === 'Final title') {
    const start = Date.now();
    while (Date.now() - start < 200) {}
  }
  return <Text style={{fontSize: 28}}>{label}</Text>;
}

/** On-device checks for renderer behaviour that tests cannot show: presses, text layout, frames, keyboard. */
export function IssueChecks() {
  const {colors} = useTheme();
  const [pressed, setPressed] = useState('none');
  const [lines, setLines] = useState<number | null>(null);
  const [titleShown, setTitleShown] = useState(false);
  const [count, setCount] = useState(0);
  const field = useRef<TextInput>(null);
  const {height} = useReanimatedKeyboardAnimation();
  const spacer = useAnimatedStyle(() => ({height: -height.value}));
  useScreenReady('issue-checks', true);
  const base = {fontSize: 17, color: colors.text};

  return (
    <Screen>
      <View style={{flex: 1}}>
        <ScrollView contentContainerStyle={{padding: 16, gap: 14}} keyboardShouldPersistTaps="handled">
          <Title>Issue checks</Title>

          <Text testID="pressed-result" style={base}>Pressed: {pressed}</Text>
          <Text style={base} onPress={() => setPressed('outer')}>
            Outer text with a{' '}
            <Text testID="inner-link" style={{color: '#1C7ED6'}} onPress={() => setPressed('inner')}>
              nested link
            </Text>{' '}
            inside it.
          </Text>

          <Text testID="lines-result" style={base}>Lines: {lines === null ? "waiting" : lines}</Text>
          <View style={{width: 220}}>
            <Text
              style={base}
              onTextLayout={e => {
                setLines(e.nativeEvent.lines.length);
                log(`[issue] textLayout ${e.nativeEvent.lines.length}`);
              }}>
              A title that is long enough to wrap onto a second line
            </Text>
          </View>

          <Pressable testID="count" onPress={() => setCount(n => n + 1)}>
            <Text style={base}>Count {count}: {count % 2 ? 'Short' : 'A much longer line of text'}</Text>
          </Pressable>

          <Pressable testID="show-title" onPress={() => setTitleShown(s => !s)}>
            <Text style={{...base, color: '#1C7ED6'}}>{titleShown ? 'Hide' : 'Show'} title</Text>
          </Pressable>
          {titleShown && <LayoutEffectTitle />}

          <TextInput ref={field} testID="field" placeholder="Tap to type" style={{padding: 12, borderWidth: 1, color: colors.text}} />
        </ScrollView>
        <Pressable
          testID="done"
          onPress={() => field.current?.blur()}
          style={{margin: 16, padding: 16, alignItems: 'center', backgroundColor: '#3478f6'}}>
          <Text style={{color: 'white'}}>Done</Text>
        </Pressable>
        <Animated.View style={spacer} />
      </View>
    </Screen>
  );
}
