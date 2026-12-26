import React from 'react';
import {Image, StyleSheet, Text, View} from 'react-native';
import {LoomList} from '@react-native-loom/list';
import {AVATARS, PHOTOS} from './images';
import {colors, text} from './styles';

type Post = {
  id: number;
  author: {name: string; handle: string; avatar: number};
  createdAt: number;
  text: string;
  images: {id: string; ratio: number; url: number}[];
  link: {title: string; description: string; image: number} | null;
  video: {poster: number} | null;
  reactions: {like: number; laugh: number};
  commentCount: number;
};
const posts: Post[] = require('./data/feed.json');

const count = (n: number) => (n >= 1000 ? `${(n / 1000).toFixed(1)}k` : String(n));
function ago(time: number): string {
  const minutes = Math.max(1, Math.round((1_760_000_000_000 - time) / 60_000));
  return minutes < 60 ? `${minutes}m` : minutes < 1440 ? `${Math.round(minutes / 60)}h` : `${Math.round(minutes / 1440)}d`;
}

function Reaction({emoji, value}: {emoji: string; value: string}) {
  return (
    <View style={styles.reaction}>
      <Text style={styles.emoji}>{emoji}</Text>
      <Text style={text.sub}>{value}</Text>
    </View>
  );
}

function PostCard({item}: {item: Post}) {
  return (
    <View style={styles.row}>
      <View style={styles.post}>
        <View style={styles.header}>
          <Image source={AVATARS[item.author.avatar % AVATARS.length]} style={styles.face} />
          <View style={styles.author}>
            <Text style={text.title}>{item.author.name}</Text>
            <Text style={text.sub}>{`${item.author.handle} · ${ago(item.createdAt)}`}</Text>
          </View>
        </View>
        <Text style={[text.body, styles.gap]} numberOfLines={item.text.length > 600 ? 12 : 0}>{item.text}</Text>
        {item.images.length === 1 ? <Image source={PHOTOS[item.images[0].url % PHOTOS.length]} style={[styles.single, {aspectRatio: item.images[0].ratio}]} /> : null}
        {item.images.length > 1 ? (
          <View style={styles.grid}>
            {item.images.map(image => (
              <Image key={image.id} source={PHOTOS[image.url % PHOTOS.length]} style={styles.cell} />
            ))}
          </View>
        ) : null}
        {item.link ? (
          <View style={styles.link}>
            <Image source={PHOTOS[item.link.image % PHOTOS.length]} style={styles.linkImage} />
            <View style={styles.linkText}>
              <Text style={text.title14}>{item.link.title}</Text>
              <Text style={text.sub} numberOfLines={2}>{item.link.description}</Text>
              <Text style={text.sub}>example.com</Text>
            </View>
          </View>
        ) : null}
        {item.video ? (
          <View style={styles.video}>
            <Image source={PHOTOS[item.video.poster % PHOTOS.length]} style={StyleSheet.absoluteFill} />
            <View style={styles.shade} />
            <Text style={styles.play}>▶</Text>
          </View>
        ) : null}
        <View style={styles.reactions}>
          <Reaction emoji="🤍" value={count(item.reactions.like)} />
          <Reaction emoji="💬" value={String(item.commentCount)} />
          <Reaction emoji="😂" value={count(item.reactions.laugh)} />
        </View>
      </View>
    </View>
  );
}
const renderPost = ({item}: {item: Post}) => <PostCard item={item} />;
const keyOf = (p: Post) => String(p.id);
const typeOf = (p: Post) => `${p.images.length}${p.link ? 'l' : ''}${p.video ? 'v' : ''}${p.text.length > 600 ? 'c' : ''}`;

function Posts({items}: {items: Post[]}) {
  return <LoomList nativeID="bench-list" style={styles.screen} data={items} keyExtractor={keyOf} getItemType={typeOf} renderItem={renderPost} estimatedItemSize={400} />;
}
const firstPage = posts.slice(0, 20);
export const Home = () => <Posts items={firstPage} />;
export const Feed = () => <Posts items={posts} />;

const styles = StyleSheet.create({
  screen: {flex: 1, backgroundColor: colors.background},
  row: {paddingVertical: 6, paddingHorizontal: 12},
  post: {backgroundColor: colors.surface, borderWidth: 1, borderColor: colors.line, borderRadius: 12, padding: 12},
  header: {flexDirection: 'row', alignItems: 'center', marginBottom: 8},
  author: {flex: 1, marginLeft: 10},
  face: {width: 40, height: 40, borderRadius: 20, backgroundColor: colors.line},
  gap: {marginBottom: 8},
  single: {width: '100%', height: 'auto', borderRadius: 10, marginBottom: 8, backgroundColor: colors.line},
  grid: {flexDirection: 'row', flexWrap: 'wrap', gap: 4, marginBottom: 8},
  cell: {aspectRatio: 1, borderRadius: 8, width: '49%', height: 'auto', backgroundColor: colors.line},
  link: {flexDirection: 'row', borderWidth: 1, borderColor: colors.line, borderRadius: 10, marginBottom: 8, overflow: 'hidden'},
  linkImage: {width: 96, height: 96, backgroundColor: colors.line},
  linkText: {flex: 1, gap: 2, padding: 8},
  video: {alignItems: 'center', justifyContent: 'center', borderRadius: 10, height: 190, marginBottom: 8, overflow: 'hidden'},
  shade: {...StyleSheet.absoluteFill, experimental_backgroundImage: 'linear-gradient(rgba(0, 0, 0, 0), rgba(0, 0, 0, 0.67))'},
  play: {color: '#ffffff', fontSize: 34},
  reactions: {flexDirection: 'row', gap: 24, paddingTop: 4},
  reaction: {flexDirection: 'row', alignItems: 'center', gap: 6},
  emoji: {fontSize: 18},
});
