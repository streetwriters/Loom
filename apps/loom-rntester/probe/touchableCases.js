// Touchable wrappers around a View with static children, side by side: the native dump of each shows whether the wrapper
// keeps its view. Rendered over the app by `<scheme>://probe/touchable`.
import * as React from 'react';
import RNTesterModuleContainer from '../upstream/js/components/RNTesterModuleContainer';
import RNTesterBlock from '../upstream/js/components/RNTesterBlock';
import {Animated, ScrollView, Pressable, StyleSheet, Text, TouchableWithoutFeedback, View} from 'react-native';

const body = label => [
  <View key="a">
    <Text>{label}</Text>
  </View>,
  <View key="b" style={{flexDirection: 'row'}}>
    <Text>{label}-row</Text>
  </View>,
];

const rows = StyleSheet.create({row: {padding: 10, zIndex: 1}, block: {width: 50, height: 50, backgroundColor: 'blue'}});
const Label = ({children}) => (
  <View>
    <Text>{children}</Text>
  </View>
);

// The shape of NativeAnimationsExample's Tester: a touchable around a View of labels and animated rows.
class AnimatedRows extends React.Component {
  state = {native: new Animated.Value(0), js: new Animated.Value(0)};
  render() {
    const child = anim => <Animated.View style={[rows.block, {opacity: anim}]} />;
    return (
      <TouchableWithoutFeedback onPress={() => {}}>
        <View>
          <Label>Native:</Label>
          <View style={rows.row}>{child(this.state.native)}</View>
          <Label>JavaScript:</Label>
          <View style={rows.row}>{child(this.state.js)}</View>
        </View>
      </TouchableWithoutFeedback>
    );
  }
}

export function TouchableCases() {
  const noop = () => {};
  // The parent renders again after the first frames, as the examples' containers do: a block's clone props must survive an update.
  const [tick, setTick] = React.useState(0);
  React.useEffect(() => {
    const id = setTimeout(() => setTick(1), 800);
    return () => clearTimeout(id);
  }, []);
  return (
    <View style={{position: 'absolute', top: 100, left: 0, width: 300, backgroundColor: 'white'}}>
      <TouchableWithoutFeedback onPress={noop}>
        <View>{body('touchable')}</View>
      </TouchableWithoutFeedback>
      <View accessible>{body('accessible')}</View>
      <View onClick={noop}>{body('onclick')}</View>
      <Pressable onPress={noop}>
        <View>{body('pressable')}</View>
      </Pressable>
      <View focusable={false} accessible accessibilityState={{busy: undefined}}>
        {body('state')}
      </View>
      <AnimatedRows tick={tick} />
      {require('../upstream/js/examples/NativeAnimation/NativeAnimationsExample').examples[0].render()}
      <RNTesterBlock title="in block">{require('../upstream/js/examples/NativeAnimation/NativeAnimationsExample').examples[0].render()}</RNTesterBlock>
      <ScrollView style={{height: 200}}>{require('../upstream/js/examples/NativeAnimation/NativeAnimationsExample').examples[0].render()}</ScrollView>
      <View style={{height: 300}}>
        <RNTesterModuleContainer module={require('../upstream/js/examples/NativeAnimation/NativeAnimationsExample')} />
      </View>
      <View style={{borderWidth: 1, marginHorizontal: 20}}>
        <View style={{marginHorizontal: 20, marginVertical: 10}}>{require('../upstream/js/examples/NativeAnimation/NativeAnimationsExample').examples[0].render()}</View>
      </View>
    </View>
  );
}
