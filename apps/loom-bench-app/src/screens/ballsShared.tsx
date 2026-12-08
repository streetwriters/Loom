// Shared by the bouncing-circles screens (anim-balls with Reanimated, anim-balls-core with React Native's Animated):
// the same 300 circles in the same box. The screens draw nothing else, so the bench measures their frame rate and
// CPU from outside (the suites balls-reanimated and balls-core).
import React, {useMemo} from 'react';
import {StyleSheet, Text, View, useWindowDimensions} from 'react-native';

export const COUNT = 300;
const COLORS = ['#e5195f', '#8b3fd9', '#14b8a6', '#f5c518', '#ec4899', '#22c55e'];

export type Ball = {x: number; y: number; vx: number; vy: number; size: number; color: string};

/** Position (0..1) and speed (fractions of the box per second, either direction) of every circle. */
function makeBalls(): Ball[] {
  let seed = 7;
  const random = () => {
    seed = (seed * 1103515245 + 12345) & 0x7fffffff;
    return seed / 0x7fffffff;
  };
  return Array.from({length: COUNT}, (_, i) => ({
    x: random(),
    y: random(),
    vx: (0.04 + random() * 0.14) * (random() < 0.5 ? -1 : 1),
    vy: (0.04 + random() * 0.14) * (random() < 0.5 ? -1 : 1),
    size: 12 + Math.floor(random() * 11),
    color: COLORS[i % COLORS.length],
  }));
}

export function useArena() {
  const {width, height} = useWindowDimensions();
  const balls = useMemo(makeBalls, []);
  return {balls, width: width - 24, height: Math.max(200, height - 220)};
}

export function BallsScreen({caption, arena, children}: {caption: string; arena: {width: number; height: number}; children: React.ReactNode}) {
  return (
    <View style={styles.root}>
      <Text style={styles.caption}>{caption}</Text>
      <View style={[styles.arena, {width: arena.width, height: arena.height}]}>{children}</View>
    </View>
  );
}

export const ballStyles = StyleSheet.create({
  ball: {position: 'absolute', left: 0, top: 0, opacity: 0.8},
});

const styles = StyleSheet.create({
  root: {flex: 1, backgroundColor: '#ffffff', alignItems: 'center', paddingTop: 8},
  caption: {alignSelf: 'flex-start', marginLeft: 14, marginVertical: 10, fontSize: 14, fontWeight: '600', color: '#3c3c43'},
  arena: {backgroundColor: '#fafafa', borderRadius: 12, borderWidth: 1, borderColor: '#e5e7eb', overflow: 'hidden'},
});
