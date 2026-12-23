// A realistic social feed for recordings (/showcase/feed: real photos, people and posts). The same row
// renders in LoomList (Loom app) and LegendList (stock React Native app).
import React, {useMemo} from 'react';
import {Image, Pressable, StyleSheet, Text, View} from 'react-native';
import {LegendList} from '@legendapp/list/react-native';
import {useInfiniteQuery} from '@tanstack/react-query';
import {useLoomSignal} from 'react-native-loom';
import {LoomList} from '@react-native-loom/list';
import {api} from '../api';
import {abs} from '../config';
import {ReadyMark, useScreenReady} from '../components/common';

type Raw = {
  id: number;
  author: {name: string; handle: string; avatar: string; verified: boolean};
  time: string;
  text: string;
  images: {id: string; url: string; ratio: number}[];
  likes: number;
  likesLabel: string;
  commentsLabel: string;
  repostsLabel: string;
  topComment: string | null;
};

// Everything a row shows is a field, computed here once, so LoomList binds the row natively.
type ShowPost = {
  key: string;
  type: 'text' | 'photo' | 'pair';
  name: string;
  handle: string;
  meta: string;
  verified: boolean;
  avatar: string;
  text: string;
  photo: string;
  photoRatio: number;
  second: string;
  likesLabel: string;
  likedLabel: string;
  commentsLabel: string;
  repostsLabel: string;
  topComment: string;
};

function shape(p: Raw): ShowPost {
  const n = p.images.length;
  const plus = p.likes + 1;
  return {
    key: String(p.id),
    type: n === 0 ? 'text' : n === 1 ? 'photo' : 'pair',
    name: p.author.name,
    handle: p.author.handle,
    meta: `${p.author.handle} · ${p.time}`,
    verified: p.author.verified,
    avatar: abs(p.author.avatar),
    text: p.text,
    photo: n > 0 ? abs(p.images[0].url) : '',
    photoRatio: n === 1 ? p.images[0].ratio : 1,
    second: n > 1 ? abs(p.images[1].url) : '',
    likesLabel: p.likesLabel,
    likedLabel: plus >= 1000 ? `${(plus / 1000).toFixed(1).replace(/\.0$/, '')}k` : String(plus),
    commentsLabel: p.commentsLabel,
    repostsLabel: p.repostsLabel,
    topComment: p.topComment ?? '',
  };
}

function useShowcaseFeed() {
  const q = useInfiniteQuery({
    queryKey: ['showcase-feed'],
    initialPageParam: '0',
    queryFn: ({pageParam}) => api<{items: Raw[]; nextCursor: string | null}>(`/showcase/feed?limit=600&cursor=${pageParam}`),
    getNextPageParam: last => last.nextCursor,
  });
  const posts = useMemo(() => q.data?.pages.flatMap(p => p.items.map(shape)) ?? [], [q.data]);
  const more = () => {
    if (q.hasNextPage && !q.isFetchingNextPage) {
      q.fetchNextPage();
    }
  };
  return {posts, more};
}

function FeedCard({post}: {post: ShowPost}) {
  const liked = useLoomSignal(false);
  return (
    <View style={s.card}>
      <Image source={{uri: post.avatar}} style={s.avatar} />
      <View style={s.main}>
        <View style={s.header}>
          <Text style={s.name} numberOfLines={1}>
            {post.name}
          </Text>
          {post.verified ? <Text style={s.badge}>✓</Text> : null}
          <Text style={s.meta} numberOfLines={1}>
            {post.meta}
          </Text>
        </View>
        <Text style={s.text}>{post.text}</Text>
        {post.type === 'photo' ? <Image source={{uri: post.photo}} style={[s.photo, {aspectRatio: post.photoRatio}]} /> : null}
        {post.type === 'pair' ? (
          <View style={s.pair}>
            <Image source={{uri: post.photo}} style={s.half} />
            <Image source={{uri: post.second}} style={s.half} />
          </View>
        ) : null}
        {post.topComment !== '' ? (
          <Text style={s.comment} numberOfLines={1}>
            {post.topComment}
          </Text>
        ) : null}
        <View style={s.actions}>
          <Text style={s.action}>💬 {post.commentsLabel}</Text>
          <Text style={s.action}>🔁 {post.repostsLabel}</Text>
          <Pressable onPress={() => (liked.value = !liked.value)} hitSlop={8}>
            <Text style={[s.action, {color: liked.value ? '#F91880' : '#536471'}]}>
              {liked.value ? '♥' : '♡'} {liked.value ? post.likedLabel : post.likesLabel}
            </Text>
          </Pressable>
          <Text style={s.action}>↗</Text>
        </View>
      </View>
    </View>
  );
}

const renderItem = ({item}: {item: ShowPost}) => <FeedCard post={item} />;

/** The showcase feed in LoomList. */
export function ShowcaseLoom() {
  useScreenReady('showcase-loom', true);
  const {posts, more} = useShowcaseFeed();
  return (
    <View style={s.root}>
      <LoomList
        data={posts}
        keyExtractor={p => p.key}
        getItemType={p => p.type}
        estimatedItemSize={380}
        renderItem={renderItem}
        onEndReached={more}
        onEndReachedThreshold={1.5}
      />
      <ReadyMark id="showcase-loom" />
    </View>
  );
}

/** The same feed in LegendList (run it in the stock React Native app). */
export function ShowcaseLegend() {
  useScreenReady('showcase-legend', true);
  const {posts, more} = useShowcaseFeed();
  return (
    <View style={s.root}>
      <LegendList
        data={posts}
        keyExtractor={p => p.key}
        getItemType={p => p.type}
        estimatedItemSize={380}
        recycleItems
        renderItem={renderItem}
        onEndReached={more}
        onEndReachedThreshold={1.5}
      />
      <ReadyMark id="showcase-legend" />
    </View>
  );
}

const s = StyleSheet.create({
  root: {flex: 1, backgroundColor: '#FFFFFF'},
  card: {flexDirection: 'row', paddingHorizontal: 14, paddingTop: 12, paddingBottom: 10, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: '#E1E8ED', backgroundColor: '#FFFFFF'},
  avatar: {width: 44, height: 44, borderRadius: 22, backgroundColor: '#E1E8ED'},
  main: {flex: 1, marginLeft: 10},
  header: {flexDirection: 'row', alignItems: 'center'},
  name: {fontSize: 15, fontWeight: '700', color: '#0F1419', flexShrink: 1},
  badge: {marginLeft: 4, width: 16, height: 16, borderRadius: 8, overflow: 'hidden', backgroundColor: '#1D9BF0', color: '#FFFFFF', fontSize: 10, fontWeight: '800', textAlign: 'center', lineHeight: 16},
  meta: {marginLeft: 6, fontSize: 14, color: '#536471', flexShrink: 1},
  text: {marginTop: 3, fontSize: 15, lineHeight: 20, color: '#0F1419'},
  photo: {marginTop: 10, width: '100%', borderRadius: 16, backgroundColor: '#E1E8ED'},
  pair: {marginTop: 10, flexDirection: 'row', gap: 3, borderRadius: 16, overflow: 'hidden'},
  half: {flex: 1, aspectRatio: 0.85, backgroundColor: '#E1E8ED'},
  comment: {marginTop: 8, fontSize: 13, color: '#536471'},
  actions: {marginTop: 10, flexDirection: 'row', justifyContent: 'space-between', paddingRight: 24},
  action: {fontSize: 13, color: '#536471'},
});
