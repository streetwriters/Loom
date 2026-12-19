# Reanimated on Loom

## Animations

Reanimated writes animated props through React Native's shared animation backend, which Loom
implements on its own renderer: a paint-only prop (`opacity`, `transform`, colors) goes straight
to the view, and a layout prop (`width`, `top`, ...) is laid out by Loom and mounted in the same
frame. Nothing is committed to a tree for an animation frame.

<LoomDiagram name="animprops" />

Reanimated hands each frame's styles over as JavaScript objects. Loom reads them straight into its
typed props, with no `folly::dynamic` in between, and remembers each view's node between frames.
Then the frame takes the same path as `Animated`'s: paint-only writes reach the views in one call
to the platform.

Most of what remains is Reanimated's own worklets, which run the same on both renderers. The rest is reading the style objects from JavaScript. Every read is a call into the JS engine, and
Reanimated's worklet runtime takes a lock on each call, so the cost grows with the number of
animated props, not the number of frames Loom paints.

Until the frame is folded into the renderer's props, the lane keeps the paint values as a
replayable overlay. Writes to a text node leave the lane and take the ordinary per-call path.

Reanimated chooses that path at build time through two static feature flags. Loom's build
integration sets them for Reanimated's native build on both platforms, whatever the app
configures:

- `USE_ANIMATION_BACKEND` is `true`.
- `FORCE_REACT_RENDER_FOR_SETTLED_ANIMATIONS` is `false`.

Other static flags are the app's own (`reanimated.staticFeatureFlags` in `package.json`).

CSS transitions and animations are computed in Reanimated's operations loop, which asks the
platform for its frames. With the backend on, only the backend applies them, so the adapter starts
the backend whenever the loop asks for a frame, whether JavaScript or a pseudo selector started
the transition.

A transition starts in the render that changes the style, before React commits it. On Fabric,
Reanimated's commit hook merges the values the view must show into that commit. Loom applies
React's commits itself, so the adapter hands those values to Loom
(`loomStageCommitAnimationProps`), and the surface's next commit puts them over React's values for
the views it updates, whichever path the commit takes. Otherwise the commit's frame would show
React's new value before the transition's first frame.

`measure`, `scrollTo` and reading a view's layout from a worklet read Loom's tree through the
same `UIManager` calls Reanimated makes on Fabric.

## Layout animations

On Fabric, Reanimated runs layout animations by rewriting every mount transaction of a surface,
and to do that it keeps its own copy of every view on the surface. Loom has no shadow tree and
no mutation stream for it to rewrite, and producing them for Reanimated would add their cost to
every commit of every app that installs Reanimated.

Instead, Loom builds a small adapter into the app when a supported Reanimated is installed
(`packages/react-native-loom/adapters/reanimated`). It receives each of Loom's mount batches
before the platform applies it and follows only the views of Animated components; every other
view costs one lookup per mount operation that names it. The animations themselves are still
Reanimated's own: the adapter starts them through Reanimated's code, which runs the configured
worklet on the UI runtime, and mounts each frame's values.

<LoomDiagram name="layoutanim" />

Exits follow Reanimated's rule. An exiting view keeps its subtree mounted. A removed ancestor of
exiting views stays until the last of them ends, and its other children are removed at once.
Siblings inserted or removed while views exit keep their order.

The adapter is automatic:

- **iOS:** the `RNReanimated` pod leaves out one source file (`ReanimatedModuleProxy.cpp`), and
  `pod install` adds the adapter and the replacement for that file to the same pod, so it builds
  with static libraries and with dynamic frameworks (`use_frameworks!`).
- **Android:** Reanimated's own CMake build runs unchanged; the adapter's sources take that
  file's place in `libreanimated`.

`node_modules` is never modified. The replacement file is Reanimated's own with a four-line
change: the layout-animations handler is created by the adapter. Another Reanimated version
builds unmodified, with a build warning; its layout animations mount without animating.

## Android build note

This applies to Reanimated 4.7.x on a React Native release newer than the ones it declares. There, the Android build compiles
against React Native's generic graphics headers instead of the Android ones React Native itself
is built with, and the two define colors with different sizes. The view props Reanimated reads
then disagree with the ones React Native wrote for every field after the first color: layout
animations only read `opacity` and are unaffected, but shared element transitions read box
shadows and border radii from the wrong place. Loom's integration compiles Reanimated against
the Android headers. Reanimated 4.8 and newer do not need it.

## What would make the adapter unnecessary

One public extension point in Reanimated: a way for the renderer to supply the per-surface
layout-animations handler, for example a factory registered through React Native's
`ContextContainer` that Reanimated uses instead of its default. The adapter's handler would then
ship as ordinary Loom code against Reanimated's public headers, and no Reanimated source file
would be replaced.
