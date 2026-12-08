// anim-balls: 300 small circles bouncing inside a box, each with its own Reanimated animated style, all driven by one
// UI-thread frame callback. Plain Reanimated, so stock Fabric and Loom run it as is.
import React, {memo} from 'react';
import Animated, {useAnimatedStyle, useFrameCallback, useSharedValue, type SharedValue} from 'react-native-reanimated';
import {useScreenReady} from '../components/common';
import {type Ball, BallsScreen, COUNT, ballStyles, useArena} from './ballsShared';

/** 0 to 1 and back: the position of a ball that bounces off both walls. */
function bounce(p: number) {
  'worklet';
  const m = ((p % 2) + 2) % 2;
  return m <= 1 ? m : 2 - m;
}

const BallView = memo(function BallView({ball, time, width, height}: {ball: Ball; time: SharedValue<number>; width: number; height: number}) {
  const style = useAnimatedStyle(() => ({
    transform: [
      {translateX: bounce(ball.x + ball.vx * time.value) * (width - ball.size)},
      {translateY: bounce(ball.y + ball.vy * time.value) * (height - ball.size)},
    ],
  }));
  return (
    <Animated.View
      style={[ballStyles.ball, {width: ball.size, height: ball.size, borderRadius: ball.size / 2, backgroundColor: ball.color}, style]}
    />
  );
});

export function AnimBallsScreen() {
  useScreenReady('anim-balls', true);
  const arena = useArena();
  const time = useSharedValue(0);
  useFrameCallback(frame => {
    'worklet';
    time.value = frame.timestamp / 1000;
  });
  return (
    <BallsScreen caption={`Reanimated, ${COUNT} bouncing circles`} arena={arena}>
      {arena.balls.map((ball, i) => (
        <BallView key={i} ball={ball} time={time} width={arena.width} height={arena.height} />
      ))}
    </BallsScreen>
  );
}
