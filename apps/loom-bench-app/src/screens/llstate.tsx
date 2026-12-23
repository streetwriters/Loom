import React, {useCallback, useMemo, useRef} from 'react';
import {Image, Pressable, StyleSheet, Text, View, type HostComponent, type StyleProp, type ViewStyle} from 'react-native';
import {LegendList, useRecyclingState} from '@legendapp/list/react-native';
import {useRoute} from '@react-navigation/native';
import {create} from 'zustand';
import {useLoomComputed, useLoomSignal} from 'react-native-loom';
import {useScreenReady, ReadyMark} from '../components/common';
import {launchConfig, mark} from '../bench/probe';
// React Native's image view, by its native name: the `Image` component registers it, and this is what its native
// component is at runtime. Folded as a host node (a module-level string).
const ImageView = 'RCTImageView' as unknown as HostComponent<{style?: StyleProp<ViewStyle>}>;
void Image; // loads Image's module, which registers RCTImageView's view config

// LoomList v2 benchmarks with STATEFUL rows (.local/loom-list-v2-plan.md section 10): rows written the way apps write
// them, with per-item state, a store, async per-item work and neighbour-dependent layout.
//
//   - per item state: a like and an expand toggle (`useLoomSignal` inside the row: per item automatically), the like
//     count and its color derived from it (`useLoomComputed`);
//   - a zustand store (who you follow, how far the other side has read) mapped into `data` at list level;
//   - formatted counts (`1.2k`), images (a native image view), `previous`/`next` grouping (day headers, avatars on the
//     last message of a run);
//   - async work per item: `onItemsShown` marks items seen once a scroll settles.
//
// Arms (launch setting `debug.loom.bench_list_arm`, as in llbench): `loom` (every type bindable: no JS while scrolling),
// `loom-values` (the same rows forced into values mode: JS renders cells while scrolling), `loom-hookstore` (the follow
// badge reads the store with a hook inside the row: that type is a values-mode type, the others stay bound) and
// `legend` (Legend List with `useRecyclingState`: the Fabric baseline on a stock build).

// react-native-loom's LoomList: null on stock React Native.
// eslint-disable-next-line @typescript-eslint/no-var-requires
const LoomList: any = require('@react-native-loom/list').LoomList;

const WORDS = [
  'the', 'quick', 'build', 'ships', 'when', 'every', 'frame', 'lands', 'on', 'time', 'and', 'nobody', 'sees', 'a', 'blank',
  'while', 'scrolling', 'through', 'long', 'threads', 'of', 'real', 'conversation', 'about', 'design', 'systems', 'native',
  'lists', 'recycling', 'layout', 'cost', 'budget', 'latency', 'smooth', 'release', 'notes', 'coffee', 'weekend', 'plans',
];
const NAMES = ['Ana Ruiz', 'Bo Chen', 'Cyrus Vale', 'Dee Okafor', 'Eli Brandt', 'Fay Moreau', 'Gus Lindqvist', 'Hana Sato', 'Ivo Petrov'];
const DAYS = ['Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday', 'Sunday'];

function lcg(seed: number) {
  let state = seed >>> 0;
  return () => {
    state = (state * 1664525 + 1013904223) >>> 0;
    return state / 4294967296;
  };
}

function words(random: () => number, count: number) {
  const out: string[] = [];
  for (let i = 0; i < count; i++) {
    out.push(WORDS[Math.floor(random() * WORDS.length)]);
  }
  return out.join(' ');
}

function color(hue: number, light: number) {
  return `hsl(${hue}, 55%, ${light}%)`;
}

// ---- Data and the store

export type StatePost = {
  id: string;
  kind: 'text' | 'media';
  author: string;
  handle: string;
  day: string;
  time: string;
  body: string;
  more: string;
  likes: number;
  replies: number;
  views: number;
  likedByMe: boolean;
  hue: string;
  mediaHue: string;
  mediaHeight: number;
  following: boolean;
};

export function makeStatePosts(count: number): Omit<StatePost, 'following'>[] {
  const random = lcg(4242);
  const out: Omit<StatePost, 'following'>[] = [];
  for (let i = 0; i < count; i++) {
    const author = NAMES[Math.floor(random() * NAMES.length)];
    out.push({
      id: 'sp-' + String(i),
      kind: random() < 0.4 ? 'media' : 'text',
      author,
      handle: '@' + author.split(' ')[0].toLowerCase(),
      day: DAYS[Math.floor(i / 9) % DAYS.length],
      time: `${1 + (i % 12)}:${String(10 + (i % 50))}`,
      body: words(random, 6 + Math.floor(random() * random() * 50)),
      more: words(random, 20 + Math.floor(random() * 30)),
      likes: Math.floor(random() * random() * 30000),
      replies: Math.floor(random() * 400),
      views: Math.floor(random() * 250000),
      likedByMe: random() < 0.15,
      hue: color(Math.floor(random() * 360), 62),
      mediaHue: color(Math.floor(random() * 360), 78),
      mediaHeight: 160 + Math.floor(random() * 5) * 24,
    });
  }
  return out;
}

export type StateMessage = {
  id: string;
  kind: 'in' | 'out';
  author: string;
  body: string;
  time: string;
  reaction: string;
  hue: string;
  status: string;
};

export function makeStateMessages(count: number): Omit<StateMessage, 'status'>[] {
  const random = lcg(99);
  const out: Omit<StateMessage, 'status'>[] = [];
  let author = NAMES[0];
  for (let i = 0; i < count; i++) {
    if (random() < 0.35) {
      author = NAMES[Math.floor(random() * NAMES.length)];
    }
    const mine = author === NAMES[0];
    out.push({
      id: 'sm-' + String(i),
      kind: mine ? 'out' : 'in',
      author,
      body: words(random, 2 + Math.floor(random() * random() * 40)),
      time: `${9 + (i % 12)}:${String(10 + (i % 50))}`,
      reaction: random() < 0.2 ? '👍' : '',
      hue: color(Math.floor(random() * 360), 72),
    });
  }
  return out;
}

type FeedStore = {
  following: Record<string, boolean>;
  readUpTo: number;
  seen: number;
  toggleFollow: (author: string) => void;
  markSeen: (count: number) => void;
};

export const useFeedStore = create<FeedStore>(set => ({
  following: {'Bo Chen': true, 'Hana Sato': true},
  readUpTo: 0,
  seen: 0,
  toggleFollow: author => set(s => ({following: {...s.following, [author]: !s.following[author]}})),
  markSeen: count => set(s => ({seen: s.seen + count})),
}));

// ---- Loom rows: per-item state through item-scoped signals

function LikeButton({item}: {item: StatePost}) {
  const liked = useLoomSignal(item.likedByMe);
  const count = useLoomComputed(() => item.likes + (liked.value ? 1 : 0));
  const tint = useLoomComputed(() => (liked.value ? '#e0435f' : '#6b7a90'));
  return (
    <Pressable
      style={styles.action}
      onPress={() => {
        liked.value = !liked.value;
      }}>
      <View style={[styles.actionIcon, {backgroundColor: tint}]} />
      <Text style={styles.actionLabel}>{count}</Text>
    </Pressable>
  );
}

function Counter({value, fill}: {value: number; fill: string}) {
  return (
    <View style={styles.action}>
      <View style={[styles.actionIcon, {backgroundColor: fill}]} />
      <Text style={styles.actionLabel}>{value >= 1000 ? (value / 1000).toFixed(1) + 'k' : String(value)}</Text>
    </View>
  );
}

function FollowBadge({following, author}: {following: boolean; author: string}) {
  return (
    <Pressable style={styles.follow} onPress={() => useFeedStore.getState().toggleFollow(author)}>
      <Text style={[styles.followText, {color: following ? '#2563eb' : '#6b7686'}]}>{following ? 'Following' : 'Follow'}</Text>
    </Pressable>
  );
}

/** The follow badge reading the store itself: a hook with item data inside the row (a values-mode type). */
function FollowBadgeHook({author}: {author: string}) {
  const following = useFeedStore(s => s.following[author] === true);
  return (
    <Pressable style={styles.follow} onPress={() => useFeedStore.getState().toggleFollow(author)}>
      <Text style={[styles.followText, {color: following ? '#2563eb' : '#6b7686'}]}>{following ? 'Following' : 'Follow'}</Text>
    </Pressable>
  );
}

function PostHeader({item, hookStore}: {item: StatePost; hookStore: boolean}) {
  return (
    <View style={styles.header}>
      <View style={[styles.avatar, {backgroundColor: item.hue}]}>
        <Text style={styles.avatarText}>{item.author.charAt(0)}</Text>
      </View>
      <View style={styles.headerText}>
        <Text style={styles.name}>{item.author}</Text>
        <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
      </View>
      {hookStore ? <FollowBadgeHook author={item.author} /> : <FollowBadge following={item.following} author={item.author} />}
    </View>
  );
}

function ExpandableBody({item}: {item: StatePost}) {
  const expanded = useLoomSignal(false);
  const moreDisplay = useLoomComputed(() => (expanded.value ? 'flex' : 'none'));
  const label = useLoomComputed(() => (expanded.value ? 'Show less' : 'Show more'));
  return (
    <View>
      <Text style={styles.body}>{item.body}</Text>
      <Text style={[styles.body, {display: moreDisplay}]}>{item.more}</Text>
      <Pressable
        onPress={() => {
          expanded.value = !expanded.value;
        }}>
        <Text style={styles.more}>{label}</Text>
      </Pressable>
    </View>
  );
}

function StatePostRow({item, previous, hookStore}: {item: StatePost; previous?: StatePost; hookStore: boolean}) {
  return (
    <View style={styles.post}>
      {previous?.day !== item.day ? <Text style={styles.day}>{item.day}</Text> : null}
      <PostHeader item={item} hookStore={hookStore} />
      <ExpandableBody item={item} />
      {item.kind === 'media' ? (
        <View style={[styles.media, {height: item.mediaHeight, backgroundColor: item.mediaHue}]}>
          <ImageView style={StyleSheet.absoluteFill} />
          <View style={styles.mediaBadge}>
            <Text style={styles.mediaBadgeText}>{'photo · ' + (item.views >= 1000 ? (item.views / 1000).toFixed(1) + 'k' : String(item.views))}</Text>
          </View>
        </View>
      ) : null}
      <View style={styles.actions}>
        <Counter value={item.replies} fill="#6b7a90" />
        <LikeButton item={item} />
        <Counter value={item.views} fill="#4f9cf9" />
      </View>
    </View>
  );
}

function renderStatePost({item, previous}: {item: StatePost; previous?: StatePost}) {
  return <StatePostRow item={item} previous={previous} hookStore={false} />;
}

function renderStatePostHookStore({item, previous}: {item: StatePost; previous?: StatePost}) {
  return <StatePostRow item={item} previous={previous} hookStore />;
}

function ChatBubble({item, next}: {item: StateMessage; next?: StateMessage}) {
  const reaction = useLoomSignal(item.reaction);
  const reactionLabel = useLoomComputed(() => (reaction.value === '' ? '' : reaction.value + ' 1'));
  return (
    <Pressable
      onLongPress={() => {
        reaction.value = reaction.value === '' ? '❤️' : '';
      }}
      style={styles.bubbleIn}>
      {next?.author !== item.author ? <Text style={styles.sender}>{item.author}</Text> : null}
      <Text style={styles.bubbleText}>{item.body}</Text>
      <View style={styles.meta}>
        <Text style={styles.reaction}>{reactionLabel}</Text>
        <Text style={styles.time}>{item.time}</Text>
      </View>
    </Pressable>
  );
}

function ChatIn({item, next}: {item: StateMessage; next?: StateMessage}) {
  return (
    <View style={styles.rowIn}>
      <View style={[styles.chatAvatar, {backgroundColor: next?.author !== item.author ? item.hue : 'transparent'}]}>
        <Text style={styles.avatarText}>{next?.author !== item.author ? item.author.charAt(0) : ''}</Text>
      </View>
      <ChatBubble item={item} next={next} />
    </View>
  );
}

function ChatOut({item}: {item: StateMessage}) {
  const reaction = useLoomSignal(item.reaction);
  return (
    <View style={styles.rowOut}>
      <Pressable
        onLongPress={() => {
          reaction.value = reaction.value === '' ? '❤️' : '';
        }}
        style={styles.bubbleOut}>
        <Text style={styles.bubbleTextOut}>{item.body}</Text>
        <View style={styles.meta}>
          <Text style={styles.reactionOut}>{reaction}</Text>
          <Text style={styles.timeOut}>{item.time + ' ' + item.status}</Text>
        </View>
      </Pressable>
    </View>
  );
}

function renderStateMessage({item, next}: {item: StateMessage; next?: StateMessage}) {
  return item.kind === 'out' ? <ChatOut item={item} /> : <ChatIn item={item} next={next} />;
}

// ---- Legend rows: the same rows with recycled React state (Legend's `useRecyclingState`)

function LegendLike({item}: {item: StatePost}) {
  const [liked, setLiked] = useRecyclingState(() => item.likedByMe);
  return (
    <Pressable style={styles.action} onPress={() => setLiked(!liked)}>
      <View style={[styles.actionIcon, {backgroundColor: liked ? '#e0435f' : '#6b7a90'}]} />
      <Text style={styles.actionLabel}>{String(item.likes + (liked ? 1 : 0))}</Text>
    </Pressable>
  );
}

function LegendBody({item}: {item: StatePost}) {
  const [expanded, setExpanded] = useRecyclingState(false);
  return (
    <View>
      <Text style={styles.body}>{item.body}</Text>
      {expanded ? <Text style={styles.body}>{item.more}</Text> : null}
      <Pressable onPress={() => setExpanded(!expanded)}>
        <Text style={styles.more}>{expanded ? 'Show less' : 'Show more'}</Text>
      </Pressable>
    </View>
  );
}

function LegendPost({item, previous}: {item: StatePost; previous?: StatePost}) {
  return (
    <View style={styles.post}>
      {previous?.day !== item.day ? <Text style={styles.day}>{item.day}</Text> : null}
      <View style={styles.header}>
        <View style={[styles.avatar, {backgroundColor: item.hue}]}>
          <Text style={styles.avatarText}>{item.author.charAt(0)}</Text>
        </View>
        <View style={styles.headerText}>
          <Text style={styles.name}>{item.author}</Text>
          <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
        </View>
        <FollowBadge following={item.following} author={item.author} />
      </View>
      <LegendBody item={item} />
      {item.kind === 'media' ? (
        <View style={[styles.media, {height: item.mediaHeight, backgroundColor: item.mediaHue}]}>
          <ImageView style={StyleSheet.absoluteFill} />
          <View style={styles.mediaBadge}>
            <Text style={styles.mediaBadgeText}>{'photo · ' + (item.views >= 1000 ? (item.views / 1000).toFixed(1) + 'k' : String(item.views))}</Text>
          </View>
        </View>
      ) : null}
      <View style={styles.actions}>
        <Counter value={item.replies} fill="#6b7a90" />
        <LegendLike item={item} />
        <Counter value={item.views} fill="#4f9cf9" />
      </View>
    </View>
  );
}

function LegendMessage({item, next}: {item: StateMessage; next?: StateMessage}) {
  const [reaction, setReaction] = useRecyclingState(() => item.reaction);
  const mine = item.kind === 'out';
  const last = next?.author !== item.author;
  return (
    <View style={mine ? styles.rowOut : styles.rowIn}>
      {mine ? null : (
        <View style={[styles.chatAvatar, {backgroundColor: last ? item.hue : 'transparent'}]}>
          <Text style={styles.avatarText}>{last ? item.author.charAt(0) : ''}</Text>
        </View>
      )}
      <Pressable onLongPress={() => setReaction(reaction === '' ? '❤️' : '')} style={mine ? styles.bubbleOut : styles.bubbleIn}>
        {!mine && last ? <Text style={styles.sender}>{item.author}</Text> : null}
        <Text style={mine ? styles.bubbleTextOut : styles.bubbleText}>{item.body}</Text>
        <View style={styles.meta}>
          <Text style={mine ? styles.reactionOut : styles.reaction}>{reaction === '' ? '' : reaction + ' 1'}</Text>
          <Text style={mine ? styles.timeOut : styles.time}>{mine ? item.time + ' ' + item.status : item.time}</Text>
        </View>
      </Pressable>
    </View>
  );
}

// ---- Screens

const keyOf = (item: {id: string}) => item.id;
const typeOf = (item: {kind: string}) => item.kind;

type Arm = 'loom' | 'loom-values' | 'loom-hookstore' | 'legend';

function armOf(): Arm {
  const name = String(launchConfig.listArm ?? '').split(':')[0];
  if (LoomList == null || name === 'legend') {
    return 'legend';
  }
  return name === 'loom-values' || name === 'loom-hookstore' ? name : 'loom';
}

function useFirstWindow(id: string) {
  const reported = useRef(false);
  const [ready, setReady] = React.useState(false);
  const onViewable = useCallback(
    ({viewableItems}: {viewableItems: unknown[]}) => {
      if (!reported.current && viewableItems.length >= 2) {
        reported.current = true;
        mark('list_first_window', id);
        setReady(true);
      }
    },
    [id],
  );
  useScreenReady(id, ready);
  return onViewable;
}

export function LLStateFeed() {
  const route = useRoute();
  const onViewable = useFirstWindow(route.name);
  const arm = armOf();
  const posts = useMemo(() => makeStatePosts(5000), []);
  // The store, mapped into the data at list level: one subscription for the list, none per row.
  const following = useFeedStore(s => s.following);
  const data = useMemo(() => posts.map(post => ({...post, following: following[post.author] === true})), [posts, following]);
  const onItemsShown = useCallback((keys: string[]) => {
    // Async work per item once a scroll settles (here: a count in the store, no render).
    setTimeout(() => useFeedStore.getState().markSeen(keys.length), 0);
  }, []);
  return (
    <View style={styles.root}>
      {arm === 'legend' ? (
        <LegendList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={({item, index}: {item: StatePost; index: number}) => <LegendPost item={item} previous={index > 0 ? data[index - 1] : undefined} />}
          estimatedItemSize={320}
          recycleItems
          onViewableItemsChanged={onViewable}
        />
      ) : (
        <LoomList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={arm === 'loom-hookstore' ? renderStatePostHookStore : renderStatePost}
          loomForceValues={arm === 'loom-values'}
          estimatedItemSize={320}
          onItemsShown={onItemsShown}
          onViewableItemsChanged={onViewable}
        />
      )}
      <ReadyMark id={route.name} />
    </View>
  );
}

export function LLStateChat() {
  const route = useRoute();
  const onViewable = useFirstWindow(route.name);
  const arm = armOf();
  const messages = useMemo(() => makeStateMessages(5000), []);
  const readUpTo = useFeedStore(s => s.readUpTo);
  const data = useMemo(
    () => messages.map((message, index) => ({...message, status: index <= readUpTo ? '✓✓' : '✓'})),
    [messages, readUpTo],
  );
  React.useEffect(() => {
    // The other side reads the whole thread once the screen is up: one store write, one data change.
    const t = setTimeout(() => useFeedStore.setState({readUpTo: messages.length}), 1000);
    return () => clearTimeout(t);
  }, [messages.length]);
  return (
    <View style={styles.root}>
      {arm === 'legend' ? (
        <LegendList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={({item, index}: {item: StateMessage; index: number}) => <LegendMessage item={item} next={data[index + 1]} />}
          estimatedItemSize={90}
          recycleItems
          alignItemsAtEnd
          maintainScrollAtEnd
          initialScrollIndex={data.length - 1}
          onViewableItemsChanged={onViewable}
        />
      ) : (
        <LoomList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={renderStateMessage}
          loomForceValues={arm === 'loom-values'}
          estimatedItemSize={90}
          alignItemsAtEnd
          maintainScrollAtEnd
          initialScrollIndex={data.length - 1}
          initialScrollAlign="end"
          onViewableItemsChanged={onViewable}
        />
      )}
      <ReadyMark id={route.name} />
    </View>
  );
}

const styles = StyleSheet.create({
  root: {flex: 1, backgroundColor: '#ffffff'},
  list: {flex: 1},
  post: {paddingHorizontal: 14, paddingVertical: 12, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: '#e3e7ee', backgroundColor: '#ffffff'},
  day: {color: '#6b7686', fontSize: 12, fontWeight: '700', marginBottom: 8},
  header: {flexDirection: 'row', alignItems: 'center', marginBottom: 8},
  avatar: {width: 42, height: 42, borderRadius: 21, alignItems: 'center', justifyContent: 'center'},
  avatarText: {color: '#ffffff', fontSize: 16, fontWeight: '700'},
  headerText: {flex: 1, marginLeft: 10},
  name: {color: '#111827', fontSize: 15, fontWeight: '700'},
  handle: {color: '#6b7686', fontSize: 13},
  follow: {paddingHorizontal: 10, paddingVertical: 4, borderRadius: 12, borderWidth: 1, borderColor: '#d5dbe5'},
  followText: {fontSize: 12, fontWeight: '700'},
  body: {color: '#1f2937', fontSize: 15, lineHeight: 21},
  more: {color: '#4f9cf9', fontSize: 13, marginTop: 4},
  media: {marginTop: 10, borderRadius: 12, justifyContent: 'flex-end', padding: 8},
  mediaBadge: {alignSelf: 'flex-start', backgroundColor: '#000000aa', paddingHorizontal: 8, paddingVertical: 3, borderRadius: 8},
  mediaBadgeText: {color: '#ffffff', fontSize: 12},
  actions: {flexDirection: 'row', justifyContent: 'space-between', marginTop: 10, paddingRight: 24},
  action: {flexDirection: 'row', alignItems: 'center'},
  actionIcon: {width: 16, height: 16, borderRadius: 4},
  actionLabel: {color: '#6b7686', fontSize: 13, marginLeft: 6},
  rowIn: {flexDirection: 'row', alignItems: 'flex-end', paddingHorizontal: 10, paddingVertical: 3},
  rowOut: {flexDirection: 'row', justifyContent: 'flex-end', paddingHorizontal: 10, paddingVertical: 3},
  chatAvatar: {width: 32, height: 32, borderRadius: 16, alignItems: 'center', justifyContent: 'center', marginRight: 8},
  bubbleIn: {maxWidth: '78%', backgroundColor: '#eef1f6', borderRadius: 16, paddingHorizontal: 12, paddingVertical: 8},
  bubbleOut: {maxWidth: '78%', backgroundColor: '#2563eb', borderRadius: 16, paddingHorizontal: 12, paddingVertical: 8},
  sender: {color: '#2563eb', fontSize: 12, fontWeight: '700', marginBottom: 2},
  bubbleText: {color: '#111827', fontSize: 15, lineHeight: 20},
  bubbleTextOut: {color: '#ffffff', fontSize: 15, lineHeight: 20},
  meta: {flexDirection: 'row', justifyContent: 'space-between', marginTop: 4},
  reaction: {color: '#374151', fontSize: 12},
  reactionOut: {color: '#dbe7ff', fontSize: 12},
  time: {color: '#6b7686', fontSize: 11, marginLeft: 12},
  timeOut: {color: '#dbe7ff', fontSize: 11, marginLeft: 12},
});
