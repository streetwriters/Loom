import React, {memo, useEffect, useMemo, useRef, useState} from 'react';
import {FlatList, Pressable, ScrollView, StyleSheet, Text, TextInput, View} from 'react-native';
import {useQuery} from '@tanstack/react-query';
import {useNavigation} from '@react-navigation/native';
import {GestureDetector, useLongPressGesture} from 'react-native-gesture-handler';
import Animated, {LinearTransition, useAnimatedStyle, useSharedValue, withTiming} from 'react-native-reanimated';
import {WebView} from 'react-native-webview';
import Markdown from 'react-native-markdown-display';
import type {Note} from '../api';
import {api} from '../api';
import {queryNotes, syncNotes} from '../db';
import {Body, ErrorScreen, ReadyMark, Screen, Separator, Sub, Title, timeAgo, useReadyAfter, useScreenReady} from '../components/common';
import {registerController} from '../bench/bridge';
import {launchConfig, mark} from '../bench/probe';
import {emit} from '../bench/events';
import {useApp} from '../store';
import {useTheme} from '../theme';

const PANES = ['Notes', 'Notebooks', 'Tags'];

const NoteRow = memo(function NoteRow({note, pane, index, onLayout}: {note: Note; pane: number; index: number; onLayout?: () => void}) {
  const {colors} = useTheme();
  const nav = useNavigation<any>();
  const selected = useApp(s => s.selection.includes(note.id));
  const selecting = useApp(s => s.selection.length > 0);
  const toggle = useApp(s => s.toggleSelect);
  const lp = useLongPressGesture({
    minDuration: 400,
    runOnJS: true,
    onActivate: () => toggle(note.id),
  });
  return (
    <GestureDetector gesture={lp}>
      <Animated.View layout={LinearTransition.duration(120)} onLayout={onLayout} testID={`note-${pane}-${index}`} style={[styles.noteRow, {backgroundColor: selected ? colors.primary + '33' : colors.card}]}>
        <Pressable
          onPress={() => (selecting ? toggle(note.id) : nav.navigate('editor', {noteId: note.id}))}
          onLongPress={() => {}}
          style={{flex: 1}}>
          <Title>{note.title}</Title>
          <Body lines={2}>{note.body}</Body>
          <Sub>
            {timeAgo(note.updatedAt)} {note.tags.map(t => `#${t}`).join(' ')}
          </Sub>
        </Pressable>
        {selecting ? <Text style={{fontSize: 20}}>{selected ? '☑' : '☐'}</Text> : null}
      </Animated.View>
    </GestureDetector>
  );
});

// The sidebar-tabs pattern: every pane is mounted at launch and the hidden ones are `display: none`.
export function Notes() {
  const {colors} = useTheme();
  const [pane, setPane] = useState(0);
  const selection = useApp(s => s.selection);
  const clear = useApp(s => s.clearSelection);
  const indicator = useSharedValue(0);
  const [width, setWidth] = useState(0);
  const q = useQuery({
    queryKey: ['notes-db'],
    queryFn: async () => {
      await syncNotes();
      return [queryNotes(0), queryNotes(1), queryNotes(2)];
    },
  });
  const hit = useReadyAfter('notes', 10, !!q.data);
  useEffect(() => registerController('notes', {setPane}), []);
  useEffect(() => {
    indicator.value = withTiming(pane, {duration: 180});
    emit(`pane:${pane}`);
  }, [pane, indicator]);
  useEffect(() => () => clear(), [clear]);
  const barStyle = useAnimatedStyle(() => ({transform: [{translateX: (indicator.value * width) / PANES.length}]}));

  if (q.isError) {
    return <ErrorScreen message={String(q.error)} />;
  }
  return (
    <Screen>
      <View style={[styles.tabs, {backgroundColor: colors.card}]} onLayout={e => setWidth(e.nativeEvent.layout.width)}>
        {PANES.map((p, i) => (
          <Pressable key={p} testID={`pane-${i}`} onPress={() => setPane(i)} style={styles.tab}>
            <Text style={{color: pane === i ? colors.primary : colors.sub, fontWeight: '600'}}>{launchConfig.snapshotVariant === 1 && i === 0 ? `${p}!` : p}</Text>
          </Pressable>
        ))}
        <Animated.View style={[styles.indicator, {width: width / PANES.length, backgroundColor: colors.primary}, barStyle]} />
      </View>
      {selection.length ? (
        <View style={[styles.selectBar, {backgroundColor: colors.primary}]}>
          <Text style={{color: '#fff'}}>{selection.length} selected</Text>
          <Pressable testID="clear-selection" onPress={clear}>
            <Text style={{color: '#fff'}}>Done</Text>
          </Pressable>
        </View>
      ) : null}
      {PANES.map((name, i) => (
        <View key={name} style={[styles.pane, pane !== i && {display: 'none'}]} testID={`pane-view-${i}`}>
          <FlatList
            data={q.data?.[i] ?? []}
            keyExtractor={n => String(n.id)}
            ItemSeparatorComponent={Separator}
            initialNumToRender={14}
            renderItem={({item, index}) => <NoteRow note={item} pane={i} index={index} onLayout={i === 0 && index < 10 ? hit : undefined} />}
          />
        </View>
      ))}
      <ReadyMark id="notes" />
    </Screen>
  );
}

const TOOLBAR = ['B', 'I', 'U', 'H1', 'H2', '•', '1.', '“', '</>', '🔗'];

function ToolbarButton({label, onPress}: {label: string; onPress: (l: string) => void}) {
  const {colors} = useTheme();
  const lp = useLongPressGesture({minDuration: 300, runOnJS: true, onActivate: () => onPress(label)});
  return (
    <GestureDetector gesture={lp}>
      <Pressable onPress={() => onPress(label)} style={[styles.tool, {backgroundColor: colors.card}]}>
        <Text style={{color: colors.text, fontWeight: '700'}}>{label}</Text>
      </Pressable>
    </GestureDetector>
  );
}

export function Editor() {
  const {colors} = useTheme();
  const doc = useQuery({queryKey: ['document'], queryFn: () => api<{markdown: string}>('/document')});
  const [text, setText] = useState('');
  const [preview, setPreview] = useState(false);
  const history = useRef<string[]>([]);
  const [undos, setUndos] = useState(0);
  const loaded = useRef(false);
  const [laidOut, setLaidOut] = useState(false);
  useEffect(() => {
    if (doc.data && !loaded.current) {
      loaded.current = true;
      setText(doc.data.markdown.slice(0, 20000));
    }
  }, [doc.data]);
  useScreenReady('editor', laidOut && text.length > 0);
  useEffect(
    () =>
      registerController('editor', {
        togglePreview: () => setPreview(p => !p),
        undo: () => {
          const prev = history.current.pop();
          if (prev !== undefined) {
            setText(prev);
            setUndos(n => n + 1);
          }
        },
      }),
    [],
  );
  useEffect(() => {
    if (text) mark('key-committed', String(text.length));
  }, [text]);
  const html = useMemo(
    () =>
      `<html><head><meta name="viewport" content="width=device-width, initial-scale=1"><style>body{font-family:-apple-system,sans-serif;padding:12px;color:${colors.text};background:${colors.bg}}</style></head><body>${text
        .slice(0, 4000)
        .replace(/</g, '&lt;')
        .split('\n')
        .map(l => `<p>${l}</p>`)
        .join('')}</body></html>`,
    [text, colors],
  );
  if (doc.isError) {
    return <ErrorScreen message={String(doc.error)} />;
  }
  const onChange = (t: string) => {
    if (history.current.length < 500) {
      history.current.push(text);
    }
    mark('key', String(t.length));
    setText(t);
    emit('typed');
  };
  return (
    <Screen>
      <View style={styles.toolbar}>
        <ScrollView horizontal keyboardShouldPersistTaps="handled" showsHorizontalScrollIndicator={false} contentContainerStyle={{gap: 8, padding: 8}}>
          <Pressable testID="toggle-preview" onPress={() => setPreview(p => !p)} style={[styles.tool, {backgroundColor: colors.primary}]}>
            <Text style={{color: '#fff', fontWeight: '700'}}>{preview ? 'Edit' : 'Preview'}</Text>
          </Pressable>
          <Pressable testID="undo" onPress={() => {
              registerControllerUndo(history, setText);
              setUndos(n => n + 1);
            }} style={[styles.tool, {backgroundColor: colors.card}]}>
            <Text style={{color: colors.text}}>Undo {undos}</Text>
          </Pressable>
          {TOOLBAR.map(t => (
            <ToolbarButton key={t} label={t} onPress={l => onChange(text + l)} />
          ))}
        </ScrollView>
      </View>
      {preview ? (
        <WebView testID="preview" source={{html}} originWhitelist={['*']} style={{flex: 1}} onLoadEnd={() => emit('preview-loaded')} />
      ) : (
        <TextInput
          testID="editor-input"
          multiline
          value={text}
          onChangeText={onChange}
          onLayout={() => setLaidOut(true)}
          style={[styles.editor, {color: colors.text}]}
          textAlignVertical="top"
        />
      )}
      <ReadyMark id="editor" />
    </Screen>
  );
}

function registerControllerUndo(history: React.MutableRefObject<string[]>, setText: (t: string) => void) {
  const prev = history.current.pop();
  if (prev !== undefined) {
    setText(prev);
  }
}

export function Reader() {
  const {colors} = useTheme();
  const doc = useQuery({queryKey: ['document'], queryFn: () => api<{markdown: string; sections: {id: number; heading: string}[]}>('/document')});
  const scroll = useRef<React.ComponentRef<typeof ScrollView>>(null);
  const offsets = useRef<Record<number, number>>({});
  const [laidOut, setLaidOut] = useState(false);
  useScreenReady('reader', laidOut && !!doc.data);
  useEffect(
    () =>
      registerController('reader', {
        jumpTo: (section: number) => {
          scroll.current?.scrollTo({y: Math.max(0, offsets.current[section] ?? section * 1500), animated: false});
          emit('jumped');
        },
        toEnd: () => scroll.current?.scrollToEnd({animated: false}),
      }),
    [],
  );
  if (doc.isError) {
    return <ErrorScreen message={String(doc.error)} />;
  }
  const md = doc.data?.markdown ?? '';
  let headingIndex = 0;
  return (
    <Screen>
      <ScrollView ref={scroll} testID="reader-scroll" contentContainerStyle={{padding: 16}} onContentSizeChange={() => setLaidOut(true)}>
        {doc.data ? (
          <Markdown
            style={{
              body: {color: colors.text, fontSize: 16, lineHeight: 24},
              heading2: {color: colors.text, marginTop: 24},
              code_block: {backgroundColor: colors.card, color: colors.text},
              fence: {backgroundColor: colors.card, color: colors.text},
            }}
            rules={{
              heading2: (node: any, children: any, _p: any, styles2: any) => {
                const index = headingIndex++;
                return (
                  <View key={node.key} onLayout={e => (offsets.current[index] = e.nativeEvent.layout.y)}>
                    <Text style={styles2.heading2}>{children}</Text>
                  </View>
                );
              },
              image: (node: any) => <View key={node.key} style={{height: 160, backgroundColor: colors.border, borderRadius: 8, marginVertical: 8}} />,
            }}>
            {md}
          </Markdown>
        ) : null}
      </ScrollView>
      <ReadyMark id="reader" />
    </Screen>
  );
}

const styles = StyleSheet.create({
  tabs: {flexDirection: 'row'},
  tab: {flex: 1, alignItems: 'center', paddingVertical: 12},
  indicator: {position: 'absolute', bottom: 0, height: 3},
  selectBar: {flexDirection: 'row', justifyContent: 'space-between', padding: 12},
  pane: {flex: 1},
  noteRow: {flexDirection: 'row', alignItems: 'center', padding: 12, minHeight: 84},
  toolbar: {borderBottomWidth: StyleSheet.hairlineWidth, borderColor: '#8884'},
  tool: {paddingHorizontal: 14, paddingVertical: 8, borderRadius: 8},
  editor: {flex: 1, padding: 16, fontSize: 16},
});
