/**
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 *
 * @flow strict-local
 * @format
 */

'use strict';

const Sources = require('../LoomSources');

describe('createSource', () => {
  afterEach(() => {
    delete global.nativeFabricUIManager;
  });

  it('gives each channel as a native value and publishes through the host', () => {
    const ids = new Map();
    const set = jest.fn();
    global.nativeFabricUIManager = {
      loomSourceRegister: (name, count) => {
        if (!ids.has(name)) {
          ids.set(name, 0x40000001 + ids.size);
        }
        return ids.get(name);
      },
      loomSourceSet: set,
      loomSourceRead: jest.fn(() => 7),
    };
    const source = Sources.createSource('acme.scene', ['yaw', 'pitch']);
    expect(source.id).toBe(0x40000001);
    expect(Sources.toSpec(source.pitch.mul(2))).toEqual({v: 1, e: ['mul', ['source', 0x40000001, 1], 2]});
    source.set('yaw', 0.5);
    source.set({pitch: 1.5});
    source.set(1, 2);
    expect(set.mock.calls).toEqual([
      [0x40000001, 0, 0.5],
      [0x40000001, 1, 1.5],
      [0x40000001, 1, 2],
    ]);
    expect(source.read('yaw')).toBe(7);
    expect(Sources.createSource('acme.scene', ['yaw', 'pitch']).id).toBe(source.id);
  });

  it('rejects bad names, channels and values', () => {
    global.nativeFabricUIManager = {loomSourceRegister: () => 1, loomSourceSet: jest.fn(), loomSourceRead: () => 0};
    expect(() => Sources.createSource('', ['a'])).toThrow(/name first/);
    expect(() => Sources.createSource('a.b', ['id'])).toThrow(/channel/);
    expect(() => Sources.createSource('a.b', ['x', 'x'])).toThrow(/twice/);
    const source = Sources.createSource('a.b', 2);
    expect(() => source.set('nope', 1)).toThrow(/no channel/);
    expect(() => source.set(0, NaN)).toThrow(/numbers/);
    expect(() => Sources.toSpec(3)).toThrow(/native value/);
    expect(() => Sources.asProp(3)).toThrow(/native value/);
    expect(Sources.asProp(source[0])).toBe(source[0]);
  });

  it('works without the Loom host: nothing is published and reads give 0', () => {
    const source = Sources.createSource('acme.scene', ['yaw']);
    source.set('yaw', 1);
    expect(source.read('yaw')).toBe(0);
    expect(Sources.isNativeValue(source.yaw)).toBe(true);
  });

  it('settles and halts a channel through the host', () => {
    const settle = jest.fn();
    const halt = jest.fn();
    global.nativeFabricUIManager = {loomSourceRegister: () => 0x40000009, loomSourceSet: jest.fn(), loomSourceRead: () => 0, loomSourceSettle: settle, loomSourceHalt: halt};
    const source = Sources.createSource('acme.motor', ['angle']);
    source.settle('angle', {to: 90, velocity: 40, snap: [0, 90]});
    source.halt(0);
    expect(settle).toHaveBeenCalledWith(0x40000009, 0, {to: 90, velocity: 40, snap: [0, 90]});
    expect(halt).toHaveBeenCalledWith(0x40000009, 0);
    expect(() => source.settle('angle', {snap: ['a']})).toThrow(/snap/);
    expect(() => source.settle('angle', {to: NaN})).toThrow(/number/);
  });

  it('defines a kind of per-view source and finds its prop', () => {
    global.nativeFabricUIManager = {loomSourceKind: jest.fn((name, count) => 17)};
    const kind = Sources.defineSourceKind('acme.video', {channels: ['time', 'duration'], prop: 'progressSource'});
    expect(kind.id).toBe(17);
    expect(Sources.getSourceProps()).toEqual(expect.arrayContaining(['onScroll', 'onTouchStart', 'onPointerMove', 'progressSource']));
    const made = kind.create();
    expect(Sources.isSource(made)).toBe(true);
    expect(Sources.producersOf(made)).toEqual([[17, expect.any(Number)]]);
    expect(Sources.toSpec(made.duration).e[0]).toBe('source');
    expect(Sources.defineSourceKind('acme.video', {channels: ['time', 'duration'], prop: 'progressSource'})).toBe(kind);
    expect(() => Sources.defineSourceKind('acme.video', {channels: ['time'], prop: 'progressSource'})).toThrow(/already defined/);
    expect(() => Sources.defineSourceKind('loom.mine', {channels: ['a'], prop: 'p'})).toThrow(/Loom's own/);
    expect(() => Sources.defineSourceKind('acme.x', {channels: ['name'], prop: 'p'})).toThrow(/channels/);
    expect(() => Sources.defineSourceKind('acme.y', {channels: ['a']})).toThrow(/prop/);
  });
});

describe('linkSource', () => {
  afterEach(() => {
    delete global.nativeFabricUIManager;
  });

  it('reads the followed value, else stores the current one for the views about to be bound', () => {
    const handle = {value: undefined};
    const set = jest.fn();
    global.nativeFabricUIManager = {loomSourceLink: jest.fn(() => handle), loomSourceSet: set, loomSourceRead: () => 0};
    let now = 0.25;
    const unlinked = jest.fn();
    const value = Sources.linkSource('shared', () => now, unlinked);
    const half = value.mul(2);
    const id = Sources.toSpec(value).e[1];
    expect(Sources.initialOf(half.tree)).toBe(0.5);
    now = 0.5;
    expect(half.get()).toBe(1);
    expect(set).toHaveBeenLastCalledWith(id, 0, 0.5);
    const stored = set.mock.calls.length;
    handle.value = 3;
    expect(half.get()).toBe(6);
    expect(set).toHaveBeenCalledTimes(stored);
    expect(Sources.toSpec(half)).toEqual({v: 1, e: ['mul', ['source', id, 0], 2]});
    expect(unlinked).not.toHaveBeenCalled();
  });

  it('keeps the first value when no library follows it', () => {
    global.nativeFabricUIManager = {loomSourceLink: () => null, loomSourceSet: jest.fn(), loomSourceRead: () => 0};
    const unlinked = jest.fn();
    expect(Sources.linkSource('shared', () => 4, unlinked).get()).toBe(4);
    expect(unlinked).toHaveBeenCalledTimes(1);
  });
});
