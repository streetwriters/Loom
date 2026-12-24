import React, {useEffect, useMemo} from 'react';
import {Linking, StatusBar, StyleSheet} from 'react-native';
import {NavigationContainer} from '@react-navigation/native';
import {GestureHandlerRootView} from 'react-native-gesture-handler';
import {SafeAreaProvider, initialWindowMetrics} from 'react-native-safe-area-context';
import {KeyboardProvider} from 'react-native-keyboard-controller';
import {QueryClientProvider} from '@tanstack/react-query';
import {scheduleOnRN, scheduleOnUI} from 'react-native-worklets';
import {queryClient} from './src/api';
import {BenchHost} from './src/BenchHost';
import {arm, launchConfig, mark} from './src/bench/probe';
import {initialStateFor, goToScreen, navigationRef, SCREEN_TAB} from './src/nav/registry';
import {RootNavigator} from './src/nav';
import {SheetsProvider} from './src/screens/sheets';
import {Splash} from './src/Splash';
import {useApp} from './src/store';
import {LoomSnapshot} from '@react-native-loom/startup';
import {SUITES} from './src/suites/definitions';
import './src/suites/memorySuites';
import {ThemeProvider, useTheme} from './src/theme';
import {useSession} from './src/store';

// Which screen the app boots into: the deep link / launch argument, else the suite's start, else the Explore page.
function startScreen(): string {
  const wanted = launchConfig.screen ?? (launchConfig.suite ? SUITES[launchConfig.suite.replace(/^busy:/, '')]?.start : undefined);
  if (!wanted) {
    return 'explore';
  }
  return SCREEN_TAB[wanted] ? wanted : 'home';
}
const START = startScreen();
arm(START);
mark('js_module_eval_end');

function onUiRuntimeReady(n: number) {
  mark('ui_runtime_ready', String(n));
}

function Shell() {
  const {nav} = useTheme();
  const initialState = useMemo(() => initialStateFor(START), []);
  // The UI runtime is created during launch, as in apps that use worklets for gestures and
  // animations: a worklet is scheduled on it at startup and calls back to JS.
  useEffect(() => {
    scheduleOnUI(() => {
      'worklet';
      let acc = 0;
      for (let i = 0; i < 1000; i++) {
        acc += i;
      }
      scheduleOnRN(onUiRuntimeReady, acc);
    });
    const sub = Linking.addEventListener('url', ({url}) => {
      const m = url.match(/^loombench:\/\/screen\/([\w-]+)/);
      if (m) {
        goToScreen(m[1]);
      }
    });
    return () => sub.remove();
  }, []);
  return (
    <NavigationContainer ref={navigationRef} theme={nav} initialState={initialState} onReady={() => mark('nav_ready', START)}>
      <RootNavigator />
      <BenchHost initial={START} />
    </NavigationContainer>
  );
}

function StatusBarTheme() {
  const dark = useSession(s => s.theme === 'dark');
  return <StatusBar barStyle={dark ? 'light-content' : 'dark-content'} />;
}

export default function App() {
  // A replayed screen is already on display (native snapshot): the JS splash must not cover it.
  // On a miss or with snapshots off this is false and the splash behaves as before.
  const hideSplash = useApp(s => s.hideSplash);
  React.useEffect(() => {
    if (LoomSnapshot.isReplayed()) {
      hideSplash();
    }
  }, [hideSplash]);
  return (
    <GestureHandlerRootView style={styles.root}>
      {/* initialMetrics: the provider renders its children on the first render instead of after the native insets event, so a replayed snapshot can hydrate through it. */}
      <SafeAreaProvider initialMetrics={initialWindowMetrics}>
        <KeyboardProvider>
          <QueryClientProvider client={queryClient}>
            <ThemeProvider>
              <StatusBarTheme />
              <SheetsProvider>
                <Shell />
              </SheetsProvider>
              <Splash />
            </ThemeProvider>
          </QueryClientProvider>
        </KeyboardProvider>
      </SafeAreaProvider>
    </GestureHandlerRootView>
  );
}

const styles = StyleSheet.create({root: {flex: 1}});
