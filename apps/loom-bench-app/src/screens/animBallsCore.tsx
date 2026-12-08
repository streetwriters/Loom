// anim-balls-core: the same 300 circles as anim-balls, animated with React Native's own Animated and the native driver.
// Each circle runs two looping linear timings (one per axis), so no JavaScript runs per frame.
import React, {memo, useEffect, useRef} from 'react';
import {Animated, Easing} from 'react-native';
import {useScreenReady} from '../components/common';
import {type Ball, BallsScreen, COUNT, ballStyles, useArena} from './ballsShared';

/** Moves `value` (0..1) from `p0` in the direction of `speed` and bounces between the ends forever. */
function axisLoop(value: Animated.Value, p0: number, speed: number) {
  const full = 1000 / Math.abs(speed);
  const toEnd = speed > 0 ? 1 : 0;
  const toStart = 1 - toEnd;
  const timing = (toValue: number, duration: number) =>
    Animated.timing(value, {toValue, duration, easing: Easing.linear, useNativeDriver: true});
  return Animated.sequence([
    timing(toEnd, (speed > 0 ? 1 - p0 : p0) * full),
    Animated.loop(Animated.sequence([timing(toStart, full), timing(toEnd, full)])),
  ]);
}

const BallView = memo(function BallView({ball, width, height}: {ball: Ball; width: number; height: number}) {
  const x = useRef(new Animated.Value(ball.x)).current;
  const y = useRef(new Animated.Value(ball.y)).current;
  useEffect(() => {
    const ax = axisLoop(x, ball.x, ball.vx);
    const ay = axisLoop(y, ball.y, ball.vy);
    ax.start();
    ay.start();
    return () => {
      ax.stop();
      ay.stop();
    };
  }, [x, y, ball]);
  return (
    <Animated.View
      style={[
        ballStyles.ball,
        {width: ball.size, height: ball.size, borderRadius: ball.size / 2, backgroundColor: ball.color},
        {
          transform: [
            {translateX: x.interpolate({inputRange: [0, 1], outputRange: [0, width - ball.size]})},
            {translateY: y.interpolate({inputRange: [0, 1], outputRange: [0, height - ball.size]})},
          ],
        },
      ]}
    />
  );
});

export function AnimBallsCoreScreen() {
  useScreenReady('anim-balls-core', true);
  const arena = useArena();
  return (
    <BallsScreen caption={`React Native Animated, ${COUNT} bouncing circles`} arena={arena}>
      {arena.balls.map((ball, i) => (
        <BallView key={i} ball={ball} width={arena.width} height={arena.height} />
      ))}
    </BallsScreen>
  );
}
