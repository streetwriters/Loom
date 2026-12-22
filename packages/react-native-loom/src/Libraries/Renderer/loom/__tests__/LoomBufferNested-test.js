/**
 * A nested attribute set in a view config (a prop whose config is an object of attributes, like `style`): as in
 * Fabric, its value's keys reach the native view as top-level props, each with the set's own `process`.
 */
'use strict';

global.__DEV__ = false;
jest.mock('../LoomRNContract', () => ({
  deepDiffer: (a, b) => JSON.stringify(a) !== JSON.stringify(b),
  processColor: value => value,
}));

const K_NUMBER = 0;
const K_RESET = 3;
const K_STRING = 4;
const OP_UPDATE = 7;

describe('LoomBuffer nested attribute sets', () => {
  let Buffer;
  let commits;
  beforeEach(() => {
    jest.resetModules();
    commits = [];
    global.nativeFabricUIManager = {
      loomCommit: (rootTag, defs, defsLength, ops, opsLength, side) => {
        commits.push({ops: Array.from(new Float64Array(ops).subarray(0, opsLength))});
      },
    };
    Buffer = require('../LoomBuffer');
  });

  function makeType() {
    const valid = {shadow: {offsetX: true, tint: {process: value => 'p-' + value}}, opacity: true};
    return {id: Buffer.defineType('RCTLib'), name: 'RCTLib', valid, attrs: Object.create(null), process: Object.create(null), diffs: Object.create(null), nested: Object.create(null)};
  }

  it('writes the keys of a nested set (arrays merged) as props of their own', () => {
    const type = makeType();
    Buffer.writeProps(type, {shadow: [{offsetX: 1}, {tint: 'red', unknown: 3}], opacity: 0.5});
    Buffer.commit(1);
    const offsetX = Buffer.defineKey('offsetX');
    const tint = Buffer.defineKey('tint');
    const opacity = Buffer.defineKey('opacity');
    const ops = commits[0].ops;
    // count, then [key * 8 + kind, value] pairs; the string's value is its interned id
    expect(ops[0]).toBe(3);
    expect(ops.slice(1, 3)).toEqual([offsetX * 8 + K_NUMBER, 1]);
    expect(ops[3]).toBe(tint * 8 + K_STRING);
    expect(ops.slice(5, 7)).toEqual([opacity * 8 + K_NUMBER, 0.5]);
  });

  it('lets a prop after `style` win over a style that sets it, and the style over a prop before it', () => {
    const reader = require('../../../../../tests/helpers/wireModel').createReader();
    global.nativeFabricUIManager.loomCommit = (...args) => reader.commit(...args);
    const type = {...makeType(), valid: {opacity: true}, attrs: Object.create(null)};
    Buffer.addStyleSource({opacity: true});
    const create = (tag, props) => {
      Buffer.writeCreate(tag, type.id, 0, 1, -1);
      Buffer.writeProps(type, props, true);
      Buffer.endOp();
    };
    create(2, {style: [{opacity: 0.2}], opacity: 0.5});
    create(4, {opacity: 0.5, style: [{opacity: 0.2}]});
    Buffer.commit(1);
    expect(reader.snapshot(1).map(view => view.style.opacity)).toEqual([0.5, 0.2]);
  });

  it('sends only changed keys of a nested set and resets the removed ones', () => {
    const type = makeType();
    const instance = {nativeTag: 7, type, propCount: 1};
    Buffer.writeProps(type, {shadow: {offsetX: 1, tint: 'red'}});
    Buffer.commit(1);
    Buffer.writeUpdate(instance, {shadow: {offsetX: 1, tint: 'red'}}, {shadow: {offsetX: 2}});
    Buffer.commit(1);
    const offsetX = Buffer.defineKey('offsetX');
    const tint = Buffer.defineKey('tint');
    const ops = commits[1].ops;
    expect(ops.slice(0, 7)).toEqual([OP_UPDATE, 7, 2, offsetX * 8 + K_NUMBER, 2, tint * 8 + K_RESET, 0]);
  });

  it('resets every key when the nested prop is removed', () => {
    const type = makeType();
    const instance = {nativeTag: 7, type, propCount: 1};
    Buffer.writeProps(type, {shadow: {offsetX: 1}});
    Buffer.commit(1);
    Buffer.writeUpdate(instance, {shadow: {offsetX: 1}}, {});
    Buffer.commit(1);
    const offsetX = Buffer.defineKey('offsetX');
    expect(commits[1].ops.slice(0, 5)).toEqual([OP_UPDATE, 7, 1, offsetX * 8 + K_RESET, 0]);
  });
});
