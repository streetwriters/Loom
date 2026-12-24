import * as React from 'react';
import {Button, FlatList, I18nManager, Image, Modal, RefreshControl, ScrollView, Text, View} from 'react-native';
import {useLoomSignal, useLoomStore} from 'react-native-loom';
import {LoomList, registerListAdapter, registerListProcessor} from '@react-native-loom/list';
import {ViewTransition} from 'react';
import {LIST_OUTS, ListCase, Row, heights, makeData, listControls, supported} from './lists.shared';

// Target: 120 examples, written: 119 (RNTester's FlatListExample has about 40). Every case shows a fixed-height list with the same
// controls: resize, prepend, append, remove, reverse, edit, extraData, remount, rapid changes, and per-prop value
// buttons that end with a reset to undefined. FlatList twins mark parity.

const Btn = ({id, title, onPress}) => (
  <Text testID={id} accessibilityRole="button" onPress={onPress} style={{padding: 6, margin: 2, backgroundColor: '#dde', fontSize: 12}}>
    {title}
  </Text>
);

const scrollControls = id => ctx => (
  <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>
    {[['start', 0], ['center', 0], ['end', 0]].map(([align]) => (
      <Btn key={align} id={`${id}-to-index-${align}`} title={`index 10 ${align}`} onPress={() => ctx.ref.current?.scrollToIndex({index: 10, align, animated: false})} />
    ))}
    <Btn id={`${id}-to-index-offset`} title="index 10 offset 20" onPress={() => ctx.ref.current?.scrollToIndex({index: 10, offset: 20, animated: false})} />
    <Btn id={`${id}-to-index-animated`} title="index 15 animated" onPress={() => ctx.ref.current?.scrollToIndex({index: 15, animated: true})} />
    <Btn id={`${id}-to-key`} title="key k12" onPress={() => ctx.ref.current?.scrollToKey({key: 'k12', animated: false})} />
    <Btn id={`${id}-to-offset`} title="offset 300" onPress={() => ctx.ref.current?.scrollToOffset({offset: 300, animated: false})} />
    <Btn id={`${id}-to-end`} title="end" onPress={() => ctx.ref.current?.scrollToEnd({animated: false})} />
    <Btn id={`${id}-to-start`} title="start" onPress={() => ctx.ref.current?.scrollToStart({animated: false})} />
    <Btn id={`${id}-anchor`} title="anchor" onPress={() => ctx.log(JSON.stringify(ctx.ref.current?.getAnchor?.()))} />
  </View>
);

const cases = [];
// name, title, config, twin?: also register a FlatList twin
function add(name, title, config, {twin = false, platform} = {}) {
  const controls = listControls(config.vary);
  cases.push({name, title: `LOOM: ${title}`, platform, controls, outs: LIST_OUTS, render: () => <ListCase id={name} {...config} />});
  if (twin) cases.push({name: `${name}-flatlist`, title: `LOOM: ${title} (FlatList twin)`, platform, controls, outs: LIST_OUTS, render: () => <ListCase id={`${name}-flatlist`} twin {...config} />});
}

// ---- expressions over an item, evaluated natively for the rows a cell is recycled for --------------------------------------
const tagged = Array.from({length: 40}, (_, i) => ({id: `t${i}`, title: `élève ß ж ${i}`, tags: i % 2 ? ['new', 'sale'] : ['old']}));
function ExpressionRow({item}) {
  return (
    <View testID={`expr-${item.id}`} style={{height: 48, justifyContent: 'center', backgroundColor: item.tags.includes('sale') ? '#cfe8cf' : '#f3f3f3'}}>
      <Text testID={`expr-title-${item.id}`}>{item.title.toUpperCase()}</Text>
      <Text testID={`expr-tags-${item.id}`} style={{fontSize: 10}}>{item.tags.includes('sale') ? 'on sale' : 'full price'} at {item.tags.indexOf('sale')} of {item.tags.slice(0, 1).length}</Text>
    </View>
  );
}
cases.push({
  name: 'row-expressions',
  title: 'LOOM: array and Unicode string methods in recycled rows',
  render: () => (
    <View testID="row-expressions-root" style={{height: 300}}>
      {supported ? <LoomList testID="row-expressions-list" data={tagged} keyExtractor={item => item.id} renderItem={({item}) => <ExpressionRow item={item} />} /> : null}
    </View>
  ),
});

// ---- renders React throws away: a row's host views register with their cell only once the commit creates them ----------
const interrupted = {renders: 0, commits: 0};
// Counts the row's renders and commits, and takes a couple of milliseconds so a render yields to the timer below.
function RowProbe() {
  interrupted.renders += 1;
  React.useLayoutEffect(() => {
    interrupted.commits += 1;
  });
  const until = Date.now() + 2;
  while (Date.now() < until);
  return null;
}
const urgentStore = {
  value: 0,
  listeners: new Set(),
  get: () => urgentStore.value,
  subscribe: l => {
    urgentStore.listeners.add(l);
    return () => urgentStore.listeners.delete(l);
  },
  bump: () => {
    urgentStore.value += 1;
    urgentStore.listeners.forEach(l => l());
  },
};
const inlineBox = {height: 240};
// Inline LoomList with an inline renderItem, so react-native-loom/babel compiles the row's host views into bindings.
function InterruptedList() {
  // New item data reaches a compiled row without a render, so each restart mounts a new list. React lets only an urgent
  // update interrupt a transition: a store's update always is one.
  const urgent = React.useSyncExternalStore(urgentStore.subscribe, urgentStore.get);
  const [{data, mount}, setList] = React.useState(() => ({data: makeData(30, heights.uniform), mount: 0}));
  const remount = suffix => setList(l => ({data: l.data.map(x => ({...x, title: `${x.title}${suffix}`})), mount: l.mount + 1}));
  const [discarded, setDiscarded] = React.useState('');
  const [unplaced, setUnplaced] = React.useState('');
  return (
    <View testID="render-interrupted-root">
      <Button
        testID="render-interrupted-restart"
        title="Restart"
        onPress={() => {
          interrupted.renders = 0;
          interrupted.commits = 0;
          React.startTransition(() => remount('a'));
          setTimeout(urgentStore.bump, 8);
          setTimeout(() => {
            setDiscarded(String(interrupted.renders - interrupted.commits));
            setUnplaced(String(globalThis.__LOOM_UNPLACED__ ?? 'off'));
          }, 1500);
        }}
      />
      <Text testID="render-interrupted-discarded">{discarded}</Text>
      <Text testID="render-interrupted-unplaced">{unplaced}</Text>
      {supported ? (
        <View style={inlineBox}>
          <LoomList
            key={`${mount}.${urgent}`}
            data={data}
            keyExtractor={it => it.id}
            renderItem={({item}) => (
              <View style={{height: 40, paddingHorizontal: 12, justifyContent: 'center'}}>
                <Text>{item.title}</Text>
                <RowProbe />
              </View>
            )}
          />
        </View>
      ) : (
        <Text testID="render-interrupted-fallback">LoomList needs the Loom renderer.</Text>
      )}
    </View>
  );
}
// Android only: on iOS React Native runs timers on the JavaScript thread, where they cannot interrupt a render.
cases.push({name: 'render-interrupted', platform: 'android', title: 'LOOM: rows whose render a restart interrupts keep their bindings', render: () => <InterruptedList />});
class RowBoundary extends React.Component {
  state = {error: null};
  static getDerivedStateFromError(error) {
    return {error};
  }
  render() {
    return this.state.error ? <Text testID={this.props.caughtId ?? 'render-sibling-throws-caught'}>{String(this.state.error.message)}</Text> : this.props.children;
  }
}
function Thrower({bad}) {
  if (bad) throw new Error('row render failed');
  return null;
}
function SiblingThrowsList() {
  const data = React.useMemo(() => makeData(12, heights.uniform), []);
  const [unplaced, setUnplaced] = React.useState('');
  React.useEffect(() => {
    const timer = setTimeout(() => setUnplaced(String(globalThis.__LOOM_UNPLACED__ ?? 'off')), 1500);
    return () => clearTimeout(timer);
  }, []);
  return (
    <View testID="render-sibling-throws-root">
      <Text testID="render-sibling-throws-unplaced">{unplaced}</Text>
      {supported ? (
        <View style={inlineBox}>
          <LoomList
            data={data}
            keyExtractor={it => it.id}
            renderItem={({item, index}) => (
              <RowBoundary>
                <View style={{height: 40, paddingHorizontal: 12, justifyContent: 'center'}}>
                  <Text>{item.title}</Text>
                </View>
                <Thrower bad={index === 3} />
              </RowBoundary>
            )}
          />
        </View>
      ) : (
        <Text testID="render-sibling-throws-fallback">LoomList needs the Loom renderer.</Text>
      )}
    </View>
  );
}
cases.push({name: 'render-sibling-throws', title: 'LOOM: a sibling that throws after a bound row view was created', render: () => <SiblingThrowsList />});

function MissingFieldList() {
  const data = React.useMemo(() => makeData(8, heights.uniform).map(it => (it.n === 0 ? it : {...it, a: {b: it.title}})), []);
  const List = supported ? LoomList : FlatList;
  return (
    <RowBoundary caughtId="missing-field-throws-caught">
      <View testID="missing-field-throws-root" style={inlineBox}>
        <List
          data={data}
          keyExtractor={it => it.id}
          renderItem={({item}) => (
            <View style={{height: 40, paddingHorizontal: 12, justifyContent: 'center'}}>
              <Text>{item.a.b}</Text>
            </View>
          )}
        />
      </View>
    </RowBoundary>
  );
}
cases.push({name: 'missing-field-throws', title: 'LOOM: a shown row element that reads a missing field throws, as under Fabric', render: () => <MissingFieldList />});

// ---- data -----------------------------------------------------------------------------------------------------
add('data-basic', 'data: 20 rows', {n: 20}, {twin: true});
add('data-empty', 'data: empty with ListEmptyComponent', {n: 0, props: {ListEmptyComponent: <Text testID="empty-view">nothing here</Text>}}, {twin: true});
add('data-single', 'data: one row', {n: 1}, {twin: true});
add('data-large', 'data: 2000 rows', {n: 2000, height: heights.varied});
add('data-tiny-rows', 'data: 8pt rows', {n: 100, height: heights.tiny});
add('data-tall-rows', 'data: rows taller than the list', {n: 6, height: heights.tall, box: {height: 100}});
add('data-varied-heights', 'data: varied heights', {n: 60, height: heights.varied}, {twin: true});
add('data-not-items', 'data: data that is not items (numbers as keys)', {n: 10, props: {keyExtractor: it => String(it.n)}});
add('key-extractor-index', 'keyExtractor: key from the index', {n: 10, props: {keyExtractor: (it, i) => `i${i}`}});
add('extra-data', 'extraData: rows read an outside value', {n: 12, extraRow: true}, {twin: true});
add('extra-data-missing', 'extraData: a change without it', {n: 12, extraRow: true, props: {extraData: undefined}});

// ---- sections -------------------------------------------------------------------------------------------------
const sectionProps = {
  renderSectionHeader: ({section}) => <Text testID={`header-${section.key}`} style={{backgroundColor: '#ccd', padding: 6}}>{section.title}</Text>,
  renderSectionFooter: ({section}) => <Text testID={`footer-${section.key}`} style={{fontSize: 10, padding: 2}}>end of {section.title}</Text>,
};
add('sections-basic', 'sections with header and footer', {sections: {count: 4, per: 5}, props: sectionProps}, {twin: true});
add('sections-sticky', 'sections: stickySectionHeaders', {sections: {count: 4, per: 8}, props: {...sectionProps, stickySectionHeaders: true}, vary: {stickySectionHeaders: [true, false]}});
add('sections-empty-section', 'sections: an empty section', {sections: {count: 3, per: 0}, props: sectionProps});
add('sections-single', 'sections: one section', {sections: {count: 1, per: 12}, props: sectionProps});
add('sections-render-info', 'renderItem info: index, neighbours and section', {sections: {count: 2, per: 4}, props: sectionProps, rowInfo: ({index, previous, next, section}) => `i${index} p${previous?.n ?? '-'} n${next?.n ?? '-'} s${section?.key ?? '-'}`});
add('render-info', 'renderItem info: index and neighbours', {n: 6, rowInfo: ({index, previous, next}) => `i${index} p${previous?.n ?? '-'} n${next?.n ?? '-'}`});

// ---- rows -----------------------------------------------------------------------------------------------------
add('item-type', 'getItemType: two row types', {n: 40, props: {getItemType: (it, i) => (i % 3 === 0 ? 'wide' : 'row')}, height: i => (i % 3 === 0 ? 96 : 40)});
add('item-type-number', 'getItemType: numbers as types', {n: 20, props: {getItemType: (it, i) => i % 2}});
add('header-component', 'ListHeaderComponent: a component, an element, then undefined', {n: 10, vary: {ListHeaderComponent: [() => <Text testID="header-component">component header</Text>, <Text testID="header-element">element header</Text>, null]}});
add('footer-component', 'ListFooterComponent: a component, an element, then undefined', {n: 10, vary: {ListFooterComponent: [() => <Text testID="footer-component">component footer</Text>, <Text testID="footer-element">element footer</Text>, null]}});
add('empty-component', 'ListEmptyComponent: a component, an element, then undefined', {n: 0, vary: {ListEmptyComponent: [() => <Text testID="empty-component">component empty</Text>, <Text testID="empty-element">element empty</Text>, null]}});
add('header-footer-empty', 'header, footer and empty together', {n: 0, props: {ListHeaderComponent: <Text testID="all-header">H</Text>, ListFooterComponent: <Text testID="all-footer">F</Text>, ListEmptyComponent: <Text testID="all-empty">E</Text>}}, {twin: true});

// ---- layout ---------------------------------------------------------------------------------------------------
add('horizontal', 'horizontal', {n: 30, props: {horizontal: true}, box: {height: 80}, renderRow: ({item}) => <View testID={`row-${item.id}`} style={{width: 80, height: 60, margin: 2, backgroundColor: '#e6eef7'}}><Text>{item.title}</Text></View>, vary: {horizontal: [true, false]}}, {twin: true});
add('inverted', 'inverted', {n: 20, props: {inverted: true}, vary: {inverted: [true, false]}}, {twin: true});
for (const cols of [1, 2, 3, 5]) add(`columns-${cols}`, `numColumns ${cols}`, {n: 30, props: {numColumns: cols}, height: heights.varied}, {twin: true});
add('columns-change', 'numColumns: change and reset', {n: 30, props: {numColumns: 2}, vary: {numColumns: [1, 3, 4]}});
add('masonry', 'masonry', {n: 40, props: {numColumns: 2, masonry: true}, height: heights.varied, vary: {masonry: [true, false]}});
add('masonry-three', 'masonry in three columns', {n: 60, props: {numColumns: 3, masonry: true}, height: heights.varied});
add('item-span', 'getItemSpan: full-width items in a grid', {n: 30, props: {numColumns: 3, getItemSpan: (it, i) => (i % 7 === 0 ? 'full' : 1)}});
add('item-gap', 'itemGap', {n: 15, props: {itemGap: 8}, vary: {itemGap: [0, 8, 32, 200]}});
add('column-gap', 'columnGap', {n: 15, props: {numColumns: 2, columnGap: 12}, vary: {columnGap: [0, 12, 60]}});
add('estimated-size', 'estimatedItemSize', {n: 100, height: heights.varied, props: {estimatedItemSize: 64}, vary: {estimatedItemSize: [1, 64, 500]}});
add('content-container-style', 'contentContainerStyle padding', {n: 10, props: {contentContainerStyle: {padding: 16}}, vary: {contentContainerStyle: [{padding: 0}, {paddingHorizontal: 40, paddingVertical: 4}]}});
add('align-at-end', 'alignItemsAtEnd with short content', {n: 3, props: {alignItemsAtEnd: true}, vary: {alignItemsAtEnd: [true, false]}});
add('align-at-end-long', 'alignItemsAtEnd with long content', {n: 50, props: {alignItemsAtEnd: true}});
add('list-id', 'listId remembers the average row size', {n: 30, height: heights.varied, props: {listId: 'rntester-list'}});
add('item-layout', 'getItemLayout is accepted and not used', {n: 20, props: {getItemLayout: (d, i) => ({length: 48, offset: 48 * i, index: i})}});

// ---- sticky ---------------------------------------------------------------------------------------------------
add('sticky-item', 'isStickyItem', {n: 40, props: {isStickyItem: (it, i) => i % 10 === 0}, vary: {isStickyItem: [(it, i) => i % 5 === 0]}});
add('sticky-indices', 'stickyHeaderIndices', {n: 40, props: {stickyHeaderIndices: [0, 10, 20]}, vary: {stickyHeaderIndices: [[5], []]}}, {twin: true});
add('sticky-with-header', 'stickyHeaderIndices with ListHeaderComponent as 0', {n: 40, props: {ListHeaderComponent: <Text testID="sticky-lh" style={{padding: 8, backgroundColor: '#fcc'}}>list header</Text>, stickyHeaderIndices: [0, 8]}});

// ---- scrolling ------------------------------------------------------------------------------------------------
add('initial-index', 'initialScrollIndex', {n: 100, props: {initialScrollIndex: 40}, vary: {initialScrollIndex: [0, 99, 500, -1]}});
add('initial-index-align', 'initialScrollAlign', {n: 100, props: {initialScrollIndex: 40, initialScrollAlign: 'center'}, vary: {initialScrollAlign: ['start', 'center', 'end']}});
add('initial-key', 'initialScrollKey', {n: 100, props: {initialScrollKey: 'k60'}, vary: {initialScrollKey: ['k0', 'missing']}});
add('initial-offset', 'initialScrollOffset', {n: 100, props: {initialScrollOffset: 500}, vary: {initialScrollOffset: [0, 100000]}});
add('maintain-end', 'maintainScrollAtEnd', {n: 30, props: {maintainScrollAtEnd: true, initialScrollIndex: 29, initialScrollAlign: 'end'}, vary: {maintainScrollAtEnd: [true, {threshold: 0.1}, false]}});
add('maintain-visible', 'maintainVisibleContentPosition on prepend', {n: 50, props: {initialScrollIndex: 25, maintainVisibleContentPosition: {minIndexForVisible: 0}}});
add('start-reached', 'onStartReached and its threshold', {n: 30, props: ctx => ({initialScrollIndex: 15, onStartReached: e => ctx.log(`start ${Math.round(e.distanceFromStart)}`), onStartReachedThreshold: 1}), vary: {onStartReachedThreshold: [0, 0.5, 5]}});
add('end-reached', 'onEndReached and its threshold', {n: 30, props: ctx => ({onEndReached: e => ctx.log(`end ${Math.round(e.distanceFromEnd)}`), onEndReachedThreshold: 1}), vary: {onEndReachedThreshold: [0, 0.5, 5]}}, {twin: true});
add('scroll-methods', 'scrollToIndex, scrollToKey, scrollToOffset, scrollToEnd, scrollToStart, getAnchor', {n: 60, height: heights.varied, children: scrollControls('scroll-methods')});
add('scroll-methods-horizontal', 'scroll methods on a horizontal list', {n: 60, props: {horizontal: true}, box: {height: 80}, children: scrollControls('scroll-methods-horizontal'), renderRow: ({item}) => <View testID={`row-${item.id}`} style={{width: 80, height: 60, margin: 2, backgroundColor: '#e6eef7'}}><Text>{item.title}</Text></View>});
add('scroll-methods-inverted', 'scroll methods on an inverted list', {n: 60, props: {inverted: true}, children: scrollControls('scroll-methods-inverted')});

function Refreshing() {
  const [refreshing, setRefreshing] = React.useState(false);
  const [count, setCount] = React.useState(0);
  return (
    <View testID="refresh-case">
      <ListCase
        id="refresh"
        n={20}
        props={{refreshControl: <RefreshControl refreshing={refreshing} onRefresh={() => { setCount(c => c + 1); setRefreshing(true); setTimeout(() => setRefreshing(false), 400); }} />}}
      />
      <Text testID="refresh-count">refreshes: {count}</Text>
      <Btn id="refresh-trigger" title="Refresh" onPress={() => { setCount(c => c + 1); setRefreshing(true); setTimeout(() => setRefreshing(false), 400); }} />
    </View>
  );
}
cases.push({name: 'refresh-control', title: 'LOOM: refreshControl', render: Refreshing});

function RefreshStyle() {
  const [styled, setStyled] = React.useState(true);
  const [refreshing, setRefreshing] = React.useState(false);
  return (
    <View testID="refresh-style-case">
      <ListCase
        id="refresh-style"
        n={20}
        props={{
          keyboardDismissMode: styled ? 'on-drag' : undefined,
          showsIndicator: styled ? false : undefined,
          refreshControl: <RefreshControl refreshing={refreshing} tintColor={styled ? 'tomato' : undefined} colors={undefined} title={styled ? 'Loading' : undefined} titleColor={styled ? 'rgb(0, 128, 0)' : undefined} onRefresh={() => setRefreshing(true)} />,
        }}
      />
      <Btn id="refresh-style-refresh" title="Start or stop refreshing" onPress={() => setRefreshing(on => !on)} />
      <Btn id="refresh-style-toggle" title="Remove the colors and the title" onPress={() => setStyled(on => !on)} />
    </View>
  );
}
cases.push({name: 'refresh-style', title: 'LOOM: refreshControl with named colors, then without', render: RefreshStyle});
add('scroll-end', 'an animated scroll reports its end and the rows it stopped at', {
  n: 60,
  props: ctx => ({onMomentumScrollEnd: e => ctx.log(`end ${Math.round(e.nativeEvent.contentOffset.y)}`), onItemsShown: keys => ctx.log(`shown ${keys.length}`)}),
  children: scrollControls('scroll-end'),
});

// ---- visibility -----------------------------------------------------------------------------------------------
const viewableLog = ctx => ({onViewableItemsChanged: ({viewableItems, changed}) => ctx.log(`v${viewableItems.length} c${changed.length}`)});
add('viewable', 'onViewableItemsChanged', {n: 40, props: viewableLog}, {twin: true});
add('viewable-percent', 'viewabilityConfig itemVisiblePercentThreshold', {n: 40, props: ctx => ({...viewableLog(ctx), viewabilityConfig: {itemVisiblePercentThreshold: 50}}), vary: {viewabilityConfig: [{itemVisiblePercentThreshold: 100}, {itemVisiblePercentThreshold: 1}]}}, {twin: true});
add('viewable-area', 'viewabilityConfig viewAreaCoveragePercentThreshold', {n: 40, props: ctx => ({...viewableLog(ctx), viewabilityConfig: {viewAreaCoveragePercentThreshold: 50}})}, {twin: true});
add('viewable-min-time', 'viewabilityConfig minimumViewTime', {n: 40, props: ctx => ({...viewableLog(ctx), viewabilityConfig: {itemVisiblePercentThreshold: 50, minimumViewTime: 500}})}, {twin: true});
add('items-shown', 'onItemsShown', {n: 60, props: ctx => ({onItemsShown: keys => ctx.log(`shown ${keys.length}`)})});

// ---- reordering -----------------------------------------------------------------------------------------------
const reorderProps = ctx => ({reorderable: true, onReorder: e => ctx.log(`${e.key} ${e.fromIndex}>${e.toIndex}`)});
add('reorder-basic', 'reorderable', {n: 12, props: reorderProps, vary: {reorderable: [true, false]}});
add('reorder-section', 'reorderScope section', {sections: {count: 3, per: 4}, props: ctx => ({...reorderProps(ctx), reorderScope: 'section', ...sectionProps}), vary: {reorderScope: ['list', 'section']}});
add('reorder-sections-list', 'reorderScope list across sections', {sections: {count: 3, per: 4}, props: ctx => ({...reorderProps(ctx), reorderScope: 'list', ...sectionProps})});
add('reorder-draggable', 'isItemDraggable: locked rows', {n: 12, props: ctx => ({...reorderProps(ctx), isItemDraggable: (it, i) => i % 3 !== 0})});
add('reorder-droppable', 'isItemDroppable: protected rows', {n: 12, props: ctx => ({...reorderProps(ctx), isItemDroppable: (it, i) => i !== 5})});
add('reorder-grid', 'reorder in a grid', {n: 18, props: ctx => ({...reorderProps(ctx), numColumns: 3}), height: () => 60});
add('reorder-masonry', 'reorder in masonry', {n: 18, props: ctx => ({...reorderProps(ctx), numColumns: 2, masonry: true}), height: heights.varied});
add('reorder-settle', 'settleReorder accepts or undoes the move', {n: 10, props: ctx => ({reorderable: true, onReorder: e => ctx.log(`moved ${e.key} to ${e.toIndex}`)}), children: ctx => (
  <View style={{flexDirection: 'row'}}>
    <Btn id="settle-accept" title="Accept" onPress={() => ctx.ref.current?.settleReorder(true)} />
    <Btn id="settle-reject" title="Reject" onPress={() => ctx.ref.current?.settleReorder(false)} />
  </View>
)});
add('reorder-horizontal', 'reorder in a horizontal list', {n: 12, props: ctx => ({...reorderProps(ctx), horizontal: true}), box: {height: 80}, renderRow: ({item}) => <View testID={`row-${item.id}`} style={{width: 80, height: 60, margin: 2, backgroundColor: '#e6eef7'}}><Text>{item.title}</Text></View>});

function BetweenLists() {
  const [left, setLeft] = React.useState(() => makeData(6));
  const [right, setRight] = React.useState(() => makeData(6, heights.uniform, 100));
  const [log, setLog] = React.useState('');
  if (!supported) return <Text testID="between-fallback">LoomList needs the Loom renderer.</Text>;
  const render = ({item}) => <Row item={item} />;
  return (
    <View testID="between-root" style={{flexDirection: 'row'}}>
      <View style={{flex: 1, height: 300}}>
        <LoomList
          listId="left"
          reorderGroup="g"
          reorderable
          data={left}
          keyExtractor={i => i.id}
          renderItem={render}
          onReorder={e => { setLog(l => `${l}L ${e.key}>${e.toIndex};`); }}
          onReorderOut={e => { setLog(l => `${l}out ${e.key};`); setLeft(d => d.filter(x => x.id !== e.key)); }}
        />
      </View>
      <View style={{flex: 1, height: 300}}>
        <LoomList
          listId="right"
          reorderGroup="g"
          reorderable
          data={right}
          keyExtractor={i => i.id}
          renderItem={render}
          onReorder={e => { setLog(l => `${l}R ${e.key}<${e.fromList};`); if (e.item) setRight(d => { const c = [...d]; c.splice(e.toIndex, 0, e.item); return c; }); }}
        />
      </View>
      <Text testID="between-log">{log}</Text>
    </View>
  );
}
cases.push({name: 'reorder-between-lists', title: 'LOOM: reorderGroup, onReorderOut and fromList', render: BetweenLists});

// ---- library hooks --------------------------------------------------------------------------------------------
const LibraryList = ({items, render}) => <View testID="adapter-host">{items.map(i => <View key={i.id}>{render(i)}</View>)}</View>;
function AdapterExample() {
  const [ok, setOk] = React.useState('');
  React.useEffect(() => {
    try {
      registerListAdapter?.(LibraryList, {props: {data: 'items', renderItem: 'render'}, host: 'rows'});
      registerListProcessor?.('upper', v => String(v).toUpperCase());
      setOk('registered');
    } catch (e) {
      setOk(`failed: ${e.message}`);
    }
  }, []);
  return (
    <View testID="adapter-root">
      <Text testID="adapter-status">{ok}</Text>
    </View>
  );
}
cases.push({name: 'library-hooks', title: 'LOOM: registerListAdapter and registerListProcessor', render: AdapterExample});

// ---- rows: state, events, images, animation --------------------------------------------------------------------
function StateRow({item, scope}) {
  const liked = useLoomSignal(false, {scope});
  return (
    <Text testID={`state-row-${item.id}`} onPress={() => (liked.value = !liked.value)} style={{height: 48, padding: 12}}>
      {item.title}: {liked.value ? 'liked' : 'not liked'}
    </Text>
  );
}
add('row-state-item', 'state per item, scope item (survives scrolling)', {n: 60, renderRow: ({item}) => <StateRow item={item} scope="item" />});
add('row-state-cell', 'state per item, scope cell (starts over per cell)', {n: 60, renderRow: ({item}) => <StateRow item={item} scope="cell" />});
add('row-taps', 'taps and other events', {n: 12, onRowPress: (it, log) => log(`tap ${it.id}`)});
function ImageRow({item}) {
  return (
    <View testID={`image-row-${item.id}`} style={{height: 60, flexDirection: 'row', alignItems: 'center'}}>
      <Image testID={`image-${item.id}`} source={{uri: `data:image/gif;base64,R0lGODlhAQABAIAAAAUEBAAAACwAAAAAAQABAAACAkQBADs=`}} style={{width: 40, height: 40}} />
      <Text>{item.title}</Text>
    </View>
  );
}
add('row-images', 'images in rows', {n: 20, renderRow: ({item}) => <ImageRow item={item} />});


// A store as data: the list gets a snapshot of the array and changed fields reach native one item at a time.
function StoreData() {
  const app = useLoomStore({inbox: {messages: makeData(8)}});
  const [log, setLog] = React.useState('');
  return (
    <View testID="store-data-root">
      <View style={{height: 260}}>
        {supported ? (
          <LoomList data={app.inbox.messages} keyExtractor={m => m.id} renderItem={({item}) => <Text testID={`store-row-${item.id}`} style={{height: 48, padding: 12}}>{item.title}</Text>} />
        ) : (
          <Text testID="store-data-fallback">LoomList needs the Loom renderer.</Text>
        )}
      </View>
      <Text testID="store-data-log">{log}</Text>
      <Btn id="store-data-edit" title="Edit first" onPress={() => { app.inbox.messages[0].title = 'Edited'; setLog('edited'); }} />
      <Btn id="store-data-push" title="Push" onPress={() => { app.inbox.messages.push({id: `n${app.inbox.messages.length}`, title: 'Pushed', h: 48, n: 1}); setLog('pushed'); }} />
      <Btn id="store-data-remove" title="Remove first" onPress={() => { app.inbox.messages.shift(); setLog('removed'); }} />
      <Btn id="store-data-reverse" title="Reverse" onPress={() => { app.inbox.messages.reverse(); setLog('reversed'); }} />
    </View>
  );
}
cases.push({name: 'data-store', title: 'LOOM: a store passed as data', render: StoreData});

// Rows that animate inserts and removals with <ViewTransition> (default and none).
function AnimatedRows({mode}) {
  const [data, setData] = React.useState(() => makeData(6));
  const Transition = ViewTransition;
  const render = ({item}) =>
    Transition ? (
      <Transition default={mode === 'none' ? 'none' : undefined}>
        <Row item={item} />
      </Transition>
    ) : (
      <Row item={item} />
    );
  return (
    <View testID={`animated-${mode}-root`}>
      <View style={{height: 260}}>
        {supported ? <LoomList data={data} keyExtractor={m => m.id} renderItem={render} /> : <Text testID={`animated-${mode}-fallback`}>LoomList needs the Loom renderer.</Text>}
      </View>
      <Text testID={`animated-${mode}-count`}>{data.length}</Text>
      <Btn id={`animated-${mode}-insert`} title="Insert at 2" onPress={() => setData(d => [...d.slice(0, 2), {...makeData(1, () => 48, d.length + 300)[0]}, ...d.slice(2)])} />
      <Btn id={`animated-${mode}-remove`} title="Remove at 1" onPress={() => setData(d => d.filter((_, i) => i !== 1))} />
      <Btn id={`animated-${mode}-resize`} title="Resize first" onPress={() => setData(d => d.map((x, i) => (i ? x : {...x, h: x.h === 48 ? 120 : 48})))} />
    </View>
  );
}
cases.push({name: 'row-animated-insert', title: 'LOOM: ViewTransition animates inserts, removals and size changes', render: () => <AnimatedRows mode="default" />});
cases.push({name: 'row-animated-none', title: 'LOOM: ViewTransition default none', render: () => <AnimatedRows mode="none" />});

// A row type that cannot bind: an item passed to a hook. It falls back to values mode and still renders the item.
function MemoRow({item}) {
  const label = React.useMemo(() => `memo ${item.title}`, [item]);
  return <Text testID={`unbindable-${item.id}`} style={{height: 48, padding: 12}}>{label}</Text>;
}
cases.push({name: 'row-unbindable', title: 'LOOM: a row that cannot be bound renders in values mode', render: () => <ListCase id="row-unbindable" n={20} renderRow={({item}) => <MemoRow item={item} />} />});
function FormatRow({item}) {
  return <Text testID={`format-${item.id}`} style={{height: 48, padding: 12}}>{formatLabel(item.title, item.n)}</Text>;
}
function formatLabel(title, n) {
  const parts = [];
  for (let i = 0; i <= n % 3; i++) parts.push(title);
  return parts.join('/');
}
cases.push({name: 'row-opaque-call', title: 'LOOM: a call the compiler cannot see into falls back', render: () => <ListCase id="row-opaque-call" n={20} renderRow={({item}) => <FormatRow item={item} />} />});

// ---- accessibility, RTL ---------------------------------------------------------------------------------------
add('a11y-roles', 'accessibility: list role, count and row labels', {n: 15, props: {accessibilityLabel: 'messages'}, renderRow: ({item}) => <View testID={`row-${item.id}`} accessible accessibilityLabel={item.title} accessibilityRole="button" style={{height: 48, justifyContent: 'center'}}><Text>{item.title}</Text></View>});
cases.push({name: 'rtl-vertical', title: 'LOOM: RTL, vertical', render: () => <View style={{direction: 'rtl'}}><ListCase id="rtl-vertical" n={12} /></View>});
cases.push({name: 'rtl-horizontal', title: 'LOOM: RTL, horizontal', render: () => <View style={{direction: 'rtl'}}><ListCase id="rtl-horizontal" n={30} props={{horizontal: true}} box={{height: 80}} renderRow={({item}) => <View testID={`row-${item.id}`} style={{width: 80, height: 60, margin: 2, backgroundColor: '#e6eef7'}}><Text>{item.title}</Text></View>} /></View>});
cases.push({name: 'rtl-grid', title: 'LOOM: RTL, grid', render: () => <View style={{direction: 'rtl'}}><ListCase id="rtl-grid" n={18} props={{numColumns: 3}} /></View>});
cases.push({name: 'rtl-reorder', title: 'LOOM: RTL, reorder', render: () => <View style={{direction: 'rtl'}}><ListCase id="rtl-reorder" n={12} props={ctx => ({reorderable: true, onReorder: e => ctx.log(`${e.key}>${e.toIndex}`)})} /></View>});

// ---- contexts -------------------------------------------------------------------------------------------------
function InModalList() {
  const [open, setOpen] = React.useState(false);
  return (
    <View testID="list-modal-root">
      <Btn id="list-modal-open" title="Open" onPress={() => setOpen(true)} />
      <Modal visible={open} transparent onRequestClose={() => setOpen(false)}>
        <View style={{marginTop: 80, backgroundColor: '#fff'}}>
          <ListCase id="list-modal" n={20} box={{height: 260}} />
          <Btn id="list-modal-close" title="Close" onPress={() => setOpen(false)} />
        </View>
      </Modal>
    </View>
  );
}
cases.push({name: 'context-modal', title: 'LOOM: a list in a Modal', render: InModalList});
cases.push({name: 'context-scrollview', title: 'LOOM: a list in a ScrollView', render: () => <ScrollView testID="list-scroll" style={{height: 420}} nestedScrollEnabled><Text>above</Text><ListCase id="list-in-scroll" n={20} box={{height: 220}} skipControls /><Text>below</Text></ScrollView>});
cases.push({name: 'context-hidden', title: 'LOOM: a hidden list keeps its data', render: () => { const Hidden = () => { const [d, setD] = React.useState('flex'); return <View><View style={{display: d}}><ListCase id="list-hidden" n={20} /></View><Btn id="list-hidden-toggle" title="Toggle display" onPress={() => setD(x => (x === 'flex' ? 'none' : 'flex'))} /></View>; }; return <Hidden />; }});
cases.push({name: 'context-transform', title: 'LOOM: a list under a transform', render: () => <View style={{transform: [{scale: 0.9}, {rotate: '2deg'}]}}><ListCase id="list-transform" n={20} /></View>});
cases.push({name: 'context-font-scale', title: 'LOOM: rows with font scaling', render: () => <ListCase id="list-fontscale" n={20} renderRow={({item}) => <Text testID={`row-${item.id}`} style={{fontSize: 22, padding: 8}}>{item.title}</Text>} />});
cases.push({name: 'context-nested-text', title: 'LOOM: nested Text in rows', render: () => <ListCase id="list-nested-text" n={15} renderRow={({item}) => <Text testID={`row-${item.id}`} style={{padding: 8}}>row <Text style={{fontWeight: 'bold'}}>{item.title}</Text> end</Text>} />});

// ---- from FlatList --------------------------------------------------------------------------------------------
add('flatlist-scroll-props', 'FlatList scroll props: bounces, scrollEnabled, pagingEnabled', {n: 30, props: {bounces: false, scrollEnabled: true}, vary: {scrollEnabled: [false, true], pagingEnabled: [true]}}, {twin: true});
add('flatlist-separator', 'ItemSeparatorComponent replaced by itemGap', {n: 10, props: {itemGap: 4}}, {twin: true});

// ---- chats, combinations --------------------------------------------------------------------------------------
function Chat() {
  const [messages, setMessages] = React.useState(() => makeData(15));
  const [older, setOlder] = React.useState(0);
  const ref = React.useRef(null);
  if (!supported) return <Text testID="chat-fallback">LoomList needs the Loom renderer.</Text>;
  return (
    <View testID="chat-root">
      <View style={{height: 300}}>
        <LoomList
          ref={ref}
          data={messages}
          keyExtractor={m => m.id}
          inverted
          maintainScrollAtEnd
          alignItemsAtEnd
          onEndReached={() => setOlder(o => o + 1)}
          renderItem={({item}) => <Row item={item} />}
        />
      </View>
      <Text testID="chat-older">older loads: {older}</Text>
      <Btn id="chat-send" title="Send" onPress={() => setMessages(m => [{...makeData(1, () => 48, m.length + 100)[0]}, ...m])} />
      <Btn id="chat-load" title="Load older" onPress={() => setMessages(m => [...m, ...makeData(5, () => 48, m.length + 200)])} />
    </View>
  );
}
cases.push({name: 'chat', title: 'LOOM: chat, inverted with load-more and maintainScrollAtEnd', render: Chat});

function SignalRows() {
  const count = useLoomSignal(0);
  const store = useLoomStore({rows: makeData(8)});
  return (
    <View testID="signal-rows-root">
      <Text testID="signal-rows-count">{count.value}</Text>
      <Btn id="signal-rows-inc" title="Inc" onPress={() => count.value++} />
      <Btn id="signal-rows-edit" title="Edit first" onPress={() => (store.rows[0].title = `Edited ${count.value}`)} />
      {supported ? (
        <View style={{height: 260}}>
          <LoomList data={store.rows} keyExtractor={r => r.id} renderItem={({item}) => <Text testID={`signal-row-${item.id}`} style={{height: 48, padding: 12}}>{item.title} {count.value}</Text>} />
        </View>
      ) : (
        <Text testID="signal-rows-fallback">LoomList needs the Loom renderer.</Text>
      )}
    </View>
  );
}
cases.push({name: 'combo-signals-and-rows', title: 'LOOM: a signal and a store drive rows', render: SignalRows});
add('combo-grid-sticky-header', 'a grid with a list header and footer', {n: 30, props: {numColumns: 2, ListHeaderComponent: <Text testID="combo-h">header</Text>, ListFooterComponent: <Text testID="combo-f">footer</Text>, itemGap: 6, columnGap: 6}});
add('combo-sections-grid', 'sections and a grid', {sections: {count: 3, per: 6}, props: {...sectionProps, numColumns: 2}});

export default {
  moduleKey: 'LoomLists',
  title: 'LOOM Lists',
  description: 'LoomList: data, rows, layout, sticky rows, scrolling, visibility, reordering, state, events and accessibility.',
  category: 'Loom',
  examples: cases,
};
