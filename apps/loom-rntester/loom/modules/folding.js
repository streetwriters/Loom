import * as React from 'react';
import {Button, Pressable, Text, View} from 'react-native';
import {Loom} from 'react-native-loom';

const box = {width: 40, height: 24, backgroundColor: '#4a90d9'};
const folded = () => Loom?.jsFold === true;

// A card whose tree folds: static props baked in, title and count as slots, footer as a hole.
function Card({title, count, footer}) {
  return (
    <View testID="fold-card" style={{padding: 12, backgroundColor: '#eee'}}>
      <Text testID="fold-card-title" style={{fontWeight: 'bold'}}>{title}</Text>
      <Text testID="fold-card-count">{count} items</Text>
      {footer}
    </View>
  );
}

function Counter({children}) {
  const [n, setN] = React.useState(0);
  return (
    <>
      <Button testID="fold-inc" title="Increment" onPress={() => setN(c => c + 1)} />
      {children(n)}
    </>
  );
}

function StaticTree() {
  return (
    <View testID="fold-static-root">
      <View testID="fold-static" style={{padding: 8, backgroundColor: '#eee'}}>
        <Text testID="fold-static-a">static a</Text>
        <Text testID="fold-static-b" style={{color: '#d94a4a'}}>static b</Text>
        <View testID="fold-static-c" style={box} />
      </View>
      <Text testID="fold-static-mode">jsFold: {String(folded())}</Text>
    </View>
  );
}

function DynamicSlots() {
  return (
    <View testID="fold-slots-root">
      <Counter>
        {n => <Card title={`Title ${n}`} count={n} footer={<Text testID="fold-card-footer">footer {n}</Text>} />}
      </Counter>
    </View>
  );
}

function PressableRow() {
  const [presses, setPresses] = React.useState(0);
  const [longs, setLongs] = React.useState(0);
  return (
    <View testID="fold-pressable-root">
      <Pressable
        testID="fold-pressable"
        onPress={() => setPresses(n => n + 1)}
        onLongPress={() => setLongs(n => n + 1)}
        style={({pressed}) => [{padding: 12, backgroundColor: '#eee'}, pressed && {backgroundColor: '#9bc'}]}>
        <Text testID="fold-pressable-title">Row title</Text>
        <Text testID="fold-pressable-body">Row body</Text>
      </Pressable>
      <Text testID="fold-pressable-presses">presses: {presses}</Text>
      <Text testID="fold-pressable-longs">long presses: {longs}</Text>
    </View>
  );
}

function PressableUnfolded() {
  const [presses, setPresses] = React.useState(0);
  return (
    <View testID="fold-pressable-ripple-root">
      <Pressable testID="fold-pressable-ripple" android_ripple={{color: '#0003'}} onPress={() => setPresses(n => n + 1)} style={{padding: 12, backgroundColor: '#eee'}}>
        <Text>android_ripple: not folded</Text>
        <Text>second child</Text>
      </Pressable>
      <Text testID="fold-pressable-ripple-presses">presses: {presses}</Text>
    </View>
  );
}

function SpreadProps() {
  const rest = {testID: 'fold-spread', style: {padding: 8, backgroundColor: '#eee'}};
  return (
    <View testID="fold-spread-root">
      <View {...rest}>
        <Text testID="fold-spread-a">spread props: not folded</Text>
      </View>
    </View>
  );
}

function StringChild() {
  return (
    <View testID="fold-string-root">
      <View testID="fold-string" style={{padding: 8, backgroundColor: '#eee'}}>
        <Text testID="fold-string-a">a</Text>
      </View>
      <Text testID="fold-string-note">A string child of a View is not folded.</Text>
    </View>
  );
}

function KeyBelowRoot() {
  const [order, setOrder] = React.useState(['a', 'b', 'c']);
  return (
    <View testID="fold-key-root">
      <View testID="fold-key-list">
        {order.map(k => (
          <Text key={k} testID={`fold-key-${k}`}>{k}</Text>
        ))}
      </View>
      <Button testID="fold-key-reverse" title="Reverse" onPress={() => setOrder(o => [...o].reverse())} />
    </View>
  );
}

function ObservedElement() {
  const [n, setN] = React.useState(0);
  const child = <Text testID="fold-observed-child">child {n}</Text>;
  const count = React.Children.count(child);
  const cloned = React.cloneElement(child, {style: {color: '#d94a4a'}});
  return (
    <View testID="fold-observed-root">
      <View testID="fold-observed">{cloned}</View>
      <Text testID="fold-observed-count">Children.count: {count}</Text>
      <Button testID="fold-observed-inc" title="Update" onPress={() => setN(c => c + 1)} />
    </View>
  );
}

function RefOnFolded() {
  const ref = React.useRef(null);
  const [out, setOut] = React.useState('');
  return (
    <View testID="fold-ref-root">
      <View testID="fold-ref-box" ref={ref} style={{...box, width: 90}} collapsable={false}>
        <Text>ref</Text>
        <Text>target</Text>
      </View>
      <Button testID="fold-ref-measure" title="Measure" onPress={() => ref.current.measure((x, y, w, h) => setOut(`${Math.round(w)}x${Math.round(h)}`))} />
      <Text testID="fold-ref-out">{out}</Text>
    </View>
  );
}

function StateSurvives() {
  const [parent, setParent] = React.useState(0);
  const [keyed, setKeyed] = React.useState(0);
  return (
    <View testID="fold-state-root">
      <Counter key={keyed}>{n => <Card title="Inside" count={n} footer={<Text testID="fold-state-parent">parent {parent}</Text>} />}</Counter>
      <Button testID="fold-state-parent-update" title="Update parent" onPress={() => setParent(n => n + 1)} />
      <Button testID="fold-state-key" title="Change key" onPress={() => setKeyed(n => n + 1)} />
    </View>
  );
}

function ContainerAllowlist() {
  return (
    <View testID="fold-containers-root">
      <View testID="fold-containers" style={{padding: 8, backgroundColor: '#eee'}}>
        <Pressable testID="fold-containers-pressable"><Text>pressable</Text><Text>child</Text></Pressable>
        <Text testID="fold-containers-text">text</Text>
      </View>
    </View>
  );
}

function CapitalizedFunction() {
  const Item = ({label}) => <Text testID={`fold-fn-${label}`}>{label}</Text>;
  const items = ['x', 'y'].map(label => Item({label}));
  return (
    <View testID="fold-fn-root">
      <View testID="fold-fn">{items}</View>
      <Text testID="fold-fn-note">A capitalized function called, not used as JSX, is not folded.</Text>
    </View>
  );
}

function TemplateRepeat() {
  const [n, setN] = React.useState(3);
  const rows = Array.from({length: n}, (_, i) => i);
  return (
    <View testID="fold-template-root">
      {rows.map(i => (
        <View key={i} testID={`fold-template-${i}`} style={{flexDirection: 'row', padding: 4}}>
          <Text>row</Text>
          <Text testID={`fold-template-n-${i}`}>{i}</Text>
        </View>
      ))}
      <Button testID="fold-template-more" title="Add row" onPress={() => setN(c => c + 1)} />
      <Button testID="fold-template-fewer" title="Remove row" onPress={() => setN(c => Math.max(0, c - 1))} />
      <Text testID="fold-template-count">{n}</Text>
    </View>
  );
}

function TemplateRootExtras() {
  return (
    <View testID="fold-root-extras-root">
      <View testID="fold-root-extras" style={{padding: 8, backgroundColor: '#eee'}}>
        <Text testID="fold-root-extras-a">a</Text>
        <Text>b</Text>
      </View>
    </View>
  );
}

export default {
  moduleKey: 'LoomFolding',
  title: 'LOOM Folding',
  description: 'Which trees fold into one block, which stay as React Native builds them, and that output is the same either way.',
  category: 'Loom',
  examples: [
    {name: 'static-tree', title: 'LOOM: a static tree folds', render: StaticTree},
    {name: 'dynamic-slots', title: 'LOOM: slots and holes update without a render', render: DynamicSlots},
    {name: 'pressable-row', title: 'LOOM: a Pressable folds with its press handling', render: PressableRow},
    {name: 'pressable-unfolded', title: 'LOOM: a Pressable with android_ripple stays unfolded', render: PressableUnfolded},
    {name: 'spread-props', title: 'LOOM: spread props do not fold', render: SpreadProps},
    {name: 'string-child', title: 'LOOM: a string child of a View does not fold', render: StringChild},
    {name: 'key-below-root', title: 'LOOM: a key below the root does not fold', render: KeyBelowRoot},
    {name: 'observed-element', title: 'LOOM: an element another component reads does not fold', render: ObservedElement},
    {name: 'ref-on-folded', title: 'LOOM: refs on a folded tree', render: RefOnFolded},
    {name: 'state-survives', title: 'LOOM: state survives a parent update and a key change resets it', render: StateSurvives},
    {name: 'container-allowlist', title: 'LOOM: React Native containers fold what they are handed', render: ContainerAllowlist},
    {name: 'capitalized-function', title: 'LOOM: a capitalized function not used as JSX does not fold', render: CapitalizedFunction},
    {name: 'template-repeat', title: 'LOOM: a template instance repeated in a map', render: TemplateRepeat},
    {name: 'template-root-extras', title: 'LOOM: a template instance root carries no extras', render: TemplateRootExtras},
  ],
};
