import React, {useCallback, useEffect, useState} from 'react';
import {StyleSheet, View} from 'react-native';
import {ScreenStack, ScreenStackItem, Tabs} from 'react-native-screens';
import {SafeAreaView} from 'react-native-screens/experimental';
import {launchConfig, mark} from '../bench/probe';
import {colors} from './styles';

// Platform tabs and stack, as the Nucleus bench app has them: the open tab has its stack, the others get theirs when they are
// opened. A screen's module is loaded when it is shown.
const SCREENS: Record<string, {title: string; tab: number; load: () => React.ComponentType}> = {
  home: {title: 'Home', tab: 0, load: () => require('./feed').Home},
  feed: {title: 'Feed', tab: 0, load: () => require('./feed').Feed},
  'chat-thread': {title: 'Chat', tab: 1, load: () => require('./chat').ChatThread},
  settings: {title: 'Settings', tab: 4, load: () => require('./settings').Settings},
};
const TABS = [
  {title: 'Feed', icon: 'match_house'},
  {title: 'Chats', icon: 'match_message_circle'},
  {title: 'Shop', icon: 'match_shopping_bag'},
  {title: 'Notes', icon: 'match_file_text'},
  {title: 'Profile', icon: 'match_user'},
];
// The content ends above the tab bar.
const BOTTOM = {bottom: true};
const START = SCREENS[launchConfig.screen ?? 'home'] ?? SCREENS.home;
mark('js_module_eval_end');

function Stack({title, load}: {title: string; load?: () => React.ComponentType}) {
  const Content = load?.();
  return (
    <ScreenStack style={styles.fill}>
      <ScreenStackItem screenId="root" style={StyleSheet.absoluteFill} contentStyle={styles.fill} activityState={2} headerConfig={{title, backgroundColor: colors.surface, color: colors.text}}>
        <SafeAreaView edges={BOTTOM} style={styles.fill}>{Content ? <Content /> : <View style={styles.fill} />}</SafeAreaView>
      </ScreenStackItem>
    </ScreenStack>
  );
}

export function App() {
  const [state, setState] = useState({selectedScreenKey: String(START.tab), baseProvenance: 0});
  const [opened, setOpened] = useState([START.tab]);
  const select = useCallback((e: {nativeEvent: {selectedScreenKey: string; provenance: number}}) => {
    const {selectedScreenKey, provenance} = e.nativeEvent;
    setState({selectedScreenKey, baseProvenance: provenance});
    setOpened(o => (o.includes(Number(selectedScreenKey)) ? o : [...o, Number(selectedScreenKey)]));
  }, []);
  useEffect(() => mark('host_mounted', launchConfig.screen ?? 'home'), []);
  return (
    <Tabs.Host navStateRequest={state} onTabSelected={select}>
      {TABS.map(({title, icon}, i) => (
        <Tabs.Screen key={icon} screenKey={String(i)} title={title} android={{icon: {type: 'drawableResource', name: icon}}}>
          {opened.includes(i) ? <Stack title={i === START.tab ? START.title : title} load={i === START.tab ? START.load : undefined} /> : null}
        </Tabs.Screen>
      ))}
    </Tabs.Host>
  );
}

const styles = StyleSheet.create({fill: {flex: 1, backgroundColor: colors.background}});
