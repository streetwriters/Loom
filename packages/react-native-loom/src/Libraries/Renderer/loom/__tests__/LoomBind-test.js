/**
 * The signal bindings against a fake commit buffer: one update per write, a text child as one
 * `OP_TEXT`, native mode skipping the buffer, and disposal on unmount.
 */
'use strict';

jest.mock('../LoomRNContract', () => ({
  // A deterministic stand-in for the real colour processing.
  processColor: value => (typeof value === 'string' ? 0x00ff00 : value),
}));

jest.mock('../LoomBuffer', () => ({
  OP_TEXT: 8,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value,
  writeUpdate: jest.fn(),
  writeOp: jest.fn(),
  hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0,
  commit: jest.fn(),
  styleTable: {attrs: {opacity: 1, backgroundColor: 2, width: 3, transform: 4, shadowOffset: 5}, process: {}},
  processValue: (process, value) => process(value),
  resolveKey: (type, key) => (type.attrs[key] = 0),
  resolveStyleKey: key => 0,
}));

jest.mock('../LoomTypes', () => {
  let nextTag = 2;
  function Instance(tag, type, props, handle, container) {
    this.nativeTag = tag;
    this.type = type;
    this.currentProps = props;
    this.propCount = 0;
    this.internalInstanceHandle = handle;
    this.container = container;
    this.children = null;
    this.placed = false;
    this.hidden = false;
    this.publicInstance = null;
  }
  function TextInstance(tag, text, handle, container) {
    this.nativeTag = tag;
    this.text = text;
    this.type = undefined;
    this.container = container;
    this.placed = false;
    this.publicInstance = null;
  }
  return {
    allocateTags(count) {
      const first = nextTag;
      nextTag += 2 * count;
      return first;
    },
    getType(name) {
      return {id: 1, name, attrs: {opacity: 1, backgroundColor: 2}, process: {}, diffs: {}, viewConfig: {}};
    },
    Instance,
    TextInstance,
  };
});

const nativeSet = jest.fn();
const nativeSetMany = jest.fn();
const nativeBind = jest.fn();
const nativeUnbind = jest.fn();

beforeAll(() => {
  // The binding module reads the capabilities once; one global for the whole file, cleared per test.
  global.nativeFabricUIManager = {
    loomSignalSet: nativeSet,
    loomSignalSetMany: nativeSetMany,
    loomSignalBind: nativeBind,
    loomSignalUnbind: nativeUnbind,
  };
});

afterAll(() => {
  delete global.nativeFabricUIManager;
});

const LoomBuffer = require('../LoomBuffer');
const {Instance} = require('../LoomTypes');
LoomBuffer.styleTable.process.backgroundColor = require('../LoomRNContract').processColor;
const {signal, computed, observerCount} = require('../LoomSignals');
const {resolveProps, createSignalText, placedSignalText, disposeBindings, clearContainer, foldNativeSets} = require('../LoomBind');

function makeView(tag) {
  const type = {id: 1, name: 'RCTView', attrs: {opacity: 1, backgroundColor: 2}, process: {}, diffs: {}};
  const instance = new Instance(tag, type, {opacity: 1}, null, {containerTag: 1});
  instance.placed = true; // created natively: a bound write becomes an Update op
  return instance;
}

// Bound writes in the JS lane reach the commit buffer once per flush (a scheduler task after two microtasks).
const flushBound = () => new Promise(resolve => setTimeout(resolve, 0));

describe('LoomBind', () => {
  beforeEach(() => {
    LoomBuffer.writeUpdate.mockClear();
    LoomBuffer.writeOp.mockClear();
    nativeSet.mockClear();
    nativeSetMany.mockClear();
    nativeBind.mockClear();
    nativeUnbind.mockClear();
  });

  it('returns the same props object when nothing is bound', async () => {
    const instance = makeView(4);
    const props = {opacity: 0.5};
    expect(resolveProps(instance, props)).toBe(props);
    expect(instance.bindings).toBeUndefined();
  });

  it('resolves a bound prop value once and updates it without a render', async () => {
    const fade = signal(1);
    const instance = makeView(4);
    const resolved = resolveProps(instance, {opacity: fade});
    expect(resolved).not.toBeUndefined();
    expect(resolved.opacity).toBe(1);
    expect(instance.bindings.length).toBe(1);
    fade.value = 0.5;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(1);
    const [target, before, after] = LoomBuffer.writeUpdate.mock.calls[0];
    expect(target).toBe(instance);
    expect(before.opacity).toBe(1);
    expect(after.opacity).toBe(0.5);
    expect(instance.currentProps.opacity).toBe(0.5);
  });

  it('resolves a flat style value', async () => {
    const fade = signal(0.25);
    const instance = makeView(4);
    const resolved = resolveProps(instance, {style: {opacity: fade, width: 10}});
    instance.currentProps = resolved; // what the host config does at create
    expect(resolved.style.opacity).toBe(0.25);
    expect(resolved.style.width).toBe(10);
    fade.value = 0.75;
    await flushBound(); // JS-lane writes apply once per flush
    const after = LoomBuffer.writeUpdate.mock.calls[0][2];
    expect(after.style).toEqual({opacity: 0.75, width: 10});
  });

  it('binds a signal in a style array layer', async () => {
    const fade = signal(1);
    const instance = makeView(4);
    const style = [{width: 10}, {opacity: fade, margin: 2}];
    const resolved = resolveProps(instance, {style});
    instance.currentProps = resolved;
    expect(resolved.style[1].opacity).toBe(1);
    expect(style[1].opacity).toBe(fade); // the element's own style object is not mutated
    fade.value = 0.5;
    await flushBound(); // JS-lane writes apply once per flush
    const after = LoomBuffer.writeUpdate.mock.calls[0][2];
    expect(after.style[0]).toEqual({width: 10});
    expect(after.style[1]).toEqual({opacity: 0.5, margin: 2});
  });

  it('writes a signal text child as one OP_TEXT on its own raw text node', async () => {
    const title = signal('a');
    const instance = createSignalText({signal: title}, {containerTag: 1}, {isInAParentText: true}, null);
    instance.placed = true; // `place` already created the raw text
    expect(instance.type).toBeUndefined(); // one node: the raw text itself carries the binding
    expect(instance.children).toBeUndefined();
    expect(instance.text).toBe('a');
    title.value = 'b';
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeOp).toHaveBeenCalledTimes(1);
    expect(LoomBuffer.writeOp.mock.calls[0]).toEqual([8, instance.nativeTag, 'b']);
    disposeBindings(instance);
    title.value = 'c';
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeOp).toHaveBeenCalledTimes(1);
  });

  it('updates only the pending props of an instance that is not placed yet', async () => {
    const fade = signal(1);
    const instance = makeView(4);
    instance.placed = false;
    resolveProps(instance, {opacity: fade});
    fade.value = 0.5;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
    expect(instance.currentProps.opacity).toBe(0.5); // `place` writes these props in the CREATE
  });

  it('updates the pending raw text of a signal text that is not placed yet', async () => {
    const title = signal('a');
    const instance = createSignalText({signal: title}, {containerTag: 1}, {isInAParentText: true}, null);
    expect(instance.placed).toBe(false);
    title.value = 'b';
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeOp).not.toHaveBeenCalled();
    expect(instance.text).toBe('b'); // folded into the CREATE by `place`
  });

  it('disposes every binding on unmount', async () => {
    const fade = signal(1);
    const instance = makeView(4);
    resolveProps(instance, {opacity: fade});
    disposeBindings(instance);
    expect(instance.bindings).toBeNull();
    fade.value = 0;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
  });

  it('drops a binding whose path is no longer a signal', async () => {
    const fade = signal(1);
    const instance = makeView(4);
    resolveProps(instance, {opacity: fade});
    resolveProps(instance, {opacity: 0.5});
    expect(instance.bindings).toBeNull();
    fade.value = 0;
    await flushBound(); // JS-lane writes apply once per flush
    expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
  });

  it('coalesces 200 native bindings of one signal into one native set per tick', async () => {
    const fade = signal(1, {native: true});
    const instances = [];
    for (let i = 0; i < 200; i++) {
      const instance = makeView(4 + i * 2);
      resolveProps(instance, {opacity: fade});
      instances.push(instance);
    }
    expect(nativeBind).toHaveBeenCalledTimes(200);
    fade.value = 0.5;
    // One microtask: 200 subscriptions saw it, but the table fans one value out to every node.
    await new Promise(resolve => setTimeout(resolve, 0));
    expect(nativeSetMany).toHaveBeenCalledTimes(1);
    expect(nativeSetMany).toHaveBeenLastCalledWith(1, [fade.signalId, 0.5]);
    // Two writes before the flush: still one call, with the last value.
    fade.value = 0.75;
    fade.value = 0.25;
    await new Promise(resolve => setTimeout(resolve, 0));
    expect(nativeSetMany).toHaveBeenCalledTimes(2);
    expect(nativeSetMany).toHaveBeenLastCalledWith(1, [fade.signalId, 0.25]);
  });

  it('moves the bindings of a signal bound to many views to the native lane', async () => {
    const fade = signal(1);
    for (let i = 0; i < 8; i++) {
      resolveProps(makeView(4 + i * 2), {opacity: fade});
    }
    expect(nativeBind).toHaveBeenCalledTimes(7); // the first stays on the JS lane
    fade.value = 0.5;
    await flushBound();
    await new Promise(resolve => setTimeout(resolve, 0));
    expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(1);
    expect(nativeSetMany).toHaveBeenLastCalledWith(1, [fade.signalId, 0.5]);

    const pinned = signal(1, {native: false});
    nativeBind.mockClear();
    for (let i = 0; i < 8; i++) {
      resolveProps(makeView(100 + i * 2), {opacity: pinned});
    }
    expect(nativeBind).not.toHaveBeenCalled();
  });

  it('encodes native values like the commit buffer', async () => {
    const background = signal('red', {native: true});
    const instance = makeView(4);
    resolveProps(instance, {style: {backgroundColor: background}});
    background.value = 'blue';
    await new Promise(resolve => setTimeout(resolve, 0)); // the coalesced set is one microtask later
    // A string colour reaches native as the processed integer, never as a string.
    expect(nativeSetMany).toHaveBeenLastCalledWith(1, [background.signalId, 0x00ff00]);
    // A value native cannot represent (a function, a host object) falls back to a JS update.
    const warn = jest.spyOn(console, 'warn').mockImplementation(() => {});
    const opacity = signal(1, {native: true});
    resolveProps(instance, {opacity});
    opacity.value = () => 1;
    expect(LoomBuffer.writeUpdate).toHaveBeenCalled();
    expect(warn.mock.calls[0][0]).toMatch(/runs on the JS path: its value is a function/); // development warning, once
    warn.mockRestore();
  });

  it('uses the native signal table for an opt-in paint-only value', async () => {
    const fade = signal(1, {native: true});
    const instance = makeView(4);
    const resolved = resolveProps(instance, {opacity: fade});
    expect(resolved.opacity).toBe(1);
    expect(nativeBind).toHaveBeenCalledWith(1, 4, 'opacity', fade.signalId);
    fade.value = 0.5;
    await new Promise(resolve => setTimeout(resolve, 0)); // coalesced into one microtask
    expect(nativeSetMany).toHaveBeenCalledWith(1, [fade.signalId, 0.5]);
    expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
    expect(instance.currentProps.opacity).toBe(1);
    disposeBindings(instance);
    expect(nativeUnbind).toHaveBeenCalledWith(1, 4);
  });

  describe('native signals for any prop', () => {
    const settle = () => new Promise(resolve => setTimeout(resolve, 0));

    it('takes a layout key through the native table, with no JS commit', async () => {
      const width = signal(10, {native: true});
      const instance = makeView(4);
      resolveProps(instance, {style: {width}});
      expect(nativeBind).toHaveBeenCalledWith(1, 4, 'width', width.signalId);
      width.value = 20;
      await settle();
      expect(nativeSetMany).toHaveBeenLastCalledWith(1, [width.signalId, 20]);
      expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
    });

    it('sends the processed value of the attribute, not the raw one', async () => {
      const type = {id: 1, name: 'RCTView', attrs: {opacity: 1}, process: {}, diffs: {}};
      const instance = new Instance(4, type, {}, null, {containerTag: 1});
      instance.placed = true;
      const tint = signal('red', {native: true});
      resolveProps(instance, {style: {backgroundColor: tint}});
      tint.value = 'blue';
      await settle();
      expect(nativeSetMany).toHaveBeenLastCalledWith(1, [tint.signalId, 0x00ff00]);
    });

    it('lets a React commit in the same tick carry the native writes in its own buffer', async () => {
      const fade = signal(1, {native: true});
      const instance = makeView(4);
      instance.currentProps = resolveProps(instance, {opacity: fade});
      fade.value = 0.5;
      foldNativeSets(instance.container); // what resetAfterCommit does with ops pending
      expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(1);
      expect(LoomBuffer.writeUpdate.mock.calls[0][2].opacity).toBe(0.5);
      await settle();
      expect(nativeSetMany).not.toHaveBeenCalled();
      // The tree now owns the new value: a later render does not put the old one back.
      expect(resolveProps(instance, {opacity: fade}).opacity).toBe(0.5);
    });

    it('folds a native text signal into the React commit the same way', async () => {
      const title = signal('a', {native: true});
      const instance = createSignalText({signal: title}, {containerTag: 1}, {isInAParentText: true}, null);
      instance.placed = true;
      title.value = 'b';
      foldNativeSets(instance.container);
      expect(LoomBuffer.writeOp).toHaveBeenCalledTimes(1);
      expect(LoomBuffer.writeOp.mock.calls[0]).toEqual([8, instance.nativeTag, 'b']);
      await settle();
      expect(nativeSetMany).not.toHaveBeenCalled();
    });

    it('sends every native signal written in a tick in one call per surface', async () => {
      const width = signal(10, {native: true});
      const fade = signal(1, {native: true});
      const instance = makeView(4);
      resolveProps(instance, {opacity: fade, style: {width}});
      width.value = 20;
      fade.value = 0.5;
      await settle();
      expect(nativeSetMany).toHaveBeenCalledTimes(1);
      expect(nativeSetMany).toHaveBeenCalledWith(1, [width.signalId, 20, fade.signalId, 0.5]);
    });

    it('falls back to one call per signal when the build has no batched set', async () => {
      const saved = global.nativeFabricUIManager;
      const single = jest.fn();
      global.nativeFabricUIManager = {loomSignalSet: single, loomSignalBind: jest.fn(), loomSignalUnbind: jest.fn()};
      jest.isolateModules(() => {
        const isolated = require('../LoomBind');
        const {signal: isolatedSignal} = require('../LoomSignals');
        const {Instance: IsolatedInstance} = require('../LoomTypes');
        const type = {id: 1, name: 'RCTView', attrs: {opacity: 1}, process: {}, diffs: {}};
        const view = new IsolatedInstance(4, type, {}, null, {containerTag: 1});
        view.placed = true;
        const fade = isolatedSignal(1, {native: true});
        isolated.resolveProps(view, {opacity: fade});
        fade.value = 0.5;
      });
      await settle();
      expect(single).toHaveBeenCalledTimes(1);
      global.nativeFabricUIManager = saved;
    });

    it('writes one native signal bound to many views with one set, and releases its group with the last binding', async () => {
      const fade = signal(1, {native: true});
      const type = {id: 1, name: 'RCTView', attrs: {opacity: 1}, process: {}, diffs: {}};
      const views = [];
      for (let i = 0; i < 50; i++) {
        const view = new Instance(10 + 2 * i, type, {}, null, {containerTag: 1});
        view.placed = true;
        view.currentProps = resolveProps(view, {opacity: fade});
        views.push(view);
      }
      expect(observerCount(fade)).toBe(50);
      fade.value = 0.5;
      await settle();
      expect(nativeSetMany).toHaveBeenCalledTimes(1);
      expect(nativeSetMany).toHaveBeenCalledWith(1, [fade.signalId, 0.5]);
      expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
      for (let i = 0; i < 25; i++) {
        disposeBindings(views[i]);
      }
      expect(observerCount(fade)).toBe(25);
      for (let i = 25; i < 50; i++) {
        disposeBindings(views[i]);
      }
      expect(observerCount(fade)).toBe(0);
      fade.value = 0.25;
      await settle();
      expect(nativeSetMany).toHaveBeenCalledTimes(1); // nothing bound: nothing sent
      // A new binding starts a new group.
      views[0].currentProps = resolveProps(views[0], {opacity: fade});
      fade.value = 0.75;
      await settle();
      expect(nativeSetMany).toHaveBeenLastCalledWith(1, [fade.signalId, 0.75]);
    });

    it('moves a native binding to the JS path when native cannot take a value', async () => {
      const fade = signal(1, {native: true});
      const instance = makeView(4);
      instance.currentProps = resolveProps(instance, {opacity: fade});
      fade.value = {nested: () => {}};
      expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(1);
      fade.value = 0.5; // from here the binding writes the commit buffer, once per flush
      await settle();
      expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(2);
      expect(LoomBuffer.writeUpdate.mock.calls[1][2].opacity).toBe(0.5);
      expect(observerCount(fade)).toBe(1);
      await settle();
      expect(nativeSetMany).not.toHaveBeenCalled();
    });

    it('keeps a key the view config does not know on the JS path', async () => {
      const warn = jest.spyOn(console, 'warn').mockImplementation(() => {});
      const unknown = signal(1, {native: true});
      const instance = makeView(4);
      resolveProps(instance, {mystery: unknown});
      expect(nativeBind).not.toHaveBeenCalled();
      expect(warn.mock.calls[0][0]).toMatch(/the view config does not know `mystery`/);
      warn.mockRestore();
    });

    it('binds a native signal text child to the raw text leaf and updates it natively', async () => {
      const title = signal('a', {native: true});
      const instance = createSignalText({signal: title}, {containerTag: 1}, {isInAParentText: true}, null);
      instance.placed = true;
      placedSignalText(instance); // `place` calls this once the tag is final
      expect(nativeBind).toHaveBeenCalledWith(1, instance.nativeTag, 'text', title.signalId);
      title.value = 'b';
      await settle();
      expect(nativeSetMany).toHaveBeenLastCalledWith(1, [title.signalId, 'b']);
      expect(LoomBuffer.writeOp).not.toHaveBeenCalled();
      // Native owns the text: the tree keeps the value it was created with (a write is O(1), whatever the
      // number of bound views), as it does for a native prop, until a React commit folds a write in.
      expect(instance.text).toBe('a');
      disposeBindings(instance);
      expect(nativeUnbind).toHaveBeenCalledWith(1, instance.nativeTag);
    });

    it('turns a number into its JavaScript string for a native text child', async () => {
      const count = signal(0.1 + 0.2, {native: true});
      const instance = createSignalText({signal: count}, {containerTag: 1}, {isInAParentText: true}, null);
      instance.placed = true;
      count.value = 5;
      await settle();
      expect(nativeSetMany).toHaveBeenLastCalledWith(1, [count.signalId, '5']);
    });
  });

  describe('signals nested in a style value', () => {
    it('rebuilds the one array on a change and writes the key', async () => {
      const scale = signal(1);
      const rotate = signal('0deg');
      const instance = makeView(4);
      const style = {transform: [{scale}, {rotate}], width: 10};
      const resolved = resolveProps(instance, {style});
      instance.currentProps = resolved;
      expect(resolved.style.transform).toEqual([{scale: 1}, {rotate: '0deg'}]);
      expect(style.transform[0].scale).toBe(scale); // the element's own value is not mutated
      expect(instance.bindings.map(b => b.path)).toEqual(['style.transform[0].scale', 'style.transform[1].rotate']);
      scale.value = 2;
      await flushBound(); // JS-lane writes apply once per flush
      let after = LoomBuffer.writeUpdate.mock.calls[0][2];
      expect(after.style.transform).toEqual([{scale: 2}, {rotate: '0deg'}]);
      expect(after.style.width).toBe(10);
      rotate.value = '90deg';
      await flushBound(); // JS-lane writes apply once per flush
      after = LoomBuffer.writeUpdate.mock.calls[1][2];
      expect(after.style.transform).toEqual([{scale: 2}, {rotate: '90deg'}]);
    });

    it('binds an object value and a style array layer', async () => {
      const dx = signal(1);
      const instance = makeView(4);
      const resolved = resolveProps(instance, {style: [{width: 1}, {shadowOffset: {width: dx, height: 2}}]});
      instance.currentProps = resolved;
      expect(resolved.style[1].shadowOffset).toEqual({width: 1, height: 2});
      dx.value = 5;
      await flushBound(); // JS-lane writes apply once per flush
      const after = LoomBuffer.writeUpdate.mock.calls[0][2];
      expect(after.style[1].shadowOffset).toEqual({width: 5, height: 2});
      expect(instance.bindings[0].path).toBe('style[1].shadowOffset.width');
    });

    it('binds a signal in a StyleSheet style on every view that uses it', async () => {
      const {registerStyle} = require('../LoomStyleIds');
      const fade = signal(1);
      const bound = {opacity: fade, transform: [{scale: 1}]};
      const plain = {width: 1, transform: [{scale: 1}]};
      registerStyle(bound);
      registerStyle(plain);
      for (const tag of [4, 5]) {
        const instance = makeView(tag);
        const props = {style: [plain, bound]};
        const resolved = resolveProps(instance, props);
        expect(resolved).not.toBe(props);
        expect(resolved.style[1].opacity).toBe(1);
        expect(instance.bindings.map(b => b.path)).toEqual(['style[1].opacity']);
      }
      const props = {style: plain};
      expect(resolveProps(makeView(6), props)).toBe(props);
    });

    it('keeps its bindings across a re-resolve with a new element, and drops the one that went', async () => {
      const scale = signal(1);
      const instance = makeView(4);
      instance.currentProps = resolveProps(instance, {style: {transform: [{scale}]}});
      const first = instance.bindings[0];
      instance.currentProps = resolveProps(instance, {style: {transform: [{scale}]}});
      expect(instance.bindings[0]).toBe(first);
      instance.currentProps = resolveProps(instance, {style: {width: 3}});
      expect(instance.bindings).toBeNull();
      scale.value = 4;
      await flushBound(); // JS-lane writes apply once per flush
      expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
    });
  });

  describe('native values', () => {
    const Sources = require('../LoomSources');

    it('binds a native value in a style key, a transform and a prop, and unbinds when they go', () => {
      const scroll = Sources.createScrollSource();
      const fade = scroll.y.interpolate([0, 100], [1, 0]);
      const instance = makeView(4);
      const plain = {width: 1};
      const resolved = resolveProps(instance, {
        progress: scroll.y,
        style: [plain, {opacity: fade, transform: [{translateY: scroll.y}, {scale: 2}]}],
      });
      expect(resolved.style[0]).toBe(plain);
      expect(resolved.style[1]).toEqual({opacity: 1, transform: [{translateY: 0}, {scale: 2}]});
      expect(resolved.progress).toBe(0);
      const spec = JSON.parse(instance.loomSourceJson);
      expect(Object.keys(spec.props).sort()).toEqual(['opacity', 'progress']);
      expect(spec.transform.map(([op]) => op)).toEqual(['translateY', 'scale']);

      const props = {style: [plain, {opacity: 0.5, transform: [{scale: 2}]}]};
      expect(resolveProps(instance, props)).toBe(props);
      expect(instance.loomSourceJson).toBeNull();
    });
  });

  describe('lifetime and errors', () => {
    it('does nothing and leaks nothing for a write after the bound view is disposed', async () => {
      const fade = signal(1);
      const instance = makeView(4);
      resolveProps(instance, {opacity: fade});
      disposeBindings(instance);
      fade.value = 0.2;
      await flushBound(); // JS-lane writes apply once per flush
      expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
      expect(observerCount(fade)).toBe(0);
    });

    it('drops pending native sets of a stopped surface', async () => {
      const fade = signal(1, {native: true});
      const instance = makeView(4);
      resolveProps(instance, {opacity: fade});
      fade.value = 0.5;
      clearContainer(1);
      await new Promise(resolve => setTimeout(resolve, 0));
      expect(nativeSetMany).not.toHaveBeenCalled();
    });

    it('goes on applying the other bindings when one value cannot be written', async () => {
      const source = signal(1, {native: false});
      const first = makeView(4);
      const second = makeView(6);
      first.currentProps = resolveProps(first, {opacity: source});
      second.currentProps = resolveProps(second, {opacity: source});
      LoomBuffer.writeUpdate.mockImplementationOnce(() => {
        throw new Error('cannot process');
      });
      let thrown = null;
      const schedule = jest.spyOn(require('scheduler'), 'unstable_scheduleCallback').mockImplementation((priority, task) => {
        try {
          task();
        } catch (error) {
          thrown = error;
        }
      });
      source.value = 2;
      await flushBound();
      schedule.mockRestore();
      expect(thrown.message).toBe('cannot process');
      expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(2);
      source.value = 3;
      await flushBound();
      expect(second.currentProps.opacity).toBe(3);
      expect(LoomBuffer.writeUpdate).toHaveBeenCalledTimes(4);
    });

    it('keeps the last value, reports once with the signal name, and recovers when a computed throws', async () => {
      const error = jest.spyOn(console, 'error').mockImplementation(() => {});
      const source = signal(1);
      let explode = false;
      const derived = computed(() => {
        const value = source.value; // read before throwing, so the computed stays subscribed
        if (explode) {
          throw new Error('boom');
        }
        return value * 2;
      }, {name: 'doubled'});
      const instance = makeView(4);
      instance.currentProps = resolveProps(instance, {opacity: derived});
      expect(() => {
        explode = true;
        source.value = 2;
      }).not.toThrow();
      await flushBound(); // JS-lane writes apply once per flush
      source.value = 3;
      await flushBound(); // JS-lane writes apply once per flush
      expect(error).not.toHaveBeenCalled(); // a render on its way may be about to remove the binding
      await new Promise(resolve => setTimeout(resolve, 130));
      expect(error).toHaveBeenCalledTimes(1);
      expect(error.mock.calls[0][0]).toMatch(/"doubled"/);
      expect(LoomBuffer.writeUpdate).not.toHaveBeenCalled();
      expect(instance.currentProps.opacity).toBe(2);
      explode = false;
      source.value = 4;
      await flushBound(); // JS-lane writes apply once per flush
      expect(LoomBuffer.writeUpdate.mock.calls[0][2].opacity).toBe(8);
      error.mockRestore();
    });
  });
});
