// rtlh: a horizontal FlatList and LoomList side by side, driven through the same calls, to compare what each
// reports under right-to-left (offsets, first viewable item) after every step.
import React, {useEffect, useRef} from 'react';
import {FlatList, I18nManager, StyleSheet, Text, View} from 'react-native';
import {LoomList} from '@react-native-loom/list';
import {Screen, useScreenReady} from '../components/common';
import {log} from '../bench/probe';

const DATA = Array.from({length: 40}, (_, i) => ({id: String(i)}));
const settle = (ms: number) => new Promise<void>(resolve => setTimeout(resolve, ms));

const styles = StyleSheet.create({
  cell: {width: 80, height: 90, alignItems: 'center', justifyContent: 'center', borderWidth: 1, borderColor: '#888'},
  list: {height: 100, marginBottom: 16},
});

export function RtlHorizontalScreen() {
  useScreenReady('rtlh', true);
  const flat = useRef<FlatList>(null);
  const loom = useRef<any>(null);
  const seen = useRef({flat: {x: -1, first: -1}, loom: {x: -1, first: -1}});

  useEffect(() => {
    const snap = (step: string) =>
      log(`[bench] rtlh ${JSON.stringify({step, isRTL: I18nManager.isRTL, flat: seen.current.flat, loom: seen.current.loom})}`);
    (async () => {
      await settle(2500);
      if (!I18nManager.isRTL) {
        // The direction is read at startup: set it now, then launch the screen again.
        I18nManager.allowRTL(true);
        I18nManager.forceRTL(true);
        log('[bench] rtlh forced, relaunch');
        return;
      }
      snap('initial');
      flat.current?.scrollToOffset({offset: 160, animated: false});
      loom.current?.scrollToOffset({offset: 160, animated: false});
      await settle(900);
      snap('scrollToOffset160');
      loom.current?.scrollToOffset({offset: 170, animated: false});
      await settle(900);
      snap('scrollToOffset170');
      loom.current?.scrollToOffset({offset: 330, animated: true});
      await settle(1500);
      snap('animated330');
      flat.current?.scrollToIndex({index: 10, animated: false});
      loom.current?.scrollToIndex({index: 10, animated: false});
      await settle(900);
      snap('scrollToIndex10');
      flat.current?.scrollToEnd({animated: false});
      loom.current?.scrollToEnd({animated: false});
      await settle(900);
      snap('scrollToEnd');
      I18nManager.forceRTL(false);
      log('[bench] rtlh done');
    })();
  }, []);

  const cell = ({item}: {item: {id: string}}) => (
    <View style={styles.cell}>
      <Text>{item.id}</Text>
    </View>
  );
  return (
    <Screen>
      <FlatList
        ref={flat}
        style={styles.list}
        horizontal
        data={DATA}
        keyExtractor={d => d.id}
        renderItem={cell}
        getItemLayout={(_, index) => ({length: 80, offset: 80 * index, index})}
        scrollEventThrottle={16}
        onScroll={e => {
          seen.current.flat.x = Math.round(e.nativeEvent.contentOffset.x);
        }}
        onViewableItemsChanged={({viewableItems}) => {
          seen.current.flat.first = viewableItems.length ? Math.min(...viewableItems.map(v => v.index as number)) : -1;
        }}
      />
      <LoomList
        ref={loom}
        style={styles.list}
        horizontal
        data={DATA}
        keyExtractor={d => d.id}
        renderItem={cell}
        estimatedItemSize={80}
        scrollEventThrottle={16}
        onScroll={(e: any) => {
          seen.current.loom.x = Math.round(e.nativeEvent.contentOffset.x);
        }}
        onViewableItemsChanged={({viewableItems}: any) => {
          seen.current.loom.first = viewableItems.length ? Math.min(...viewableItems.map((v: any) => v.index as number)) : -1;
        }}
      />
    </Screen>
  );
}
