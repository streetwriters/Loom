/**
 * What the signal graph lets go of, and store writes that must not observe themselves.
 */
'use strict';

const {signal, computed, effect, observerCount, renderTracker, beginTrack, endTrack, stopTrack} = require('../LoomSignals');
const {createStore, snapshot} = require('../LoomStore');

describe('computed values nothing observes', () => {
  it('leave their sources and take their value back without running again', () => {
    const source = signal(2);
    let runs = 0;
    const double = computed(() => {
      runs++;
      return source.value * 2;
    });
    const quad = computed(() => double.value * 2);
    const seen = [];
    let stop = effect(() => {
      seen.push(quad.value);
    });
    expect(observerCount(source)).toBe(1);
    stop();
    expect(observerCount(source)).toBe(0);
    stop = effect(() => {
      seen.push(quad.value);
    });
    expect(runs).toBe(1);
    expect(observerCount(source)).toBe(1);
    source.value = 3;
    expect(seen).toEqual([8, 8, 12]);
    stop();
    source.value = 4;
    expect(quad.peek()).toBe(16);
  });

  it('keep a render that reads the same values linked, and drop what it stops reading', () => {
    const a = signal(1);
    const b = signal(1);
    let runs = 0;
    const sum = computed(() => {
      runs++;
      return a.value + 1;
    });
    const tracker = renderTracker();
    const render = both => {
      beginTrack(tracker);
      const out = sum.value + (both ? b.value : 0);
      endTrack(tracker);
      return out;
    };
    render(true);
    render(true);
    expect(runs).toBe(1);
    expect(observerCount(b)).toBe(1);
    render(false);
    expect(observerCount(b)).toBe(0);
    expect(observerCount(a)).toBe(1);
    stopTrack(tracker);
    expect(observerCount(a)).toBe(0);
  });
});

describe('stores', () => {
  it('an effect that pushes to a list does not run again for its own write', () => {
    const trigger = signal(0);
    const store = createStore({log: []});
    let runs = 0;
    const stop = effect(() => {
      runs++;
      store.log.push(trigger.value);
    });
    trigger.value = 1;
    expect(runs).toBe(2);
    expect(snapshot(store).log).toEqual([0, 1]);
    stop();
  });

  it('hold frozen objects, at the root and inside', () => {
    const store = createStore(Object.freeze({user: Object.freeze({name: 'Ann'}), tags: Object.freeze(['a'])}));
    const names = [];
    const stop = effect(() => {
      names.push(store.user.name + store.tags.length);
    });
    store.user.name = 'Bo';
    store.tags.push('b');
    store.user = Object.freeze({name: 'Cy'});
    expect(names).toEqual(['Ann1', 'Bo1', 'Bo2', 'Cy2']);
    const copy = snapshot(store);
    store.saved = copy;
    store.saved.user.name = 'Di';
    expect(copy.user.name).toBe('Cy');
    stop();
  });

  it('copy a part that holds itself', () => {
    const store = createStore({node: {name: 'a'}});
    store.node.self = store.node;
    const copy = snapshot(store);
    expect(copy.node.self).toBe(copy.node);
    store.node.name = 'b';
    expect(snapshot(store).node.self.name).toBe('b');
    expect(copy.node.name).toBe('a');
  });
});
