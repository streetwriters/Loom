import * as React from 'react';
import {Button, FlatList, Pressable, SectionList, Text, View} from 'react-native';
import {LoomList} from '@react-native-loom/list';

export const supported = LoomList != null;

export function makeData(n, height = i => 48, start = 0) {
  return Array.from({length: n}, (_, i) => ({id: `k${start + i}`, title: `Row ${start + i}`, h: height(start + i), n: start + i}));
}

export const heights = {
  uniform: () => 48,
  varied: i => 32 + ((i * 37) % 70),
  tall: () => 120,
  tiny: () => 8,
};

export function makeSections(count, per, height = () => 48) {
  return Array.from({length: count}, (_, s) => ({key: `s${s}`, title: `Section ${s}`, data: makeData(per, height, s * per)}));
}

export function Row({item, extra, info, onPress}) {
  const body = (
    <View testID={`row-${item.id}`} style={{height: item.h, paddingHorizontal: 12, justifyContent: 'center', backgroundColor: item.n % 2 ? '#f3f3f3' : '#e6eef7'}}>
      <Text testID={`row-text-${item.id}`}>{item.title}{extra != null ? ` [${String(extra)}]` : ''}</Text>
      {info != null ? <Text testID={`row-info-${item.id}`} style={{fontSize: 10}}>{info}</Text> : null}
    </View>
  );
  return onPress ? <Pressable testID={`row-press-${item.id}`} onPress={() => onPress(item)}>{body}</Pressable> : body;
}

const small = {margin: 1};
function Btn({id, title, onPress}) {
  return <Button testID={id} title={title} onPress={onPress} />;
}

// One list under a fixed box, with the same controls for every case. `vary` maps a prop to the values the buttons set;
// the last button of each resets the prop to undefined.
export function ListCase({
  id,
  n = 20,
  height = heights.uniform,
  sections,
  props = {},
  vary = {},
  rowInfo,
  onRowPress,
  box = {height: 300},
  twin = false,
  extraRow = false,
  skipControls = false,
  renderRow,
  children,
}) {
  const [data, setData] = React.useState(() => makeData(n, height));
  const [secs, setSecs] = React.useState(() => (sections ? makeSections(sections.count, sections.per, height) : null));
  const [extra, setExtra] = React.useState(0);
  const [log, setLog] = React.useState('');
  const [overrides, setOverrides] = React.useState({});
  const [mounted, setMounted] = React.useState(true);
  const ref = React.useRef(null);
  const next = React.useRef(n);
  const push = React.useCallback(m => setLog(l => `${l}${m};`), []);
  const ctx = {log: push, ref, setData};
  const staticProps = typeof props === 'function' ? props(ctx) : props;
  const merged = {...staticProps};
  for (const [k, v] of Object.entries(overrides)) {
    if (v === undefined) delete merged[k];
    else merged[k] = v;
  }
  const render =
    renderRow ??
    (({item, index, previous, next: nxt, section}) => (
      <Row
        item={item}
        extra={extraRow ? extra : null}
        info={rowInfo ? rowInfo({index, previous, next: nxt, section}) : null}
        onPress={onRowPress ? it => onRowPress(it, push) : undefined}
      />
    ));
  const common = {keyExtractor: it => it.id, extraData: extraRow ? extra : undefined};
  let list;
  if (!mounted) {
    list = <Text testID={`${id}-unmounted`}>unmounted</Text>;
  } else if (twin) {
    const flat = {...merged};
    delete flat.masonry;
    delete flat.estimatedItemSize;
    delete flat.itemGap;
    delete flat.columnGap;
    delete flat.getItemSpan;
    delete flat.getItemType;
    delete flat.isStickyItem;
    delete flat.reorderable;
    list = secs ? (
      <SectionList ref={ref} sections={secs} renderItem={({item, index, section}) => render({item, index, section})} keyExtractor={it => it.id} {...flat} />
    ) : (
      <FlatList ref={ref} data={data} renderItem={({item, index}) => render({item, index, previous: data[index - 1], next: data[index + 1]})} {...common} {...flat} />
    );
  } else if (!supported) {
    list = <Text testID={`${id}-fallback`}>LoomList needs the Loom renderer; stock React Native renders no LoomList.</Text>;
  } else {
    list = secs ? (
      <LoomList ref={ref} sections={secs} renderItem={render} {...common} {...merged} />
    ) : (
      <LoomList ref={ref} data={data} renderItem={render} {...common} {...merged} />
    );
  }
  return (
    <View testID={id}>
      <View testID={`${id}-box`} style={box}>
        {list}
      </View>
      <Text testID={`${id}-count`}>count: {secs ? secs.reduce((s, x) => s + x.data.length, 0) : data.length}</Text>
      <Text testID={`${id}-events`}>{log}</Text>
      {children ? children(ctx) : null}
      {skipControls ? null : (
        <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>
          {[0, 1, 5, 20, 200, 2000].map(size => (
            <Btn key={size} id={`${id}-size-${size}`} title={`${size}`} onPress={() => { next.current = size; setData(makeData(size, height)); if (secs) setSecs(makeSections(Math.max(1, Math.min(size, 5)), Math.ceil(size / 5), height)); }} />
          ))}
          <Btn id={`${id}-prepend`} title="Prepend" onPress={() => { const start = -++next.current; setData(d => [{...makeData(1, height, 0)[0], id: `p${start}`, title: `Prepended ${-start}`, n: 1}, ...d]); }} />
          <Btn id={`${id}-append`} title="Append" onPress={() => setData(d => [...d, ...makeData(1, height, d.length + 1000 + next.current++)])} />
          <Btn id={`${id}-remove`} title="Remove first" onPress={() => setData(d => d.slice(1))} />
          <Btn id={`${id}-remove-last`} title="Remove last" onPress={() => setData(d => d.slice(0, -1))} />
          <Btn id={`${id}-shuffle`} title="Reverse" onPress={() => setData(d => [...d].reverse())} />
          <Btn id={`${id}-edit`} title="Edit first" onPress={() => setData(d => d.map((x, i) => (i ? x : {...x, title: `${x.title}*`})))} />
          <Btn id={`${id}-extra`} title="extraData" onPress={() => setExtra(e => e + 1)} />
          <Btn id={`${id}-toggle-mount`} title="Remount" onPress={() => { setMounted(false); setTimeout(() => setMounted(true), 50); }} />
          <Btn id={`${id}-unmount`} title="Unmount" onPress={() => setMounted(m => !m)} />
          <Btn id={`${id}-rapid`} title="Rapid x20" onPress={() => { for (let i = 0; i < 20; i++) setData(d => (i % 2 ? d.slice(1) : [...d, ...makeData(1, height, 5000 + d.length + i)])); }} />
          <Btn id={`${id}-clear-log`} title="Clear log" onPress={() => setLog('')} />
        </View>
      )}
      {Object.entries(vary).map(([prop, values]) => (
        <View key={prop} style={{flexDirection: 'row', flexWrap: 'wrap'}}>
          {values.map((v, i) => (
            <Btn key={i} id={`${id}-set-${prop}-${i}`} title={`${prop}=${typeof v === 'function' ? 'fn' : JSON.stringify(v)}`} onPress={() => setOverrides(o => ({...o, [prop]: v}))} />
          ))}
          <Btn id={`${id}-reset-${prop}`} title={`reset ${prop}`} onPress={() => setOverrides(o => ({...o, [prop]: undefined}))} />
        </View>
      ))}
    </View>
  );
}

// The suffixes of the buttons and outputs a case exposes, for the generated flows.
export function listControls(vary = {}) {
  const sets = Object.entries(vary).flatMap(([prop, values]) => [...values.map((_, i) => `set-${prop}-${i}`), `reset-${prop}`]);
  return ['size-1', 'size-200', 'prepend', 'append', 'remove', 'edit', 'shuffle', 'extra', 'toggle-mount', ...sets];
}
export const LIST_OUTS = ['count', 'events'];
