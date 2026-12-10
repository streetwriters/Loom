/**
 * `<LoomSnapshotSplash>`: the app's JS splash, and the animation a replayed launch plays natively.
 *
 *   <LoomSnapshotSplash play animation={LoomSnapshotSplash.presets.zoom()}>
 *     <LoomSnapshotSplash.Target id="logo"><Logo /></LoomSnapshotSplash.Target>
 *   </LoomSnapshotSplash>
 *
 * A normal launch renders the children and, once, native draws the splash: the root and every view whose
 * `nativeID` the animation names, each without the animated views inside it. With `play` the splash plays the
 * animation itself (after `hold`) and unmounts; without it the app animates the children its own way. A replayed
 * launch renders nothing: native shows those drawings over the replayed screen on its first frame and plays the
 * animation, sampled here into per-frame values, at once and before any JavaScript runs. Both launches play the
 * same samples. The splash is never part of a route snapshot.
 */
'use strict';

const React = require('react');
const View = require('../../Components/View/View').default;
const StyleSheet = require('../../StyleSheet/StyleSheet').default;
const {findNodeHandle} = require('../../ReactNative/RendererProxy');
const Animated = require('../../Animated/Animated').default;
const Easing = require('../../Animated/Easing').default;
const Snapshot = require('./LoomSnapshot');

const {createContext, useContext, useEffect, useMemo, useRef, useState} = React;

const DEFAULT_DURATION = 500;
const DEFAULT_CAPTURE_DELAY = 300;
const FRAME_MS = 1000 / 60;
const MAX_SAMPLES = 600;
const TRACKS = ['opacity', 'scale', 'translateX', 'translateY', 'rotate'];
const IDENTITY = {opacity: 1, scale: 1, translateX: 0, translateY: 0, rotate: 0};

function angle(value) {
  if (typeof value === 'number') {
    return (value * Math.PI) / 180;
  }
  if (typeof value !== 'string') {
    return 0;
  }
  const number = parseFloat(value);
  return value.endsWith('rad') ? number : (number * Math.PI) / 180;
}

/** One keyframe's values by track: flat (`scale: 2`) or Reanimated's form (`transform: [{scale: 2}]`). */
function valuesOf(frame) {
  const values = {};
  if (typeof frame.opacity === 'number') {
    values.opacity = frame.opacity;
  }
  const take = (key, value) => {
    if (key === 'scale' || key === 'translateX' || key === 'translateY') {
      if (typeof value === 'number') {
        values[key] = value;
      }
    } else if (key === 'rotate' || key === 'rotateZ') {
      values.rotate = angle(value);
    }
  };
  for (const key in frame) {
    take(key, frame[key]);
  }
  if (Array.isArray(frame.transform)) {
    for (const entry of frame.transform) {
      for (const key in entry) {
        take(key, entry[key]);
      }
    }
  }
  return values;
}

/** An easing function: a function, a Reanimated easing factory (`{factory}`), else linear. */
function easingOf(easing) {
  if (typeof easing === 'function') {
    return easing;
  }
  if (easing != null && typeof easing.factory === 'function') {
    return easing.factory();
  }
  return null;
}

/**
 * A target's keyframes as tracks of [progress, value, easing] points. A target is a Reanimated `Keyframe`
 * (its definitions, duration and delay) or `{keyframes, duration, delay}` or a plain keyframes object
 * (`{0: {...}, 100: {...}}` or `{from, to}`). An easing applies to the segment that ends at its keyframe.
 */
function targetOf(spec, fallbackDuration) {
  const reanimated = spec != null && spec.definitions != null;
  const frames = reanimated ? spec.definitions : spec.keyframes != null ? spec.keyframes : spec;
  const duration = reanimated
    ? typeof spec.durationV === 'number' && spec.durationV > 0 ? spec.durationV : fallbackDuration
    : typeof spec.duration === 'number' ? spec.duration : fallbackDuration;
  const delay = reanimated ? spec.delayV || 0 : spec.delay || 0;
  const tracks = {};
  const points = [];
  for (const key in frames) {
    const progress = key === 'from' ? 0 : key === 'to' ? 1 : parseFloat(key) / 100;
    if (!(progress >= 0 && progress <= 1) || frames[key] == null || typeof frames[key] !== 'object') {
      continue;
    }
    points.push([progress, frames[key]]);
  }
  points.sort((a, b) => a[0] - b[0]);
  for (const [progress, frame] of points) {
    const values = valuesOf(frame);
    const easing = easingOf(frame.easing);
    for (const track in values) {
      (tracks[track] || (tracks[track] = [])).push([progress, values[track], easing]);
    }
  }
  return {tracks, duration, delay};
}

function valueAt(points, progress) {
  if (points[0][0] > 0 && progress <= points[0][0]) {
    return points[0][1];
  }
  for (let i = 1; i < points.length; i++) {
    const [end, to, easing] = points[i];
    if (progress <= end) {
      const [start, from] = points[i - 1];
      const local = end > start ? (progress - start) / (end - start) : 1;
      return from + (to - from) * (easing !== null ? easing(local) : local);
    }
  }
  return points[points.length - 1][1];
}

/**
 * `{duration, samples, targets: [{id, opacity?, scale?, translateX?, translateY?, rotate?}]}`: every track sampled
 * once per frame over the whole animation (rotation in radians). Native plays the samples linearly, so any easing
 * a function can express plays as written.
 */
function sampleSplashAnimation(animation) {
  const targets = animation != null && animation.targets != null ? animation.targets : animation;
  const fallbackDuration =
    animation != null && typeof animation.duration === 'number' ? animation.duration : DEFAULT_DURATION;
  const parsed = [];
  let total = 0;
  for (const id in targets) {
    const target = targetOf(targets[id], fallbackDuration);
    parsed.push([id, target]);
    total = Math.max(total, target.delay + target.duration);
  }
  if (total <= 0 || parsed.length === 0) {
    return null;
  }
  const samples = Math.min(MAX_SAMPLES, Math.ceil(total / FRAME_MS) + 1);
  const out = [];
  for (const [id, {tracks, duration, delay}] of parsed) {
    const entry = {id};
    for (const track of TRACKS) {
      const points = tracks[track];
      if (points === undefined) {
        continue;
      }
      if (points[0][0] > 0) {
        points.unshift([0, IDENTITY[track], null]);
      }
      const values = new Array(samples);
      for (let i = 0; i < samples; i++) {
        const time = (total * i) / (samples - 1);
        const progress = Math.min(1, Math.max(0, duration > 0 ? (time - delay) / duration : 1));
        values[i] = Math.round(valueAt(points, progress) * 10000) / 10000;
      }
      entry[track] = values;
    }
    out.push(entry);
  }
  return {duration: total, samples, targets: out};
}

/** Native-driver styles that play a sampled target as `progress` goes 0..1: the same values native plays. */
function styleOf(entry, samples, progress) {
  if (entry == null) {
    return null;
  }
  const inputRange = new Array(samples);
  for (let i = 0; i < samples; i++) {
    inputRange[i] = samples > 1 ? i / (samples - 1) : 0;
  }
  const track = (values, unit) =>
    progress.interpolate({inputRange, outputRange: unit === undefined ? values : values.map(v => v + unit)});
  const style = {};
  if (entry.opacity !== undefined) {
    style.opacity = track(entry.opacity);
  }
  // Translation, rotation, then scale: the order Core Animation and Android views compose them in.
  const transform = [];
  if (entry.translateX !== undefined) {
    transform.push({translateX: track(entry.translateX)});
  }
  if (entry.translateY !== undefined) {
    transform.push({translateY: track(entry.translateY)});
  }
  if (entry.rotate !== undefined) {
    transform.push({rotate: track(entry.rotate, 'rad')});
  }
  if (entry.scale !== undefined) {
    transform.push({scale: track(entry.scale)});
  }
  if (transform.length > 0) {
    style.transform = transform;
  }
  return style;
}

const TargetContext = createContext(null);

/** A part of the splash that `animation` moves by `id` (its `nativeID`): played by `play`, drawn for a replay. */
function Target(props) {
  const styles_ = useContext(TargetContext);
  const animated = styles_ !== null ? styles_[props.id] : null;
  return React.createElement(
    Animated.View,
    {
      nativeID: props.id,
      collapsable: false,
      pointerEvents: props.pointerEvents,
      style: animated != null ? [props.style, animated] : props.style,
    },
    props.children,
  );
}

function LoomSnapshotSplash(props) {
  // Read once: a replayed launch already played the splash natively, so it never renders here.
  const [replayed] = useState(Snapshot.isReplayed);
  const [finished, setFinished] = useState(false);
  const ref = useRef(null);
  const started = useRef(false);
  const {animation, captureDelay, play, hold, onFinish} = props;
  const sampled = useMemo(() => sampleSplashAnimation(animation), []); // eslint-disable-line react-hooks/exhaustive-deps
  const progress = useMemo(() => (play ? new Animated.Value(0) : null), []); // eslint-disable-line react-hooks/exhaustive-deps
  const animated = useMemo(() => {
    if (progress === null || sampled === null) {
      return null;
    }
    const byId = {};
    for (const entry of sampled.targets) {
      byId[entry.id] = styleOf(entry, sampled.samples, progress);
    }
    return byId;
  }, [progress, sampled]);
  const capture = () => {
    const tag = ref.current != null ? findNodeHandle(ref.current) : null;
    if (typeof tag === 'number' && sampled !== null) {
      Snapshot.captureSplash(tag, sampled);
    }
  };
  const capturing = !replayed && Snapshot.isSnapshotEnabled();
  const delay = captureDelay !== undefined ? captureDelay : DEFAULT_CAPTURE_DELAY;
  useEffect(() => {
    if (replayed) {
      onFinish?.();
      return undefined;
    }
    if (!capturing) {
      return undefined;
    }
    // Drawn once, as it first shows, before it moves: `play` starts after this.
    const timer = setTimeout(capture, delay);
    return () => clearTimeout(timer);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);
  if (replayed || finished) {
    return null;
  }
  const onLayout = event => {
    props.onLayout?.(event);
    if (progress === null || started.current) {
      return;
    }
    started.current = true;
    const done = () => {
      setFinished(true);
      onFinish?.();
    };
    if (sampled === null) {
      done();
      return;
    }
    // The hold is the normal launch's: JavaScript is still loading there. A replay plays at once.
    Animated.timing(progress, {
      toValue: 1,
      duration: sampled.duration,
      delay: Math.max(hold !== undefined ? hold : 0, capturing ? delay + FRAME_MS * 2 : 0),
      easing: Easing.linear,
      useNativeDriver: true,
    }).start(done);
  };
  const style = props.style !== undefined ? [styles.splash, props.style] : styles.splash;
  return React.createElement(
    TargetContext.Provider,
    {value: animated},
    React.createElement(
      Animated.View,
      {
        ref,
        loomSplash: true,
        collapsable: false,
        pointerEvents: 'box-none',
        onLayout,
        style: animated !== null && animated.root != null ? [style, animated.root] : style,
      },
      props.children,
    ),
  );
}

LoomSnapshotSplash.Target = Target;

const styles = StyleSheet.create({
  splash: {position: 'absolute', top: 0, left: 0, right: 0, bottom: 0, zIndex: 10000, elevation: 10000},
});

const presets = require('./LoomSplashPresets');
LoomSnapshotSplash.presets = presets;

module.exports = {LoomSnapshotSplash, sampleSplashAnimation};
