import {LoomListSocialFlash, LoomListSocialFlat, LoomListSocialFlat1, LoomListSocialLegend, LoomListSocialLoom} from '../screens/loomlistSocial';
import {AccessibilityScreen} from '../screens/accessibility';
import {BindingsScreen} from '../screens/bindings';
import {BindingsCutoffScreen} from '../screens/bindingsCutoff';
import {BindingsCheckNativeScreen, BindingsCheckScreen} from '../screens/bindingsCheck';
import {RtlHorizontalScreen} from '../screens/rtlHorizontal';
import {RtlLayoutsScreen} from '../screens/rtlLayouts';
import {HiddenHeavyScreen} from '../screens/hiddenHeavy';
import {ElementsScreen} from '../screens/elements';
import React, {useState} from 'react';
import {JankTestScreen, SourceLayoutScreen} from '../screens/jankTest';
import {FlatList, Pressable, StyleSheet, Text, View} from 'react-native';
import {createDrawerNavigator, type DrawerContentComponentProps} from '@react-navigation/drawer';
import {createBottomTabNavigator} from '@react-navigation/bottom-tabs';
import {createNativeStackNavigator} from '@react-navigation/native-stack';
import {DrawerActions} from '@react-navigation/native';
import Animated, {useAnimatedStyle, useSharedValue, withTiming} from 'react-native-reanimated';
import {Separator, Sub, Title} from '../components/common';
import {Icon, type IconName} from '../components/Icon';
import {Explore} from '../screens/explore';
import {screenTitle} from './titles';
import {LiveMarketScreen, LiveRanksScreen} from '../screens/liveStress';
import {goToScreen, navigationRef, SCREEN_IDS} from './registry';
import {useSession} from '../store';
import {useTheme} from '../theme';
import {Home, HomeLegend, FeedDetail} from '../screens/feed';
import {ShowcaseLegend, ShowcaseLoom} from '../screens/showcase';
import {Chats, ChatThread} from '../screens/chats';
import {Shop, ProductScreen} from '../screens/shop';
import {Search} from '../screens/search';
import {Notes, Editor, Reader} from '../screens/notes';
import {InlineViews} from '../screens/inline';
import {NestedText} from '../screens/nestedText';
import {IssueChecks} from '../screens/issueChecks';
import {TextOverflow} from '../screens/textOverflow';
import {LineSpacing} from '../screens/lineSpacing';
import {SignalsScreen} from '../screens/signals';
import {CartLoom, CartStock, ReanimatedPrice, TickerLoom, TickerStock} from '../screens/signalsShowcase';
import {PaintCardScreen, PaintInteropScreen, PaintResizeScreen, PaintScrollScreen, PaintSignalsScreen, PaintSvgScreen, PaintStressScreen} from '../screens/paint';
import {Sheets} from '../screens/sheets';
import {Dashboard, Calendar} from '../screens/dashboard';
import {Settings, Profile} from '../screens/settings';
import {CommitsScreen} from '../screens/commits';
import {SignalsCostScreen} from '../screens/signalsCost';
import {MicroBenchScreen} from '../screens/microBench';
import {MountBenchScreen, MountHooksLoop, MountNativeLoop, MountNoTrackLoop, MountDeriveLoop, MountOneLoop, MountPlainLoop, MountSignalLoop, MountStateLoop} from '../screens/mountBench';
import {ReactiveScreen} from '../screens/reactive';
import {AnimatedCheckScreen} from '../screens/animatedCheck';
import {PostHomeScreen, PostOrbitScreen, PostPlayerJsScreen, PostPlayerScreen, PostShopScreen, PostWalletJsScreen, PostWalletScreen} from '../screens/paintPost';
import {PostAnyAScreen, PostAnyBScreen, PostAnyCScreen, PostBlockScreen, PostStyleScreen, PostVtScreen} from '../screens/animPost';
import {AnimLayoutScreen, AnimPaintScreen} from '../screens/animStress';
import {CommitHeavyScreen} from '../screens/commitHeavy';
import {AnimReanimatedScreen} from '../screens/animReanimated';
import {AnimBallsScreen} from '../screens/animBalls';
import {AnimBallsCoreScreen} from '../screens/animBallsCore';
import {ReaLabScreen} from '../screens/reaLab';
import {ReaLayoutScreen} from '../screens/reaLayout';
import {LayoutAnimScreen} from '../screens/layoutAnim';
import {PaintHitScreen} from '../screens/paintHit';
import {PaintTextScreen} from '../screens/paintText';
import {MountCostScreen} from '../screens/mountCost';
import {PaintHostsScreen} from '../screens/paintHosts';
import {PaintPerf0Screen, PaintPerfScreen} from '../screens/paintPerf';
import {PaintScaleScreen} from '../screens/paintScale';
import {PaintFilmScreen} from '../screens/paintFilm';
import {PaintCurlScreen} from '../screens/paintCurl';
import {PaintCurlHostsScreen} from '../screens/paintCurlHosts';
import {PaintCasesAScreen, PaintCasesBScreen, PaintCasesCScreen, PaintCasesDScreen, PaintCasesGScreen, PaintCasesHScreen} from '../screens/paintCurlCases';
import {PaintTiltScreen} from '../screens/paintTilt';
import {PaintListScreen, PaintStaticScreen} from '../screens/paintStatic';
import {WarpKidScreen, WarpListScreen, WarpLiveScreen, WarpOffScreen, WarpScreen} from '../screens/warp';
import {AnimLoomApiScreen, AnimTextScreen} from '../screens/animLoomApi';
import {InputFormatScreen, InputFormatSignalScreen, InputFormatMultilineScreen, InputFormatSignalMultilineScreen, InputUpperSingleScreen, InputUpperMultilineScreen, InputUpperStateSingleScreen, InputUpperStateMultilineScreen, InputUpperNativeSingleScreen, InputUpperNativeMultilineScreen, InputTypingScreen, InputTypingLargeScreen, InputGrowScreen, PressableThemeScreen, KavScreen, SafeAreaScreen} from '../screens/inputFormat';
import {FeatTransitionScreen, FeatWhenScreen, FeatMeasureScreen, FeatActivityScreen, FeatPerfScreen} from '../screens/features';
import {FeatTextChurnScreen, FeatSpringScreen, FeatScreenSnapshotScreen, FeatVtFlashScreen, FeatVtLegendScreen, FeatViewTransitionScreen, FeatEnvChatScreen, FeatEnvFormScreen, FeatEnvScreen, FeatSourcesHeaderScreen, FeatSourcesKbScreen, FeatSourcesPanScreen, FeatSourcesStickyScreen, FeatSourceHorizontalScreen, FeatPrerenderScreen, FeatPrerenderOpenScreen, FeatStatesScreen, FeatSourcesScreen, FeatStickyListScreen, FeatCountersScreen, FeatFlashReverseScreen, FeatPreloadNavScreen, FeatPreloadNavTargetScreen, FeatValuesFeedScreen, FeatListScrollSourceScreen, FeatReaRowScreen, FeatInvertedScreen} from '../screens/features3';
import {PressableListScreen} from '../screens/pressableList';
import {PointerLoadScreen} from '../screens/pointerLoad';
import {TrackCostScreen} from '../screens/trackcost';
import {LongList} from '../screens/longlist';
import {LLBenchChat, LLBenchFeed} from '../screens/llbench';
import {LLStateChat, LLStateFeed} from '../screens/llstate';
import {
  LoomList100K,
  LoomListCarousels,
  LoomListChat,
  LoomListChatAnim,
  LoomListCheckChat,
  LoomListGridFlash,
  LoomListMasonryFlash,
  LoomListChatFlash,
  LoomListChatFlat,
  LoomListChatLegend,
  LoomListCheckFeed,
  LoomListEmpty,
  LoomListFeed,
  LoomListFeedFlat,
  LoomListFeedFlash,
  LoomListFeedInitial,
  LoomListFeedLegend, LoomListFeedLoom, LoomListChatLoom, LoomListGridLoom, LoomListMasonryLoom,
  LoomListFeedMixed,
  LoomListGrid,
  LoomListMasonry,
  LoomListOne,
  LoomListReorder,
  LoomListReorderGrid,
  LoomListReorderMasonry,
  LoomListReorderLists,
  LoomListReorderNested,
  LoomListSections,
  LoomListSelfTest,
  LoomListSnapItems,
  LoomListSnapInterval,
  LoomListSnapOffsets,
  LoomListInset,
  LoomListRefresh,
  LoomListKeyboard,
  LoomListKeyboardPersist,
} from '../screens/loomlist';
import {Media, Onboarding, OnboardingDetail, MapScreen, StressMount, StressTarget} from '../screens/media';

function HeaderLeft() {
  const {colors} = useTheme();
  return (
    <Pressable testID="menu" hitSlop={10} onPress={() => navigationRef.dispatch(DrawerActions.openDrawer())} style={{paddingRight: 12}}>
      <Icon name="menu" size={22} color={colors.text} />
    </Pressable>
  );
}

function HeaderRight({explore = true}: {explore?: boolean}) {
  const {colors, dark} = useTheme();
  const setTheme = useSession(s => s.setTheme);
  return (
    <View style={{flexDirection: 'row', alignItems: 'center', gap: 18}}>
      {explore ? (
        <Pressable testID="explore-button" hitSlop={10} onPress={() => navigationRef.navigate('Root', {screen: 'Explore'})}>
          <Icon name="compass" size={22} color={colors.text} />
        </Pressable>
      ) : null}
      <Pressable testID="theme-toggle" hitSlop={10} onPress={() => setTheme(dark ? 'light' : 'dark')}>
        <Icon name={dark ? 'sun' : 'moon'} size={22} color={colors.text} />
      </Pressable>
    </View>
  );
}

const Stack = createNativeStackNavigator();
function useStackOptions() {
  const {colors} = useTheme();
  // The drawer button only on a stack's first screen: a screen pushed on top of it (from the
  // drawer, a list or a link) keeps the native back button, so the tab can always return to its root.
  // (`canGoBack()` would also count the tab and drawer history, so it is not used here.)
  return ({route, navigation}: {route: {key: string}; navigation: {getState: () => {routes: {key: string}[]}}}) => ({
    headerStyle: {backgroundColor: colors.bg},
    headerShadowVisible: false,
    headerTintColor: colors.text,
    headerLeft: navigation.getState().routes[0]?.key === route.key ? () => <HeaderLeft /> : undefined,
    headerRight: () => <HeaderRight />,
    contentStyle: {backgroundColor: colors.bg},
  });
}

function makeStack(screens: [string, () => React.ComponentType<any>][]) {
  return function StackNav() {
    const options = useStackOptions();
    return (
      <Stack.Navigator screenOptions={options}>
        {screens.map(([name, component]) => (
          <Stack.Screen key={name} name={name} getComponent={component} options={{title: screenTitle(name)}} />
        ))}
      </Stack.Navigator>
    );
  };
}

const FeedStack = makeStack([['home', () => Home], ['home-legend', () => HomeLegend], ['showcase-loom', () => ShowcaseLoom], ['showcase-legend', () => ShowcaseLegend],
  ['feed-detail', () => FeedDetail], ['search', () => Search], ['dashboard', () => Dashboard], ['media', () => Media]]);
const ChatsStack = makeStack([['chats', () => Chats], ['chat-thread', () => ChatThread]]);
const ShopStack = makeStack([['shop', () => Shop], ['product', () => ProductScreen]]);
const NotesStack = makeStack([['notes', () => Notes], ['editor', () => Editor], ['reader', () => Reader], ['sheets', () => Sheets]]);
const PROFILE_SCREENS: [string, () => React.ComponentType<any>][] = [
  ['inline', () => InlineViews],
  ['nested-text', () => NestedText],
  ['issue-checks', () => IssueChecks],
  ['text-overflow', () => TextOverflow],
  ['line-spacing', () => LineSpacing],
  ['signals', () => SignalsScreen],
  ['ticker-loom', () => TickerLoom],
  ['ticker-stock', () => TickerStock],
  ['cart-loom', () => CartLoom],
  ['cart-stock', () => CartStock],
  ['reanimated-price', () => ReanimatedPrice],
  ['mount-bench', () => MountBenchScreen],
  ['mount-signal', () => MountSignalLoop],
  ['mount-state', () => MountStateLoop],
  ['mount-hooks', () => MountHooksLoop],
  ['mount-one', () => MountOneLoop],
  ['mount-plain', () => MountPlainLoop],
  ['mount-native', () => MountNativeLoop],
  ['mount-notrack', () => MountNoTrackLoop],
  ['mount-derive', () => MountDeriveLoop],
  ['primitives', () => MicroBenchScreen],

  ['profile', () => Profile],
  ['settings', () => Settings],
  ['calendar', () => Calendar],
  ['onboarding', () => Onboarding],
  ['onboarding-detail', () => OnboardingDetail],
  ['map', () => MapScreen],
  ['stress-mount', () => StressMount],
  ['commits', () => CommitsScreen],
  ['signals-cost', () => SignalsCostScreen],
  ['reactive', () => ReactiveScreen],
  ['animated', () => AnimatedCheckScreen],
  ['post-block', () => PostBlockScreen],
  ['post-wallet', () => PostWalletScreen],
  ['post-wallet-js', () => PostWalletJsScreen],
  ['post-player', () => PostPlayerScreen],
  ['post-home', () => PostHomeScreen],
  ['post-player-js', () => PostPlayerJsScreen],
  ['post-shop', () => PostShopScreen],
  ['post-orbit', () => PostOrbitScreen],
  ['post-any-a', () => PostAnyAScreen],
  ['post-any-b', () => PostAnyBScreen],
  ['post-any-c', () => PostAnyCScreen],
  ['post-style', () => PostStyleScreen],
  ['post-vt', () => PostVtScreen],
  ['anim-paint', () => AnimPaintScreen],
  ['anim-layout', () => AnimLayoutScreen],
  ['commit-heavy', () => CommitHeavyScreen],
  ['anim-reanimated', () => AnimReanimatedScreen],
  ['anim-balls', () => AnimBallsScreen],
  ['anim-balls-core', () => AnimBallsCoreScreen],
  ['anim-loom-api', () => AnimLoomApiScreen],
  ['anim-text', () => AnimTextScreen],
  ['input-format', () => InputFormatScreen],
  ['input-format-signal', () => InputFormatSignalScreen],
  ['input-format-multiline', () => InputFormatMultilineScreen],
  ['input-format-signal-multiline', () => InputFormatSignalMultilineScreen],
  ['input-upper', () => InputUpperSingleScreen],
  ['input-upper-native', () => InputUpperNativeSingleScreen],
  ['input-upper-native-multiline', () => InputUpperNativeMultilineScreen],
  ['input-typing', () => InputTypingScreen],
  ['input-typing-large', () => InputTypingLargeScreen],
  ['input-grow', () => InputGrowScreen],
  ['pressable-theme', () => PressableThemeScreen],
  ['kav', () => KavScreen],
  ['safe-area', () => SafeAreaScreen],
  ['feat-transition', () => FeatTransitionScreen],
  ['feat-when', () => FeatWhenScreen],
  ['feat-measure', () => FeatMeasureScreen],
  ['feat-activity', () => FeatActivityScreen],
  ['feat-perf', () => FeatPerfScreen],
  ['feat-states', () => FeatStatesScreen],
  ['feat-sources', () => FeatSourcesScreen],
  ['feat-src-header', () => FeatSourcesHeaderScreen],
  ['feat-src-kb', () => FeatSourcesKbScreen],
  ['feat-src-pan', () => FeatSourcesPanScreen],
  ['jank-test', () => JankTestScreen],
  ['source-layout', () => SourceLayoutScreen],
  ['feat-src-sticky', () => FeatSourcesStickyScreen],
  ['feat-src-hscroll', () => FeatSourceHorizontalScreen],
  ['feat-prerender', () => FeatPrerenderScreen],
  ['feat-pre-open', () => FeatPrerenderOpenScreen],
  ['feat-sticky-list', () => FeatStickyListScreen],
  ['feat-counters', () => FeatCountersScreen],
  ['feat-values-feed', () => FeatValuesFeedScreen],
  ['feat-list-scroll-source', () => FeatListScrollSourceScreen],
  ['feat-rea-row', () => FeatReaRowScreen],
  ['feat-inverted', () => FeatInvertedScreen],
  ['feat-pre-nav', () => FeatPreloadNavScreen],
  ['feat-pre-nav-target', () => FeatPreloadNavTargetScreen],
  ['feat-flash-reverse', () => FeatFlashReverseScreen],
  ['feat-env', () => FeatEnvScreen],
  ['feat-vt', () => FeatViewTransitionScreen],
  ['feat-spring', () => FeatSpringScreen],
  ['feat-text-churn', () => FeatTextChurnScreen],
  ['feat-screen-snap', () => FeatScreenSnapshotScreen],
  ['feat-vt-flash', () => FeatVtFlashScreen],
  ['feat-vt-legend', () => FeatVtLegendScreen],
  ['feat-env-chat', () => FeatEnvChatScreen],
  ['feat-env-form', () => FeatEnvFormScreen],
  ['input-upper-multiline', () => InputUpperMultilineScreen],
  ['input-upper-state', () => InputUpperStateSingleScreen],
  ['input-upper-state-multiline', () => InputUpperStateMultilineScreen],
  ['live-market', () => LiveMarketScreen],
  ['live-ranks', () => LiveRanksScreen],
  ['paint-card', () => PaintCardScreen],
  ['paint-stress', () => PaintStressScreen],
  ['paint-signals', () => PaintSignalsScreen],
  ['paint-resize', () => PaintResizeScreen],
  ['paint-interop', () => PaintInteropScreen],
  ['paint-scroll', () => PaintScrollScreen],
  ['paint-svg', () => PaintSvgScreen],
  ['paint-hit', () => PaintHitScreen],
  ['paint-text', () => PaintTextScreen],
  ['warp', () => WarpScreen],
  ['warp-off', () => WarpOffScreen],
  ['warp-live', () => WarpLiveScreen],
  ['warp-list', () => WarpListScreen],
  ['warp-kid', () => WarpKidScreen],
  ['paint-static', () => PaintStaticScreen],
  ['paint-list', () => PaintListScreen],
  ['mount-cost', () => MountCostScreen],
  ['paint-hosts', () => PaintHostsScreen],
  ['paint-perf', () => PaintPerfScreen],
  ['paint-perf0', () => PaintPerf0Screen],
  ['paint-scale', () => PaintScaleScreen],
  ['paint-film', () => PaintFilmScreen],
  ['paint-curl', () => PaintCurlScreen],
  ['paint-curl-hosts', () => PaintCurlHostsScreen],
  ['paint-tilt', () => PaintTiltScreen],
  ['paint-cases-a', () => PaintCasesAScreen],
  ['paint-cases-b', () => PaintCasesBScreen],
  ['paint-cases-c', () => PaintCasesCScreen],
  ['paint-cases-d', () => PaintCasesDScreen],
  ['paint-cases-g', () => PaintCasesGScreen],
  ['paint-cases-h', () => PaintCasesHScreen],
  ['rea-lab', () => ReaLabScreen],
  ['rea-layout', () => ReaLayoutScreen],
  ['layout-anim', () => LayoutAnimScreen],
  ['trackcost', () => TrackCostScreen],
  ['pressable-list', () => PressableListScreen],
  ['pointer-load', () => PointerLoadScreen],
  ['ll-feed', () => LLBenchFeed],
  ['ll-chat', () => LLBenchChat],
  ['ll-state-feed', () => LLStateFeed],
  ['ll-state-chat', () => LLStateChat],
  ['longlist', () => LongList],
  ['longlist-center', () => LongList],
  ['loomlist-chat', () => LoomListChat],
  ['loomlist-chat-anim', () => LoomListChatAnim],
  ['loomlist-feed', () => LoomListFeed],
  ['loomlist-feed-mixed', () => LoomListFeedMixed],
  ['loomlist-feed-at', () => LoomListFeedInitial],
  ['loomlist-grid', () => LoomListGrid],
  ['loomlist-masonry', () => LoomListMasonry],
  ['loomlist-sections', () => LoomListSections],
  ['loomlist-reorder', () => LoomListReorder],
  ['loomlist-reorder-grid', () => LoomListReorderGrid],
  ['loomlist-reorder-masonry', () => LoomListReorderMasonry],
  ['loomlist-reorder-lists', () => LoomListReorderLists],
  ['a11y', () => AccessibilityScreen],
  ['bindings', () => BindingsScreen],
  ['bindcut', () => BindingsCutoffScreen],
  ['bindcheck', () => BindingsCheckScreen],
  ['bindcheckn', () => BindingsCheckNativeScreen],
  ['rtlh', () => RtlHorizontalScreen],
  ['rtlx', () => RtlLayoutsScreen],
  ['hiddenheavy', () => HiddenHeavyScreen],
  ['elements', () => ElementsScreen],
  ['loomlist-reorder-nested', () => LoomListReorderNested],
  ['loomlist-carousels', () => LoomListCarousels],
  ['loomlist-empty', () => LoomListEmpty],
  ['loomlist-one', () => LoomListOne],
  ['loomlist-100k', () => LoomList100K],
  ['loomlist-selftest', () => LoomListSelfTest],
  ['loomlist-snap-items', () => LoomListSnapItems],
  ['loomlist-snap-interval', () => LoomListSnapInterval],
  ['loomlist-snap-offsets', () => LoomListSnapOffsets],
  ['loomlist-inset', () => LoomListInset],
  ['loomlist-refresh', () => LoomListRefresh],
  ['loomlist-keyboard', () => LoomListKeyboard],
  ['loomlist-keyboard-persist', () => LoomListKeyboardPersist],
  ['loomlist-feed-loom', () => LoomListFeedLoom],
  ['loomlist-grid-loom', () => LoomListGridLoom],
  ['loomlist-masonry-loom', () => LoomListMasonryLoom],
  ['loomlist-chat-loom', () => LoomListChatLoom],
  ['loomlist-feed-legend', () => LoomListFeedLegend],
  ['loomlist-feed-flash', () => LoomListFeedFlash],
  ['loomlist-feed-flat', () => LoomListFeedFlat],
  ['loomlist-social-loom', () => LoomListSocialLoom],
  ['loomlist-social-legend', () => LoomListSocialLegend],
  ['loomlist-social-flash', () => LoomListSocialFlash],
  ['loomlist-social-flat', () => LoomListSocialFlat],
  ['loomlist-social-flat1', () => LoomListSocialFlat1],
  ['loomlist-check-feed', () => LoomListCheckFeed],
  ['loomlist-check-chat', () => LoomListCheckChat],
  ['loomlist-chat-legend', () => LoomListChatLegend],
  ['loomlist-chat-flash', () => LoomListChatFlash],
  ['loomlist-chat-flat', () => LoomListChatFlat],
  ['loomlist-grid-flash', () => LoomListGridFlash],
  ['loomlist-masonry-flash', () => LoomListMasonryFlash],
  ['stress-target', () => StressTarget],
]
const TAB_FLOW_SCREENS = ['profile', 'settings', 'calendar', 'onboarding', 'onboarding-detail', 'map', 'stress-mount', 'stress-target'];
const ProfileStack = makeStack(PROFILE_SCREENS.filter(([n]) => TAB_FLOW_SCREENS.includes(n)));
// A demo remounts when the theme flips: its hook-free rows read the palette when they render.
const keyed = (get: () => React.ComponentType<any>) => {
  let Themed: React.ComponentType<any> | undefined;
  return () =>
    (Themed ??= function Themed(props: any) {
      const C = get();
      const theme = useSession(s => s.theme);
      return <C key={theme} {...props} />;
    });
};
const DEMO_SCREENS = PROFILE_SCREENS.filter(([n]) => !TAB_FLOW_SCREENS.includes(n)).map(([n, get]) => [n, keyed(get)] as [string, () => React.ComponentType<any>]);


const Tab = createBottomTabNavigator();
const tabIcon = (name: IconName) => ({color}: {color: string}) => <Icon name={name} size={22} color={color} />;
function Tabs() {
  const {colors} = useTheme();
  return (
    <Tab.Navigator
      screenOptions={{
        headerShown: false,
        tabBarStyle: {backgroundColor: colors.bg, borderTopColor: colors.border},
        tabBarActiveTintColor: colors.primary,
        tabBarInactiveTintColor: colors.sub,
        tabBarLabelStyle: {fontSize: 11, fontWeight: '600'},
        lazy: true,
      }}>
      <Tab.Screen name="FeedTab" component={FeedStack} options={{title: 'Feed', tabBarIcon: tabIcon('home'), tabBarButtonTestID: 'tab-feed'}} />
      <Tab.Screen name="ChatsTab" component={ChatsStack} options={{title: 'Chats', tabBarIcon: tabIcon('chat'), tabBarButtonTestID: 'tab-chats'}} />
      <Tab.Screen name="ShopTab" component={ShopStack} options={{title: 'Shop', tabBarIcon: tabIcon('bag'), tabBarButtonTestID: 'tab-shop'}} />
      <Tab.Screen name="NotesTab" component={NotesStack} options={{title: 'Notes', tabBarIcon: tabIcon('note'), tabBarButtonTestID: 'tab-notes'}} />
      <Tab.Screen name="ProfileTab" component={ProfileStack} options={{title: 'Profile', tabBarIcon: tabIcon('user'), tabBarButtonTestID: 'tab-profile'}} />
    </Tab.Navigator>
  );
}

// ---- the sidebar: three panes, the hidden ones `display: none` (the Notesnook sidebar pattern) -----

const PANES = ['Screens', 'Notebooks', 'Tags'];
const NOTEBOOKS = Array.from({length: 120}, (_, i) => ({id: String(i), title: `Notebook ${i + 1}`}));
const TAGS = Array.from({length: 150}, (_, i) => ({id: String(i), title: `#tag-${i + 1}`}));

function Sidebar({navigation}: DrawerContentComponentProps) {
  const {colors} = useTheme();
  const [pane, setPane] = useState(0);
  const [width, setWidth] = useState(0);
  const x = useSharedValue(0);
  const bar = useAnimatedStyle(() => ({transform: [{translateX: (x.value * width) / PANES.length}]}));
  const select = (i: number) => {
    setPane(i);
    x.value = withTiming(i, {duration: 160});
  };
  const row = ({item}: {item: {id: string; title: string}}) => (
    <View style={styles.sideRow}>
      <Text style={{color: colors.text}}>{item.title}</Text>
    </View>
  );
  return (
    <View style={{flex: 1, backgroundColor: colors.card, paddingTop: 48}}>
      <Title style={{padding: 16, fontSize: 22}}>Loom Bench</Title>
      <View style={styles.sideTabs} onLayout={e => setWidth(e.nativeEvent.layout.width)}>
        {PANES.map((p, i) => (
          <Pressable key={p} testID={`side-tab-${i}`} onPress={() => select(i)} style={styles.sideTab}>
            <Text style={{color: pane === i ? colors.primary : colors.sub, fontWeight: '600'}}>{p}</Text>
          </Pressable>
        ))}
        <Animated.View style={[styles.sideIndicator, {width: width / PANES.length, backgroundColor: colors.primary}, bar]} />
      </View>
      <View style={[{flex: 1}, pane !== 0 && {display: 'none'}]}>
        <FlatList
          data={SCREEN_IDS}
          keyExtractor={id => id}
          ItemSeparatorComponent={Separator}
          renderItem={({item}) => (
            <Pressable
              testID={`drawer-link-${item}`}
              style={styles.sideRow}
              onPress={() => {
                goToScreen(item);
                navigation.closeDrawer();
              }}>
              <Text style={{color: colors.text, fontSize: 16}}>{screenTitle(item)}</Text>
            </Pressable>
          )}
        />
      </View>
      <View style={[{flex: 1}, pane !== 1 && {display: 'none'}]}>
        <FlatList data={NOTEBOOKS} keyExtractor={n => n.id} renderItem={row} />
      </View>
      <View style={[{flex: 1}, pane !== 2 && {display: 'none'}]}>
        <FlatList data={TAGS} keyExtractor={n => n.id} renderItem={row} ListFooterComponent={<Sub style={{padding: 12}}>{TAGS.length} tags</Sub>} />
      </View>
    </View>
  );
}

function RootStack() {
  const {colors} = useTheme();
  return (
    <Stack.Navigator initialRouteName="Explore">
      <Stack.Screen name="Explore" component={Explore} options={{headerShown: false}} />
      <Stack.Screen name="Tabs" component={Tabs} options={{headerShown: false}} />
      {DEMO_SCREENS.map(([name, component]) => (
        <Stack.Screen
          key={name}
          name={name}
          getComponent={component}
          options={{
            title: screenTitle(name),
            headerStyle: {backgroundColor: colors.bg},
            headerShadowVisible: false,
            headerTintColor: colors.text,
            headerBackButtonDisplayMode: 'minimal',
            headerLeft: ({canGoBack}: {canGoBack?: boolean}) =>
              canGoBack ? undefined : (
                <Pressable testID="back-to-explore" hitSlop={10} onPress={() => navigationRef.navigate('Root', {screen: 'Explore'})} style={{paddingRight: 12}}>
                  <Icon name="chevron" size={22} color={colors.text} style={{transform: [{scaleX: -1}]}} />
                </Pressable>
              ),
            headerRight: () => <HeaderRight explore={false} />,
            contentStyle: {backgroundColor: colors.bg},
          }}
        />
      ))}
    </Stack.Navigator>
  );
}

const Drawer = createDrawerNavigator();
export function RootNavigator() {
  return (
    <Drawer.Navigator drawerContent={p => <Sidebar {...p} />} screenOptions={{headerShown: false, drawerType: 'front', swipeEnabled: false}}>
      <Drawer.Screen name="Root" component={RootStack} />
    </Drawer.Navigator>
  );
}

const styles = StyleSheet.create({
  sideTabs: {flexDirection: 'row'},
  sideTab: {flex: 1, alignItems: 'center', paddingVertical: 10},
  sideIndicator: {position: 'absolute', bottom: 0, height: 2},
  sideRow: {paddingHorizontal: 16, paddingVertical: 12},
});
