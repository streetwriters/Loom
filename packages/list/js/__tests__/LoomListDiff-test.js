/**
 * @format
 * @oncall react_native
 */

'use strict';

const {KeyInterner, diffData, extractKeys} = require('../LoomListDiff');

const keyOf = (item) => item.id;
const make = (...ids) => ids.map(id => ({id}));

describe('diffData', () => {
  it('reports no change for the same array', () => {
    const data = make('a', 'b');
    expect(diffData(data, ['a', 'b'], data, keyOf)).toBeNull();
  });

  it('finds an append by identity', () => {
    const old = make('a', 'b');
    const next = [...old, {id: 'c'}];
    expect(diffData(old, ['a', 'b'], next, keyOf)).toEqual({start: 2, deleteCount: 0, keys: ['c'], maybeChanged: []});
  });

  it('keeps the suffix and prefix apart when every key is unchanged and only the last item keeps its identity', () => {
    const old = make('a', 'b', 'c');
    const next = [{id: 'a'}, {id: 'b'}, old[2]];
    expect(diffData(old, ['a', 'b', 'c'], next, keyOf)).toEqual({start: 2, deleteCount: 0, keys: [], maybeChanged: [0, 1]});
  });

  it('checks only the changed item when the rest of a long list keeps its identity', () => {
    const old = make(...Array.from({length: 1000}, (_, i) => `k${i}`));
    const next = [{id: 'k0'}, ...old.slice(1)];
    const splice = diffData(old, old.map(item => item.id), next, keyOf);
    expect(splice?.maybeChanged).toEqual([0]);
  });

  it('finds a prepend by identity', () => {
    const old = make('a', 'b');
    const next = [{id: 'z'}, ...old];
    expect(diffData(old, ['a', 'b'], next, keyOf)).toEqual({start: 0, deleteCount: 0, keys: ['z'], maybeChanged: []});
  });

  it('finds a removal in the middle', () => {
    const old = make('a', 'b', 'c');
    const next = [old[0], old[2]];
    expect(diffData(old, ['a', 'b', 'c'], next, keyOf)).toEqual({start: 1, deleteCount: 1, keys: [], maybeChanged: []});
  });

  it('treats a refetch (new objects, same keys) as maybe-changed rows, not new ones', () => {
    const old = make('a', 'b', 'c');
    const next = make('a', 'b', 'c');
    const splice = diffData(old, ['a', 'b', 'c'], next, keyOf);
    expect(splice).not.toBeNull();
    expect(splice?.deleteCount).toBe(0);
    expect(splice?.keys).toEqual([]);
    expect([...(splice?.maybeChanged ?? [])].sort()).toEqual([0, 1, 2]);
  });

  it('keeps the middle small when a refetch also inserts', () => {
    const old = make('a', 'b', 'c');
    const next = make('a', 'x', 'b', 'c');
    const splice = diffData(old, ['a', 'b', 'c'], next, keyOf);
    expect(splice?.start).toBe(1);
    expect(splice?.deleteCount).toBe(0);
    expect(splice?.keys).toEqual(['x']);
  });

  it('handles an empty previous array', () => {
    const next = make('a', 'b');
    expect(diffData(null, [], next, keyOf)).toEqual({start: 0, deleteCount: 0, keys: ['a', 'b'], maybeChanged: []});
  });
});

describe('extractKeys', () => {
  it('gives duplicates a derived key', () => {
    const spy = jest.spyOn(console, 'error').mockImplementation(() => {});
    expect(extractKeys(make('a', 'a', 'b'), keyOf)).toEqual(['a', 'a#2', 'b']);
    spy.mockRestore();
  });
});

describe('KeyInterner', () => {
  it('interns names to stable positive ids', () => {
    const interner = new KeyInterner();
    const a = interner.intern('a');
    expect(a).toBeGreaterThan(0);
    expect(interner.intern('a')).toBe(a);
    expect(interner.nameOf(a)).toBe('a');
    expect(interner.intern('b')).not.toBe(a);
  });
});
