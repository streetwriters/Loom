import React, {useCallback, useMemo, useRef} from 'react';
import {Image, StyleSheet, Text, View, type HostComponent, type StyleProp, type ViewStyle} from 'react-native';
import FastImage from '@d11/react-native-fast-image';
import {SERVER} from '../config';
import {LegendList} from '@legendapp/list/react-native';
import {useRoute} from '@react-navigation/native';
import {useScreenReady, ReadyMark} from '../components/common';
import {launchConfig, mark} from '../bench/probe';
// React Native's image view, by its native name: the `Image` component registers it, and this is what its native
// component is at runtime. Folded as a host node (a module-level string).
const ImageView = 'RCTImageView' as unknown as HostComponent<{style?: StyleProp<ViewStyle>}>;
void Image; // loads Image's module, which registers RCTImageView's view config

// LoomList against Legend List on heavy rows (the 4b benchmark). Both arms render the SAME row components from the
// SAME data with the equivalent props; the arm is a launch setting (`debug.loom.bench_list_arm`), so one build, one
// route and one suite serve both. Rows are written the way an app writes them: plain function components of View and
// Text with constant styles and no hooks, so the LoomList arm gets native rows through the normal compiler and
// nothing is hand-tuned. Images are View blocks (local, no network in the numbers).

// Stock React Native has no LoomList: the stock build only ever runs the Legend arm.
// react-native-loom's LoomList: null on stock React Native.
// eslint-disable-next-line @typescript-eslint/no-var-requires
const LoomList: any = require('@react-native-loom/list').LoomList;

const WORDS = [
  'the', 'quick', 'build', 'ships', 'when', 'every', 'frame', 'lands', 'on', 'time', 'and', 'nobody', 'sees', 'a', 'blank',
  'while', 'scrolling', 'through', 'long', 'threads', 'of', 'real', 'conversation', 'about', 'design', 'systems', 'native',
  'lists', 'recycling', 'layout', 'cost', 'budget', 'latency', 'smooth', 'release', 'notes', 'coffee', 'weekend', 'plans',
];
const NAMES = ['Ana Ruiz', 'Bo Chen', 'Cyrus Vale', 'Dee Okafor', 'Eli Brandt', 'Fay Moreau', 'Gus Lindqvist', 'Hana Sato', 'Ivo Petrov'];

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

export type BenchPost = {
  id: string;
  kind: 'text' | 'media' | 'quote';
  name: string;
  handle: string;
  time: string;
  body: string;
  tags: string;
  likes: string;
  replies: string;
  reposts: string;
  views: string;
  hue: string;
  mediaHue: string;
  mediaHeight: number;
  quoteName: string;
  quoteBody: string;
};

function color(hue: number, light: number) {
  return `hsl(${hue}, 55%, ${light}%)`;
}

export function makeBenchPosts(count: number): BenchPost[] {
  const random = lcg(2026);
  const posts: BenchPost[] = [];
  for (let i = 0; i < count; i++) {
    const roll = random();
    const kind = roll < 0.45 ? 'media' : roll < 0.65 ? 'quote' : 'text';
    const length = 6 + Math.floor(random() * random() * 70); // many short, some long
    const hue = Math.floor(random() * 360);
    const name = NAMES[i % NAMES.length];
    posts.push({
      id: 'post-' + String(i),
      kind,
      name,
      handle: '@' + name.split(' ')[0].toLowerCase() + String(i % 97),
      time: `${1 + (i % 23)}h`,
      body: words(random, length),
      tags: '#' + words(random, 1) + ' #' + words(random, 1),
      likes: String(Math.floor(random() * 9000)),
      replies: String(Math.floor(random() * 400)),
      reposts: String(Math.floor(random() * 1200)),
      views: String(Math.floor(random() * 90000)),
      hue: color(hue, 62),
      mediaHue: color((hue + 40) % 360, 78),
      mediaHeight: 160 + Math.floor(random() * 5) * 24,
      quoteName: NAMES[(i + 3) % NAMES.length],
      quoteBody: words(random, 8 + Math.floor(random() * 20)),
    });
  }
  return posts;
}

export type BenchMessage = {
  id: string;
  kind: 'in' | 'out' | 'date' | 'photo';
  name: string;
  body: string;
  time: string;
  reaction: string;
  hue: string;
  photoHeight: number;
};

export function makeBenchMessages(count: number): BenchMessage[] {
  const random = lcg(77);
  const out: BenchMessage[] = [];
  let day = 0;
  for (let i = 0; i < count; i++) {
    if (i % 28 === 0) {
      out.push({id: 'msg-' + String(i), kind: 'date', name: '', body: `Day ${++day}`, time: '', reaction: '', hue: color(210, 92), photoHeight: 0});
      continue;
    }
    const roll = random();
    const kind = roll < 0.07 ? 'photo' : roll < 0.52 ? 'in' : 'out';
    const length = 2 + Math.floor(random() * random() * 60);
    const hue = Math.floor(random() * 360);
    out.push({
      id: 'msg-' + String(i),
      kind,
      name: NAMES[Math.floor(random() * NAMES.length)],
      body: words(random, length),
      time: `${9 + (i % 12)}:${String(10 + (i % 50))}`,
      reaction: random() < 0.25 ? '👍 ' + String(1 + Math.floor(random() * 5)) : '',
      hue: color(hue, 72),
      photoHeight: 140 + Math.floor(random() * 4) * 30,
    });
  }
  return out;
}

// ---- Feed rows: three pure components, picked per item (an app's usual `item.kind` switch).

export function PostText({item}: {item: BenchPost}) {
  return (
    <View style={styles.post}>
      <View style={styles.header}>
        <View style={[styles.avatar, {backgroundColor: item.hue}]}>
          <Text style={styles.avatarText}>{item.name.charAt(0)}</Text>
        </View>
        <View style={styles.headerText}>
          <Text style={styles.name}>{item.name}</Text>
          <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
        </View>
        <View style={styles.more}>
          <View style={styles.dot} />
          <View style={styles.dot} />
          <View style={styles.dot} />
        </View>
      </View>
      <Text style={styles.body}>{item.body}</Text>
      <Text style={styles.tags}>{item.tags}</Text>
      <View style={styles.actions}>
        <Action label={item.replies} fill="#6b7a90" />
        <Action label={item.reposts} fill="#3fae6a" />
        <Action label={item.likes} fill="#e0435f" />
        <Action label={item.views} fill="#4f9cf9" />
      </View>
    </View>
  );
}

export function PostMedia({item}: {item: BenchPost}) {
  return (
    <View style={styles.post}>
      <View style={styles.header}>
        <View style={[styles.avatar, {backgroundColor: item.hue}]}>
          <Text style={styles.avatarText}>{item.name.charAt(0)}</Text>
        </View>
        <View style={styles.headerText}>
          <Text style={styles.name}>{item.name}</Text>
          <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
        </View>
        <View style={styles.more}>
          <View style={styles.dot} />
          <View style={styles.dot} />
          <View style={styles.dot} />
        </View>
      </View>
      <Text style={styles.body}>{item.body}</Text>
      <View style={[styles.media, {height: item.mediaHeight, backgroundColor: item.mediaHue}]}>
        <View style={styles.mediaBadge}>
          <Text style={styles.mediaBadgeText}>{'photo · ' + item.views}</Text>
        </View>
      </View>
      <Text style={styles.tags}>{item.tags}</Text>
      <View style={styles.actions}>
        <Action label={item.replies} fill="#6b7a90" />
        <Action label={item.reposts} fill="#3fae6a" />
        <Action label={item.likes} fill="#e0435f" />
        <Action label={item.views} fill="#4f9cf9" />
      </View>
    </View>
  );
}

export function PostQuote({item}: {item: BenchPost}) {
  return (
    <View style={styles.post}>
      <View style={styles.header}>
        <View style={[styles.avatar, {backgroundColor: item.hue}]}>
          <Text style={styles.avatarText}>{item.name.charAt(0)}</Text>
        </View>
        <View style={styles.headerText}>
          <Text style={styles.name}>{item.name}</Text>
          <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
        </View>
        <View style={styles.more}>
          <View style={styles.dot} />
          <View style={styles.dot} />
          <View style={styles.dot} />
        </View>
      </View>
      <Text style={styles.body}>{item.body}</Text>
      <View style={styles.quote}>
        <Text style={styles.quoteName}>{item.quoteName}</Text>
        <Text style={styles.quoteBody}>{item.quoteBody}</Text>
      </View>
      <View style={styles.actions}>
        <Action label={item.replies} fill="#6b7a90" />
        <Action label={item.reposts} fill="#3fae6a" />
        <Action label={item.likes} fill="#e0435f" />
        <Action label={item.views} fill="#4f9cf9" />
      </View>
    </View>
  );
}

function Action({label, fill}: {label: string; fill: string}) {
  return (
    <View style={styles.action}>
      <View style={[styles.actionIcon, {backgroundColor: fill}]} />
      <Text style={styles.actionLabel}>{label}</Text>
    </View>
  );
}

// ---- Chat rows.

export function MessageIn({item}: {item: BenchMessage}) {
  return (
    <View style={styles.rowIn}>
      <View style={[styles.chatAvatar, {backgroundColor: item.hue}]}>
        <Text style={styles.avatarText}>{item.name.charAt(0)}</Text>
      </View>
      <View style={styles.bubbleIn}>
        <Text style={styles.sender}>{item.name}</Text>
        <Text style={styles.bubbleText}>{item.body}</Text>
        <View style={styles.meta}>
          <Text style={styles.reaction}>{item.reaction}</Text>
          <Text style={styles.time}>{item.time}</Text>
        </View>
      </View>
    </View>
  );
}

export function MessageOut({item}: {item: BenchMessage}) {
  return (
    <View style={styles.rowOut}>
      <View style={styles.bubbleOut}>
        <Text style={styles.bubbleTextOut}>{item.body}</Text>
        <View style={styles.meta}>
          <Text style={styles.reactionOut}>{item.reaction}</Text>
          <Text style={styles.timeOut}>{item.time + ' ✓✓'}</Text>
        </View>
      </View>
    </View>
  );
}

export function MessagePhoto({item}: {item: BenchMessage}) {
  return (
    <View style={styles.rowIn}>
      <View style={[styles.chatAvatar, {backgroundColor: item.hue}]}>
        <Text style={styles.avatarText}>{item.name.charAt(0)}</Text>
      </View>
      <View style={styles.bubbleIn}>
        <Text style={styles.sender}>{item.name}</Text>
        <View style={[styles.chatPhoto, {height: item.photoHeight, backgroundColor: item.hue}]} />
        <Text style={styles.bubbleText}>{item.body}</Text>
        <View style={styles.meta}>
          <Text style={styles.time}>{item.time}</Text>
        </View>
      </View>
    </View>
  );
}

export function DateRow({item}: {item: BenchMessage}) {
  return (
    <View style={styles.dateRow}>
      <Text style={styles.dateText}>{item.body}</Text>
    </View>
  );
}

// ---- Generic feed rows (`loom-generic`): the same posts written the way an app with an image library splits them: a
// memo'd header, a one-element avatar component, and the media as a native image view (no source: local numbers)
// under the badge. One node more than the View posts (the image inside the media box).

const Avatar = React.memo(function Avatar({hue, name}: {hue: string; name: string}) {
  return (
    <View style={[styles.avatar, {backgroundColor: hue}]}>
      <Text style={styles.avatarText}>{name.charAt(0)}</Text>
    </View>
  );
});

function Photo({height, hue, views}: {height: number; hue: string; views: string}) {
  return (
    <View style={[styles.media, {height, backgroundColor: hue}]}>
      <ImageView style={StyleSheet.absoluteFill} />
      <View style={styles.mediaBadge}>
        <Text style={styles.mediaBadgeText}>{'photo · ' + views}</Text>
      </View>
    </View>
  );
}

const PostHeader = React.memo(function PostHeader({item}: {item: BenchPost}) {
  return (
    <View style={styles.header}>
      <Avatar hue={item.hue} name={item.name} />
      <View style={styles.headerText}>
        <Text style={styles.name}>{item.name}</Text>
        <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
      </View>
      <View style={styles.more}>
        <View style={styles.dot} />
        <View style={styles.dot} />
        <View style={styles.dot} />
      </View>
    </View>
  );
});

function Actions({item}: {item: BenchPost}) {
  return (
    <View style={styles.actions}>
      <Action label={item.replies} fill="#6b7a90" />
      <Action label={item.reposts} fill="#3fae6a" />
      <Action label={item.likes} fill="#e0435f" />
      <Action label={item.views} fill="#4f9cf9" />
    </View>
  );
}

export function PostGeneric({item}: {item: BenchPost}) {
  return (
    <View style={styles.post}>
      <PostHeader item={item} />
      <Text style={styles.body}>{item.body}</Text>
      {item.kind === 'media' ? <Photo height={item.mediaHeight} hue={item.mediaHue} views={item.views} /> : null}
      {item.kind === 'quote' ? <Quote name={item.quoteName} body={item.quoteBody} /> : null}
      {item.kind !== 'quote' ? <Text style={styles.tags}>{item.tags}</Text> : null}
      <Actions item={item} />
    </View>
  );
}

function Quote({name, body}: {name: string; body: string}) {
  return (
    <View style={styles.quote}>
      <Text style={styles.quoteName}>{name}</Text>
      <Text style={styles.quoteBody}>{body}</Text>
    </View>
  );
}

function renderPostGeneric({item}: {item: BenchPost}) {
  return <PostGeneric item={item} />;
}

function renderPost({item}: {item: BenchPost}) {
  return item.kind === 'media' ? <PostMedia item={item} /> : item.kind === 'quote' ? <PostQuote item={item} /> : <PostText item={item} />;
}

function renderMessage({item}: {item: BenchMessage}) {
  return item.kind === 'date' ? <DateRow item={item} /> : item.kind === 'photo' ? <MessagePhoto item={item} /> : item.kind === 'out' ? <MessageOut item={item} /> : <MessageIn item={item} />;
}

// A hook makes a component a React row; the content it wraps is the same row.
function ReactRow({children}: {children: React.ReactElement}) {
  React.useState(0);
  return children;
}
function renderPostMixed({item, index}: {item: BenchPost; index: number}) {
  return index % 3 === 1 ? <ReactRow>{renderPost({item})}</ReactRow> : renderPost({item});
}
function renderMessageMixed({item, index}: {item: BenchMessage; index: number}) {
  return index % 3 === 1 ? <ReactRow>{renderMessage({item})}</ReactRow> : renderMessage({item});
}

const keyOf = (item: {id: string}) => item.id;
const typeOf = (item: {kind: string}) => item.kind;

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

// Feed rows with real images (per-item avatar and photo from the data server, larger than shown, as real feeds serve): RN's Image and FastImage, both compiled
// by the Loom plugin like app code (props getters), no adapter.
function avatarUri(id: string) {
  return SERVER + '/img/avatar-' + id + '/256.png';
}
function photoUri(id: string) {
  return SERVER + '/img/p' + id + '/1080.png';
}
export function PostImageRN({item}: {item: BenchPost}) {
  return (
    <View style={styles.post}>
      <View style={styles.header}>
        <Image source={{uri: avatarUri(item.id)}} style={styles.avatarImage} />
        <View style={styles.headerText}>
          <Text style={styles.name}>{item.name}</Text>
          <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
        </View>
      </View>
      <Text style={styles.body}>{item.body}</Text>
      {item.kind === 'media' ? <Image source={{uri: photoUri(item.id)}} style={[styles.photo, {height: item.mediaHeight}]} resizeMode="cover" /> : null}
    </View>
  );
}
export function PostImageFast({item}: {item: BenchPost}) {
  return (
    <View style={styles.post}>
      <View style={styles.header}>
        <FastImage source={{uri: avatarUri(item.id)}} style={styles.avatarImage} />
        <View style={styles.headerText}>
          <Text style={styles.name}>{item.name}</Text>
          <Text style={styles.handle}>{item.handle + ' · ' + item.time}</Text>
        </View>
      </View>
      <Text style={styles.body}>{item.body}</Text>
      {item.kind === 'media' ? <FastImage source={{uri: photoUri(item.id)}} style={[styles.photo, {height: item.mediaHeight}] as never} resizeMode="cover" /> : null}
    </View>
  );
}
function renderPostImageRN({item}: {item: BenchPost}) {
  return <PostImageRN item={item} />;
}
function renderPostImageFast({item}: {item: BenchPost}) {
  return <PostImageFast item={item} />;
}

// `loom`, `legend`, or a form `loom:<count>:<kind>` (kind text|media|quote|all).
function armOptions() {
  const [name, count, kind, estimate] = String(launchConfig.listArm ?? '').split(':');
  return {
    which: name.startsWith('legend') || LoomList == null ? 'legend' : 'loom',
    // `loom-images` / `legend-images`: rows with RN Image; `loom-fastimage` / `legend-fastimage`: with FastImage.
    images: name.endsWith('-images') ? 'rn' : name.endsWith('-fastimage') ? 'fast' : null,
    // `loom-values`: every type forced into values mode (cells render in JS for each item while scrolling).
    values: name === 'loom-values' || name === 'loom-generic-values',
    // `loom-generic`: the feed's rows split into components with a native image view (`PostGeneric`). The chat stays
    // the plain rows.
    generic: name === 'loom-generic' || name === 'loom-generic-values',
    // `loom-mixed`: every third item wrapped in a component with a hook (its type renders in values mode).
    mixed: name === 'loom-mixed',
    count: count ? Number(count) : 5000,
    kind: kind ?? 'all',
    estimate: estimate ? Number(estimate) : 300,
  } as const;
}
function arm(): 'loom' | 'legend' {
  return armOptions().which;
}

export function LLBenchFeed() {
  const route = useRoute();
  const renderCount = useRef(0);
  const onViewable = useFirstWindow(route.name);
  const options = armOptions();
  const data = useMemo(() => {
    const posts = makeBenchPosts(options.count);
    return options.kind === 'all' ? posts : posts.map(post => ({...post, kind: options.kind as BenchPost['kind']}));
  }, [options.count, options.kind]);
  const which = arm();
  renderCount.current++;
  React.useEffect(() => {
    const t = setTimeout(() => console.log('LLPROFILE', JSON.stringify((globalThis as any).__llProfile ?? null), 'renders', renderCount.current), 4000);
    return () => clearTimeout(t);
  }, []);
  return (
    <View style={styles.root}>
      {which === 'loom' ? (
        <LoomList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={
            options.images === 'rn' ? renderPostImageRN : options.images === 'fast' ? renderPostImageFast : options.generic ? renderPostGeneric : options.mixed ? renderPostMixed : renderPost
          }
          loomForceValues={options.values}
          estimatedItemSize={options.estimate}
          onViewableItemsChanged={onViewable}
        />
      ) : (
        <LegendList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={options.images === 'rn' ? renderPostImageRN : options.images === 'fast' ? renderPostImageFast : renderPost}
          estimatedItemSize={300}
          recycleItems
          onViewableItemsChanged={onViewable}
        />
      )}
      <ReadyMark id={route.name} />
    </View>
  );
}

export function LLBenchChat() {
  const route = useRoute();
  const onViewable = useFirstWindow(route.name);
  const data = useMemo(() => makeBenchMessages(5000), []);
  const which = arm();
  const options = armOptions();
  return (
    <View style={styles.root}>
      {which === 'loom' ? (
        <LoomList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={options.mixed ? renderMessageMixed : renderMessage}
          loomForceValues={options.values}
          estimatedItemSize={90}
          alignItemsAtEnd
          maintainScrollAtEnd
          initialScrollIndex={data.length - 1}
          initialScrollAlign="end"
          onViewableItemsChanged={onViewable}
        />
      ) : (
        <LegendList
          nativeID="bench-list"
          style={styles.list}
          data={data}
          keyExtractor={keyOf}
          getItemType={typeOf}
          renderItem={renderMessage}
          estimatedItemSize={90}
          recycleItems
          alignItemsAtEnd
          maintainScrollAtEnd
          initialScrollIndex={data.length - 1}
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
  header: {flexDirection: 'row', alignItems: 'center', marginBottom: 8},
  avatarImage: {width: 40, height: 40, borderRadius: 20, marginRight: 10, backgroundColor: '#dfe5ee'},
  photo: {width: '100%', borderRadius: 12, marginTop: 8, backgroundColor: '#dfe5ee'},
  avatar: {width: 42, height: 42, borderRadius: 21, alignItems: 'center', justifyContent: 'center'},
  avatarText: {color: '#ffffff', fontSize: 16, fontWeight: '700'},
  headerText: {flex: 1, marginLeft: 10},
  name: {color: '#111827', fontSize: 15, fontWeight: '700'},
  handle: {color: '#6b7686', fontSize: 13},
  more: {flexDirection: 'row', alignItems: 'center'},
  dot: {width: 4, height: 4, borderRadius: 2, backgroundColor: '#6b7a90', marginLeft: 3},
  body: {color: '#1f2937', fontSize: 15, lineHeight: 21},
  tags: {color: '#4f9cf9', fontSize: 14, marginTop: 6},
  media: {marginTop: 10, borderRadius: 12, justifyContent: 'flex-end', padding: 8},
  mediaBadge: {alignSelf: 'flex-start', backgroundColor: '#000000aa', paddingHorizontal: 8, paddingVertical: 3, borderRadius: 8},
  mediaBadgeText: {color: '#ffffff', fontSize: 12},
  quote: {marginTop: 10, borderWidth: 1, borderColor: '#d5dbe5', borderRadius: 12, padding: 10},
  quoteName: {color: '#374151', fontSize: 13, fontWeight: '700'},
  quoteBody: {color: '#4b5563', fontSize: 14, marginTop: 2},
  actions: {flexDirection: 'row', justifyContent: 'space-between', marginTop: 10, paddingRight: 24},
  action: {flexDirection: 'row', alignItems: 'center'},
  actionIcon: {width: 16, height: 16, borderRadius: 4},
  actionLabel: {color: '#6b7686', fontSize: 13, marginLeft: 6},
  rowIn: {flexDirection: 'row', alignItems: 'flex-end', paddingHorizontal: 10, paddingVertical: 4},
  rowOut: {flexDirection: 'row', justifyContent: 'flex-end', paddingHorizontal: 10, paddingVertical: 4},
  chatAvatar: {width: 32, height: 32, borderRadius: 16, alignItems: 'center', justifyContent: 'center', marginRight: 8},
  bubbleIn: {maxWidth: '78%', backgroundColor: '#eef1f6', borderRadius: 16, paddingHorizontal: 12, paddingVertical: 8},
  bubbleOut: {maxWidth: '78%', backgroundColor: '#2563eb', borderRadius: 16, paddingHorizontal: 12, paddingVertical: 8},
  sender: {color: '#2563eb', fontSize: 12, fontWeight: '700', marginBottom: 2},
  bubbleTextOut: {color: '#ffffff', fontSize: 15, lineHeight: 20},
  reactionOut: {color: '#dbe7ff', fontSize: 12},
  timeOut: {color: '#dbe7ff', fontSize: 11, marginLeft: 12},
  bubbleText: {color: '#111827', fontSize: 15, lineHeight: 20},
  meta: {flexDirection: 'row', justifyContent: 'space-between', marginTop: 4},
  reaction: {color: '#374151', fontSize: 12},
  time: {color: '#6b7686', fontSize: 11, marginLeft: 12},
  chatPhoto: {width: 220, borderRadius: 12, marginVertical: 4},
  dateRow: {alignItems: 'center', paddingVertical: 10},
  dateText: {color: '#6b7686', fontSize: 12, backgroundColor: '#eef1f6', paddingHorizontal: 12, paddingVertical: 4, borderRadius: 10},
});
