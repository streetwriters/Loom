/**
 * LoomList's data diff: one splice per data change, found by identity first and by key second.
 *
 * Pure functions over arrays, with no React and no native calls, so the cases are plain jest tests.
 *
 * @flow strict
 * @format
 */

'use strict';

/** The interned key for each item key: native keys are small integers (doubles in the buffer), 0 is "no key". */
class KeyInterner {
  _ids: Map<string, number> = new Map();
  _names: Array<string> = [''];
  /** Duplicates get a derived key (`key#2`) in production, so every item still renders. */
  _seen: Map<string, number> = new Map();

  intern(name: string): number {
    let id = this._ids.get(name);
    if (id === undefined) {
      id = this._names.length;
      this._ids.set(name, id);
      this._names.push(name);
    }
    return id;
  }

  nameOf(id: number): string {
    return this._names[id];
  }

  size(): number {
    return this._names.length - 1;
  }
}

export type DataSplice = {
  /** The first changed index. */
  start: number,
  /** How many old rows the splice replaces. */
  deleteCount: number,
  /** The key names of the new rows in the replaced range. */
  keys: Array<string>,
  /** The indices (in the new data) of items inside the unchanged prefix or suffix whose object changed. */
  maybeChanged: Array<number>,
};

/**
 * The splice that turns `previous` into `next`, or null when nothing changed.
 *
 * 1. The same array is no change.
 * 2. The common prefix and suffix by item identity: an unchanged object is an unchanged row.
 * 3. When identity misses (a refetch makes new objects for every row), the prefix and suffix are extended by key. A key
 *    at the same position is "maybe changed", not new: it is reported in `maybeChanged` so only those rows are projected
 *    again, and the middle stays small.
 */
function diffData<T>(
  previous: ?$ReadOnlyArray<T>,
  previousKeys: $ReadOnlyArray<string>,
  next: $ReadOnlyArray<T>,
  keyOf: (item: T, index: number) => string,
): ?DataSplice {
  if (previous === next) {
    return null;
  }
  const oldLength = previous == null ? 0 : previous.length;
  const newLength = next.length;
  const old = previous == null ? [] : previous;
  const limit = Math.min(oldLength, newLength);

  let prefix = 0;
  while (prefix < limit && old[prefix] === next[prefix]) {
    prefix++;
  }
  let suffix = 0;
  while (suffix < limit - prefix && old[oldLength - 1 - suffix] === next[newLength - 1 - suffix]) {
    suffix++;
  }

  const maybeChanged: Array<number> = [];
  // Identity missed somewhere in the middle: continue by key from both ends.
  let keyPrefix = prefix;
  while (keyPrefix < limit && keyOf(next[keyPrefix], keyPrefix) === previousKeys[keyPrefix]) {
    maybeChanged.push(keyPrefix);
    keyPrefix++;
  }
  let keySuffix = Math.min(suffix, limit - keyPrefix);
  while (keySuffix < limit - keyPrefix) {
    const newIndex = newLength - 1 - keySuffix;
    if (keyOf(next[newIndex], newIndex) !== previousKeys[oldLength - 1 - keySuffix]) {
      break;
    }
    maybeChanged.push(newIndex);
    keySuffix++;
  }

  const start = keyPrefix;
  const deleteCount = oldLength - keyPrefix - keySuffix;
  const insertCount = newLength - keyPrefix - keySuffix;
  if (deleteCount === 0 && insertCount === 0 && maybeChanged.length === 0) {
    return null;
  }
  const keys: Array<string> = new Array(insertCount);
  for (let i = 0; i < insertCount; i++) {
    keys[i] = keyOf(next[start + i], start + i);
  }
  return {start, deleteCount, keys, maybeChanged};
}

/** The key names of `data`, once. Duplicates get a derived name in production and an error in development. */
function extractKeys<T>(data: $ReadOnlyArray<T>, keyOf: (item: T, index: number) => string): Array<string> {
  const keys: Array<string> = new Array(data.length);
  const seen: Map<string, number> = new Map();
  for (let i = 0; i < data.length; i++) {
    let key = keyOf(data[i], i);
    const count = seen.get(key);
    if (count !== undefined) {
      if (__DEV__) {
        console.error(
          `LoomList: duplicate key "${key}" at index ${i} (first seen at ${String(count)}). Keys must be unique.`,
        );
      }
      let n = 2;
      while (seen.has(key + '#' + n)) {
        n++;
      }
      seen.set(key, count);
      key = key + '#' + n;
    }
    seen.set(key, i);
    keys[i] = key;
  }
  return keys;
}

module.exports = {KeyInterner, diffData, extractKeys};
