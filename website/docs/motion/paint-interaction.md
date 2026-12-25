---
aside: false
---

# Making paint move

A drawing can move by itself, follow your finger, react to taps or tilt with the phone. None of it needs
your component to re-render, so it stays smooth even when your JavaScript is busy.

## Native values

A normal number is fixed the moment you write it. A **native value** (a "moving number", in plain words) is a
number that changes on its own, every frame. You can use one anywhere a number or a color goes inside a
drawing. The simplest is `clock`, the seconds since the view first drew:

```tsx
import {View} from 'react-native';
import {circle, clock, paint} from '@react-native-loom/paint';

const bouncing = paint(() => [
  circle({x: clock.loop(2000).lerp(30, 270), y: 60, radius: 20, fill: '#ef476f'}),
]);

export const Bounce = () => <View style={{width: 300, height: 120}} paint={bouncing} />;
```

Read it from left to right: `clock.loop(2000)` goes from 0 to 1 every 2000 milliseconds, and
`.lerp(30, 270)` turns that into a position between 30 and 270. So the circle slides across and starts
over.

You cannot use `+` or `*` on a native value, so it has methods instead:

- **Math:** `add`, `sub`, `mul`, `div`, `min`, `max`, `clamp(low, high)` and `mod`. For example,
  `w.div(2)` is half the width.
- **Map one range to another:** `interpolate([0, 1], [0, 100])`.
- **Choose:** `select(a, b)` gives `a` while the number is true (not 0) and `b` otherwise. It works on two numbers or two colors.
- **Smooth:** `timing({duration})` and `spring()` ease a number toward a new value instead of jumping.
- **Time helpers:** `loop(ms)` repeats every `ms` milliseconds, `progress(ms)` goes from 0 to 1 over `ms`,
  `lerp(a, b)` turns a fraction from 0 to 1 into a value between `a` and `b`, and `fade(n)` turns a fraction into a value that starts at `n` and falls to 0, which is handy for fading something out.

`w` and `h` in `paint(({w, h}) => ...)` are native values too: they hold the view's size and follow it
when it changes. Use `w.div(2)`, not `w / 2`.

A [Loom signal](/docs/state/) works the same way: put it in a drawing and the drawing follows it.

## Wobble: `noise`

`noise(x, y?)` gives a smooth random number between -1 and 1. Feed it the clock and you get a wobble, a
flicker or a floating particle:

```tsx
import {noise} from 'react-native-loom';
import {circle, clock, paint} from '@react-native-loom/paint';

paint(() => [
  circle({x: noise(clock.mul(0.8)).mul(40).add(150), y: 60, radius: 14, fill: '#06d6a0'}),
]);
```

Give it a second number to walk through a field of noise.

## Follow the finger: `useGestureSource`

A drawing follows the finger through Loom's own [gesture and pan sources](/docs/motion/gestures). Give the view a
source as `onTouchStart` and read its values in the drawing:

- `useGestureSource()`: `focalX` and `focalY` are where the finger is in the view, and `pressed` is 1 while it is
  down. After the finger lifts, `focalX` and `focalY` stay where it was, so a shape can fade out in place.
- `usePanSource()`: `x` and `y` are how far a drag has moved, and `vx` and `vy` how fast, in points per second.

`pan.with(gesture)` gives a view both.

```tsx
import {View} from 'react-native';
import {useGestureSource} from 'react-native-loom';
import {circle, paint} from '@react-native-loom/paint';

export function Spotlight() {
  const gesture = useGestureSource();
  const light = paint(() => [
    circle({x: gesture.focalX, y: gesture.focalY, radius: gesture.pressed.mul(60), fill: 'rgba(255,255,255,0.5)'}),
  ]);
  return <View onTouchStart={gesture} style={{width: 300, height: 300, backgroundColor: '#222'}} paint={light} />;
}
```

## Ripples and trails: `taps` and `trail`

These are lists of recent touches on the view that holds the drawing, newest first. `taps` has one entry per touch down
(the last 8). `trail` holds the finger's recent positions (the last 48). Use `each(list, build)` to draw one shape per
entry. Each entry has `x`, `y`, `age` (seconds), `index` and `count`. The touch is only observed: the view's children
and its touch handlers keep working.

An entry leaves the list after one second. Call `.life(ms)` to change that and `.max(n)` to limit how many
are drawn.

```tsx
import {View} from 'react-native';
import {above, circle, color, each, paint, taps} from '@react-native-loom/paint';

export function Ripple() {
  const art = paint(() => [
    above([
      each(taps.life(700), tap =>
        circle({
          x: tap.x,
          y: tap.y,
          radius: tap.age.progress(700).lerp(0, 120),
          fill: color('#61dafb').alpha(tap.age.progress(700).fade(0.35)),
        }),
      ),
    ]),
  ]);
  return <View style={{width: 300, height: 200, backgroundColor: '#111'}} paint={art} />;
}
```

Each tap draws a circle that grows from 0 to 120 points over 0.7 seconds while it fades out.

## Press a shape

Any shape or group takes `onPress`, `onPressIn` and `onPressOut`, so you can build buttons and hit areas
inside a drawing. They receive `{x, y}`, the point inside the view.

```tsx
import {circle, group, paint, roundRect} from '@react-native-loom/paint';

paint(() => [
  circle({x: 70, y: 70, radius: 40, fill: '#f5a623', onPress: () => console.log('open')}),
  group({translate: [150, 200], onPress: () => console.log('card')}, [
    roundRect({x: -80, y: -30, w: 160, h: 60, radius: 12, fill: '#4a90e2'}),
    circle({radius: 18, fill: '#fff', onPress: () => console.log('dot')}),
  ]),
]);
```

- `onPressIn` runs when the finger goes down on the shape. `onPress` runs when it lifts on the same shape.
  `onPressOut` runs when it lifts anywhere, or the touch is cancelled.
- The top shape under the finger that has a handler gets the press. A shape with no handler lets the
  press through to the shapes below it.
- A filled shape is pressed anywhere inside it. A line, or a shape with no fill, is pressed within its
  stroke width (at least 6 points).
- It follows the drawing as it is right now, so a shape that is moving is pressed where you see it.

## Tilt and shake: `useMotionSource`

The phone's motion sensors, as native values, from the `@react-native-loom/motion` package:

```bash
npm install @react-native-loom/motion
```

- `gravity.x`, `gravity.y`, `gravity.z`: which way is down, in g. Holding the phone upright in portrait
  gives `y = -1`, lying face up gives `z = -1`, and tilting it to the right makes `x` positive.
- `rotation.x`, `rotation.y`, `rotation.z`: how fast the phone is turning, in radians per second.
- `shake`: 0 at rest, above 1 for a hard shake, and it falls back within a second.

```tsx
import {View} from 'react-native';
import {useMotionSource} from '@react-native-loom/motion';
import {circle, paint} from '@react-native-loom/paint';

export function Level() {
  const motion = useMotionSource();
  const level = paint(({w, h}) => [
    circle({x: w.div(2).add(motion.gravity.x.mul(w.div(2.4))), y: h.div(2), radius: 14, fill: '#ef476f'}),
  ]);
  return <View style={{width: 300, height: 100}} paint={level} />;
}
```

The sensors run only while a style, a watch or a `paint` reads them, on iOS and Android alike. The axes belong to the device and do not
turn with the screen's orientation. A device without the sensor reads 0.

## With Reanimated and Gesture Handler

A view with `paint` is a normal view, so it can be an `Animated.View` and sit in a `GestureDetector`.
Reanimated's size, opacity and transform animations move the drawing with the view, and `taps`, `trail` and pressed shapes
keep working while a gesture runs.

A Reanimated shared value goes in a drawing through [`fromShared`](/docs/motion/reanimated#shared-values-in-loom-styles):

```tsx
import {fromShared} from 'react-native-loom/reanimated';

const progress = useSharedValue(0); // moved by a gesture, withSpring...
const p = fromShared(progress);
const dial = paint(({w, h}) => [circle({x: w.div(2), y: h.div(2), radius: p.mul(40), fill: '#ef476f'})]);
```
