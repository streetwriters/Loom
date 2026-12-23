import React, {useCallback, useEffect, useMemo, useRef, useState, ViewTransition} from 'react';
import {FlatList, Pressable, RefreshControl, StyleSheet, Text, TextInput, View} from 'react-native';
import {FlashList} from '@shopify/flash-list';
import {LegendList} from '@legendapp/list/react-native';
import {useRoute} from '@react-navigation/native';
import {useScreenReady} from '../components/common';
import {mark} from '../bench/probe';
import {themeColors, tint} from '../theme';
import {makeCarousels, makeMessages, makePosts, makeSections, type Post, type Section} from '../data/lists';

// LoomList behaviour screens for 4a: every scenario from .local/loom-list-plan.md section 15, driven by hand (adb) or by
// the self-test timeline, plus the Legend List / FlashList / FlatList arms on the same data. Deterministic data, no
// network. Nothing here is a benchmark.

// Stock React Native has no LoomList: the requires are optional (Metro skips a require inside try), so the stock
// benchmark build still bundles this file; its LoomList screens are never opened there.
// react-native-loom's LoomList: null on stock React Native.
// eslint-disable-next-line @typescript-eslint/no-var-requires
const LoomList: any = require('@react-native-loom/list').LoomList;

/** Both platforms have a LoomList host now (iOS: RCTLoomListComponentView, plan 17 item 8). */
const LoomListHost = LoomList;

const hue = tint;
const accentOf = (h: number) => `hsl(${String(h)}, 65%, 52%)`;
let cached: {key: unknown; sheet: ReturnType<typeof makeStyles>} | undefined;
/** The stylesheet for the current theme (screens remount when it changes). */
const S = () => {
  const c = themeColors();
  if (cached?.key !== c) {
    cached = {key: c, sheet: makeStyles(c)};
  }
  return cached.sheet;
};

type PressInfo = {count: number; longCount: number; last: string};

function Toolbar({children}: {children: React.ReactNode}) {
  return <View style={S().toolbar}>{children}</View>;
}

function Button({id, label, onPress}: {id: string; label: string; onPress: () => void}) {
  return (
    <Pressable testID={id} onPress={onPress} style={S().button}>
      <Text style={S().buttonText}>{label}</Text>
    </Pressable>
  );
}

function Status({id, children}: {id: string; children: React.ReactNode}) {
  return (
    <Text testID={id} style={S().status} numberOfLines={2}>
      {children}
    </Text>
  );
}

// ---- Rows. The native-row candidates are hook-free, hole-free, and get their press slots from these props (a function
// prop becomes `true` in the record; a tap re-projects the item and calls the fresh handler, plan 7.2 item 3).

function FeedRow({item, onPress, onLongPress}: {item: Post; onPress: (id: string) => void; onLongPress: (id: string) => void}) {
  return (
    <Pressable
      testID={'row-' + item.id}
      onPress={() => onPress(item.id)}
      onLongPress={() => onLongPress(item.id)}
      style={[S().row, {height: item.height, backgroundColor: themeColors().card}]}>
      <Text style={S().rowTitle} numberOfLines={1}>
        {item.title}
      </Text>
      <Text style={S().rowBody} numberOfLines={2}>
        {item.body}
      </Text>
    </Pressable>
  );
}

/** A row with React state of its own (per cell: it stays with the cell, not the item). */
function HookFeedRow({item, onPress}: {item: Post; onPress: (id: string) => void}) {
  const [seen] = React.useState(0);
  return (
    <Pressable
      testID={'hook-row-' + item.id}
      onPress={() => onPress(item.id)}
      style={[S().row, {height: item.height, backgroundColor: themeColors().card}]}>
      <Text style={S().rowTitle}>{item.title}</Text>
      <Text style={S().rowBody}>{`hook row · state ${seen}`}</Text>
    </Pressable>
  );
}

function MessageRow({item, onPress, onLongPress}: {item: any; onPress: (id: string) => void; onLongPress: (id: string) => void}) {
  return (
    <Pressable
      testID={'msg-' + item.id}
      onPress={() => onPress(item.id)}
      onLongPress={() => onLongPress(item.id)}
      style={S().message}>
      <Text style={[S().messageAuthor, {color: accentOf(item.hue)}]}>{item.author}</Text>
      <Text style={S().messageBody}>{item.body}</Text>
    </Pressable>
  );
}

function GridCell({item, onPress}: {item: Post; onPress: (id: string) => void}) {
  return (
    <Pressable
      testID={'cell-' + item.id}
      onPress={() => onPress(item.id)}
      style={[S().gridCell, {height: item.height, backgroundColor: hue(item.hue)}]}>
      <Text style={S().gridText}>{item.title}</Text>
    </Pressable>
  );
}

function SectionHeader({section}: {section: Section}) {
  return (
    <View testID={'section-' + section.key} style={S().sectionHeader}>
      <Text style={S().sectionTitle}>{section.title}</Text>
    </View>
  );
}

function CarouselCard({item}: {item: any}) {
  return (
    <View style={[S().card, {backgroundColor: hue(item.hue)}]}>
      <Text style={S().cardText}>{item.title}</Text>
    </View>
  );
}

// ---- Screens

function usePress(): [PressInfo, (id: string) => void, (id: string) => void] {
  const [info, setInfo] = useState<PressInfo>({count: 0, longCount: 0, last: '-'});
  return [
    info,
    id => setInfo(previous => ({...previous, count: previous.count + 1, last: 'press ' + id})),
    id => setInfo(previous => ({...previous, longCount: previous.longCount + 1, last: 'long ' + id})),
  ];
}

function ChatScreen({testHooks, animate}: {testHooks?: boolean; animate?: boolean}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const [messages, setMessages] = useState(() => makeMessages(300));
  const nextId = useRef(300);
  const [prepends, setPrepends] = useState(0);
  const [press, onPress, onLongPress] = usePress();
  const listRef = useRef<any>(null);
  const firstWindow = useFirstWindow(route.name);
  useEffect(() => {
    const timer = setTimeout(() => {
      console.log('LLPROFILE', JSON.stringify((globalThis as any).__llProfile ?? null));
    }, 2500);
    return () => clearTimeout(timer);
  }, []);

  const prepend = () => {
    const older = makeMessages(20, nextId.current, 3 + nextId.current);
    nextId.current += 20;
    setMessages(previous => [...older, ...previous]);
    setPrepends(n => n + 1);
    mark('loomlist_prepend', String(older.length));
  };

  // loomlist-chat-anim: rows change in view, so the `<ViewTransition>` rows have something to move.
  const insertNearEnd = () => {
    const added = makeMessages(1, nextId.current, 7 + nextId.current);
    nextId.current += 1;
    const at = (listRef.current?.getAnchor?.()?.index ?? 290) + 2;
    setMessages(previous => [...previous.slice(0, at), ...added, ...previous.slice(at)]);
  };
  const removeNearEnd = () => {
    const at = (listRef.current?.getAnchor?.()?.index ?? 290) + 1;
    setMessages(previous => [...previous.slice(0, at), ...previous.slice(at + 1)]);
  };
  useEffect(() => {
    if (!animate) {
      return;
    }
    const timers = [setTimeout(insertNearEnd, 1500), setTimeout(insertNearEnd, 3000), setTimeout(removeNearEnd, 4500)];
    return () => timers.forEach(clearTimeout);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [animate]);

  return (
    <View style={S().root}>
      <Toolbar>
        <Button id="ll-prepend" label="Prepend 20" onPress={prepend} />
        <Button id="ll-start" label="Start" onPress={() => listRef.current?.scrollToStart({animated: false})} />
        <Button id="ll-middle" label="Middle" onPress={() => listRef.current?.scrollToIndex({index: 150, animated: false, align: 'center'})} />
        <Button id="ll-end" label="End" onPress={() => listRef.current?.scrollToEnd({animated: false})} />
        {animate ? (
          <>
            <Button id="ll-insert" label="Insert" onPress={insertNearEnd} />
            <Button id="ll-remove" label="Remove" onPress={removeNearEnd} />
          </>
        ) : null}
      </Toolbar>
      <Status id="ll-status">{`chat · rows ${messages.length} · prepends ${prepends} · press ${press.count}/${press.longCount} · ${press.last} · anchor ${JSON.stringify(listRef.current?.getAnchor?.() ?? null)}`}</Status>
      <LoomListHost
        ref={listRef}
        style={S().list}
        data={messages}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) =>
          animate ? (
            <ViewTransition>
              <MessageRow item={item} onPress={onPress} onLongPress={onLongPress} />
            </ViewTransition>
          ) : (
            <MessageRow item={item} onPress={onPress} onLongPress={onLongPress} />
          )
        }
        alignItemsAtEnd
        maintainScrollAtEnd
        estimatedItemSize={72}
        itemGap={8}
        contentContainerStyle={{padding: 8}}
        loomTestHooks={testHooks === true}
        onViewableItemsChanged={({viewableItems}: any) => firstWindow(viewableItems.length)}
      />
    </View>
  );
}

/** The launch-relative mark for the first list window that is fully laid out (first-mount time, all arms). */
const FLAT_VIEWABILITY = {itemVisiblePercentThreshold: 1};
function useFirstWindow(id: string) {
  const hit = useRef(false);
  return useCallback(
    (count: number) => {
      if (!hit.current && count >= 4) {
        hit.current = true;
        mark('list_first_window', id);
      }
    },
    [id],
  );
}

export function LoomListChatAnim() {
  return <ChatScreen animate />;
}

export function LoomListChat() {
  return <ChatScreen />;
}

export function LoomListCheckChat() {
  return <ChatScreen testHooks />;
}

function FeedScreen({initialIndex, mode, testHooks}: {initialIndex?: number; mode: 'plain' | 'mixed'; testHooks?: boolean}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const [generation, setGeneration] = useState(0);
  const posts = useMemo(() => makePosts(1000, 11 + generation * 101), [generation]);
  const [press, onPress, onLongPress] = usePress();
  const listRef = useRef<any>(null);
  const [offset, setOffset] = useState(0);
  const firstWindow = useFirstWindow(route.name);
  useEffect(() => {
    const timer = setTimeout(() => {
      console.log('LLPROFILE', JSON.stringify((globalThis as any).__llProfile ?? null));
    }, 2500);
    return () => clearTimeout(timer);
  }, []);
  return (
    <View style={S().root}>
      <Toolbar>
        <Button id="ll-top" label="Top" onPress={() => listRef.current?.scrollToStart({animated: false})} />
        <Button id="ll-mid" label="Middle" onPress={() => listRef.current?.scrollToIndex({index: 500, animated: false, align: 'center'})} />
        <Button id="ll-endjump" label="End" onPress={() => listRef.current?.scrollToEnd({animated: false})} />
        <Button id="ll-prev" label="Prev" onPress={() => listRef.current?.scrollToOffset({offset: Math.max(0, offset - 600), animated: true})} />
        <Button id="ll-replace" label="Replace" onPress={() => setGeneration(g => g + 1)} />
      </Toolbar>
      <Status id="ll-status">{`feed${initialIndex != null ? ' @' + String(initialIndex) : ''} · offset ${Math.round(offset)} · press ${press.count}/${press.longCount} · ${press.last}`}</Status>
      <LoomListHost
        ref={listRef}
        style={S().list}
        data={posts}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) =>
          mode === 'mixed' && item.kind === 2 ? (
            <HookFeedRow item={item} onPress={onPress} />
          ) : (
            <FeedRow item={item} onPress={onPress} onLongPress={onLongPress} />
          )
        }
        initialScrollIndex={initialIndex}
        extraData={generation}
        initialScrollAlign={initialIndex != null ? 'center' : undefined}
        estimatedItemSize={96}
        itemGap={6}
        contentContainerStyle={{padding: 6}}
        onScroll={(event: any) => setOffset(event.nativeEvent.contentOffset.y)}
        scrollEventThrottle={16}
        loomTestHooks={testHooks === true}
        loomProfile
        onViewableItemsChanged={({viewableItems}: any) => firstWindow(viewableItems.length)}
      />
    </View>
  );
}

export function LoomListFeed() {
  return <FeedScreen mode="plain" />;
}
export function LoomListFeedMixed() {
  return <FeedScreen mode="mixed" />;
}
export function LoomListFeedInitial() {
  return <FeedScreen mode="plain" initialIndex={500} />;
}
export function LoomListCheckFeed() {
  return <FeedScreen mode="plain" testHooks />;
}

export function LoomListGrid() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const posts = useMemo(() => makePosts(300), []);
  const [press, onPress] = usePress();
  return (
    <View style={S().root}>
      <Status id="ll-status">{`grid 3 · rows ${posts.length} · press ${press.count} · ${press.last}`}</Status>
      <LoomListHost
        style={S().list}
        data={posts}
        numColumns={3}
        columnGap={6}
        itemGap={6}
        keyExtractor={(item: any) => item.id}
        getItemSpan={(item: any) => (item.kind === 2 ? 'full' : 1)}
        renderItem={({item}: any) => <GridCell item={item} onPress={onPress} />}
        estimatedItemSize={80}
        contentContainerStyle={{padding: 6}}
      />
    </View>
  );
}

export function LoomListMasonry() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const posts = useMemo(() => makePosts(300), []);
  const [press, onPress] = usePress();
  return (
    <View style={S().root}>
      <Status id="ll-status">{`masonry 2 · rows ${posts.length} · press ${press.count} · ${press.last}`}</Status>
      <LoomListHost
        style={S().list}
        data={posts}
        numColumns={2}
        masonry
        columnGap={6}
        itemGap={6}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) => <GridCell item={item} onPress={onPress} />}
        estimatedItemSize={90}
        contentContainerStyle={{padding: 6}}
      />
    </View>
  );
}

export function LoomListSections() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const sections = useMemo(() => makeSections(6, 40), []);
  const [press, onPress] = usePress();
  return (
    <View style={S().root}>
      <Status id="ll-status">{`sections ${sections.length} · sticky · press ${press.count} · ${press.last}`}</Status>
      <LoomListHost
        style={S().list}
        sections={sections}
        stickySectionHeaders
        keyExtractor={(item: any) => item.id}
        renderSectionHeader={({section}: any) => <SectionHeader section={section} />}
        renderItem={({item}: any) => <GridCell item={item} onPress={onPress} />}
        estimatedItemSize={80}
        contentContainerStyle={{padding: 6}}
      />
    </View>
  );
}

function ReorderScreen({layout}: {layout: 'list' | 'grid' | 'masonry'}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const [rows, setRows] = useState(() => makePosts(30));
  const [reorders, setReorders] = useState(0);
  const [last, setLast] = useState('-');
  const listRef = useRef<any>(null);
  const onReorder = ({key, fromIndex, toIndex}: {key: string; fromIndex: number; toIndex: number}) => {
    setRows(previous => {
      const next = previous.slice();
      const [moved] = next.splice(fromIndex, 1);
      next.splice(toIndex, 0, moved);
      return next;
    });
    setReorders(n => n + 1);
    setLast(`${key} ${fromIndex}→${toIndex}`);
    listRef.current?.settleReorder(true);
  };
  return (
    <View style={S().root}>
      <Status id="ll-status">{`reorder · rows ${rows.length} · drops ${reorders} · last ${last}`}</Status>
      <LoomListHost
        ref={listRef}
        style={S().list}
        data={rows}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) => <FeedRow item={item} onPress={() => {}} onLongPress={() => {}} />}
        reorderable
        numColumns={layout === 'grid' ? 3 : layout === 'masonry' ? 2 : 1}
        masonry={layout === 'masonry'}
        columnGap={6}
        isItemDraggable={(item: any) => layout !== 'list' || item.id !== 'p3'}
        isItemDroppable={(item: any) => layout !== 'list' || item.id !== 'p3'}
        onReorder={onReorder}
        estimatedItemSize={96}
        itemGap={6}
        contentContainerStyle={{padding: 6}}
      />
    </View>
  );
}

export function LoomListReorder() {
  return <ReorderScreen layout="list" />;
}

export function LoomListReorderGrid() {
  return <ReorderScreen layout="grid" />;
}

export function LoomListReorderMasonry() {
  return <ReorderScreen layout="masonry" />;
}

type Board = {a: Post[]; b: Post[]; c: Post[]};
type Slot = keyof Board;

function useBoard() {
  const [board, setBoard] = useState<Board>(() => ({
    a: makePosts(8, 1).map(post => ({...post, id: 'a' + post.id, title: 'A ' + post.title})),
    b: makePosts(6, 2).map(post => ({...post, id: 'b' + post.id, title: 'B ' + post.title})),
    c: makePosts(4, 3).map(post => ({...post, id: 'c' + post.id, title: 'C ' + post.title})),
  }));
  const [last, setLast] = useState('-');
  const refs = useRef<Record<string, any>>({});
  const move = (to: Slot, info: {key: string; fromIndex: number; toIndex: number; fromList?: string | null}) => {
    const from = (info.fromList ?? to) as Slot;
    setBoard(previous => {
      const source = previous[from].slice();
      const [moved] = source.splice(info.fromIndex, 1);
      if (from === to) {
        source.splice(info.toIndex, 0, moved);
        return {...previous, [from]: source};
      }
      const target = previous[to].slice();
      target.splice(info.toIndex, 0, moved);
      return {...previous, [from]: source, [to]: target};
    });
    setLast(`${info.key} ${from}${info.fromIndex}→${to}${info.toIndex}`);
    refs.current[from]?.settleReorder(true);
    refs.current[to]?.settleReorder(true);
  };
  const props = (slot: Slot) => ({
    ref: (list: any) => {
      refs.current[slot] = list;
    },
    listId: slot,
    data: board[slot],
    keyExtractor: (item: any) => item.id,
    renderItem: ({item}: any) => <GridCell item={item} onPress={() => {}} />,
    reorderable: true,
    reorderGroup: 'board',
    onReorder: (info: any) => move(slot, info),
    estimatedItemSize: 80,
    itemGap: 6,
    contentContainerStyle: {padding: 6},
  });
  const counts = `${board.a.length}/${board.b.length}/${board.c.length}`;
  return {props, last, counts};
}

export function LoomListReorderLists() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const {props, last, counts} = useBoard();
  return (
    <View style={S().root}>
      <Status id="ll-status">{`lists ${counts} · last ${last}`}</Status>
      <View style={{flex: 1, flexDirection: 'row'}}>
        <LoomListHost style={{flex: 1}} {...props('a')} />
        <LoomListHost style={{flex: 1}} {...props('b')} />
        <LoomListHost style={{flex: 1}} {...props('c')} />
      </View>
    </View>
  );
}

export function LoomListReorderNested() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const {props, last, counts} = useBoard();
  const slots: Slot[] = ['a', 'b', 'c'];
  return (
    <View style={S().root}>
      <Status id="ll-status">{`nested ${counts} · last ${last}`}</Status>
      <LoomListHost
        style={S().list}
        data={slots}
        keyExtractor={(slot: string) => slot}
        renderItem={({item}: any) => (
          <View style={{height: 300, backgroundColor: '#8884', borderRadius: 12}}>
            <Text style={S().carouselTitle}>{'List ' + String(item).toUpperCase()}</Text>
            <LoomListHost style={{flex: 1}} {...props(item as Slot)} />
          </View>
        )}
        estimatedItemSize={300}
        itemGap={10}
        contentContainerStyle={{padding: 8}}
      />
    </View>
  );
}

export function LoomListCarousels() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const carousels = useMemo(() => makeCarousels(60, 20), []);
  const [outerOffset, setOuterOffset] = useState(0);
  const [innerOffset, setInnerOffset] = useState(0);
  return (
    <View style={S().root}>
      <Status id="ll-status">
        {`carousels ${carousels.length} × ${carousels[0].cards.length} · outer ${String(Math.round(outerOffset))} · inner ${String(Math.round(innerOffset))}`}
      </Status>
      <LoomListHost
        style={S().list}
        data={carousels}
        keyExtractor={(item: any) => item.id}
        onScroll={(event: any) => setOuterOffset(event.nativeEvent.contentOffset.y)}
        scrollEventThrottle={16}
        renderItem={({item, index}: any) => (
          <View style={S().carouselRow}>
            <Text style={S().carouselTitle}>{item.title}</Text>
            <LoomListHost
              style={S().carousel}
              data={item.cards}
              horizontal
              keyExtractor={(card: any) => card.id}
              renderItem={({item: card}: any) => <CarouselCard item={card} />}
              estimatedItemSize={120}
              itemGap={8}
              contentContainerStyle={{padding: 8}}
              // Every inner list reports: a nested gesture check can tell whether one moved at all.
              onScroll={(event: any) => setInnerOffset(event.nativeEvent.contentOffset.x)}
              scrollEventThrottle={16}
            />
          </View>
        )}
        estimatedItemSize={180}
        itemGap={10}
        contentContainerStyle={{padding: 8}}
      />
    </View>
  );
}

export function LoomListEmpty() {
  const route = useRoute();
  useScreenReady(route.name, true);
  return (
    <View style={S().root}>
      <Status id="ll-status">empty list</Status>
      <LoomListHost
        style={S().list}
        data={[]}
        keyExtractor={(item: any) => item.id}
        renderItem={() => null}
        ListEmptyComponent={<Text style={S().empty}>Nothing here</Text>}
      />
    </View>
  );
}

export function LoomListOne() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const data = useMemo(() => makePosts(1), []);
  return (
    <View style={S().root}>
      <Status id="ll-status">one row</Status>
      <LoomListHost
        style={S().list}
        data={data}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) => <FeedRow item={item} onPress={() => {}} onLongPress={() => {}} />}
        estimatedItemSize={96}
      />
    </View>
  );
}

export function LoomList100K() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const data = useMemo(() => makePosts(100000), []);
  const [press, onPress] = usePress();
  const listRef = useRef<any>(null);
  const [offset, setOffset] = useState(0);
  return (
    <View style={S().root}>
      <Toolbar>
        <Button id="ll-mid" label="Middle" onPress={() => listRef.current?.scrollToIndex({index: 50000, animated: false, align: 'center'})} />
        <Button id="ll-endjump" label="End" onPress={() => listRef.current?.scrollToEnd({animated: false})} />
        <Button id="ll-top" label="Top" onPress={() => listRef.current?.scrollToStart({animated: false})} />
      </Toolbar>
      <Status id="ll-status">{`100k · offset ${Math.round(offset)} · press ${press.count}`}</Status>
      <LoomListHost
        ref={listRef}
        style={S().list}
        data={data}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) => <FeedRow item={item} onPress={onPress} onLongPress={() => {}} />}
        estimatedItemSize={96}
        onScroll={(event: any) => setOffset(event.nativeEvent.contentOffset.y)}
        scrollEventThrottle={16}
      />
    </View>
  );
}

// ---- Arms on the same data: Legend List, FlashList, FlatList.

function ArmRow({item, onPress}: {item: Post; onPress: (id: string) => void}) {
  return (
    <Pressable
      testID={'arm-row-' + item.id}
      onPress={() => onPress(item.id)}
      style={[S().row, {height: item.height, backgroundColor: themeColors().card}]}>
      <Text style={S().rowTitle}>{item.title}</Text>
      <Text style={S().rowBody} numberOfLines={2}>
        {item.body}
      </Text>
    </Pressable>
  );
}

function ArmScreen({arm}: {arm: 'loom' | 'legend' | 'flash' | 'flat'}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const posts = useMemo(() => makePosts(1000), []);
  const [press, onPress] = usePress();
  const firstWindow = useFirstWindow(route.name);
  const renderItem = ({item}: {item: Post}) => <ArmRow item={item} onPress={onPress} />;
  const viewability = ({viewableItems}: any) => firstWindow(viewableItems.length);
  return (
    <View style={S().root}>
      <Status id="ll-status">{`${arm} · rows ${posts.length} · press ${press.count} · ${press.last}`}</Status>
      {arm === 'loom' ? (
        <LoomListHost
          style={S().list}
          data={posts}
          keyExtractor={(item: any) => item.id}
          renderItem={({item}: any) => <ArmRow item={item} onPress={onPress} />}
          estimatedItemSize={96}
          onViewableItemsChanged={viewability}
        />
      ) : arm === 'legend' ? (
        <LegendList
          style={S().list}
          data={posts}
          keyExtractor={item => item.id}
          renderItem={renderItem}
          estimatedItemSize={96}
          onViewableItemsChanged={viewability}
        />
      ) : arm === 'flash' ? (
        <FlashList
          style={S().list}
          data={posts}
          keyExtractor={item => item.id}
          renderItem={renderItem}
          onViewableItemsChanged={viewability}
        />
      ) : (
        <FlatList
          style={S().list}
          data={posts}
          keyExtractor={item => item.id}
          renderItem={renderItem}
          initialNumToRender={12}
          removeClippedSubviews
          viewabilityConfig={FLAT_VIEWABILITY}
          onViewableItemsChanged={viewability}
        />
      )}
    </View>
  );
}

function ArmMessage({item, onPress}: {item: any; onPress: (id: string) => void}) {
  return (
    <Pressable testID={'arm-msg-' + item.id} onPress={() => onPress(item.id)} style={S().message}>
      <Text style={S().messageAuthor}>{item.author}</Text>
      <Text style={S().messageBody}>{item.body}</Text>
    </Pressable>
  );
}

function ChatArmScreen({arm}: {arm: 'loom' | 'legend' | 'flash' | 'flat'}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const messages = useMemo(() => makeMessages(300), []);
  const [press, onPress] = usePress();
  const firstWindow = useFirstWindow(route.name);
  const listRef = useRef<any>(null);
  useEffect(() => {
    if (arm === 'flat') {
      // FlatList cannot start at a dynamic index without getItemLayout; it scrolls to the end once after mount.
      listRef.current?.scrollToEnd({animated: false});
    }
  }, [arm]);
  const renderItem = ({item}: any) => <ArmMessage item={item} onPress={onPress} />;
  const viewability = ({viewableItems}: any) => firstWindow(viewableItems.length);
  return (
    <View style={S().root}>
      <Status id="ll-status">{`chat ${arm} · rows ${messages.length} · press ${press.count}`}</Status>
      {arm === 'loom' ? (
        <LoomListHost
          style={S().list}
          data={messages}
          keyExtractor={(item: any) => item.id}
          renderItem={({item}: any) => <ArmMessage item={item} onPress={onPress} />}
          estimatedItemSize={72}
          initialScrollIndex={299}
          onViewableItemsChanged={viewability}
        />
      ) : arm === 'legend' ? (
        <LegendList
          style={S().list}
          data={messages}
          keyExtractor={item => item.id}
          renderItem={renderItem}
          estimatedItemSize={72}
          initialScrollIndex={299}
          onViewableItemsChanged={viewability}
        />
      ) : arm === 'flash' ? (
        <FlashList
          style={S().list}
          data={messages}
          keyExtractor={item => item.id}
          renderItem={renderItem}
          initialScrollIndex={299}
          onViewableItemsChanged={viewability}
        />
      ) : (
        <FlatList
          ref={listRef}
          style={S().list}
          data={messages}
          keyExtractor={item => item.id}
          renderItem={renderItem}
          initialNumToRender={12}
          viewabilityConfig={FLAT_VIEWABILITY}
          onViewableItemsChanged={viewability}
        />
      )}
    </View>
  );
}

// The LoomList arms of the list benchmarks: the same rows, status line and props as the other arms.
export function LoomListChatLoom() {
  return <ChatArmScreen arm="loom" />;
}
export function LoomListChatLegend() {
  return <ChatArmScreen arm="legend" />;
}
export function LoomListChatFlash() {
  return <ChatArmScreen arm="flash" />;
}
export function LoomListChatFlat() {
  return <ChatArmScreen arm="flat" />;
}

function GridArmScreen({arm, masonry}: {arm: 'loom' | 'flash'; masonry?: boolean}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const posts = useMemo(() => makePosts(300), []);
  const [press, onPress] = usePress();
  const firstWindow = useFirstWindow(route.name);
  return (
    <View style={S().root}>
      <Status id="ll-status">{`${masonry ? 'masonry' : 'grid'} ${arm} · rows ${posts.length} · press ${press.count}`}</Status>
      {arm === 'loom' ? (
        <LoomListHost
          style={S().list}
          data={posts}
          numColumns={masonry ? 2 : 3}
          masonry={masonry === true}
          keyExtractor={(item: any) => item.id}
          renderItem={({item}: any) => <GridCell item={item} onPress={onPress} />}
          contentContainerStyle={{padding: 6}}
          onViewableItemsChanged={({viewableItems}: any) => firstWindow(viewableItems.length)}
        />
      ) : (
        <FlashList
          style={S().list}
          data={posts}
          numColumns={masonry ? 2 : 3}
          masonry={masonry === true}
          keyExtractor={item => item.id}
          renderItem={({item}) => <GridCell item={item} onPress={onPress} />}
          contentContainerStyle={{padding: 6}}
          onViewableItemsChanged={({viewableItems}: any) => firstWindow(viewableItems.length)}
        />
      )}
    </View>
  );
}

export function LoomListGridLoom() {
  return <GridArmScreen arm="loom" />;
}
export function LoomListMasonryLoom() {
  return <GridArmScreen arm="loom" masonry />;
}
export function LoomListGridFlash() {
  return <GridArmScreen arm="flash" />;
}
export function LoomListMasonryFlash() {
  return <GridArmScreen arm="flash" masonry />;
}

export function LoomListFeedLegend() {
  return <ArmScreen arm="legend" />;
}
export function LoomListFeedLoom() {
  return <ArmScreen arm="loom" />;
}
export function LoomListFeedFlash() {
  return <ArmScreen arm="flash" />;
}
export function LoomListFeedFlat() {
  return <ArmScreen arm="flat" />;
}

// ---- Snapping and content insets (plan 6.4): the host snaps to the core's placed rows with no JS during the fling.

function SnapScreen({mode}: {mode: 'items' | 'interval' | 'offsets' | 'inset'}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const horizontal = mode === 'interval';
  const rows = useMemo(() => makePosts(mode === 'offsets' ? 30 : mode === 'inset' ? 5 : 200), [mode]);
  const cards = useMemo(() => makeCarousels(1, 40)[0].cards, []);
  const data: Array<any> = horizontal ? cards : rows;
  const listRef = useRef<any>(null);
  const [offset, setOffset] = useState(0);
  const [maxOffset, setMaxOffset] = useState(0);
  useEffect(() => {
    if (mode !== 'inset') {
      return;
    }
    // A real offset change makes the host emit an event: with a top inset of 80, logical 40 reads as -40.
    const timer = setTimeout(() => listRef.current?.scrollToOffset({offset: 40, animated: false}), 600);
    return () => clearTimeout(timer);
  }, [mode]);
  return (
    <View style={S().root}>
      <Status id="ll-status">
        {`${mode} · offset ${String(Math.round(offset))} · max ${String(Math.round(maxOffset))}`}
      </Status>
      <LoomListHost
        ref={listRef}
        style={S().list}
        data={data}
        horizontal={horizontal}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) =>
          horizontal ? (
            <View style={S().snapCard}>
              <Text style={S().snapText}>{item.title}</Text>
            </View>
          ) : (
            <View style={S().snapRow}>
              <Text style={S().snapText}>{item.title}</Text>
            </View>
          )
        }
        estimatedItemSize={horizontal ? 120 : 100}
        snapToItems={mode === 'items'}
        snapToInterval={mode === 'interval' ? 120 : undefined}
        snapToOffsets={mode === 'offsets' ? [0, 250, 700] : undefined}
        contentInset={mode === 'inset' ? {top: 80} : undefined}
        scrollEventThrottle={16}
        onScroll={(event: any) => {
          const {contentOffset, contentSize, layoutMeasurement} = event.nativeEvent;
          setOffset(horizontal ? contentOffset.x : contentOffset.y);
          setMaxOffset(
            horizontal ? contentSize.width - layoutMeasurement.width : contentSize.height - layoutMeasurement.height,
          );
        }}
      />
    </View>
  );
}

export function LoomListSnapItems() {
  return <SnapScreen mode="items" />;
}

export function LoomListSnapInterval() {
  return <SnapScreen mode="interval" />;
}

export function LoomListSnapOffsets() {
  return <SnapScreen mode="offsets" />;
}

export function LoomListInset() {
  return <SnapScreen mode="inset" />;
}

// ---- Pull-to-refresh (plan 6.4): the RefreshControl element is read in JS; the host shows the spinner and emits the
// refresh event the component turns into the element's onRefresh.

export function LoomListRefresh() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const rows = useMemo(() => makePosts(60), []);
  const [refreshing, setRefreshing] = useState(false);
  const [count, setCount] = useState(0);
  return (
    <View style={S().root}>
      <Status id="ll-status">{`refresh · count ${String(count)}`}</Status>
      <LoomListHost
        style={S().list}
        data={rows}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) => <FeedRow item={item} onPress={() => {}} onLongPress={() => {}} />}
        estimatedItemSize={96}
        itemGap={6}
        contentContainerStyle={{padding: 6}}
        refreshControl={
          <RefreshControl
            refreshing={refreshing}
            onRefresh={() => {
              setCount(previous => previous + 1);
              setRefreshing(true);
              setTimeout(() => setRefreshing(false), 600);
            }}
            tintColor="#4f9cf9"
            title="Refreshing…"
          />
        }
      />
    </View>
  );
}

// ---- Keyboard behaviour (plan 6.4): a keyboardDismissMode drag and keyboardShouldPersistTaps on the rows.

function KeyboardScreen({persist}: {persist: boolean}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const rows = useMemo(() => makePosts(60), []);
  const [text, setText] = useState('');
  const [press, onPress] = usePress();
  return (
    <View style={S().root}>
      <Status id="ll-status">{`keyboard ${persist ? 'always' : 'never'} · press ${press.count}`}</Status>
      <TextInput
        testID="ll-input"
        style={S().input}
        value={text}
        onChangeText={setText}
        placeholder="type here"
        placeholderTextColor="#8b98a9"
      />
      <LoomListHost
        style={S().list}
        data={rows}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) => <FeedRow item={item} onPress={onPress} onLongPress={() => {}} />}
        estimatedItemSize={96}
        itemGap={6}
        keyboardDismissMode="on-drag"
        keyboardShouldPersistTaps={persist ? 'always' : 'never'}
      />
    </View>
  );
}

export function LoomListKeyboard() {
  return <KeyboardScreen persist={false} />;
}

export function LoomListKeyboardPersist() {
  return <KeyboardScreen persist />;
}

// ---- Self-test: a scripted sequence for the simulator (and Android), proving the interop view exists, scrolls and
// reports events without touch injection. The status line is the evidence in a screenshot.

export function LoomListSelfTest() {
  const route = useRoute();
  useScreenReady(route.name, true);
  const posts = useMemo(() => makePosts(1000), []);
  const listRef = useRef<any>(null);
  // `max` keeps the furthest offset seen, so a check that reads the status after the run still sees the jump to the end.
  const [state, setState] = useState({step: 0, offset: 0, max: 0, events: 0, viewable: 0, anchor: '-'});
  const events = useRef(0);
  const viewables = useRef(0);
  useEffect(() => {
    const timers = [
      setTimeout(() => {
        setState(previous => ({...previous, step: 1}));
        listRef.current?.scrollToEnd({animated: false});
        mark('loomlist_selftest', 'end');
      }, 900),
      setTimeout(() => {
        setState(previous => ({...previous, step: 2}));
        listRef.current?.scrollToIndex({index: 250, animated: false, align: 'center'});
        mark('loomlist_selftest', 'middle');
      }, 2200),
      setTimeout(() => {
        setState(previous => ({...previous, step: 3}));
        listRef.current?.scrollToStart({animated: false});
        mark('loomlist_selftest', 'start');
      }, 3500),
    ];
    return () => timers.forEach(clearTimeout);
  }, []);
  return (
    <View style={S().root}>
      <Status id="ll-status">
        {`self step ${state.step} · offset ${Math.round(state.offset)} · max ${Math.round(state.max)} · scroll ${state.events} · viewable ${state.viewable} · anchor ${state.anchor}`}
      </Status>
      <LoomListHost
        ref={listRef}
        testID="ll-selftest"
        style={S().list}
        data={posts}
        keyExtractor={(item: any) => item.id}
        renderItem={({item}: any) => <FeedRow item={item} onPress={() => {}} onLongPress={() => {}} />}
        estimatedItemSize={96}
        itemGap={6}
        contentContainerStyle={{padding: 6}}
        onScroll={(event: any) => {
          events.current++;
          const anchor = listRef.current?.getAnchor?.();
          setState(previous => ({
            ...previous,
            events: events.current,
            offset: event.nativeEvent.contentOffset.y,
            max: Math.max(previous.max, event.nativeEvent.contentOffset.y),
            anchor: anchor != null ? `${anchor.key}@${String(anchor.index)}` : '-',
          }));
        }}
        onViewableItemsChanged={({viewableItems}: any) => {
          viewables.current++;
          setState(previous => ({...previous, viewable: viewables.current}));
        }}
        scrollEventThrottle={16}
      />
    </View>
  );
}

const makeStyles = (c: ReturnType<typeof themeColors>) => StyleSheet.create({
  root: {flex: 1, backgroundColor: c.bg},
  toolbar: {flexDirection: 'row', flexWrap: 'wrap', gap: 8, paddingHorizontal: 12, paddingTop: 10},
  button: {backgroundColor: c.brandSoft, borderColor: c.primary, borderWidth: 1, borderRadius: 999, paddingHorizontal: 12, paddingVertical: 6},
  buttonText: {color: c.primary, fontWeight: '600', fontSize: 12.5},
  status: {color: c.sub, fontSize: 12, paddingHorizontal: 14, paddingVertical: 8},
  list: {flex: 1},
  row: {borderRadius: 14, borderWidth: StyleSheet.hairlineWidth, borderColor: c.border, marginHorizontal: 12, marginVertical: 4, paddingHorizontal: 16, paddingVertical: 12, justifyContent: 'center'},
  rowTitle: {color: c.text, fontWeight: '600', fontSize: 16, letterSpacing: -0.2},
  rowBody: {color: c.sub, fontSize: 13.5, lineHeight: 19, marginTop: 3},
  message: {backgroundColor: c.card, borderColor: c.border, borderWidth: StyleSheet.hairlineWidth, borderRadius: 12, marginHorizontal: 12, marginVertical: 3, paddingHorizontal: 14, paddingVertical: 10},
  messageAuthor: {color: c.primary, fontSize: 12.5, fontWeight: '600'},
  messageBody: {color: c.text, fontSize: 15, lineHeight: 21, marginTop: 2},
  gridCell: {borderRadius: 12, borderWidth: 1, borderColor: c.border, padding: 10, justifyContent: 'flex-end'},
  gridText: {color: c.text, fontSize: 12.5, fontWeight: '600'},
  sectionHeader: {backgroundColor: c.bg, paddingVertical: 10, paddingHorizontal: 16},
  sectionTitle: {color: c.text, fontSize: 18, fontWeight: '700', letterSpacing: -0.3},
  carouselRow: {height: 170},
  carouselTitle: {color: c.text, fontWeight: '600', fontSize: 16, paddingHorizontal: 16, paddingVertical: 6},
  carousel: {height: 130},
  card: {width: 110, height: 110, borderRadius: 14, borderWidth: StyleSheet.hairlineWidth, borderColor: c.border, padding: 10, justifyContent: 'flex-end'},
  cardText: {color: c.text, fontWeight: '700'},
  snapRow: {height: 100, backgroundColor: c.card, borderColor: c.border, borderWidth: StyleSheet.hairlineWidth, borderRadius: 14, marginHorizontal: 12, marginVertical: 4, justifyContent: 'center', paddingHorizontal: 16},
  input: {backgroundColor: c.card, color: c.text, borderColor: c.border, borderWidth: 1, marginHorizontal: 12, marginVertical: 8, paddingHorizontal: 14, paddingVertical: 10, borderRadius: 12},
  snapCard: {width: 120, height: 100, backgroundColor: c.card, borderColor: c.border, borderWidth: StyleSheet.hairlineWidth, borderRadius: 14, justifyContent: 'flex-end', padding: 10},
  snapText: {color: c.text, fontWeight: '700'},
  empty: {color: c.sub, textAlign: 'center', marginTop: 40},
  notice: {flex: 1, alignItems: 'center', justifyContent: 'center', padding: 24},
  noticeText: {color: c.sub, fontSize: 15, textAlign: 'center'},
});
