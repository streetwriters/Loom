---
aside: false
---

# Reanimated

`react-native-reanimated` works on Loom with no changes to Reanimated, once the app has enabled
[Worklets Bundle Mode](#worklets-bundle-mode-is-required): animated
styles and shared values, `measure` and `scrollTo`, layout animations (`entering`, `exiting`,
`layout`), and shared element transitions.

Loom supports these Reanimated versions, each with its `react-native-worklets` version:

- Reanimated 4.7.1 with worklets 0.13.x
- Reanimated 4.8.0 and 4.8.1 with worklets 0.14.x
- Reanimated 4.9.0 with worklets 0.15.x, which also needs `react-native-gesture-handler` 3.5.2 or newer if the app has it<!--expo-->, and Expo SDK 59 or newer<!--/expo-->

A build with another Reanimated version logs a warning naming the supported ones.

## Worklets Bundle Mode is required

An app that uses Reanimated or `react-native-worklets` must enable Worklets Bundle Mode. Loom does not
turn it on for you: it changes how every worklet in the app is built, so it stays a choice of the app's
build, and Loom's builds of Reanimated and worklets assume it.

Both halves are needed. In `babel.config.js`, give the worklets plugin the option, listed last as the
plugin requires:

```js
// babel.config.js
module.exports = {
  presets: ['module:@react-native/babel-preset'],
  plugins: ['react-native-loom/babel', ['react-native-worklets/plugin', {bundleMode: true}]],
};
```

and in `metro.config.js`, wrap the config with worklets' Bundle Mode helper before `withLoom`:

```js
// metro.config.js
const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');
const {getBundleModeMetroConfig} = require('react-native-worklets/bundleMode');
const {withLoom} = require('react-native-loom/integration/metro');

const config = getBundleModeMetroConfig(mergeConfig(getDefaultConfig(__dirname), {}));
module.exports = withLoom(config, __dirname);
```

Bundle Mode needs a `react-native-worklets` version that supports it (see the versions above).

### Clean release builds

The first release bundle after a clean build needs nothing extra.

- With worklets 0.15 and newer, each worklet is an inline module that Metro resolves without a file.
- With worklets 0.14 and older, the plugin writes the worklets it finds into `react-native-worklets/.worklets/` while
  Metro transforms the app. `withLoom` creates that folder and lets a one-shot bundle read the files as they are written.

## Nothing to configure

Animated styles, `measure`, `scrollTo` and layout animations work with no setting in the app. Loom's build integration sets Reanimated's two feature flags for its native build on both platforms and adds the layout-animations adapter when a supported Reanimated is installed. How they work is in [Reanimated on Loom](/architecture/reanimated).

## Shared values in Loom styles

`fromShared` gives a shared value as a [native value](/docs/motion/native-values), so a plain view can follow it, with no
animated style and no `Animated.View`:

```tsx
import {View} from 'react-native';
import {useSharedValue, withSpring} from 'react-native-reanimated';
import {fromShared} from 'react-native-loom/reanimated';

function Card() {
  const progress = useSharedValue(0);
  const p = fromShared(progress);
  return (
    <View
      onTouchEnd={() => {
        progress.value = withSpring(1);
      }}
      style={{
        opacity: p.interpolate([0, 1], [0.4, 1]),
        transform: [{translateY: p.interpolate([0, 1], [40, 0])}],
      }}
    />
  );
}
```

The shared value stays Reanimated's: animate it with `withTiming`, `withSpring` or a gesture as usual. Loom listens to it
once on the UI thread, however many views follow it, and computes their styles natively. It suits one value that moves many
views, a [drawing](/docs/motion/paint-interaction#with-reanimated-and-gesture-handler), or a prop of a library's view.

- The shared value holds a number or a boolean, which is 0 or 1. For a color, use `interpolate` with color outputs.
- `fromShared` is a plain function. Call it in every render: the same shared value gives the same native value.
- Paint follows in the same frame as Reanimated's animated styles. A layout length (`height`, `padding`...) follows one frame
  later, like every native value, so to keep two views' sizes level, drive both the same way.
- Loom only reads the shared value. To change it, write to the shared value.
- To move between states (open and closed, pressed), let Loom run the motion: `fromShared(open).spring()` or `.timing()` takes
  one write to the shared value, and no worklet runs while it moves.
- When an animated style and a native value set the same prop of a view, the native value wins.

It needs one of the Reanimated versions above. With another one the views keep their first value, and development logs an
error.

## Loom values in worklets

`toShared` gives a [native value](/docs/motion/native-values) as a read-only shared value, so animated styles, derived values
and gesture callbacks can use a scroll offset, a pan, the keyboard or anything computed from them.

```tsx
import {ScrollView} from 'react-native';
import Animated, {useAnimatedStyle} from 'react-native-reanimated';
import {useScrollSource} from 'react-native-loom';
import {toShared} from 'react-native-loom/reanimated';

function Screen() {
  const scroll = useScrollSource();
  const y = toShared(scroll.y);
  const header = useAnimatedStyle(() => ({
    opacity: y.value > 100 ? 1 : 0,
  }));
  return (
    <>
      <Animated.View style={[{height: 60}, header]} />
      <ScrollView onScroll={scroll}>{/* ... */}</ScrollView>
    </>
  );
}
```

The animated style changes in the same frame as the scroll. A condition such as `scroll.y.isAbove(100)` gives a boolean, a
color gives a color string, and `spring` and `timing` give each value they pass.

- Prefer the native value where it can go in the style itself: `opacity: scroll.y.isAbove(100)` runs no JavaScript. With
  `toShared`, the worklets that read the value run on the UI thread each time it changes. `toShared(scroll.y.isAbove(100))`
  runs them only when the condition flips.
- `toShared` is a plain function. Call it in every render: the same native value gives the same shared value.
- The shared value is read-only. Writing to it throws.
- A worklet that reads it once, such as a gesture callback, gets the current value. For a `spring` or `timing` nothing
  follows, that is the value it moves to.
- The native value's source (a sensor, the keyboard) stays on for as long as the shared value exists.

It needs one of the Reanimated versions above. With another one the shared value stays still in worklets, and development logs
an error.

## Animated text

`<Animated.Text>{sharedValue}</Animated.Text>` and `animatedProps` with `text` on an animated
`TextInput` update on Loom as they do on Fabric. Loom writes the value to the paragraph's text or to
the input's content and measures it again, so a longer number can resize the view.

## Text in layout and shared transitions

From Reanimated 4.9, an `Animated.Text` whose font size changes under a layout transition or a shared element transition
animates its font size, line height and letter spacing with its frame. With earlier versions the frame animates and the
text takes its new size at once, as on Fabric.

## Shared element transitions

Shared element transitions are behind Reanimated's experimental static flag. Enable it in the
app's `package.json`:

```json
{
  "reanimated": {
    "staticFeatureFlags": {
      "ENABLE_SHARED_ELEMENT_TRANSITIONS": true
    }
  }
}
```

and use them as on Fabric: a `sharedTransitionTag` (and optionally a `sharedTransitionStyle`)
on Animated components, and each screen's content inside a `SharedTransitionBoundary`:

```tsx
import Animated, {SharedTransitionBoundary} from 'react-native-reanimated';

function Detail() {
  return (
    <SharedTransitionBoundary isActive>
      <Animated.Image
        sharedTransitionTag="photo"
        source={source}
        style={styles.photo}
      />
    </SharedTransitionBoundary>
  );
}
```

How they run on Loom:

- The screen on top is the newest active boundary. When a commit changes it, every shared view
  of the previous boundary whose tag is also in the new one is hidden together with its
  counterpart, and a copy of it, mounted at the root of the surface, animates from one to the
  other with Reanimated's `SharedTransition`. The target appears when the copy is removed.
- Frames are measured where the views really are. The source is measured on its mounted native
  view, so scroll offsets, native headers and a screen that the same commit removes are all
  accounted for. The target comes from Loom's layout, corrected by the offset its view had the
  last time it was on screen (a screen that comes back is still scrolled as it was). A pushed
  screen that React Native Screens moves below its header after mounting retargets the copy.
- On iOS, a pop that React Native Screens performs natively (the back button, the back swipe)
  is driven by the native transition's progress, as in Reanimated: the copy follows the
  gesture, and a cancelled gesture restores both screens. A pop started from JavaScript
  (`navigation.goBack()`), and every pop on Android, starts from the commit that removes the
  screen.

<LoomDiagram name="shared" />

`SharedTransitionBoundary` is `display: contents`, so, as on Fabric, it mounts no view of its
own and does not affect touch handling or layout.

Without the flag, none of the shared transition code is compiled in.
