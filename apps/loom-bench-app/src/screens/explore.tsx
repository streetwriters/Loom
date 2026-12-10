import React, {useState} from 'react';
import {Pressable, ScrollView, StyleSheet, Text, View} from 'react-native';
import {useSafeAreaInsets} from 'react-native-safe-area-context';
import {Icon, type IconName} from '../components/Icon';
import {LoomMark} from '../components/LoomMark';
import {useScreenReady} from '../components/common';
import {goToScreen, isDemo, SCREEN_IDS} from '../nav/registry';
import {screenGroup, screenTitle} from '../nav/titles';
import {useSession} from '../store';
import {useTheme} from '../theme';

type Item = {id: string; title: string; text: string; icon: IconName};
type Group = {title: string; blurb: string; items: Item[]};

const GROUPS: Group[] = [
  {
    title: 'Lists',
    blurb: 'Rows recycled and filled natively. Scrolling runs no JavaScript.',
    items: [
      {id: 'loomlist-feed-loom', title: 'Mixed rows', text: 'A long list of cards and posts', icon: 'list'},
      {id: 'loomlist-chat-loom', title: 'Chat list', text: 'Bottom-anchored, keeps its place', icon: 'chat'},
      {id: 'loomlist-grid-loom', title: 'Grid', text: 'Columns with full-width rows', icon: 'grid'},
      {id: 'loomlist-masonry-loom', title: 'Masonry', text: 'Staggered columns', icon: 'columns'},
      {id: 'loomlist-sections', title: 'Sections', text: 'Sticky headers', icon: 'layers'},
      {id: 'loomlist-reorder', title: 'Reorder', text: 'Drag a row to move it', icon: 'hand'},
      {id: 'loomlist-reorder-grid', title: 'Reorder grid', text: 'Drag a cell in any direction', icon: 'hand'},
      {id: 'loomlist-reorder-lists', title: 'Reorder between lists', text: 'Drag a card to another list', icon: 'hand'},
      {id: 'a11y', title: 'Accessibility', text: 'Labels on rows, paint, warp and a shell', icon: 'hand'},
      {id: 'loomlist-reorder-nested', title: 'Reorder nested lists', text: 'Lists inside a list', icon: 'hand'},
      {id: 'loomlist-reorder-masonry', title: 'Reorder masonry', text: 'Drag a card between columns', icon: 'hand'},
      {id: 'loomlist-carousels', title: 'Carousels', text: 'Lists inside a list', icon: 'motion'},
      {id: 'loomlist-100k', title: '100,000 rows', text: 'Scroll anywhere, instantly', icon: 'gauge'},
    ],
  },
  {
    title: 'Motion and gestures',
    blurb: 'Native values drive styles. A drag or a scroll never touches JavaScript.',
    items: [
      {id: 'feat-sources', title: 'Sources', text: 'Scroll, pan and pinch as values', icon: 'hand'},
      {id: 'source-layout', title: 'Drag and pinch', text: 'A view that stays under your fingers', icon: 'motion'},
      {id: 'feat-src-header', title: 'Collapsing header', text: 'Driven by the scroll offset', icon: 'layers'},
      {id: 'feat-transition', title: 'Style transitions', text: 'Animate any style change natively', icon: 'wave'},
      {id: 'feat-spring', title: 'Springs', text: 'Physics without a worklet', icon: 'bolt'},
      {id: 'feat-vt', title: 'View transitions', text: 'Shared elements between screens', icon: 'snapshot'},
      {id: 'feat-states', title: 'Interaction states', text: 'Pressed, hovered and focused styles', icon: 'hand'},
      {id: 'anim-reanimated', title: 'Reanimated', text: 'Your existing animations, unchanged', icon: 'motion'},
    ],
  },
  {
    title: 'State',
    blurb: 'A change updates the view that shows it. Nothing above it renders.',
    items: [
      {id: 'signals', title: 'Signals', text: 'Counters, derived values, stores', icon: 'signal'},
      {id: 'reactive', title: 'Reactive values', text: 'Reads that become bindings', icon: 'bolt'},
      {id: 'feat-counters', title: 'Counters', text: 'Hundreds updating at once', icon: 'gauge'},
      {id: 'feat-values-feed', title: 'Values in rows', text: 'Per-row state inside a list', icon: 'list'},
    ],
  },
  {
    title: 'Text and input',
    blurb: 'Text is measured and drawn off the main thread.',
    items: [
      {id: 'input-format', title: 'Formatted input', text: 'Format while you type', icon: 'edit'},
      {id: 'anim-text', title: 'Animated text', text: 'Counting, sizing, color', icon: 'type'},
      {id: 'feat-text-churn', title: 'Text churn', text: 'Many paragraphs changing', icon: 'type'},
      {id: 'inline', title: 'Inline views', text: 'Views and images inside text', icon: 'camera'},
    ],
  },
  {
    title: 'Startup',
    blurb: 'Show the last screen before JavaScript has run.',
    items: [
      {id: 'feat-screen-snap', title: 'Screen snapshot', text: 'A screen that opens already drawn', icon: 'snapshot'},
      {id: 'feat-prerender', title: 'Prerender', text: 'Build the next screen ahead', icon: 'rocket'},
      {id: 'onboarding', title: 'Onboarding', text: 'Pager and transitions', icon: 'compass'},
    ],
  },
  {
    title: 'Drawing',
    blurb: 'A built-in canvas: shapes, gradients and glow driven by native values.',
    items: [
      {id: 'paint-card', title: 'Card and shapes', text: 'A glowing card that follows your finger', icon: 'layers'},
      {id: 'paint-stress', title: '800 shapes', text: 'Animated by the clock, no JavaScript per frame', icon: 'gauge'},
    ],
  },
  {
    title: 'Stress tests',
    blurb: 'Push the update rate up and watch the frame rate.',
    items: [
      {id: 'live-market', title: 'Market', text: '800 live prices, up to 1,600 updates per frame', icon: 'gauge'},
      {id: 'live-ranks', title: 'Ranks', text: 'A leaderboard re-sorting every 250 ms', icon: 'list'},
      {id: 'anim-balls', title: 'Bouncing circles', text: '300 circles animated with Reanimated', icon: 'gauge'},
      {id: 'anim-balls-core', title: 'Bouncing circles (Animated)', text: 'The same 300 circles with React Native Animated', icon: 'gauge'},
    ],
  },
  {
    title: 'Whole apps',
    blurb: 'Realistic apps with their own tabs, the ones the benchmarks measure.',
    items: [
      {id: 'showcase-loom', title: 'Product home', text: 'A landing page with a hero and sections', icon: 'home'},
      {id: 'home', title: 'Social feed', text: 'Posts, images and avatars', icon: 'list'},
      {id: 'chats', title: 'Messaging', text: 'Threads and a live conversation', icon: 'chat'},
      {id: 'shop', title: 'Store', text: 'Product grid and details', icon: 'bag'},
      {id: 'notes', title: 'Notebook', text: 'Editor, sheets and a sidebar', icon: 'note'},
      {id: 'dashboard', title: 'Dashboard', text: 'Charts drawn with Skia', icon: 'gauge'},
      {id: 'settings', title: 'Settings', text: 'Switches, sliders, dates', icon: 'user'},
    ],
  },
];

export const TITLE_BY_ID: Record<string, string> = Object.fromEntries(GROUPS.flatMap(g => g.items.map(i => [i.id, i.title])));

const FEATURED = new Set(GROUPS.flatMap(g => g.items.map(i => i.id)));
const MORE: Array<{title: string; ids: string[]}> = (() => {
  const by: Record<string, string[]> = {};
  for (const id of SCREEN_IDS) {
    if (isDemo(id) && !FEATURED.has(id)) {
      (by[screenGroup(id)] ??= []).push(id);
    }
  }
  return ['List variants', 'Inputs', 'Animation', 'Feature checks', 'Benchmarks'].filter(t => by[t]).map(t => ({title: t, ids: by[t]}));
})();

function MoreRow({id}: {id: string}) {
  const {colors} = useTheme();
  return (
    <Pressable testID={`explore-${id}`} onPress={() => goToScreen(id)} style={({pressed}) => [styles.moreRow, {borderColor: pressed ? colors.primary : colors.border}]}>
      <Text style={[styles.moreText, {color: colors.text}]} numberOfLines={1}>
        {screenTitle(id)}
      </Text>
      <Icon name="chevron" size={14} color={colors.sub} />
    </Pressable>
  );
}

function AllScreens() {
  const {colors} = useTheme();
  const [open, setOpen] = useState(false);
  return (
    <View style={styles.group}>
      <Pressable testID="explore-all" onPress={() => setOpen(o => !o)} style={styles.moreHead}>
        <View style={{flex: 1}}>
          <Text style={[styles.groupTitle, {color: colors.text}]}>All screens</Text>
          <Text style={[styles.groupBlurb, {color: colors.sub}]}>List variants, inputs, animation and feature checks, and benchmarks.</Text>
        </View>
        <Icon name="chevron" size={18} color={colors.sub} style={{transform: [{rotate: open ? '90deg' : '0deg'}]}} />
      </Pressable>
      {open
        ? MORE.map(g => (
            <View key={g.title} style={styles.moreGroup}>
              <Text style={[styles.moreTitle, {color: colors.primary}]}>{g.title}</Text>
              {g.ids.map(id => (
                <MoreRow key={id} id={id} />
              ))}
            </View>
          ))
        : null}
    </View>
  );
}

function Card({item}: {item: Item}) {
  const {colors} = useTheme();
  return (
    <Pressable
      testID={`explore-${item.id}`}
      onPress={() => goToScreen(item.id)}
      style={({pressed}) => [styles.card, {backgroundColor: colors.card, borderColor: pressed ? colors.primary : colors.border}]}>
      <View style={[styles.cardIcon, {backgroundColor: colors.brandSoft}]}>
        <Icon name={item.icon} size={20} color={colors.primary} />
      </View>
      <View style={styles.cardText}>
        <Text style={[styles.cardTitle, {color: colors.text}]} numberOfLines={1}>
          {item.title}
        </Text>
        <Text style={[styles.cardSub, {color: colors.sub}]} numberOfLines={2}>
          {item.text}
        </Text>
      </View>
      <Icon name="chevron" size={16} color={colors.sub} />
    </Pressable>
  );
}

export function Explore() {
  const {colors, dark} = useTheme();
  const setTheme = useSession(s => s.setTheme);
  const insets = useSafeAreaInsets();
  useScreenReady('explore', true);
  return (
    <ScrollView style={{backgroundColor: colors.bg}} contentContainerStyle={[styles.content, {paddingTop: insets.top + 12, paddingBottom: insets.bottom + 32}]} testID="explore">
      <View style={styles.top}>
        <LoomMark />
        <Pressable testID="theme-toggle" hitSlop={10} onPress={() => setTheme(dark ? 'light' : 'dark')} style={[styles.round, {borderColor: colors.border, backgroundColor: colors.card}]}>
          <Icon name={dark ? 'sun' : 'moon'} size={18} color={colors.text} />
        </Pressable>
      </View>
      <Text style={[styles.hero, {color: colors.primary}]}>Loom</Text>
      <Text style={[styles.tag, {color: colors.text}]}>Try what it does.</Text>
      <Text style={[styles.lead, {color: colors.sub}]}>
        Each screen is a real use of Loom: lists, native values, motion, state and startup. Open one and use it.
      </Text>
      {GROUPS.map(g => (
        <View key={g.title} style={styles.group}>
          <Text style={[styles.groupTitle, {color: colors.text}]}>{g.title}</Text>
          <Text style={[styles.groupBlurb, {color: colors.sub}]}>{g.blurb}</Text>
          <View style={styles.cards}>
            {g.items.map(i => (
              <Card key={i.id} item={i} />
            ))}
          </View>
        </View>
      ))}
      <AllScreens />
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  content: {paddingHorizontal: 20},
  top: {flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between'},
  round: {width: 38, height: 38, borderRadius: 19, borderWidth: StyleSheet.hairlineWidth, alignItems: 'center', justifyContent: 'center'},
  hero: {fontSize: 52, fontWeight: '800', letterSpacing: -1.5, marginTop: 20},
  tag: {fontSize: 24, fontWeight: '700', letterSpacing: -0.4, marginTop: 2},
  lead: {fontSize: 15, lineHeight: 22, marginTop: 10},
  group: {marginTop: 32},
  groupTitle: {fontSize: 20, fontWeight: '700', letterSpacing: -0.3},
  groupBlurb: {fontSize: 13.5, lineHeight: 19, marginTop: 3},
  cards: {marginTop: 12, gap: 8},
  moreHead: {flexDirection: 'row', alignItems: 'center', gap: 12},
  moreGroup: {marginTop: 16, gap: 6},
  moreTitle: {fontSize: 13, fontWeight: '700', textTransform: 'uppercase', letterSpacing: 0.6, marginBottom: 2},
  moreRow: {flexDirection: 'row', alignItems: 'center', paddingHorizontal: 14, paddingVertical: 12, borderRadius: 10, borderWidth: 1},
  moreText: {flex: 1, fontSize: 14.5, fontWeight: '500'},
  card: {flexDirection: 'row', alignItems: 'center', gap: 12, padding: 12, borderRadius: 12, borderWidth: 1},
  cardIcon: {width: 40, height: 40, borderRadius: 10, alignItems: 'center', justifyContent: 'center'},
  cardText: {flex: 1},
  cardTitle: {fontSize: 15.5, fontWeight: '600'},
  cardSub: {fontSize: 13, lineHeight: 18, marginTop: 1},
});
