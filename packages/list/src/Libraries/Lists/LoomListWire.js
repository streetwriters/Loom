/**
 * The messages LoomList's controller sends to native: one `loom.list` channel (Libraries/Renderer/loom/LoomExtensions.js
 * `defineChannel`), the first number of a message says what it is. Read by ListManager (LoomListExtension.cpp).
 *
 * @flow
 * @format
 */

'use strict';

const {defineChannel, writeChannel} = require('../Renderer/loom/LoomBuffer');

const CONFIG = 1;
const SPLICE = 2;
const FIELDS = 3;
const COMMAND = 4;
const TEMPLATE = 5;
const CELL = 6;
const SIGNAL = 7;

const FIELD_NULL = 0;
const FIELD_NUMBER = 1;
const FIELD_BOOLEAN = 2;
const FIELD_VALUE = 3;

let channel = 0;

function send(tag: number, words: Array<number>, values: Array<mixed>) {
  if (channel === 0) {
    channel = defineChannel('loom.list');
  }
  writeChannel(channel, tag, words, values);
}

/** The list's settings, as numbers in the order of LoomListController.cpp `makeConfig`. */
function writeListConfig(tag: number, words: Array<number>) {
  send(tag, [CONFIG, ...words], []);
}

/** Rows replaced at `start`: `(key, type, flags)` per row. */
function writeListSplice(tag: number, start: number, deleteCount: number, keys: Array<number>, types: Array<number>, flags: Array<number>) {
  const count = keys.length;
  const words = new Array(4 + count * 3);
  words[0] = SPLICE;
  words[1] = start;
  words[2] = deleteCount;
  words[3] = count;
  for (let i = 0; i < count; i++) {
    words[4 + i * 3] = keys[i];
    words[5 + i * 3] = types[i];
    words[6 + i * 3] = flags[i];
  }
  send(tag, words, []);
}

/**
 * Item fields, merged: `changes[i]` is the item's `[slot, value, slot, value, ...]`. A number or a boolean is written in
 * place, a string or an object goes through the message's values, anything else is null.
 */
function writeListFields(tag: number, keys: Array<number>, changes: Array<Array<mixed>>) {
  const words = [FIELDS, keys.length];
  const values = [];
  for (let i = 0; i < keys.length; i++) {
    const change = changes[i];
    words.push(keys[i], change.length >> 1);
    for (let j = 0; j < change.length; j += 2) {
      const value = change[j + 1];
      words.push((change[j]: any));
      switch (typeof value) {
        case 'number':
          words.push(FIELD_NUMBER, value);
          break;
        case 'boolean':
          words.push(FIELD_BOOLEAN, value ? 1 : 0);
          break;
        case 'string':
          words.push(FIELD_VALUE, values.length);
          values.push(value);
          break;
        default:
          if (value !== null && typeof value === 'object') {
            words.push(FIELD_VALUE, values.length);
            values.push(value);
          } else {
            words.push(FIELD_NULL, 0);
          }
      }
    }
  }
  send(tag, words, values);
}

/** Binding programs, appended at `firstIndex` (LoomListBind.h). */
function writeListTemplate(tag: number, firstIndex: number, programs: mixed) {
  send(tag, [TEMPLATE, firstIndex], [programs]);
}

/** One cell, `{k: renderedKey, b: bindings}`. */
function writeListCell(tag: number, slot: number, cellTag: number, type: number, mode: number, payload: mixed) {
  send(tag, [CELL, slot, cellTag, type, mode], [payload]);
}

/** An item-scoped signal write, `[id, value, deleted]`. */
function writeListSignal(tag: number, key: number, payload: mixed) {
  send(tag, [SIGNAL, key], [payload]);
}

/** scrollToIndex (1), scrollToKey (2), scrollToOffset (3), scrollToEnd (4), scrollToStart (5), reorder settle (6). */
function writeListCommand(tag: number, command: number, a: number, b: number, c: number) {
  send(tag, [COMMAND, command, a, b, c], []);
}

module.exports = {
  writeListConfig,
  writeListSplice,
  writeListFields,
  writeListTemplate,
  writeListCell,
  writeListSignal,
  writeListCommand,
};
