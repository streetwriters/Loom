import React, {memo, useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState} from 'react';
import {LoomShell} from 'react-native-loom';
import {FlatList, Pressable, StyleSheet, Text, TextInput, View} from 'react-native';
import {useInfiniteQuery, useQuery} from '@tanstack/react-query';
import {useNavigation, useRoute} from '@react-navigation/native';
import ReanimatedSwipeable from 'react-native-gesture-handler/ReanimatedSwipeable';
import Animated, {FadeInDown, LinearTransition, useAnimatedStyle, useSharedValue, withRepeat, withTiming} from 'react-native-reanimated';
import {KeyboardStickyView} from 'react-native-keyboard-controller';
import {useSafeAreaInsets} from 'react-native-safe-area-context';
import {api, type Chat, type Message, type Page} from '../api';
import {Avatar, Body, Button, ErrorScreen, ReadyMark, Screen, Separator, Sub, Title, RemoteImage, timeAgo, useReadyAfter} from '../components/common';
import {emit} from '../bench/events';
import {registerController} from '../bench/bridge';
import {launchConfig, mark} from '../bench/probe';
import {useApp} from '../store';
import {useTheme} from '../theme';
import {wsSend, wsSubscribe} from '../ws';

// Bench: when the first JS-rendered row is committed (hydrated or mounted): the first JS content on screen.
let firstRowMarked = false;

const ChatRow = memo(function ChatRow({chat, online, onOpen, onArchive, onLayout}: {chat: Chat; online: boolean; onOpen: (c: Chat) => void; onArchive: (c: Chat) => void; onLayout?: () => void}) {
  useLayoutEffect(() => {
    if (!firstRowMarked) {
      firstRowMarked = true;
      mark('first_row', String(chat.id));
    }
  }, [chat.id]);
  const {colors} = useTheme();
  return (
    <ReanimatedSwipeable
      friction={2}
      rightThreshold={60}
      renderRightActions={() => (
        <View style={[styles.archive, {backgroundColor: colors.accent}]}>
          <Text style={{color: '#fff', fontWeight: '600'}}>Archive</Text>
        </View>
      )}
      onSwipeableOpen={() => onArchive(chat)}>
      <Pressable onPress={() => onOpen(chat)} onLayout={onLayout} testID={`chat-${chat.id}`} style={[styles.chatRow, {backgroundColor: colors.card}]}>
        <View>
          <Avatar url={chat.user.avatar} size={52} />
          {online ? <View style={[styles.presence, {borderColor: colors.card}]} /> : null}
        </View>
        <View style={styles.chatText}>
          <View style={styles.chatTop}>
            <Title>{chat.title}</Title>
            <Sub>{timeAgo(chat.lastAt)}</Sub>
          </View>
          <View style={styles.chatTop}>
            <Sub lines={1} style={{flex: 1}}>
              {chat.last}
            </Sub>
            {chat.unread ? (
              <View style={[styles.badge, {backgroundColor: colors.primary}]}>
                <Text style={styles.badgeText}>{chat.unread}</Text>
              </View>
            ) : null}
          </View>
        </View>
      </Pressable>
    </ReanimatedSwipeable>
  );
});

// Defined once, outside the screen: a component type made inside render would remount the list.
function ShellOrPlain({ready, children}: {ready: boolean; children: React.ReactNode}) {
  return launchConfig.noShell ? (
    <View style={{flex: 1}}>{children}</View>
  ) : (
    <LoomShell id="chats" ready={ready} style={{flex: 1}}>
      {children}
    </LoomShell>
  );
}

export function Chats() {
  const nav = useNavigation<any>();
  const q = useQuery({queryKey: ['chats'], queryFn: () => api<Page<Chat>>('/chats?limit=80')});
  const [archived, setArchived] = useState<number[]>([]);
  const [presence, setPresence] = useState<Record<number, boolean>>({});
  const hit = useReadyAfter('chats', 8, !!q.data);
  // Bench-only (-BenchShellHoldMs): keep the LoomShell not ready, so its placeholders stay on screen.
  const [shellReady, setShellReady] = useState(!launchConfig.shellHoldMs);
  useEffect(() => {
    if (launchConfig.shellHoldMs) {
      const t = setTimeout(() => setShellReady(true), launchConfig.shellHoldMs);
      return () => clearTimeout(t);
    }
  }, []);
  const open = useCallback((c: Chat) => nav.navigate('chat-thread', {chatId: c.id}), [nav]);
  const archive = useCallback((c: Chat) => setArchived(a => [...a, c.id]), []);

  useEffect(() => {
    if (!launchConfig.freezePresence) {
      wsSend({type: 'start', stream: 'presence'});
    }
    return wsSubscribe(msg => {
      if (msg.type === 'presence') {
        if (!launchConfig.freezePresence) {
          setPresence(p => ({...p, [msg.chatId]: msg.online}));
        }
      }
    });
  }, []);

  const items = useMemo(() => (q.data?.items ?? []).filter(c => !archived.includes(c.id)), [q.data, archived]);
  if (q.isError) {
    return <ErrorScreen message={String(q.error)} onRetry={() => q.refetch()} />;
  }
  return (
    <Screen>
      <ShellOrPlain ready={shellReady}>
      <FlatList
        testID="chat-list"
        data={items}
        keyExtractor={c => String(c.id)}
        ItemSeparatorComponent={Separator}
        renderItem={({item, index}) => (
          <ChatRow chat={item} online={presence[item.id] ?? item.online} onOpen={open} onArchive={archive} onLayout={index < 8 ? hit : undefined} />
        )}
        extraData={presence}
      />
      </ShellOrPlain>
      <ReadyMark id="chats" />
    </Screen>
  );
}

const Bubble = memo(function Bubble({m, onLayout}: {m: Message; onLayout?: () => void}) {
  const {colors} = useTheme();
  const Wrapper: any = m.live ? Animated.View : View;
  return (
    <Wrapper
      entering={m.live ? FadeInDown.duration(150) : undefined}
      layout={m.live ? LinearTransition : undefined}
      onLayout={onLayout}
      style={[styles.bubble, m.mine ? styles.mine : styles.theirs, {backgroundColor: m.mine ? colors.bubbleMine : colors.bubbleTheirs}]}>
      {m.attachment ? <RemoteImage url={m.attachment.url} size={256} ratio={m.attachment.ratio} style={{width: 200, aspectRatio: m.attachment.ratio, borderRadius: 10, marginBottom: m.text ? 6 : 0}} /> : null}
      {m.text ? <Body style={{color: m.mine ? '#fff' : colors.text}}>{m.text}</Body> : null}
    </Wrapper>
  );
});

function TypingDots() {
  const v = useSharedValue(0.3);
  useEffect(() => {
    v.value = withRepeat(withTiming(1, {duration: 500}), -1, true);
  }, [v]);
  const style = useAnimatedStyle(() => ({opacity: v.value}));
  return (
    <Animated.View style={[styles.typing, style]}>
      <Sub>typing…</Sub>
    </Animated.View>
  );
}

export function ChatThread() {
  const route = useRoute<any>();
  const chatId: number = route.params?.chatId ?? 3;
  const {colors} = useTheme();
  const insets = useSafeAreaInsets();
  const [live, setLive] = useState<Message[]>([]);
  const [typing, setTyping] = useState(false);
  const [text, setText] = useState('');
  const toast = useApp(s => s.toast);
  const listRef = useRef<FlatList<Message>>(null);
  const q = useInfiniteQuery({
    queryKey: ['messages', chatId],
    initialPageParam: undefined as number | undefined,
    queryFn: ({pageParam}) => api<{items: Message[]; nextBefore: number | null}>(`/chats/${chatId}/messages?limit=30${pageParam != null ? `&before=${pageParam}` : ''}`),
    getNextPageParam: last => last.nextBefore ?? undefined,
  });
  const history = useMemo(() => q.data?.pages.flatMap(p => p.items) ?? [], [q.data]);
  // Inverted list: index 0 is the newest message.
  const data = useMemo(() => [...live].reverse().concat(history), [live, history]);
  const hit = useReadyAfter('chat-thread', 20, history.length >= 20);
  useEffect(() => {
    if (text) mark('key-committed', String(text.length));
  }, [text]);

  useEffect(() => {
    const off = wsSubscribe(msg => {
      if (msg.type === 'chat.message' && msg.message.chatId === chatId) {
        setLive(l => [...l, msg.message]);
        emit('chat-message');
      } else if (msg.type === 'chat.typing') {
        setTyping(true);
        setTimeout(() => setTyping(false), 600);
      } else if (msg.type === 'chat.ack') {
        setLive(l => [...l, msg.message]);
        emit('chat-sent');
      } else if (msg.type === 'chat.done') {
        emit('chat-stream-done');
      }
    });
    const unreg = registerController('chat', {
      startStream: (rate: number, count: number) => wsSend({type: 'start', stream: 'chat', chatId, rate, count}),
      loadOlder: async (pages: number) => {
        for (let i = 0; i < pages; i++) {
          await q.fetchNextPage();
        }
      },
      scrollToOldest: () => listRef.current?.scrollToEnd({animated: false}),
    });
    return () => {
      off();
      unreg();
    };
  }, [chatId, q]);

  const send = useCallback(() => {
    if (!text.trim()) {
      return;
    }
    wsSend({type: 'send', chatId, text, clientId: Date.now()});
    setText('');
    toast('Sent');
  }, [text, chatId, toast]);

  if (q.isError) {
    return <ErrorScreen message={String(q.error)} />;
  }
  return (
    <Screen>
      <FlatList
        ref={listRef}
        testID="message-list"
        nativeID="bench-list"
        inverted
        data={data}
        keyExtractor={m => m.id}
        renderItem={({item, index}) => <Bubble m={item} onLayout={index >= live.length && index < live.length + 20 ? hit : undefined} />}
        onEndReached={() => q.hasNextPage && !q.isFetchingNextPage && q.fetchNextPage()}
        onEndReachedThreshold={1}
        ListHeaderComponent={typing ? <TypingDots /> : undefined}
        keyboardShouldPersistTaps="handled"
        contentContainerStyle={{paddingVertical: 8}}
      />
      <KeyboardStickyView offset={{closed: 0, opened: insets.bottom}}>
        <View style={[styles.composer, {backgroundColor: colors.card, borderTopColor: colors.border, paddingBottom: insets.bottom + 8}]}>
          <TextInput
            testID="composer"
            value={text}
            onChangeText={t => {
              mark('key', String(t.length));
              setText(t);
            }}
            placeholder="Message"
            placeholderTextColor={colors.sub}
            style={[styles.input, {color: colors.text, backgroundColor: colors.bg}]}
            multiline
          />
          <Button testID="send" label="Send" onPress={send} />
        </View>
      </KeyboardStickyView>
      <ReadyMark id="chat-thread" />
    </Screen>
  );
}

const styles = StyleSheet.create({
  chatRow: {flexDirection: 'row', padding: 12, alignItems: 'center'},
  chatText: {flex: 1, marginLeft: 12, gap: 4},
  chatTop: {flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center', gap: 8},
  presence: {position: 'absolute', right: 0, bottom: 0, width: 14, height: 14, borderRadius: 7, backgroundColor: '#2ecc71', borderWidth: 2},
  badge: {minWidth: 22, height: 22, borderRadius: 11, alignItems: 'center', justifyContent: 'center', paddingHorizontal: 6},
  badgeText: {color: '#fff', fontSize: 12, fontWeight: '700'},
  archive: {width: 90, alignItems: 'center', justifyContent: 'center'},
  bubble: {maxWidth: '78%', padding: 10, borderRadius: 16, marginVertical: 3, marginHorizontal: 10},
  mine: {alignSelf: 'flex-end'},
  theirs: {alignSelf: 'flex-start'},
  typing: {padding: 8, marginLeft: 10},
  composer: {flexDirection: 'row', alignItems: 'flex-end', gap: 8, paddingHorizontal: 10, paddingTop: 8, borderTopWidth: StyleSheet.hairlineWidth},
  input: {flex: 1, minHeight: 40, maxHeight: 120, borderRadius: 20, paddingHorizontal: 14, paddingVertical: 8, fontSize: 16},
});
