import {createNavigationContainerRef} from '@react-navigation/native';
import {arm, mark} from '../bench/probe';

// Every screen has a stable id (also its route name), lives in one tab's stack, and can be the
// first thing the app shows (`loombench://screen/<id>`).
export type TabName = 'FeedTab' | 'ChatsTab' | 'ShopTab' | 'NotesTab' | 'ProfileTab';

export const SCREEN_TAB: Record<string, TabName> = {
  home: 'FeedTab',
  'home-legend': 'FeedTab',
  'showcase-loom': 'FeedTab',
  'showcase-legend': 'FeedTab',
  'feed-detail': 'FeedTab',
  search: 'FeedTab',
  dashboard: 'FeedTab',
  media: 'FeedTab',
  chats: 'ChatsTab',
  'chat-thread': 'ChatsTab',
  shop: 'ShopTab',
  product: 'ShopTab',
  notes: 'NotesTab',
  editor: 'NotesTab',
  reader: 'NotesTab',
  sheets: 'NotesTab',
  inline: 'ProfileTab',
  'nested-text': 'ProfileTab',
  'issue-checks': 'ProfileTab',
  'text-overflow': 'ProfileTab',
  'line-spacing': 'ProfileTab',
  signals: 'ProfileTab',
  'ticker-loom': 'ProfileTab',
  'ticker-stock': 'ProfileTab',
  'cart-loom': 'ProfileTab',
  'cart-stock': 'ProfileTab',
  'reanimated-price': 'ProfileTab',
  'mount-bench': 'ProfileTab',
  'mount-signal': 'ProfileTab',
  'mount-state': 'ProfileTab',
  'mount-hooks': 'ProfileTab',
  'mount-one': 'ProfileTab',
  'mount-plain': 'ProfileTab',
  'mount-native': 'ProfileTab',
  'mount-notrack': 'ProfileTab',
  'mount-derive': 'ProfileTab',
  'primitives': 'ProfileTab',
  profile: 'ProfileTab',
  settings: 'ProfileTab',
  calendar: 'ProfileTab',
  onboarding: 'ProfileTab',
  map: 'ProfileTab',
  'stress-mount': 'ProfileTab',
  commits: 'ProfileTab',
  'signals-cost': 'ProfileTab',
  reactive: 'ProfileTab',
  animated: 'ProfileTab',
  'post-block': 'ProfileTab',
  'post-wallet': 'ProfileTab',
  'post-wallet-js': 'ProfileTab',
  'post-player': 'ProfileTab',
  'post-home': 'ProfileTab',
  'post-player-js': 'ProfileTab',
  'post-shop': 'ProfileTab',
  'post-orbit': 'ProfileTab',
  'post-any-a': 'ProfileTab',
  'post-any-b': 'ProfileTab',
  'post-any-c': 'ProfileTab',
  'post-style': 'ProfileTab',
  'post-vt': 'ProfileTab',
  'anim-paint': 'ProfileTab',
  'anim-layout': 'ProfileTab',
  'commit-heavy': 'ProfileTab',
  'anim-reanimated': 'ProfileTab',
  'anim-balls': 'ProfileTab',
  'anim-balls-core': 'ProfileTab',
  'anim-loom-api': 'ProfileTab',
  'anim-text': 'ProfileTab',
  'input-format': 'ProfileTab',
  'input-format-signal': 'ProfileTab',
  'input-format-multiline': 'ProfileTab',
  'input-format-signal-multiline': 'ProfileTab',
  'input-typing': 'ProfileTab',
  'input-typing-large': 'ProfileTab',
  'input-grow': 'ProfileTab',
  'pressable-theme': 'ProfileTab',
  'kav': 'ProfileTab',
  'safe-area': 'ProfileTab',
  'input-upper': 'ProfileTab',
  'input-upper-native': 'ProfileTab',
  'input-upper-native-multiline': 'ProfileTab',
  'loomlist-chat-anim': 'ProfileTab',
  'feat-transition': 'ProfileTab',
  'feat-when': 'ProfileTab',
  'feat-measure': 'ProfileTab',
  'feat-activity': 'ProfileTab',
  'feat-perf': 'ProfileTab',
  'feat-states': 'ProfileTab',
  'feat-sources': 'ProfileTab',
  'feat-src-header': 'ProfileTab',
  'feat-src-kb': 'ProfileTab',
  'feat-src-pan': 'ProfileTab',
  'jank-test': 'ProfileTab',
  'source-layout': 'ProfileTab',
  'feat-src-sticky': 'ProfileTab',
  'feat-src-hscroll': 'ProfileTab',
  'feat-prerender': 'ProfileTab',
  'feat-pre-open': 'ProfileTab',
  'feat-sticky-list': 'ProfileTab',
  'feat-counters': 'ProfileTab',
  'feat-values-feed': 'ProfileTab',
  'feat-list-scroll-source': 'ProfileTab',
  'feat-rea-row': 'ProfileTab',
  'feat-inverted': 'ProfileTab',
  'feat-pre-nav': 'ProfileTab',
  'feat-pre-nav-target': 'ProfileTab',
  'feat-flash-reverse': 'ProfileTab',
  'feat-env': 'ProfileTab',
  'feat-vt': 'ProfileTab',
  'feat-spring': 'ProfileTab',
  'feat-text-churn': 'ProfileTab',
  'feat-screen-snap': 'ProfileTab',
  'feat-vt-flash': 'ProfileTab',
  'feat-vt-legend': 'ProfileTab',
  'feat-env-chat': 'ProfileTab',
  'feat-env-form': 'ProfileTab',
  'input-upper-multiline': 'ProfileTab',
  'input-upper-state': 'ProfileTab',
  'input-upper-state-multiline': 'ProfileTab',
  'live-market': 'ProfileTab',
  'live-ranks': 'ProfileTab',
  'paint-card': 'ProfileTab',
  'paint-stress': 'ProfileTab',
  'paint-signals': 'ProfileTab',
  'paint-resize': 'ProfileTab',
  'paint-interop': 'ProfileTab',
  'paint-scroll': 'ProfileTab',
  'paint-svg': 'ProfileTab',
  'paint-hit': 'ProfileTab',
  'paint-text': 'ProfileTab',
  'warp': 'ProfileTab',
  'warp-off': 'ProfileTab',
  'warp-live': 'ProfileTab',
  'warp-list': 'ProfileTab',
  'warp-kid': 'ProfileTab',
  'paint-static': 'ProfileTab',
  'paint-list': 'ProfileTab',
  'mount-cost': 'ProfileTab',
  'paint-hosts': 'ProfileTab',
  'paint-perf': 'ProfileTab',
  'paint-perf0': 'ProfileTab',
  'paint-scale': 'ProfileTab',
  'paint-film': 'ProfileTab',
  'paint-curl': 'ProfileTab',
  'paint-curl-hosts': 'ProfileTab',
  'paint-tilt': 'ProfileTab',
  'paint-cases-a': 'ProfileTab',
  'paint-cases-b': 'ProfileTab',
  'paint-cases-c': 'ProfileTab',
  'paint-cases-d': 'ProfileTab',
  'paint-cases-g': 'ProfileTab',
  'paint-cases-h': 'ProfileTab',
  'rea-lab': 'ProfileTab',
  'rea-layout': 'ProfileTab',
  'layout-anim': 'ProfileTab',
  trackcost: 'ProfileTab',
  'pressable-list': 'ProfileTab',
  'pointer-load': 'ProfileTab',
  longlist: 'ProfileTab',
  'longlist-center': 'ProfileTab',
  'll-feed': 'ProfileTab',
  'll-chat': 'ProfileTab',
  'll-state-feed': 'ProfileTab',
  'll-state-chat': 'ProfileTab',
  'loomlist-chat': 'ProfileTab',
  'loomlist-feed': 'ProfileTab',
  'loomlist-feed-mixed': 'ProfileTab',
  'loomlist-feed-at': 'ProfileTab',
  'loomlist-grid': 'ProfileTab',
  'loomlist-masonry': 'ProfileTab',
  'loomlist-sections': 'ProfileTab',
  'loomlist-reorder': 'ProfileTab',
  'loomlist-reorder-grid': 'ProfileTab',
  'loomlist-reorder-masonry': 'ProfileTab',
  'loomlist-reorder-lists': 'ProfileTab',
  a11y: 'ProfileTab',
  bindings: 'ProfileTab',
  bindcut: 'ProfileTab',
  bindcheck: 'ProfileTab',
  bindcheckn: 'ProfileTab',
  rtlh: 'ProfileTab',
  rtlx: 'ProfileTab',
  hiddenheavy: 'ProfileTab',
  'loomlist-reorder-nested': 'ProfileTab',
  'loomlist-carousels': 'ProfileTab',
  'loomlist-empty': 'ProfileTab',
  'loomlist-one': 'ProfileTab',
  'loomlist-100k': 'ProfileTab',
  'loomlist-selftest': 'ProfileTab',
  'loomlist-snap-items': 'ProfileTab',
  'loomlist-snap-interval': 'ProfileTab',
  'loomlist-snap-offsets': 'ProfileTab',
  'loomlist-inset': 'ProfileTab',
  'loomlist-refresh': 'ProfileTab',
  'loomlist-keyboard': 'ProfileTab',
  'loomlist-keyboard-persist': 'ProfileTab',
  'loomlist-feed-loom': 'ProfileTab',
  'loomlist-grid-loom': 'ProfileTab',
  'loomlist-masonry-loom': 'ProfileTab',
  'loomlist-chat-loom': 'ProfileTab',
  'loomlist-feed-legend': 'ProfileTab',
  'loomlist-feed-flash': 'ProfileTab',
  'loomlist-feed-flat': 'ProfileTab',
  'loomlist-social-loom': 'ProfileTab',
  'loomlist-social-legend': 'ProfileTab',
  'loomlist-social-flash': 'ProfileTab',
  'loomlist-social-flat': 'ProfileTab',
  'loomlist-social-flat1': 'ProfileTab',
  'loomlist-check-feed': 'ProfileTab',
  'loomlist-check-chat': 'ProfileTab',
  'loomlist-chat-legend': 'ProfileTab',
  'loomlist-chat-flash': 'ProfileTab',
  'loomlist-chat-flat': 'ProfileTab',
  'loomlist-grid-flash': 'ProfileTab',
  'loomlist-masonry-flash': 'ProfileTab',
};

export const SCREEN_IDS = Object.keys(SCREEN_TAB);

// Tab apps keep their bottom tabs; every other profile-tab screen is a stand-alone demo pushed
// on the root stack, with a native back button to Explore.
const TAB_FLOW = new Set(['profile', 'settings', 'calendar', 'onboarding', 'map', 'stress-mount']);
export const isDemo = (id: string) => SCREEN_TAB[id] === 'ProfileTab' && !TAB_FLOW.has(id);

/** The first screen of each tab's stack. */
export const TAB_ROOT: Record<TabName, string> = {
  FeedTab: 'home',
  ChatsTab: 'chats',
  ShopTab: 'shop',
  NotesTab: 'notes',
  ProfileTab: 'profile',
};

// Screens that need a route param to render (the id of the thing they show).
export const DEFAULT_PARAMS: Record<string, object> = {
  'feed-detail': {postId: 7},
  'chat-thread': {chatId: 3},
  product: {productId: 11},
};

export const navigationRef = createNavigationContainerRef<any>();

/** The navigation state with `id` as the initial route of its stack, inside its real parents. */
export function initialStateFor(id: string) {
  if (id === 'explore') {
    return {routes: [{name: 'Root', state: {routes: [{name: 'Explore'}]}}]};
  }
  if (isDemo(id)) {
    return {routes: [{name: 'Root', state: {routes: [{name: id, params: DEFAULT_PARAMS[id]}]}}]};
  }
  const tab = SCREEN_TAB[id] ?? 'FeedTab';
  const screenId = SCREEN_TAB[id] ? id : 'home';
  return {
    routes: [
      {
        name: 'Root',
        state: {
          routes: [
            {
              name: 'Tabs',
              state: {
                index: 0,
                routes: [{name: tab, state: {index: 0, routes: [{name: screenId, params: DEFAULT_PARAMS[screenId]}]}}],
              },
            },
          ],
        },
      },
    ],
  };
}

/** Warm navigation to a screen: arms the probe, marks the start, then navigates. */
export function goToScreen(id: string, params?: object) {
  const tab = SCREEN_TAB[id];
  if (!tab || !navigationRef.isReady()) {
    return false;
  }
  arm(id);
  mark('nav_start', id);
  if (isDemo(id)) {
    navigationRef.navigate('Root', {screen: id, params: params ?? DEFAULT_PARAMS[id]});
    return true;
  }
  // `initial: false`: a tab opened for the first time keeps its own root screen under `id`, so
  // the stack can always go back to it (otherwise `id` becomes the stack's only screen).
  const isRoot = TAB_ROOT[tab] === id;
  navigationRef.navigate('Root', {
    screen: 'Tabs',
    params: {screen: tab, params: {screen: id, params: params ?? DEFAULT_PARAMS[id], ...(isRoot ? {} : {initial: false})}},
  });
  return true;
}
