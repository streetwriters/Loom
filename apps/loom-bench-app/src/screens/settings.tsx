import React, {createContext, useContext, useEffect, useMemo, useState} from 'react';
import {Platform, Pressable, ScrollView, StyleSheet, Switch, Text, View} from 'react-native';
import Slider from '@react-native-community/slider';
import DateTimePicker, {DateTimePickerAndroid} from '@react-native-community/datetimepicker';
import {createMaterialTopTabNavigator} from '@react-navigation/material-top-tabs';
import Animated, {Extrapolation, interpolate, useAnimatedScrollHandler, useAnimatedStyle, useSharedValue} from 'react-native-reanimated';
import {useInfiniteQuery, useQuery} from '@tanstack/react-query';
import {api, type Page, type Post} from '../api';
import {PostCard} from '../components/PostCard';
import {Avatar, Body, ReadyMark, RemoteImage, Screen, Separator, Sub, Title, useReadyAfter, useScreenReady} from '../components/common';
import {registerController} from '../bench/bridge';
import {emit} from '../bench/events';
import {useSession} from '../store';
import {useTheme} from '../theme';

const SECTIONS = ['Account', 'Notifications', 'Privacy', 'Appearance', 'Storage', 'About'];

function SwitchRow({id, label, testID}: {id: string; label: string; testID?: string}) {
  const {colors} = useTheme();
  const value = useSession(s => !!s.settings[id]);
  const set = useSession(s => s.setSetting);
  return (
    <View style={[styles.row, {backgroundColor: colors.card}]}>
      <Text style={{color: colors.text, fontSize: 16}}>{label}</Text>
      <Switch testID={testID} value={value} onValueChange={v => set(id, v)} />
    </View>
  );
}

function SliderRow({id, label}: {id: string; label: string}) {
  const {colors} = useTheme();
  const value = useSession(s => Number(s.settings[id] ?? 0.5));
  const set = useSession(s => s.setSetting);
  return (
    <View style={[styles.row, {backgroundColor: colors.card}]}>
      <Text style={{color: colors.text, fontSize: 16, width: 110}}>{label}</Text>
      <Slider style={{flex: 1, height: 40}} value={value} onSlidingComplete={v => set(id, v)} minimumTrackTintColor={colors.primary} />
    </View>
  );
}

function DateRow({label}: {label: string}) {
  const {colors} = useTheme();
  const [date, setDate] = useState(new Date(1_760_000_000_000));
  return (
    <View style={[styles.row, {backgroundColor: colors.card}]}>
      <Text style={{color: colors.text, fontSize: 16}}>{label}</Text>
      {Platform.OS === 'ios' ? (
        <DateTimePicker value={date} mode="date" display="compact" onChange={(_, d) => d && setDate(d)} />
      ) : (
        <Pressable onPress={() => DateTimePickerAndroid.open({value: date, onChange: (_, d) => d && setDate(d)})}>
          <Text style={{color: colors.primary}}>{date.toDateString()}</Text>
        </Pressable>
      )}
    </View>
  );
}

export function Settings() {
  const {colors} = useTheme();
  const theme = useSession(s => s.theme);
  const setTheme = useSession(s => s.setTheme);
  const hit = useReadyAfter('settings', 2);
  const rows = useMemo(() => {
    const out: {key: string; kind: 'header' | 'switch' | 'slider' | 'date'; label: string}[] = [];
    SECTIONS.forEach((s, si) => {
      out.push({key: `h${si}`, kind: 'header', label: s});
      for (let i = 0; i < 13; i++) {
        const kind = i % 5 === 4 ? 'slider' : i % 7 === 6 ? 'date' : 'switch';
        out.push({key: `${si}-${i}`, kind, label: `${s} option ${i + 1}`});
      }
    });
    return out;
  }, []);
  useEffect(() => registerController('theme', {toggle: () => setTheme(useSession.getState().theme === 'dark' ? 'light' : 'dark')}), [setTheme]);
  useEffect(() => emit(`theme:${theme}`), [theme]);
  return (
    <Screen>
      <ScrollView testID="settings-scroll" nativeID="bench-list" contentInsetAdjustmentBehavior="automatic">
        <View onLayout={hit} style={[styles.row, {backgroundColor: colors.card}]}>
          <Text style={{color: colors.text, fontSize: 16, fontWeight: '600'}}>Dark mode</Text>
          <Switch testID="dark-switch" value={theme === 'dark'} onValueChange={v => setTheme(v ? 'dark' : 'light')} />
        </View>
        {rows.map((r, i) =>
          r.kind === 'header' ? (
            <Text key={r.key} onLayout={i < 12 ? hit : undefined} style={[styles.header, {color: colors.sub}]}>
              {r.label.toUpperCase()}
            </Text>
          ) : r.kind === 'switch' ? (
            <SwitchRow key={r.key} id={r.key} label={r.label} />
          ) : r.kind === 'slider' ? (
            <SliderRow key={r.key} id={r.key} label={r.label} />
          ) : (
            <DateRow key={r.key} label={r.label} />
          ),
        )}
      </ScrollView>
      <ReadyMark id="settings" />
    </Screen>
  );
}

// ---- profile -------------------------------------------------------------------------------------

const ScrollCtx = createContext<{y: {value: number}}>({y: {value: 0}});
const Top = createMaterialTopTabNavigator();

function useTabScroll() {
  const {y} = useContext(ScrollCtx);
  return useAnimatedScrollHandler(e => {
    'worklet';
    y.value = e.contentOffset.y;
  });
}

function PostsTab() {
  const handler = useTabScroll();
  const q = useInfiniteQuery({
    queryKey: ['feed'],
    initialPageParam: '0',
    queryFn: ({pageParam}) => api<Page<Post>>(`/feed?limit=20&cursor=${pageParam}`),
    getNextPageParam: l => l.nextCursor,
  });
  const posts = q.data?.pages.flatMap(p => p.items) ?? [];
  return <Animated.FlatList testID="profile-posts" data={posts} onScroll={handler} scrollEventThrottle={16} keyExtractor={(p: Post) => String(p.id)} renderItem={({item}: {item: Post}) => <PostCard post={item} />} onEndReached={() => q.fetchNextPage()} />;
}

function MediaTab() {
  const handler = useTabScroll();
  const q = useQuery({queryKey: ['user-media'], queryFn: () => api<Page<{id: number; url: string; ratio: number}>>('/users/1/media?limit=60')});
  return (
    <Animated.FlatList
      testID="profile-media"
      data={q.data?.items ?? []}
      numColumns={3}
      onScroll={handler}
      scrollEventThrottle={16}
      keyExtractor={(m: any) => String(m.id)}
      renderItem={({item}: any) => <RemoteImage url={item.url} size={256} style={{flex: 1 / 3, aspectRatio: 1, margin: 1}} />}
    />
  );
}

function LikesTab() {
  const handler = useTabScroll();
  const q = useQuery({queryKey: ['notifications'], queryFn: () => api<Page<any>>('/notifications?limit=30')});
  return (
    <Animated.FlatList
      testID="profile-likes"
      data={q.data?.items ?? []}
      onScroll={handler}
      scrollEventThrottle={16}
      ItemSeparatorComponent={Separator}
      keyExtractor={(n: any) => String(n.id)}
      renderItem={({item}: any) => (
        <View style={{flexDirection: 'row', padding: 12, gap: 10}}>
          <Avatar url={item.user.avatar} size={36} />
          <View style={{flex: 1}}>
            <Title style={{fontSize: 14}}>{item.user.name}</Title>
            <Body lines={2}>{item.text}</Body>
          </View>
        </View>
      )}
    />
  );
}

export function Profile() {
  const {colors} = useTheme();
  const user = useQuery({queryKey: ['me'], queryFn: () => api<any>('/me')});
  const y = useSharedValue(0);
  const ctx = useMemo(() => ({y}), [y]);
  const [laidOut, setLaidOut] = useState(false);
  useScreenReady('profile', laidOut && !!user.data);
  const header = useAnimatedStyle(() => ({height: interpolate(y.value, [0, 160], [230, 76], Extrapolation.CLAMP)}));
  const bio = useAnimatedStyle(() => ({opacity: interpolate(y.value, [0, 100], [1, 0], Extrapolation.CLAMP)}));
  return (
    <Screen>
      <ScrollCtx.Provider value={ctx}>
        <Animated.View style={[styles.profileHeader, {backgroundColor: colors.card}, header]} onLayout={() => setLaidOut(true)} testID="profile-header">
          <View style={{flexDirection: 'row', alignItems: 'center', gap: 12}}>
            {user.data ? <Avatar url={user.data.avatar} size={56} /> : null}
            <View>
              <Title style={{fontSize: 20}}>{user.data?.name}</Title>
              <Sub>{user.data?.handle}</Sub>
            </View>
          </View>
          <Animated.View style={bio}>
            <Body lines={3}>{user.data?.bio}</Body>
          </Animated.View>
        </Animated.View>
        <Top.Navigator screenOptions={{tabBarStyle: {backgroundColor: colors.card}, tabBarLabelStyle: {color: colors.text, fontWeight: '600'}}}>
          <Top.Screen name="Posts" component={PostsTab} />
          <Top.Screen name="Media" component={MediaTab} />
          <Top.Screen name="Likes" component={LikesTab} />
        </Top.Navigator>
      </ScrollCtx.Provider>
      <ReadyMark id="profile" />
    </Screen>
  );
}

const styles = StyleSheet.create({
  row: {flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', paddingHorizontal: 16, paddingVertical: 10, minHeight: 52, borderBottomWidth: StyleSheet.hairlineWidth, borderColor: '#8884'},
  header: {paddingHorizontal: 16, paddingTop: 20, paddingBottom: 6, fontSize: 12, fontWeight: '600'},
  profileHeader: {padding: 16, overflow: 'hidden', justifyContent: 'space-between'},
});
