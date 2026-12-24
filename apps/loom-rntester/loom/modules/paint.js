import * as React from 'react';
import {Button, ScrollView, Text, View} from 'react-native';
import {noise, useGestureSource, usePanSource, useScrollSource} from 'react-native-loom';
import {
  above,
  arc,
  bleed,
  circle,
  clock,
  color,
  each,
  group,
  line,
  linear,
  oval,
  paint,
  path,
  radial,
  rect,
  roundRect,
  size,
  svg,
  sweep,
  text,
  toImage,
  taps,
  trail,
  warp,
} from '@react-native-loom/paint';
import {useMotionSource} from '@react-native-loom/motion';

// Target: 130 examples, written: 144 (the paint and warp docs show about 60 snippets; each shape, option and effect gets its own case).
// Stock builds resolve react-native-loom to inert code: a drawing that cannot be built shows "unsupported" and the view stays plain.

const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});
const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const attempt = fn => {
  try {
    return fn();
  } catch (e) {
    return undefined;
  }
};

// A view that draws `make()` (a paint) or applies `warpOf()`, with the case's own children, and reports whether it could be built.
function Case({id, make, warpOf, width = 220, height = 140, children, style, extra, fps}) {
  const drawn = React.useMemo(() => (make ? attempt(make) : undefined), [make]);
  const bent = React.useMemo(() => (warpOf ? attempt(warpOf) : undefined), [warpOf]);
  const props = {};
  if (drawn) props.paint = drawn;
  if (bent) props.warp = bent;
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-target`} style={[{width, height, backgroundColor: '#f4f4f4'}, style]} {...props}>
        {children}
      </View>
      <T id={`${id}-status`}>{(make ? drawn : bent) ? 'drawn' : 'unsupported'}</T>
      {extra}
    </View>
  );
}
const P = (name, title, build, opts = {}) => add(name, title, () => <Case id={name} make={() => paint(build, opts.paintOptions)} {...opts} />);

// ---- shapes ---------------------------------------------------------------------------------------------------
P('shape-rect', 'rect', () => [rect({x: 20, y: 20, w: 120, h: 80, fill: '#ffd166'})]);
P('shape-rect-defaults', 'rect without x and y', () => [rect({w: 100, h: 60, fill: '#06d6a0'})]);
P('shape-rect-stroke', 'rect with a stroke only', () => [rect({x: 10, y: 10, w: 100, h: 60, stroke: {color: '#073b4c', width: 4}})]);
P('shape-round-rect', 'roundRect with one radius', () => [roundRect({x: 10, y: 10, w: 200, h: 80, radius: 16, fill: '#06d6a0'})]);
P('shape-round-rect-four', 'roundRect with four radii', () => [roundRect({x: 10, y: 10, w: 200, h: 80, radius: [0, 30, 0, 30], fill: '#8338ec'})]);
P('shape-round-rect-capped', 'roundRect radius capped at half the side', () => [roundRect({x: 10, y: 10, w: 200, h: 40, radius: 500, fill: '#ef476f'})]);
P('shape-oval', 'oval', () => [oval({x: 10, y: 10, w: 200, h: 100, fill: '#118ab2'})]);
P('shape-circle', 'circle', () => [circle({x: 110, y: 70, radius: 50, fill: '#118ab2'})]);
P('shape-circle-zero', 'circle with radius 0', () => [circle({x: 110, y: 70, radius: 0, fill: '#118ab2'})]);
P('shape-line', 'line', () => [line({x0: 10, y0: 10, x1: 200, y1: 80, stroke: {color: '#073b4c', width: 3}})]);
P('shape-line-no-stroke', 'line without a stroke draws nothing', () => [line({x0: 10, y0: 10, x1: 200, y1: 80})]);
P('shape-arc', 'arc', () => [arc({x: 110, y: 70, radius: 50, start: -90, sweep: 240, stroke: {color: '#ef476f', width: 10, cap: 'round'}})]);
P('shape-arc-pie', 'arc as a pie slice', () => [arc({x: 110, y: 70, radius: 50, start: 0, sweep: 120, center: true, fill: '#ffd166'})]);
P('shape-arc-full', 'arc sweeping 360', () => [arc({x: 110, y: 70, radius: 50, sweep: 360, stroke: {color: '#118ab2', width: 6}})]);
P('shape-path-string', 'path from an SVG string', () => [path({d: 'M 10 80 Q 60 0 110 80 T 210 80', stroke: {color: '#8338ec', width: 4}})]);
P('shape-path-segments', 'path from segments', () => [path({d: [['M', 10, 10], ['L', 100, 120], ['L', 200, 10], ['Z']], fill: '#06d6a0'})]);
P('shape-path-cubic', 'path with a cubic curve', () => [path({d: [['M', 10, 100], ['C', 60, 0, 160, 200, 210, 100]], stroke: {color: '#ef476f', width: 3}})]);
P('shape-path-arcs', 'path with arc commands', () => [path({d: 'M 20 70 A 40 40 0 1 1 100 70 A 40 40 0 1 1 20 70 Z', fill: '#ffd166'})]);
P('shape-path-evenodd', 'path rule evenodd', () => [path({d: 'M 10 10 H 110 V 110 H 10 Z M 40 40 H 80 V 80 H 40 Z', rule: 'evenodd', fill: '#118ab2'})]);
P('shape-path-nonzero', 'path rule nonzero', () => [path({d: 'M 10 10 H 110 V 110 H 10 Z M 40 40 H 80 V 80 H 40 Z', rule: 'nonzero', fill: '#118ab2'})]);
P('shape-text', 'text', () => [text({x: 110, y: 80, text: 'Score', size: 28, weight: 700, align: 'center', fill: linear([0, 0], [220, 0], [[0, '#ff5e62'], [1, '#ffd200']])})]);
for (const align of ['left', 'center', 'right']) P(`shape-text-${align}`, `text aligned ${align}`, () => [line({x0: 110, y0: 0, x1: 110, y1: 140, stroke: {color: '#aaa', width: 1}}), text({x: 110, y: 80, text: 'Aligned', size: 24, align, fill: '#222'})]);
for (const weight of [100, 400, 900]) P(`shape-text-weight-${weight}`, `text weight ${weight}`, () => [text({x: 10, y: 80, text: 'Weight', size: 32, weight, fill: '#222'})]);
P('shape-text-family', 'text with a family', () => [text({x: 10, y: 80, text: 'Courier', size: 28, family: 'Courier', fill: '#222'})]);
P('shape-text-missing-family', 'text with an uninstalled family uses the system font', () => [text({x: 10, y: 80, text: 'Fallback', size: 28, family: 'NoSuchFamilyXyz', fill: '#222'})]);
P('shape-text-stroke', 'text with an outline and a shadow', () => [text({x: 10, y: 80, text: 'Outline', size: 40, weight: 800, fill: '#fff', stroke: {color: '#222', width: 2}, shadow: {color: '#00000080', blur: 4, dy: 3}})]);
P('shape-path-trim', 'path trim', () => [path({d: 'M 10 80 Q 60 0 110 80 T 210 80', stroke: {color: '#8338ec', width: 4}, trim: [0, 0.5]})]);
P('shape-path-trim-window', 'path trim with a start', () => [path({d: 'M 10 80 Q 60 0 110 80 T 210 80', stroke: {color: '#8338ec', width: 4}, trim: [0.25, 0.75]})]);
P('shape-path-trim-moving', 'path trim following the clock', () => [path({d: 'M 10 80 Q 60 0 110 80 T 210 80', stroke: {color: '#8338ec', width: 4}, trim: [0, clock.loop(2000)]})]);
P('shape-path-dash', 'path dash', () => [path({d: 'M 10 50 L 210 50', stroke: {color: '#333', width: 2}, dash: [8, 6]})]);
P('shape-path-dots', 'path dots with round caps', () => [path({d: 'M 10 50 L 210 50', stroke: {color: '#333', width: 6, cap: 'round'}, dash: [0, 12]})]);
P('shape-path-dash-offset', 'path dashOffset marches', () => [path({d: 'M 10 50 L 210 50', stroke: {color: '#333', width: 2}, dash: [8, 6], dashOffset: clock.multiply(20)})]);
P('shape-path-trim-dash', 'path trim and dash together', () => [path({d: 'M 10 50 L 210 50', stroke: {color: '#333', width: 3}, dash: [10, 5], trim: [0, 0.6]})]);

// ---- style ----------------------------------------------------------------------------------------------------
P('style-fill-color', 'fill with a color', () => [roundRect({w: 200, h: 100, x: 10, y: 10, radius: 12, fill: 'rgba(79,124,255,0.6)'})]);
P('style-stroke-widths', 'stroke widths', () => [1, 4, 12].map((width, i) => line({x0: 10, y0: 30 + i * 40, x1: 210, y1: 30 + i * 40, stroke: {color: '#222', width}})));
for (const cap of ['butt', 'round', 'square']) P(`style-stroke-cap-${cap}`, `stroke cap ${cap}`, () => [line({x0: 30, y0: 70, x1: 190, y1: 70, stroke: {color: '#222', width: 20, cap}})]);
for (const join of ['miter', 'round', 'bevel']) P(`style-stroke-join-${join}`, `stroke join ${join}`, () => [path({d: 'M 30 110 L 110 20 L 190 110', stroke: {color: '#222', width: 16, join}})]);
P('style-stroke-gradient', 'stroke with a gradient color', () => [rect({x: 20, y: 20, w: 180, h: 100, stroke: {color: linear([0, 0], [220, 0], ['#f00', '#00f']), width: 8}})]);
P('style-shadow', 'shadow with offset', () => [bleed(30), roundRect({x: 40, y: 30, w: 140, h: 80, radius: 12, fill: '#fff', shadow: {color: '#00000060', blur: 12, dx: 4, dy: 8}})], {width: 220, height: 140});
P('style-glow', 'glow: a bright shadow with no offset and a bleed', () => [bleed(40), circle({x: 110, y: 70, radius: 30, fill: '#4f7cff', shadow: {color: '#4f7cff', blur: 28}})]);
P('style-no-bleed', 'a glow without a bleed is cut at the edge', () => [circle({x: 20, y: 70, radius: 30, fill: '#4f7cff', shadow: {color: '#4f7cff', blur: 28}})]);
P('style-opacity', 'opacity', () => [0.2, 0.6, 1].map((opacity, i) => rect({x: 10 + i * 70, y: 30, w: 60, h: 80, fill: '#d94a4a', opacity}))); 
for (const blend of ['normal', 'plus', 'screen', 'multiply']) P(`style-blend-${blend}`, `blend ${blend}`, () => [circle({x: 80, y: 70, radius: 45, fill: '#ff0000'}), circle({x: 130, y: 70, radius: 45, fill: '#0000ff', blend})]);
P('style-gradient-linear', 'linear gradient', () => [rect({w: 200, h: 100, x: 10, y: 10, fill: linear([0, 0], [200, 0], ['#ff5e62', '#ffd200'])})]);
P('style-gradient-linear-diagonal', 'linear gradient with positioned stops', () => [rect({w: 200, h: 100, x: 10, y: 10, fill: linear([0, 0], [220, 120], [[0, '#fff'], [0.7, '#4f7cff'], [1, '#000']])})]);
P('style-gradient-radial', 'radial gradient', () => [rect({w: 200, h: 120, x: 10, y: 10, fill: radial([110, 70], 80, ['#fff', '#4f7cff'])})]);
P('style-gradient-sweep', 'sweep gradient', () => [circle({x: 110, y: 70, radius: 60, fill: sweep([110, 70], ['#f00', '#ff0', '#0f0', '#0ff', '#00f', '#f0f', '#f00'])})]);
P('style-gradient-sweep-start', 'sweep gradient with a start angle', () => [circle({x: 110, y: 70, radius: 60, fill: sweep([110, 70], ['#f00', '#00f'], 90)})]);
P('style-gradient-moving', 'a gradient that follows the clock', () => [rect({w: 200, h: 100, x: 10, y: 10, fill: linear([clock.loop(2000).lerp(0, 200), 0], [clock.loop(2000).lerp(200, 400), 0], ['#f00', '#00f'])})]);
P('style-color-alpha', 'color(value).alpha', () => [rect({x: 10, y: 10, w: 200, h: 100, fill: color('#4f7cff').alpha(0.3)})]);
P('style-color-mix', 'color(value).mix', () => [rect({x: 10, y: 10, w: 200, h: 100, fill: color('#ff0000').mix('#0000ff', clock.loop(2000))})]);
P('style-numbers-native', 'native values as shape numbers', () => [circle({x: clock.loop(2000).lerp(30, 190), y: 70, radius: noise(clock).multiply(8).add(20), fill: '#4f7cff'})]);
P('style-numbers-size', 'size.w and size.h fill the view', () => [rect({w: size.w, h: size.h, fill: '#ddd'}), circle({x: size.w.multiply(0.5), y: size.h.multiply(0.5), radius: 20, fill: '#d94a4a'})]);

// ---- composition ----------------------------------------------------------------------------------------------
P('group-translate', 'group translate', () => [group({translate: [100, 70]}, [rect({x: -30, y: -20, w: 60, h: 40, fill: '#4f7cff'})])]);
P('group-rotate', 'group rotate', () => [group({translate: [110, 70], rotate: 20}, [roundRect({x: -60, y: -30, w: 120, h: 60, radius: 12, fill: '#4f7cff'}), circle({radius: 10, fill: '#fff'})])]);
P('group-scale', 'group scale', () => [group({translate: [110, 70], scale: 1.5}, [rect({x: -30, y: -20, w: 60, h: 40, fill: '#4f7cff'})])]);
P('group-scale-xy', 'group scale as a pair', () => [group({translate: [110, 70], scale: [2, 0.5]}, [rect({x: -30, y: -20, w: 60, h: 40, fill: '#4f7cff'})])]);
P('group-origin', 'group origin', () => [group({rotate: 30, origin: [20, 20]}, [rect({x: 20, y: 20, w: 80, h: 40, fill: '#4f7cff'})])]);
P('group-alpha', 'group alpha', () => [group({alpha: 0.4}, [circle({x: 80, y: 70, radius: 40, fill: '#f00'}), circle({x: 130, y: 70, radius: 40, fill: '#00f'})])]);
for (const clip of ['rect', 'roundRect', 'circle']) {
  P(`group-clip-${clip}`, `group clip ${clip}`, () => [group({clip: clip === 'rect' ? rect({x: 40, y: 20, w: 100, h: 100}) : clip === 'roundRect' ? roundRect({x: 40, y: 20, w: 100, h: 100, radius: 30}) : circle({x: 90, y: 70, radius: 50})}, [rect({w: 220, h: 140, fill: linear([0, 0], [220, 140], ['#f00', '#00f'])})])]);
}
P('group-nested', 'nested groups', () => [group({translate: [60, 70], rotate: 10}, [group({translate: [50, 0], rotate: 20}, [rect({x: -20, y: -10, w: 40, h: 20, fill: '#4f7cff'})])])]);
P('group-tilt', 'group rotateX and rotateY', () => [group({translate: [110, 70], rotateY: 50}, [roundRect({x: -60, y: -40, w: 120, h: 80, radius: 10, fill: '#ff7a59'})])]);
P('group-flip', 'group rotateY 180 turns over', () => [group({translate: [110, 70], rotateY: 180}, [text({x: 0, y: 10, text: 'Back', size: 30, align: 'center', fill: '#222'})])]);
P('group-spin', 'group spinning with the clock', () => [group({translate: [110, 70], rotateY: clock.multiply(90)}, [roundRect({x: -50, y: -30, w: 100, h: 60, radius: 10, fill: '#4f7cff'})])]);
P('bleed-one', 'bleed with one number', () => [bleed(20), circle({x: 10, y: 70, radius: 30, fill: '#4f7cff'})]);
P('bleed-four', 'bleed per side', () => [bleed(0, 30, 0, 30), circle({x: 10, y: 70, radius: 30, fill: '#4f7cff'}), circle({x: 210, y: 70, radius: 30, fill: '#d94a4a'})]);
P('bleed-max', 'bleed at its largest value, 512', () => [bleed(512), circle({x: -100, y: 70, radius: 30, fill: '#4f7cff'})]);
add('above-children', 'above draws in front of the children', () => <Case id="above-children" make={() => paint(() => [rect({w: 220, h: 140, fill: '#e0e0e0'}), above([circle({x: 110, y: 70, radius: 30, fill: '#d94a4a', opacity: 0.7})])])}><Text testID="above-children-text" style={{padding: 40, fontSize: 20}}>Child text</Text></Case>);
add('behind-children', 'paint draws behind the children by default', () => <Case id="behind-children" make={() => paint(() => [circle({x: 110, y: 70, radius: 50, fill: '#4f7cff'})])}><Text testID="behind-children-text" style={{padding: 50, fontSize: 20}}>Child text</Text></Case>);
add('paint-fps', 'paint fps option', () => <Case id="paint-fps" make={() => paint(() => [circle({x: clock.loop(4000).lerp(20, 200), y: 70, radius: 20, fill: '#4f7cff'})], {fps: 30})} />);
add('paint-list-nesting', 'a draw list accepts nested lists, false, null and undefined', () => <Case id="paint-list-nesting" make={() => paint(() => [[rect({w: 60, h: 60, fill: '#4f7cff'})], false, null, undefined, [[circle({x: 150, y: 70, radius: 30, fill: '#d94a4a'})]]])} />);
add('paint-single-item', 'paint returning one item', () => <Case id="paint-single-item" make={() => paint(({w, h}) => rect({w, h, fill: '#4f7cff'}))} />);
add('paint-size-change', 'a drawing follows the view size', () => {
  const Resize = () => {
    const [wide, setWide] = React.useState(false);
    return <Case id="paint-size-change" width={wide ? 320 : 160} height={80} make={() => paint(({w, h}) => [roundRect({w, h, radius: 12, fill: '#4f7cff'})])} extra={<Btn id="paint-size-toggle" title="Resize" onPress={() => setWide(x => !x)} />} />;
  };
  return <Resize />;
});
add('paint-on-text', 'paint on a Text', () => <Text testID="paint-on-text-target" paint={attempt(() => paint(({w, h}) => [roundRect({w, h, radius: 8, fill: '#ffe08a'})]))} style={{padding: 12, fontSize: 18}}>Painted text</Text>);
add('paint-on-scrollview', 'paint on a ScrollView stays pinned to the visible box', () => (
  <ScrollView testID="paint-on-scrollview-target" style={{height: 160}} paint={attempt(() => paint(({w, h}) => [rect({w: 6, h, x: w.subtract(6), fill: '#4f7cff'})]))}>
    {Array.from({length: 30}, (_, i) => <Text key={i} style={{padding: 10}}>row {i}</Text>)}
  </ScrollView>
));
add('paint-on-textinput', 'paint on a TextInput', () => {
  const {TextInput} = require('react-native');
  return <TextInput testID="paint-on-textinput-target" paint={attempt(() => paint(({w, h}) => [roundRect({w, h, radius: 8, stroke: {color: '#4f7cff', width: 2}})]))} placeholder="painted input" style={{padding: 10}} />;
});
add('paint-shared', 'two views draw the same paint', () => {
  const Shared = () => {
    const shared = React.useMemo(() => attempt(() => paint(({w, h}) => [roundRect({w, h, radius: 10, fill: '#4f7cff'})])), []);
    return (
      <View testID="paint-shared-root">
        <View testID="paint-shared-a" paint={shared} style={{width: 120, height: 50}} />
        <View testID="paint-shared-b" paint={shared} style={{width: 200, height: 80, marginTop: 6}} />
      </View>
    );
  };
  return <Shared />;
});
add('paint-update', 'a view changes its paint', () => {
  const Swap = () => {
    const [on, setOn] = React.useState(false);
    const a = React.useMemo(() => attempt(() => paint(() => [rect({w: 120, h: 60, fill: '#4f7cff'})])), []);
    const b = React.useMemo(() => attempt(() => paint(() => [circle({x: 60, y: 30, radius: 30, fill: '#d94a4a'})])), []);
    return (
      <View testID="paint-update-root">
        <View testID="paint-update-target" paint={on ? b : a} style={{width: 140, height: 70}} />
        <T id="paint-update-state">{on ? 'b' : 'a'}</T>
        <Btn id="paint-update-toggle" title="Swap" onPress={() => setOn(x => !x)} />
        <Btn id="paint-update-remove" title="Remove" onPress={() => setOn(x => !x)} />
      </View>
    );
  };
  return <Swap />;
});
add('paint-offscreen', 'a painted view scrolled out of sight starts again when it returns', () => (
  <ScrollView testID="paint-offscreen-scroll" style={{height: 200}}>
    <View style={{height: 160, backgroundColor: '#eee'}} />
    <View testID="paint-offscreen-target" paint={attempt(() => paint(() => [circle({x: clock.loop(2000).lerp(20, 200), y: 40, radius: 20, fill: '#4f7cff'})]))} style={{height: 80}} />
    <View style={{height: 400, backgroundColor: '#eee'}} />
  </ScrollView>
));

// ---- svg --------------------------------------------------------------------------------------------------------
const WHEEL = `<svg viewBox="0 0 100 100"><g id="wheel"><circle cx="50" cy="50" r="40" fill="none" stroke="#4f7cff" stroke-width="6"/><line x1="50" y1="50" x2="50" y2="14" stroke="#4f7cff" stroke-width="6"/></g></svg>`;
const SHAPES = `<svg viewBox="0 0 100 100"><defs><linearGradient id="lg"><stop offset="0" stop-color="#f00"/><stop offset="1" stop-color="#00f"/></linearGradient></defs><rect id="box" x="5" y="5" width="40" height="40" fill="url(#lg)"/><ellipse cx="75" cy="25" rx="20" ry="12" fill="#06d6a0"/><polygon points="10,90 40,60 70,90" fill="#ffd166"/><polyline points="60,60 80,90 95,60" fill="none" stroke="#222" stroke-width="3" stroke-dasharray="4 3"/><path id="wave" d="M 5 55 Q 25 40 45 55" fill="none" stroke="#8338ec" stroke-width="3"/><use href="#box" x="50" y="50"/></svg>`;
const sv = (name, title, source, options, size = 160) => add(name, title, () => <Case id={name} width={size} height={size} make={() => paint(() => svg(source, typeof options === 'function' ? options() : options))} />);
sv('svg-basic', 'svg fills the view', WHEEL);
sv('svg-shapes', 'svg shapes, gradients, use and dashes', SHAPES);
add('svg-box', 'svg in a box with fit contain, cover and fill', () => (
  <View testID="svg-box-root">
    {['contain', 'cover', 'fill'].map(fit => <Case key={fit} id={`svg-box-${fit}`} width={200} height={80} make={() => paint(() => svg(WHEEL, {x: 10, y: 5, w: 180, h: 70, fit}))} />)}
  </View>
));
sv('svg-color', 'svg currentColor', `<svg viewBox="0 0 10 10"><rect width="10" height="10" fill="currentColor"/></svg>`, {color: '#d94a4a'});
sv('svg-part-rotate', 'svg parts rotate', WHEEL, () => ({parts: {wheel: {rotate: clock.mul(90)}}}));
sv('svg-part-translate', 'svg parts translate', WHEEL, () => ({parts: {wheel: {translate: [10, 10]}}}));
sv('svg-part-scale', 'svg parts scale', WHEEL, () => ({parts: {wheel: {scale: 0.5}}}));
sv('svg-part-scale-pair', 'svg parts scale as a pair', WHEEL, () => ({parts: {wheel: {scale: [1, 0.5]}}}));
sv('svg-part-alpha', 'svg parts alpha', WHEEL, () => ({parts: {wheel: {alpha: 0.4}}}));
sv('svg-part-origin', 'svg parts origin', WHEEL, () => ({parts: {wheel: {rotate: 45, origin: [0, 0]}}}));
sv('svg-part-trim', 'svg parts trim', SHAPES, () => ({parts: {wave: {trim: [0, clock.loop(2400)]}}}));
sv('svg-part-dash', 'svg parts dash and dashOffset', SHAPES, () => ({parts: {wave: {dash: [4, 3], dashOffset: clock.multiply(10)}}}));
sv('svg-part-fill-stroke', 'svg parts fill and stroke', SHAPES, () => ({parts: {box: {fill: '#d94a4a', stroke: '#222'}}}));
add('svg-bad-part', 'svg with an unknown part id names the ids it has', () => {
  const Bad = () => {
    const [msg, setMsg] = React.useState('');
    return (
      <View testID="svg-bad-part-root">
        <Btn id="svg-bad-part-run" title="Build" onPress={() => { try { paint(() => svg(WHEEL, {parts: {missing: {rotate: 1}}})); setMsg('no error'); } catch (e) { setMsg(/wheel/.test(String(e.message)) ? 'lists ids' : `other: ${e.message}`.slice(0, 60)); } }} />
        <T id="svg-bad-part-msg">{msg}</T>
      </View>
    );
  };
  return <Bad />;
});
add('svg-info', 'svg.info returns the size and ids', () => {
  const Info = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="svg-info-root">
        <Btn id="svg-info-run" title="Info" onPress={() => { const i = attempt(() => svg.info(SHAPES)); setOut(i ? `${i.width}x${i.height} ${i.ids.join(',')}` : 'n/a'); }} />
        <T id="svg-info-out">{out}</T>
      </View>
    );
  };
  return <Info />;
});
sv('svg-not-drawn', 'svg text, masks and clip paths are not drawn', `<svg viewBox="0 0 100 100"><text x="10" y="50">Hi</text><mask id="m"><rect width="50" height="50" fill="#fff"/></mask><rect width="100" height="100" fill="#4f7cff" mask="url(#m)"/></svg>`);

// ---- interaction ------------------------------------------------------------------------------------------------
function TouchCase({id, build}) {
  const gesture = attempt(() => useGestureSource());
  const pan = attempt(() => usePanSource());
  const [out, setOut] = React.useState('');
  const drawn = React.useMemo(() => attempt(() => paint(() => build(gesture, pan))), []);
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-target`} onTouchStart={attempt(() => pan.with(gesture))} paint={drawn} style={{width: 220, height: 140, backgroundColor: '#f4f4f4'}} />
      <T id={`${id}-status`}>{drawn ? 'drawn' : 'unsupported'}</T>
      <Btn id={`${id}-read`} title="Read" onPress={() => setOut(`pressed ${String(attempt(() => gesture.pressed.get()))}`)} />
      <T id={`${id}-out`}>{out}</T>
    </View>
  );
}
add('touch-follow', 'a shape follows the finger (useGestureSource)', () => <TouchCase id="touch-follow" build={g => [circle({x: g.focalX, y: g.focalY, radius: g.pressed.select(30, 10), fill: '#4f7cff'})]} />);
add('touch-velocity', 'a line shows the finger\'s velocity (usePanSource)', () => <TouchCase id="touch-velocity" build={(g, pan) => [line({x0: 110, y0: 70, x1: pan.vx.multiply(0.05).add(110), y1: pan.vy.multiply(0.05).add(70), stroke: {color: '#d94a4a', width: 3}})]} />);
function ListCase({id, build}) {
  const drawn = React.useMemo(() => attempt(() => paint(() => build())), []);
  return (
    <View testID={`${id}-root`}>
      <View testID={`${id}-target`} paint={drawn} style={{width: 220, height: 140, backgroundColor: '#f4f4f4'}} />
      <T id={`${id}-status`}>{drawn ? 'drawn' : 'unsupported'}</T>
    </View>
  );
}
add('touch-taps', 'taps draws a ripple per tap', () => <ListCase id="touch-taps" build={() => [each(taps.max(4).life(800), e => circle({x: e.x, y: e.y, radius: e.age.progress(800).lerp(5, 40), stroke: {color: '#4f7cff', width: 2}, opacity: e.age.progress(800).fade(1)}))]} />);
add('touch-trail', 'trail draws a trail', () => <ListCase id="touch-trail" build={() => [each(trail.max(24).life(600), e => circle({x: e.x, y: e.y, radius: e.index.multiply(-0.2).add(8), fill: '#d94a4a', opacity: e.age.progress(600).fade(1)}))]} />);
add('touch-entry-fields', 'each entry: x, y, age, index and count', () => <ListCase id="touch-entry-fields" build={() => [each(taps.max(6), e => text({x: e.x, y: e.y, text: 'o', size: e.count.multiply(4).add(10), fill: '#222'}))]} />);
add('noise', 'noise of one number and of two', () => <Case id="noise" make={() => paint(() => [circle({x: noise(clock).multiply(40).add(110), y: 70, radius: 12, fill: '#4f7cff'}), circle({x: noise(clock, 3).multiply(40).add(110), y: 100, radius: 12, fill: '#d94a4a'})])} />);
add('clock-values', 'clock loop, progress and lerp', () => <Case id="clock-values" make={() => paint(() => [rect({x: 10, y: 10, w: clock.loop(2000).lerp(10, 200), h: 20, fill: '#4f7cff'}), rect({x: 10, y: 50, w: clock.progress(2000).lerp(10, 200), h: 20, fill: '#d94a4a'})])} />);
function PressCase() {
  const [log, setLog] = React.useState('');
  const drawn = React.useMemo(() => attempt(() => paint(() => [
    group({onPress: p => setLog(l => `${l}group;`)}, [
      circle({x: 60, y: 70, radius: 40, fill: '#4f7cff', onPressIn: () => setLog(l => `${l}in;`), onPressOut: () => setLog(l => `${l}out;`), onPress: p => setLog(l => `${l}press ${Math.round(p.x)},${Math.round(p.y)};`)}),
    ]),
    rect({x: 120, y: 30, w: 80, h: 80, fill: '#d94a4a', onPress: () => setLog(l => `${l}rect;`)}),
  ])), []);
  return (
    <View testID="press-shape-root">
      <View testID="press-shape-target" paint={drawn} style={{width: 220, height: 140, backgroundColor: '#f4f4f4'}} />
      <T id="press-shape-log">{log}</T>
      <Btn id="press-shape-clear" title="Clear" onPress={() => setLog('')} />
    </View>
  );
}
add('press-shape', 'pressing shapes: onPressIn, onPressOut, onPress and group handlers', () => <PressCase />);
add('motion-source', 'useMotionSource gravity, rotation and shake', () => {
  const M = () => {
    const motion = attempt(() => useMotionSource());
    const drawn = React.useMemo(() => (motion ? attempt(() => paint(() => [circle({x: motion.gravity.x.multiply(80).add(110), y: motion.gravity.y.multiply(-60).add(70), radius: motion.shake.multiply(5).add(10), fill: '#4f7cff'}), rect({x: 10, y: 10, w: motion.rotation.z.multiply(20).add(20), h: 10, fill: '#d94a4a'})])) : undefined), [motion]);
    return (
      <View testID="motion-source-root">
        <View testID="motion-source-target" paint={drawn} style={{width: 220, height: 140, backgroundColor: '#f4f4f4'}} />
        <T id="motion-source-status">{drawn ? 'drawn' : 'unsupported'}</T>
      </View>
    );
  };
  return <M />;
});
add('paint-with-pan', 'paint driven by a pan source', () => {
  const Pan = () => {
    const pan = attempt(() => usePanSource({release: 'spring'}));
    const drawn = React.useMemo(() => (pan ? attempt(() => paint(() => [circle({x: pan.x.add(110), y: pan.y.add(70), radius: 20, fill: '#4f7cff'})])) : undefined), [pan]);
    return <View testID="paint-pan-target" onTouchStart={pan} paint={drawn} style={{width: 220, height: 140, backgroundColor: '#f4f4f4'}} />;
  };
  return <Pan />;
});
add('paint-with-scroll', 'paint driven by a scroll source', () => {
  const S = () => {
    const scroll = attempt(() => useScrollSource());
    const drawn = React.useMemo(() => (scroll ? attempt(() => paint(() => [rect({x: 0, y: 0, w: scroll.y.interpolate([0, 300], [0, 220]), h: 8, fill: '#4f7cff'})])) : undefined), [scroll]);
    return (
      <View testID="paint-scroll-root">
        <View testID="paint-scroll-bar" paint={drawn} style={{width: 220, height: 8, backgroundColor: '#ddd'}} />
        <ScrollView testID="paint-scroll-scroll" style={{height: 160}} onScroll={scroll} scrollEventThrottle={16}>
          {Array.from({length: 40}, (_, i) => <Text key={i} style={{padding: 10}}>row {i}</Text>)}
        </ScrollView>
      </View>
    );
  };
  return <S />;
});
add('paint-to-image', 'toImage renders a paint to a file', () => {
  const Img = () => {
    const [out, setOut] = React.useState('');
    return (
      <View testID="to-image-root">
        <Btn id="to-image-png" title="PNG" onPress={async () => { try { const r = await toImage(paint(() => [circle({x: 100, y: 100, radius: 80, fill: '#4f7cff'})]), {width: 200, height: 200, scale: 2, format: 'png'}); setOut(`png ${r.width}x${r.height} ${r.uri.startsWith('file:') ? 'file' : r.uri.slice(0, 12)}`); } catch (e) { setOut(`error ${String(e.message).slice(0, 60)}`); } }} />
        <Btn id="to-image-jpeg" title="JPEG" onPress={async () => { try { const r = await toImage(paint(() => [rect({w: 200, h: 200, fill: '#d94a4a'})]), {width: 100, height: 100, format: 'jpeg', quality: 0.8}); setOut(`jpeg ${r.width}x${r.height}`); } catch (e) { setOut(`error ${String(e.message).slice(0, 60)}`); } }} />
        <Btn id="to-image-bleed" title="With bleed" onPress={async () => { try { const r = await toImage(paint(() => [bleed(20), circle({x: 50, y: 50, radius: 40, fill: '#4f7cff', shadow: {color: '#4f7cff', blur: 12}})]), {width: 100, height: 100}); setOut(`bleed ${r.width}x${r.height}`); } catch (e) { setOut(`error ${String(e.message).slice(0, 60)}`); } }} />
        <T id="to-image-out">{out}</T>
      </View>
    );
  };
  return <Img />;
});

// ---- 3D ---------------------------------------------------------------------------------------------------------
add('tilt-pan', 'tilt a card under the finger', () => {
  const Tilt = () => {
    const pan = attempt(() => usePanSource({release: 'spring'}));
    const drawn = React.useMemo(() => attempt(() => paint(({w, h}) => [roundRect({w, h, radius: 16, fill: '#ff7a59'})])), []);
    return (
      <View testID="tilt-pan-target" onTouchStart={pan} paint={drawn} style={{width: 240, height: 140, transform: pan ? [{perspective: 600}, {rotateY: pan.x.interpolate([-200, 200], [-60, 60])}, {rotateX: pan.y.interpolate([-200, 200], [40, -40])}] : []}} />
    );
  };
  return <Tilt />;
});
add('tilt-scroll', 'tilt with scrolling', () => {
  const Tilt = () => {
    const scroll = attempt(() => useScrollSource());
    return (
      <ScrollView testID="tilt-scroll-scroll" style={{height: 240}} onScroll={scroll} scrollEventThrottle={16}>
        <View testID="tilt-scroll-target" style={{height: 120, backgroundColor: '#4f7cff', transform: scroll ? [{perspective: 800}, {rotateX: scroll.y.interpolate([0, 300], [0, 45])}] : []}} />
        <View style={{height: 800}} />
      </ScrollView>
    );
  };
  return <Tilt />;
});
add('tilt-perspective-values', 'perspective strengths', () => (
  <View testID="tilt-perspective-root">
    {[300, 600, 1500].map(p => <View key={p} testID={`tilt-perspective-${p}`} style={{width: 120, height: 50, margin: 8, backgroundColor: '#4f7cff', transform: [{perspective: p}, {rotateY: '50deg'}]}} />)}
  </View>
));

// ---- warp -------------------------------------------------------------------------------------------------------
const Content = ({id}) => (
  <View>
    <Text testID={`${id}-text`} style={{padding: 16, fontSize: 20}}>Warped text</Text>
    <Button testID={`${id}-button`} title="Button" onPress={() => {}} />
  </View>
);
const W = (name, title, warpOf, opts = {}) => add(name, title, () => <Case id={name} warpOf={warpOf} {...opts}><Content id={name} /></Case>, opts.platform);
W('warp-ripple', 'warp.ripple', () => warp.ripple({amplitude: 6, wavelength: 40}));
W('warp-ripple-center', 'warp.ripple with a center, radius and phase', () => warp.ripple({center: [50, 40], amplitude: 8, wavelength: 30, phase: 1, radius: 120}));
W('warp-ripple-clock', 'warp.ripple phase following the clock', () => warp.ripple({phase: clock.multiply(4), amplitude: 5}));
W('warp-wave', 'warp.wave', () => warp.wave({amplitude: 8, wavelength: 80, angle: 0}));
W('warp-wave-angle', 'warp.wave at 90 degrees', () => warp.wave({amplitude: 8, wavelength: 60, angle: 90, phase: clock.multiply(3)}));
W('warp-pinch', 'warp.pinch magnifies', () => warp.pinch({center: [110, 50], radius: 80, strength: 0.8}));
W('warp-pinch-squeeze', 'warp.pinch squeezes', () => warp.pinch({center: [110, 50], radius: 80, strength: -0.8}));
W('warp-swirl', 'warp.swirl', () => warp.swirl({center: [110, 50], radius: 90, angle: 90}));
W('warp-shift', 'warp.shift', () => warp.shift({dx: 4, dy: 0}));
W('warp-pixelate', 'warp.pixelate', () => warp.pixelate({size: 8}));
W('warp-curl', 'warp.curl', () => warp.curl({fold: 110, radius: 24, angle: 30, light: 0.5, shadow: 0.5}));
W('warp-curl-defaults', 'warp.curl with defaults', () => warp.curl());
W('warp-fps', 'warp fps option', () => warp.wave({amplitude: 6, fps: 30}));
W('warp-defaults', 'warp effects with no options', () => warp.ripple());
function WarpTouch() {
  const gesture = attempt(() => useGestureSource());
  const bent = React.useMemo(() => (gesture ? attempt(() => warp.pinch({center: [gesture.focalX, gesture.focalY], radius: 80, strength: 0.8})) : undefined), [gesture]);
  const [taps, setTaps] = React.useState(0);
  return (
    <View testID="warp-touch-root">
      <View testID="warp-touch-target" onTouchStart={gesture} warp={bent} style={{width: 220, height: 120, backgroundColor: '#f4f4f4'}}>
        <Button testID="warp-touch-button" title="Tap me" onPress={() => setTaps(t => t + 1)} />
      </View>
      <T id="warp-touch-taps">{taps}</T>
      <T id="warp-touch-status">{bent ? 'drawn' : 'unsupported'}</T>
    </View>
  );
}
add('warp-touch', 'warp following the touch keeps children touchable', () => <WarpTouch />);
function WarpCurl() {
  const pan = attempt(() => usePanSource({release: 'spring'}));
  const bent = React.useMemo(() => (pan ? attempt(() => warp.curl({fold: pan.x.add(240).clamp(0, 240), radius: 20})) : undefined), [pan]);
  const film = React.useMemo(() => attempt(() => paint(({w, h}) => [roundRect({w, h, radius: h.multiply(0.5), fill: 'rgba(226,235,255,0.6)'})])), []);
  const [pressed, setPressed] = React.useState(0);
  return (
    <View testID="warp-curl-root" style={{width: 240, height: 84}}>
      <Button testID="warp-curl-button" title="Underneath" onPress={() => setPressed(p => p + 1)} />
      <View testID="warp-curl-film" onTouchStart={pan} warp={bent} paint={film} style={{position: 'absolute', width: 240, height: 84}} />
      <T id="warp-curl-pressed">{pressed}</T>
    </View>
  );
}
add('warp-curl-film', 'warp.curl peels a film off a button', () => <WarpCurl />);
add('warp-with-paint', 'warp combined with paint', () => <Case id="warp-with-paint" make={() => paint(({w, h}) => [roundRect({w, h, radius: 12, fill: linear([0, 0], [w, h], ['#4f7cff', '#ff7a59'])})])} warpOf={() => warp.wave({amplitude: 5})}><Content id="warp-with-paint" /></Case>);
add('warp-on-image-and-text', 'warp on a Text', () => <Text testID="warp-on-text" warp={attempt(() => warp.wave({amplitude: 4}))} style={{fontSize: 28, padding: 8}}>Wavy text</Text>);
add('warp-replace', 'warp changed and removed', () => {
  const Swap = () => {
    const [step, setStep] = React.useState(0);
    const effects = React.useMemo(() => [attempt(() => warp.wave({amplitude: 6})), attempt(() => warp.pixelate({size: 6})), undefined], []);
    return (
      <View testID="warp-replace-root">
        <View testID="warp-replace-target" warp={effects[step]} style={{width: 200, height: 80, backgroundColor: '#f4f4f4'}}><Content id="warp-replace" /></View>
        <T id="warp-replace-step">{step}</T>
        <Btn id="warp-replace-next" title="Next" onPress={() => setStep(s => (s + 1) % 3)} />
      </View>
    );
  };
  return <Swap />;
});
add('warp-in-scroll', 'warp in a list of rows', () => (
  <ScrollView testID="warp-scroll" style={{height: 220}}>
    {Array.from({length: 8}, (_, i) => <View key={i} warp={attempt(() => warp.wave({amplitude: 3, phase: i}))} style={{height: 60, backgroundColor: i % 2 ? '#eef' : '#fee', justifyContent: 'center'}}><Text style={{padding: 12}}>row {i}</Text></View>)}
  </ScrollView>
));

export default {
  moduleKey: 'LoomPaint',
  title: 'LOOM Paint and Warp',
  description: 'paint shapes, style, composition, SVG, interaction and 3D, and the warp effects.',
  category: 'Loom',
  examples,
};
