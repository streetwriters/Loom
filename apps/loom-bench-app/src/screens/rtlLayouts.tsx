// rtlx: LoomList layouts under right-to-left next to FlatList where it has the same layout. Logs where the first
// rows sit (window x) after the screen settles, then after a horizontal scroll (sticky row), then a reorder.
import React, {useEffect, useRef, useState} from 'react';
import {Dimensions, FlatList, I18nManager, StyleSheet, Text, View} from 'react-native';
import {LoomList} from '@react-native-loom/list';
import {Screen, useScreenReady} from '../components/common';
import {log} from '../bench/probe';

const DATA = Array.from({length: 30}, (_, i) => ({id: String(i), h: 40 + (i % 3) * 20}));
const settle = (ms: number) => new Promise<void>(resolve => setTimeout(resolve, ms));

const styles = StyleSheet.create({
  cell: {width: 80, height: 50, alignItems: 'center', justifyContent: 'center', borderWidth: 1, borderColor: '#888'},
  sticky: {backgroundColor: '#fc0'},
  row: {height: 60, marginBottom: 6},
  label: {fontSize: 10},
  gridCell: {height: 40, borderWidth: 1, borderColor: '#888'},
});

const refs = new Map<string, any>();
const at = (key: string) =>
  new Promise<number[]>(resolve => {
    const view = refs.get(key);
    if (view == null) {
      resolve([-1, -1]);
      return;
    }
    view.measureInWindow((x: number, _y: number, w: number) => resolve([Math.round(x), Math.round(x + w)]));
  });

const cellViews = new Map<string, Set<any>>();
const spanOf = (view: any) =>
  new Promise<number[]>(resolve => view.measureInWindow((x: number, _y: number, w: number) => resolve([Math.round(x), Math.round(x + w)])));

/** Where the shown cells of a LoomList are, from the right: a ref points at a cell, whichever item it shows. */
const cells = async (tag: string) => {
  const spans = await Promise.all([...(cellViews.get(tag) ?? [])].map(spanOf));
  return spans.filter(([from, to]) => to > from && to > 0 && from < Dimensions.get('window').width).sort((a, b) => b[0] - a[0]);
};

function Cell({tag, id, style}: {tag: string; id: string; style?: any}) {
  return (
    <View ref={v => {
      refs.set(`${tag}:${id}`, v);
      if (v != null) cellViews.set(tag, (cellViews.get(tag) ?? new Set()).add(v));
    }} testID={`rtl-${tag}-${id}`} style={[styles.cell, style]} collapsable={false}>
      <Text>{id}</Text>
    </View>
  );
}

export function RtlLayoutsScreen() {
  useScreenReady('rtlx', true);
  const sticky = useRef<any>(null);
  const [order, setOrder] = useState(DATA.slice(0, 8));

  useEffect(() => {
    (async () => {
      await settle(2500);
      if (!I18nManager.isRTL) {
        I18nManager.allowRTL(true);
        I18nManager.forceRTL(true);
        log('[bench] rtlx forced, relaunch');
        return;
      }
      const frame = [0, Math.round(Dimensions.get('window').width)];
      const snap = async (step: string) =>
        log(
          `[bench] rtlx ${JSON.stringify({
            step,
            screen: frame,
            padFlat: await at('pf:0'),
            padLoom: await cells('pl'),
            invFlat: await at('if:0'),
            invLoom: await cells('il'),
            grid0: await at('g:0'),
            grid1: await at('g:1'),
            mas0: await at('m:0'),
            mas1: await at('m:1'),
            sticky: await cells('s'),
          })}`,
        );
      await snap('initial');
      sticky.current?.scrollToOffset({offset: 200, animated: false});
      await settle(800);
      await snap('stickyScrolled');
      log('[bench] rtlx ready for drag');
      await settle(9000);
      I18nManager.forceRTL(false);
      log('[bench] rtlx done');
    })();
  }, []);

  return (
    <Screen>
      <>
        <Text style={styles.label}>paddingStart 40: FlatList, LoomList</Text>
        <FlatList style={styles.row} horizontal data={DATA} keyExtractor={d => d.id} contentContainerStyle={{paddingStart: 40}} renderItem={({item}) => <Cell tag="pf" id={item.id} />} />
        <LoomList style={styles.row} horizontal data={DATA} keyExtractor={d => d.id} estimatedItemSize={80} contentContainerStyle={{paddingStart: 40}} renderItem={({item}) => <Cell tag="pl" id={item.id} />} />
        <Text style={styles.label}>inverted: FlatList, LoomList</Text>
        <FlatList style={styles.row} horizontal inverted data={DATA} keyExtractor={d => d.id} renderItem={({item}) => <Cell tag="if" id={item.id} />} />
        <LoomList style={styles.row} horizontal inverted data={DATA} keyExtractor={d => d.id} estimatedItemSize={80} renderItem={({item}) => <Cell tag="il" id={item.id} />} />
        <Text style={styles.label}>sticky first row</Text>
        <LoomList ref={sticky} style={styles.row} horizontal stickyHeaderIndices={[0]} data={DATA} keyExtractor={d => d.id} estimatedItemSize={80} renderItem={({item}) => <Cell tag="s" id={item.id} style={item.id === '0' ? styles.sticky : null} />} />
        <Text style={styles.label} testID="rtl-order">{order.map(d => d.id).join(',')}</Text>
        <Text style={styles.label}>reorder (drag 0 toward the left)</Text>
        <LoomList
          style={styles.row}
          horizontal
          reorderable
          data={order}
          keyExtractor={d => d.id}
          estimatedItemSize={80}
          onReorder={({fromIndex, toIndex}: any) => {
            const next = order.slice();
            next.splice(toIndex, 0, next.splice(fromIndex, 1)[0]);
            setOrder(next);
            log(`[bench] rtlx reorder ${JSON.stringify(next.map((d: any) => d.id))}`);
          }}
          renderItem={({item}) => <Cell tag="r" id={item.id} />}
        />
      </>
      <View style={{flexDirection: 'row', height: 160}}>
        <LoomList style={{flex: 1}} numColumns={3} data={DATA} keyExtractor={d => d.id} estimatedItemSize={40} renderItem={({item}) => (
          <View ref={v => { refs.set(`g:${item.id}`, v); }} style={styles.gridCell} collapsable={false}><Text>{item.id}</Text></View>
        )} />
        <LoomList style={{flex: 1}} numColumns={2} masonry data={DATA} keyExtractor={d => d.id} estimatedItemSize={50} renderItem={({item}) => (
          <View ref={v => { refs.set(`m:${item.id}`, v); }} style={[styles.gridCell, {height: item.h}]} collapsable={false}><Text>{item.id}</Text></View>
        )} />
      </View>
    </Screen>
  );
}
