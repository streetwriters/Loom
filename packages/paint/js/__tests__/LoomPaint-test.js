/**
 * The paint API: the program it builds, native values and signals inside it, and the checks on bad input.
 */
'use strict';

const mockPaintModule = {watchHits: jest.fn(), exportImage: jest.fn()};
const mockProcessColor = value => {
  const named = {'#ff0000': 0xffff0000, '#00ff00': 0xff00ff00, '#f00': 0xffff0000, '#00f': 0xff0000ff, '#0f0': 0xff00ff00, '#fff': 0xffffffff, '#000': 0xff000000, red: 0xffff0000, transparent: 0};
  return named[value] ?? null;
};
jest.mock('react-native', () => ({
  PixelRatio: {get: () => 2},
  TurboModuleRegistry: {get: name => (name === 'LoomPaint' ? mockPaintModule : null)},
  processColor: value => mockProcessColor(value),
}));
jest.mock('../../../react-native-loom/src/Libraries/Renderer/loom/LoomRNContract', () => ({processColor: value => mockProcessColor(value)}));

const Paint = require('../LoomPaint');
const Sources = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomSources');
const {signal} = require('../../../react-native-loom/src/Libraries/Renderer/loom/LoomSignals');

describe('Loom paint', () => {
  afterEach(() => {
    delete global.nativeFabricUIManager;
  });

  it('builds a program with size, bleed, above and shapes', () => {
    const p = Paint.paint(({w, h}) => [
      Paint.bleed(8),
      Paint.roundRect({w, h, radius: 12, fill: '#ff0000', stroke: {color: '#00ff00', width: 2, cap: 'round'}}),
      Paint.above([Paint.circle({x: 10, y: 20, radius: 5, fill: 'red', opacity: 0.5})]),
    ]);
    expect(p).toEqual({
      v: 1,
      bleed: [8, 8, 8, 8],
      below: [
        {
          t: 'roundRect',
          x: 0,
          y: 0,
          w: ['size', 0],
          h: ['size', 1],
          radius: 12,
          fill: 0xffff0000,
          stroke: {paint: 0xff00ff00, width: 2, cap: 'round'},
        },
      ],
      above: [{t: 'circle', x: 10, y: 20, radius: 5, fill: 0xffff0000, opacity: 0.5}],
    });
    expect(JSON.parse(JSON.stringify(p))).toEqual(p);
  });

  it('turns native values into trees', () => {
    const scroll = Sources.createScrollSource();
    const p = Paint.paint(() => [
      Paint.circle({x: scroll.y.interpolate([0, 100], [0, 50]), y: Paint.clock.mul(10), radius: Paint.size.w.div(2)}),
    ]);
    const circle = p.below[0];
    expect(circle.x[0]).toBe('interpolate');
    expect(circle.y).toEqual(['mul', ['clock'], 10]);
    expect(circle.radius).toEqual(['div', ['size', 0], 2]);
  });

  it('adds lerp, progress and fade to native values', () => {
    const t = Paint.clock.progress(600);
    expect(t.tree).toEqual(['clamp', ['div', ['mul', ['clock'], 1000], 600], 0, 1]);
    expect(t.lerp(0, 100).tree).toEqual(['add', 0, ['mul', ['sub', 100, 0], t.tree]]);
    expect(t.fade(0.35).tree).toEqual(['mul', ['sub', 1, t.tree], 0.35]);
    expect(Paint.clock.sub(1).tree).toEqual(['sub', ['clock'], 1]);
    expect(Paint.clock.loop(500).tree).toEqual(['div', ['mod', ['mul', ['clock'], 1000], 500], 500]);
    expect(() => Paint.clock.progress(0)).toThrow(/duration/);
    expect(() => Paint.clock.loop(-1)).toThrow(/duration/);
  });

  it('builds gradients, color alpha and stops', () => {
    const p = Paint.paint(() => [
      Paint.rect({
        w: 10,
        h: 10,
        fill: Paint.linear([0, 0], [10, 0], ['#ff0000', [0.8, '#00ff00']]),
        shadow: {color: Paint.color('#ff0000').alpha(0.4), blur: 10},
      }),
    ]);
    expect(p.below[0].fill).toEqual({g: 'linear', from: [0, 0], to: [10, 0], stops: [[0, 0xffff0000], [0.8, 0xff00ff00]]});
    expect(p.below[0].shadow).toEqual({color: ['alpha', 0xffff0000, 0.4], blur: 10, dx: 0, dy: 0});
  });

  it('describes touch lists and each', () => {
    const p = Paint.paint(() => [
      Paint.each(Paint.taps.life(600).max(3), tap => Paint.circle({x: tap.x, y: tap.y, radius: tap.age.progress(600).lerp(0, 40)})),
    ]);
    const each = p.below[0];
    expect(each).toMatchObject({t: 'each', list: 'taps', max: 3, life: 600});
    expect(each.items[0].x).toEqual(['item', 'x']);
  });

  it('reads arc flags written without separators', () => {
    const spaced = Paint.parsePathData('M0 0 a1 1 0 0 1 .5 .5 A 2 2 0 1 0 4 4');
    expect(Paint.parsePathData('M0 0a1 1 0 01.5.5A2 2 0 104 4')).toEqual(spaced);
  });

  it('parses SVG path data into segments', () => {
    expect(Paint.parsePathData('M10 10 L20 10 h5 v5 Q 1 2 3 4 C1 2 3 4 5 6 z')).toEqual([
      ['M', 10, 10],
      ['L', 20, 10],
      ['L', 25, 10],
      ['L', 25, 15],
      ['Q', 1, 2, 3, 4],
      ['C', 1, 2, 3, 4, 5, 6],
      ['Z'],
    ]);
    expect(Paint.parsePathData('m1 1 2 2').slice(0, 2)).toEqual([['M', 1, 1], ['L', 3, 3]]);
    expect(Paint.parsePathData('M0 0 C1 1 2 2 3 3 S5 5 6 6')[2]).toEqual(['C', 4, 4, 5, 5, 6, 6]);
    expect(Paint.parsePathData('M0 0 Q1 1 2 2 T4 4')[2]).toEqual(['Q', 3, 3, 4, 4]);
    expect(() => Paint.parsePathData('M1 1 X 2 2')).toThrow(/supports/);
  });

  it('passes a signal as a native source and keeps it current', () => {
    const calls = [];
    global.nativeFabricUIManager = {loomSourceSignalSet: (id, value) => calls.push([id, value])};
    const level = signal(3);
    const p = Paint.paint(() => [Paint.circle({x: level, radius: 4})]);
    expect(p.below[0].x[0]).toBe('source');
    expect(p.below[0].x[1]).toBeGreaterThanOrEqual(0x80000000);
    expect(calls).toEqual([[p.below[0].x[1] - 0x80000000, 3]]);
    level.value = 9;
    expect(calls[calls.length - 1][1]).toBe(9);
    const again = Paint.paint(() => [Paint.circle({x: level, radius: 4})]);
    expect(again.below[0].x).toEqual(p.below[0].x);
    expect(calls.length).toBe(2);
  });

  it('accepts a signal as an operand of native arithmetic', () => {
    const calls = [];
    global.nativeFabricUIManager = {loomSourceSignalSet: (id, value) => calls.push([id, value])};
    const level = signal(0.5);
    const p = Paint.paint(({w}) => [Paint.circle({x: w.mul(level), radius: 4})]);
    expect(p.below[0].x[0]).toBe('mul');
    expect(p.below[0].x[2][0]).toBe('source');
    expect(calls.length).toBe(1);
  });

  it('rejects bad input with a message that names the problem', () => {
    expect(() => Paint.paint(() => [Paint.circle({radius: 'big'})])).toThrow(/circle\(\) radius must be a number/);
    expect(() => Paint.paint(() => [Paint.circle({radius: NaN})])).toThrow(/finite/);
    expect(() => Paint.paint(() => [Paint.rect({w: 1, h: 1, fill: 'nonsense'})])).toThrow(/not a color/);
    expect(() => Paint.paint(() => [Paint.rect({w: 1, h: 1, blend: 'glow'})])).toThrow(/blend is/);
    expect(() => Paint.paint(() => [Paint.line({x0: 0, y0: 0, x1: 1, y1: 1, fill: 'red'})])).toThrow(/no fill/);
    expect(() => Paint.paint(() => ['rect'])).toThrow(/holds shapes/);
    expect(() => Paint.paint(() => [Paint.bleed(9999)])).toThrow(/between 0 and/);
    expect(() => Paint.each({}, () => [])).toThrow(/taps or trail/);
    expect(() => Paint.paint(() => [Paint.group({clip: Paint.line({x0: 0, y0: 0, x1: 1, y1: 1})}, [])])).toThrow(/clip/);
    expect(() => Paint.paint(5)).toThrow(/takes a function/);
    const text = Paint.color('#ff0000');
    expect(() => Paint.paint(() => [Paint.circle({radius: text})])).toThrow(/number/);
  });

  it('exports through the native hook and resolves with the result', async () => {
    const seen = [];
    global.nativeFabricUIManager = {loomCommit() {}};
    mockPaintModule.exportImage.mockImplementation((...args) => {
      seen.push(args);
      setTimeout(() => args[6](true, 'file:///x.png'), 0);
    });
    const p = Paint.paint(() => [Paint.bleed(4), Paint.circle({x: 5, y: 5, radius: 3, fill: 'red'})]);
    const image = await Paint.toImage(p, {width: 10, height: 10, scale: 2});
    expect(image).toEqual({uri: 'file:///x.png', width: 36, height: 36});
    expect(seen[0].slice(1, 6)).toEqual([10, 10, 2, 'png', 0.92]);
    await expect(Paint.toImage(p, {width: 0, height: 10})).rejects.toThrow(/width and a height/);
    await expect(Paint.toImage(p, {width: 1, height: 1, format: 'gif'})).rejects.toThrow(/png or jpeg/);
    await expect(Paint.toImage({}, {width: 1, height: 1})).rejects.toThrow(/value paint\(\) returns/);
  });

  describe('svg', () => {
    const {svg} = require('../LoomPaintSvg');
    const SOURCE = `<?xml version="1.0"?>
      <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50">
        <defs><linearGradient id="g" x1="0" x2="1"><stop offset="0" stop-color="#f00"/><stop offset="1" stop-color="#00f"/></linearGradient></defs>
        <g id="wheel" transform="translate(10 5)" fill="url(#g)">
          <rect x="0" y="0" width="20" height="10" rx="2"/>
          <circle cx="30" cy="5" r="5" stroke="#fff" stroke-width="2" fill="none"/>
        </g>
        <path id="trace" d="M0 0 A 10 10 0 0 1 20 0" fill="none" stroke="#0f0" stroke-dasharray="4 2"/>
      </svg>`;

    it('draws shapes into the box, fitted by the viewBox', () => {
      const program = Paint.paint(() => svg(SOURCE, {w: 200, h: 100}));
      const fit = program.below[0];
      expect(fit.t).toBe('group');
      expect(fit.scale).toEqual([2, 2]);
      expect(fit.translate).toEqual([0, 0]);
      const wheel = fit.items[0];
      expect(wheel.translate).toEqual([10, 5]);
      expect(wheel.items[0]).toMatchObject({t: 'roundRect', w: 20, h: 10, radius: 2});
      expect(wheel.items[0].fill).toMatchObject({g: 'linear', from: [0, 0], to: [20, 0]});
      expect(wheel.items[1]).toMatchObject({t: 'circle', radius: 5, x: 30});
      expect(wheel.items[1].fill).toBeUndefined();
    });

    it('moves named parts and turns dashes and arcs into path effects', () => {
      const program = Paint.paint(() => svg(SOURCE, {w: 100, h: 50, parts: {wheel: {rotate: 45}, trace: {trim: [0, 0.5]}}}));
      const fit = program.below[0];
      const wheel = fit.items[0];
      expect(wheel).toMatchObject({t: 'group', rotate: 45});
      expect(wheel.origin).toEqual([27.5, 10]);
      const trace = fit.items[1];
      expect(trace.t).toBe('path');
      expect(trace.trim).toEqual([0, 0.5]);
      expect(trace.dash).toEqual([4, 2]);
      expect(trace.d.every(segment => segment[0] !== 'A')).toBe(true);
    });

    it('rejects an id it does not have and lists the ones it has', () => {
      expect(() => svg(SOURCE, {parts: {nope: {rotate: 1}}})).toThrow(/no element with the id "nope" \(ids: g, wheel, trace\)/);
      expect(svg.info(SOURCE)).toEqual({width: 100, height: 50, ids: ['g', 'wheel', 'trace']});
    });

    it('fits with native sizes', () => {
      const program = Paint.paint(() => svg(SOURCE));
      expect(program.below[0].scale[0]).toEqual(expect.anything());
    });

    it('splits an arc into cubics that end on its endpoint', () => {
      const d = Paint.parsePathData('M0 50 A 50 50 0 1 1 100 50');
      expect(d[0]).toEqual(['M', 0, 50]);
      const end = d[d.length - 1];
      expect(end[0]).toBe('C');
      expect(end[5]).toBeCloseTo(100);
      expect(end[6]).toBeCloseTo(50);
      expect(d.length).toBeGreaterThanOrEqual(3);
    });
  });

  describe('press handlers', () => {
    it('give a shape and its group a hit id, keep the functions off the program, and reject a non-function', () => {
      const onPress = jest.fn();
      const program = Paint.paint(() => [
        Paint.group({onPress}, [Paint.circle({x: 1, y: 1, radius: 4, fill: '#fff', onPressIn: () => {}})]),
      ]);
      const group = program.below[0];
      expect(group.hit).toBeGreaterThan(0);
      expect(group.items[0].hit).toBeGreaterThan(0);
      expect(group.items[0].hit).not.toBe(group.hit);
      expect(JSON.stringify(program)).not.toContain('onPress');
      expect(() => Paint.rect({w: 1, h: 1, onPress: 3})).toThrow(/onPress is a function/);
    });
  });

  describe('text', () => {
    it('keeps the string, defaults to a black fill, and rejects what it cannot draw', () => {
      const item = Paint.text({x: 2, y: 20, text: 'Hi', size: 16, align: 'center'});
      expect(item).toMatchObject({t: 'text', text: 'Hi', size: 16, weight: 400, align: 'center', x: 2, y: 20});
      expect(item.fill).toBe(-16777216);
      expect(() => Paint.text({text: 3})).toThrow(/takes the string/);
      expect(() => Paint.text({text: 'a', align: 'top'})).toThrow(/align is left, center or right/);
      expect(() => Paint.text({text: 'x'.repeat(600)})).toThrow(/up to 512/);
    });
  });

  describe('warp', () => {
    it('is a program of a kind and eight numbers, native values kept as expressions', () => {
      const ripple = Paint.warp.ripple({amplitude: 5, phase: Paint.clock.mul(2)});
      expect(ripple.v).toBe(1);
      expect(ripple.kind).toBe(1);
      expect(ripple.args).toHaveLength(8);
      expect(ripple.args[2]).toBe(5);
      expect(Array.isArray(ripple.args[4])).toBe(true);
      expect(Array.isArray(ripple.args[0])).toBe(true); // the center follows the view's size
      expect(Paint.warp.pixelate({size: 4}).args[0]).toBe(4);
      const curl = Paint.warp.curl({fold: 120, angle: 90});
      expect(curl.kind).toBe(7);
      expect(curl.args.slice(0, 5)).toEqual([120, 18, 90, 1, 1]);
      expect(() => Paint.warp.pinch({center: 3})).toThrow(/center is \[x, y\]/);
    });
  });

  describe('fps', () => {
    it('is kept on a paint and a warp, and must be from 1 to 240', () => {
      expect(Paint.paint(() => [], {fps: 30}).fps).toBe(30);
      expect(Paint.paint(() => []).fps).toBeUndefined();
      expect(Paint.warp.wave({fps: 24}).fps).toBe(24);
      expect(() => Paint.paint(() => [], {fps: 0})).toThrow(/fps is a number from 1 to 240/);
      expect(() => Paint.warp.ripple({fps: 500})).toThrow(/fps is a number from 1 to 240/);
    });
  });
});
