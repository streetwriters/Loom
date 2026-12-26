import React from 'react';
import {StyleSheet, View} from 'react-native';
import {LoomMark} from './components/LoomMark';
import {useApp} from './store';

// The splash screen JS keeps up until the first screen's data arrives, hidden from an effect
// (useScreenReady), the way apps that use a splash library do.
export function Splash() {
  const hidden = useApp(s => s.splashHidden);
  if (hidden) {
    return null;
  }
  return (
    <View nativeID="bench-splash" style={styles.splash} pointerEvents="auto">
      <LoomMark size={96} />
    </View>
  );
}

const styles = StyleSheet.create({
  splash: {...StyleSheet.absoluteFill, backgroundColor: '#FFFFFF', alignItems: 'center', justifyContent: 'center', zIndex: 100},
});
