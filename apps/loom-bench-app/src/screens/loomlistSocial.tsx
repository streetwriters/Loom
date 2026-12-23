import React, {memo, useCallback, useMemo, useRef, useState} from 'react';
import {FlatList, Pressable, StyleSheet, Text, View} from 'react-native';
import {FlashList} from '@shopify/flash-list';
import {LegendList} from '@legendapp/list/react-native';
import {useRoute} from '@react-navigation/native';
import {useScreenReady} from '../components/common';
import {mark} from '../bench/probe';
import {themeColors} from '../theme';
import {makePosts} from '../data/lists';

// A heavy feed: rows shaped like a social app's post (avatar, header, multi-line body, an optional media card and a
// bar of pressable actions with counts), about 25 views each, with content-driven heights. Same rows in every arm.

// eslint-disable-next-line @typescript-eslint/no-var-requires
const LoomList: any = require('@react-native-loom/list').LoomList;

type Social = {
  id: string;
  author: string;
  handle: string;
  time: string;
  body: string;
  hue: number;
  media: 0 | 1 | 2;
  replies: number;
  reposts: number;
  likes: number;
};

const NAMES = ['Ana Ruiz', 'Bo Chen', 'Cy Okafor', 'Dee Patel', 'Eli Novak', 'Fay Lund', 'Gus Ito', 'Hana Berg', 'Ivo Sá'];

function makeSocial(count: number): Social[] {
  const posts = makePosts(count, 23);
  return posts.map((post, i) => {
    const name = NAMES[i % NAMES.length];
    const lines = 1 + (i % 4);
    let body = post.body;
    for (let l = 1; l < lines; l++) {
      body += '. ' + posts[(i * 7 + l) % count].body;
    }
    return {
      id: 's' + String(i),
      author: name,
      handle: '@' + name.split(' ')[0].toLowerCase() + String(i % 97),
      time: String(1 + (i % 59)) + 'm',
      body,
      hue: post.hue,
      media: (i % 3 === 0 ? 1 : i % 5 === 0 ? 2 : 0) as 0 | 1 | 2,
      replies: (i * 13) % 140,
      reposts: (i * 7) % 90,
      likes: (i * 29) % 1200,
    };
  });
}

let cached: {key: unknown; sheet: ReturnType<typeof makeStyles>} | undefined;
const S = () => {
  const c = themeColors();
  if (cached?.key !== c) {
    cached = {key: c, sheet: makeStyles(c)};
  }
  return cached.sheet;
};

function Action({label, count, active, onPress}: {label: string; count: number; active: boolean; onPress: () => void}) {
  return (
    <Pressable onPress={onPress} hitSlop={8} style={({pressed}) => [S().action, pressed && S().actionPressed]}>
      <View style={[S().actionIcon, active && S().actionIconActive]} />
      <Text style={[S().actionCount, active && S().actionCountActive]}>{count > 0 ? String(count) : label}</Text>
    </Pressable>
  );
}

const SocialRow = memo(function SocialRow({item, liked, onPress, onLike}: {item: Social; liked: boolean; onPress: (id: string) => void; onLike: (id: string) => void}) {
  const s = S();
  return (
    <Pressable testID={'social-' + item.id} onPress={() => onPress(item.id)} style={s.post}>
      <View style={[s.avatar, {backgroundColor: `hsl(${String(item.hue)}, 55%, 60%)`}]}>
        <Text style={s.avatarText}>{item.author[0]}</Text>
      </View>
      <View style={s.content}>
        <View style={s.header}>
          <Text style={s.author} numberOfLines={1}>
            {item.author}
          </Text>
          <Text style={s.handle} numberOfLines={1}>
            {item.handle}
          </Text>
          <Text style={s.time}>{item.time}</Text>
        </View>
        <Text style={s.body}>{item.body}</Text>
        {item.media === 1 ? (
          <View style={[s.media, {backgroundColor: `hsl(${String(item.hue)}, 40%, 82%)`}]}>
            <Text style={s.mediaLabel}>{'image · ' + item.id}</Text>
          </View>
        ) : item.media === 2 ? (
          <View style={s.quote}>
            <Text style={s.quoteAuthor} numberOfLines={1}>
              {'Quoting ' + item.handle}
            </Text>
            <Text style={s.quoteBody} numberOfLines={2}>
              {item.body}
            </Text>
          </View>
        ) : null}
        <View style={s.actions}>
          <Action label="Reply" count={item.replies} active={false} onPress={() => onPress(item.id)} />
          <Action label="Repost" count={item.reposts} active={false} onPress={() => onPress(item.id)} />
          <Action label="Like" count={item.likes + (liked ? 1 : 0)} active={liked} onPress={() => onLike(item.id)} />
          <Action label="Share" count={0} active={false} onPress={() => onPress(item.id)} />
        </View>
      </View>
    </Pressable>
  );
});

const FLAT_VIEWABILITY = {itemVisiblePercentThreshold: 1};

function SocialScreen({arm}: {arm: 'loom' | 'legend' | 'flash' | 'flat' | 'flat1'}) {
  const route = useRoute();
  useScreenReady(route.name, true);
  const posts = useMemo(() => makeSocial(1000), []);
  const [liked, setLiked] = useState<Record<string, boolean>>({});
  const [last, setLast] = useState('');
  const onPress = useCallback((id: string) => setLast(id), []);
  const onLike = useCallback((id: string) => setLiked(prev => ({...prev, [id]: !prev[id]})), []);
  const hit = useRef(false);
  const viewability = useCallback(
    ({viewableItems}: any) => {
      if (!hit.current && viewableItems.length >= 3) {
        hit.current = true;
        mark('list_first_window', route.name);
      }
    },
    [route.name],
  );
  const renderItem = ({item}: {item: Social}) => <SocialRow item={item} liked={liked[item.id] === true} onPress={onPress} onLike={onLike} />;
  const s = S();
  return (
    <View style={s.root}>
      <Text testID="ll-status" style={s.status}>{`${arm} · posts ${posts.length} · ${last}`}</Text>
      {arm === 'loom' ? (
        <LoomList nativeID="bench-list" style={s.list} data={posts} extraData={liked} keyExtractor={(item: Social) => item.id} renderItem={renderItem} estimatedItemSize={190} onViewableItemsChanged={viewability} />
      ) : arm === 'legend' ? (
        <LegendList nativeID="bench-list" style={s.list} data={posts} extraData={liked} keyExtractor={item => item.id} renderItem={renderItem} estimatedItemSize={190} onViewableItemsChanged={viewability} />
      ) : arm === 'flash' ? (
        <FlashList nativeID="bench-list" style={s.list} data={posts} extraData={liked} keyExtractor={item => item.id} renderItem={renderItem} onViewableItemsChanged={viewability} />
      ) : (
        <FlatList nativeID="bench-list" style={s.list} data={posts} extraData={liked} keyExtractor={item => item.id} renderItem={renderItem} initialNumToRender={6} windowSize={arm === 'flat1' ? 1 : undefined} viewabilityConfig={FLAT_VIEWABILITY} onViewableItemsChanged={viewability} />
      )}
    </View>
  );
}

export function LoomListSocialLoom() {
  return <SocialScreen arm="loom" />;
}
export function LoomListSocialLegend() {
  return <SocialScreen arm="legend" />;
}
export function LoomListSocialFlash() {
  return <SocialScreen arm="flash" />;
}
export function LoomListSocialFlat() {
  return <SocialScreen arm="flat" />;
}
export function LoomListSocialFlat1() {
  return <SocialScreen arm="flat1" />;
}

const makeStyles = (c: ReturnType<typeof themeColors>) =>
  StyleSheet.create({
    root: {flex: 1, backgroundColor: c.bg},
    status: {color: c.sub, fontSize: 12, paddingHorizontal: 14, paddingVertical: 8},
    list: {flex: 1},
    post: {flexDirection: 'row', paddingHorizontal: 14, paddingVertical: 12, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: c.border, backgroundColor: c.card},
    avatar: {width: 42, height: 42, borderRadius: 21, alignItems: 'center', justifyContent: 'center', marginRight: 10},
    avatarText: {color: '#fff', fontWeight: '700', fontSize: 17},
    content: {flex: 1},
    header: {flexDirection: 'row', alignItems: 'center'},
    author: {color: c.text, fontWeight: '700', fontSize: 15, flexShrink: 1},
    handle: {color: c.sub, fontSize: 14, marginLeft: 6, flexShrink: 1},
    time: {color: c.sub, fontSize: 14, marginLeft: 6},
    body: {color: c.text, fontSize: 15, lineHeight: 21, marginTop: 3},
    media: {height: 170, borderRadius: 12, marginTop: 10, borderWidth: StyleSheet.hairlineWidth, borderColor: c.border, justifyContent: 'flex-end', padding: 10},
    mediaLabel: {color: c.text, fontSize: 12, fontWeight: '600'},
    quote: {borderRadius: 12, borderWidth: StyleSheet.hairlineWidth, borderColor: c.border, padding: 10, marginTop: 10},
    quoteAuthor: {color: c.text, fontWeight: '600', fontSize: 13.5},
    quoteBody: {color: c.sub, fontSize: 13.5, lineHeight: 19, marginTop: 2},
    actions: {flexDirection: 'row', justifyContent: 'space-between', marginTop: 10, paddingRight: 24},
    action: {flexDirection: 'row', alignItems: 'center', paddingVertical: 2, borderRadius: 8},
    actionPressed: {opacity: 0.5},
    actionIcon: {width: 16, height: 16, borderRadius: 4, borderWidth: 1.5, borderColor: c.sub, marginRight: 6},
    actionIconActive: {borderColor: c.primary, backgroundColor: c.primary},
    actionCount: {color: c.sub, fontSize: 13},
    actionCountActive: {color: c.primary},
  });
