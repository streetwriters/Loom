import React, {createContext, useCallback, useContext, useEffect, useMemo, useRef, useState} from 'react';
import {BackHandler, FlatList, Modal, Pressable, StyleSheet, Text, View} from 'react-native';
import {BottomSheetBackdrop, BottomSheetFlatList, BottomSheetModal, BottomSheetModalProvider} from '@gorhom/bottom-sheet';
import {GestureDetector, useLongPressGesture} from 'react-native-gesture-handler';
import Animated, {FadeInDown, FadeOutDown} from 'react-native-reanimated';
import type {Post} from '../api';
import {Button, ReadyMark, Screen, Separator, Sub, Title, useReadyAfter} from '../components/common';
import {emit} from '../bench/events';
import {registerController} from '../bench/bridge';
import {useApp} from '../store';
import {useTheme} from '../theme';

type Action = {id: string; label: string};
type Ctx = {openPostSheet: (p: Post) => void; openSheet: (title: string, actions: Action[]) => void; closeSheet: () => void};
const SheetCtx = createContext<Ctx>({openPostSheet: () => {}, openSheet: () => {}, closeSheet: () => {}});
export const useSheets = () => useContext(SheetCtx);

const POST_ACTIONS: Action[] = ['Share', 'Copy link', 'Save', 'Mute author', 'Report', 'Block', 'Not interested', 'Embed', 'Open in browser', 'Translate'].map(l => ({id: l, label: l}));

export function SheetsProvider({children}: {children: React.ReactNode}) {
  const {colors} = useTheme();
  const ref = useRef<BottomSheetModal>(null);
  const [content, setContent] = useState<{title: string; actions: Action[]} | null>(null);
  const [open, setOpen] = useState(false);
  const toast = useApp(s => s.toast);

  const openSheet = useCallback((title: string, actions: Action[]) => {
    setContent({title, actions});
    ref.current?.present();
  }, []);
  const openPostSheet = useCallback((p: Post) => openSheet(`${p.author.name}'s post`, POST_ACTIONS), [openSheet]);
  const closeSheet = useCallback(() => ref.current?.dismiss(), []);
  useEffect(() => {
    if (!open) return;
    const back = BackHandler.addEventListener('hardwareBackPress', () => {
      closeSheet();
      return true;
    });
    return () => back.remove();
  }, [open, closeSheet]);
  const value = useMemo(() => ({openPostSheet, openSheet, closeSheet}), [openPostSheet, openSheet, closeSheet]);

  return (
    <SheetCtx.Provider value={value}>
      <BottomSheetModalProvider>
        {children}
        <BottomSheetModal
          ref={ref}
          snapPoints={['50%', '85%']}
          backdropComponent={props => <BottomSheetBackdrop {...props} appearsOnIndex={0} disappearsOnIndex={-1} />}
          backgroundStyle={{backgroundColor: colors.card}}
          handleIndicatorStyle={{backgroundColor: colors.sub}}
          onChange={i => {
            if (i >= 0) {
              setOpen(true);
              emit('sheet-open');
            }
          }}
          onDismiss={() => {
            setOpen(false);
            emit('sheet-closed');
          }}>
          {open ? <View nativeID="bench-ready:sheet" collapsable={false} style={styles.sheetMark} /> : null}
          <Title style={{padding: 16}}>{content?.title}</Title>
          <BottomSheetFlatList
            data={content?.actions ?? []}
            keyExtractor={(a: Action) => a.id}
            ItemSeparatorComponent={Separator}
            renderItem={({item}: {item: Action}) => (
              <Pressable
                testID={`sheet-action-${item.id}`}
                style={styles.action}
                onPress={() => {
                  toast(item.label);
                  ref.current?.dismiss();
                }}>
                <Text style={{color: colors.text, fontSize: 16}}>{item.label}</Text>
              </Pressable>
            )}
          />
        </BottomSheetModal>
      </BottomSheetModalProvider>
      <Toasts />
    </SheetCtx.Provider>
  );
}

function Toasts() {
  const toasts = useApp(s => s.toasts);
  const {colors} = useTheme();
  return (
    <View pointerEvents="none" style={styles.toasts}>
      {toasts.map(t => (
        <Animated.View key={t.id} entering={FadeInDown} exiting={FadeOutDown} style={[styles.toast, {backgroundColor: colors.text}]}>
          <Text style={{color: colors.bg}}>{t.text}</Text>
        </Animated.View>
      ))}
    </View>
  );
}

function SheetRow({i, onReady}: {i: number; onReady?: () => void}) {
  const {colors} = useTheme();
  const {openSheet} = useSheets();
  const lp = useLongPressGesture({
    minDuration: 450,
    runOnJS: true,
    onActivate: () => openSheet(`Row ${i}`, POST_ACTIONS),
  });
  return (
    <GestureDetector gesture={lp}>
      <View testID={`sheet-row-${i}`} onLayout={onReady} style={[styles.row, {backgroundColor: colors.card}]}>
        <Title>Row {i}</Title>
        <Sub>Long-press to open the sheet</Sub>
      </View>
    </GestureDetector>
  );
}

export function Sheets() {
  const [modal, setModal] = useState(false);
  const {colors} = useTheme();
  const hit = useReadyAfter('sheets', 10);
  const toast = useApp(s => s.toast);
  React.useEffect(
    () =>
      registerController('sheets', {
        openModal: () => setModal(true),
        closeModal: () => setModal(false),
      }),
    [],
  );
  const data = useMemo(() => Array.from({length: 60}, (_, i) => i), []);
  return (
    <Screen>
      <View style={styles.bar}>
        <Button testID="open-modal" label="Open modal" onPress={() => setModal(true)} />
        <Button testID="toast" label="Toast" onPress={() => toast('Hello')} />
      </View>
      <FlatList data={data} keyExtractor={i => String(i)} renderItem={({item}) => <SheetRow i={item} onReady={item < 10 ? hit : undefined} />} />
      <Modal
        visible={modal}
        animationType="slide"
        transparent
        onShow={() => emit('modal-open')}
        onRequestClose={() => setModal(false)}>
        <View style={styles.modalBackdrop}>
          <View style={[styles.modal, {backgroundColor: colors.card}]} nativeID="bench-ready:modal" collapsable={false}>
            <Title>Modal</Title>
            <Sub style={{marginVertical: 12}}>A real React Native Modal with content.</Sub>
            <Button testID="close-modal" label="Close" onPress={() => { setModal(false); emit('modal-closed'); }} />
          </View>
        </View>
      </Modal>
      <ReadyMark id="sheets" />
    </Screen>
  );
}

const styles = StyleSheet.create({
  sheetMark: {position: 'absolute', top: 0, left: 0, width: 1, height: 1, opacity: 0.01, backgroundColor: '#000'},
  action: {paddingHorizontal: 20, paddingVertical: 16},
  toasts: {position: 'absolute', bottom: 90, left: 0, right: 0, alignItems: 'center', gap: 6},
  toast: {paddingHorizontal: 16, paddingVertical: 10, borderRadius: 20},
  row: {padding: 16, marginHorizontal: 12, marginVertical: 4, borderRadius: 10},
  bar: {flexDirection: 'row', gap: 12, padding: 12},
  modalBackdrop: {flex: 1, justifyContent: 'flex-end', backgroundColor: '#0006'},
  modal: {padding: 24, borderTopLeftRadius: 20, borderTopRightRadius: 20, minHeight: 280},
});
