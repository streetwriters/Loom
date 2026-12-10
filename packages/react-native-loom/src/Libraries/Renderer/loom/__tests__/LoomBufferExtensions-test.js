/**
 * Props and style keys a library defines (`defineProp`, `defineStyle`): an `expand` writes the props and style keys its
 * value stands for in its place, sends only what changed, and resets what it stopped emitting.
 */
'use strict';
global.__DEV__ = false;
jest.mock('../LoomRNContract', () => ({
  deepDiffer: (a, b) => JSON.stringify(a) !== JSON.stringify(b),
  processColor: value => value,
}));
const K_NUMBER = 0, K_STRING = 4, K_RESET = 3;

describe('LoomBuffer extensions', () => {
  let Buffer, Ext, commits;
  beforeEach(() => {
    jest.resetModules();
    commits = [];
    global.nativeFabricUIManager = {
      loomCommit: (rootTag, defs, dl, ops, ol) => commits.push(Array.from(new Float64Array(ops).subarray(0, ol))),
    };
    Buffer = require('../LoomBuffer');
    Ext = require('../LoomExtensions');
  });
  const makeType = valid => ({id: Buffer.defineType('RCTView'), name: 'RCTView', valid, attrs: Object.create(null), process: Object.create(null), diffs: Object.create(null), nested: Object.create(null)});

  it('expands a prop into style keys and resets removed ones on update', () => {
    const valid = {};
    Ext.defineProp('css', {expand: v => ({backgroundColor: v.bg, opacity: v.o})});
    Ext.extend('RCTView', valid);
    valid.style = {};
    Ext.defineStyle('backgroundColor', {});
    Ext.defineStyle('opacity', {});
    const type = makeType(valid);
    const inst = {nativeTag: 7, type, propCount: 1};
    Buffer.writeProps(type, {css: {bg: 1, o: 0.5}});
    Buffer.commit(1);
    const bg = Buffer.defineKey('backgroundColor'), op = Buffer.defineKey('opacity');
    expect(commits[0].slice(1, 5)).toEqual([bg * 8 + K_NUMBER, 1, op * 8 + K_NUMBER, 0.5]);
    Buffer.writeUpdate(inst, {css: {bg: 1, o: 0.5}}, {css: {bg: 2}});
    Buffer.commit(1);
    const ops = commits[1];
    // OP_UPDATE, tag, count: backgroundColor changed, opacity reset; then the empty style section.
    expect(ops.slice(0, 7)).toEqual([7, 7, 2, bg * 8 + K_NUMBER, 2, op * 8 + K_RESET, 0]);
  });

  it('expands a style key', () => {
    Ext.defineStyle('size', {expand: n => ({width: n, height: n})});
    Ext.defineStyle('width', {}); Ext.defineStyle('height', {});
    const type = makeType({});
    Buffer.writeProps(type, {style: {size: 10}});
    Buffer.commit(1);
    const w = Buffer.defineKey('width'), h = Buffer.defineKey('height');
    expect(commits[0]).toContain(w * 8 + K_NUMBER);
    expect(commits[0]).toContain(h * 8 + K_NUMBER);
  });

  it('refuses a name defined twice unless the second replaces it', () => {
    Ext.defineProp('x', {});
    expect(() => Ext.defineProp('x', {})).toThrow(/already defined/);
    expect(() => Ext.defineStyle('s', {})).not.toThrow();
    expect(() => Ext.defineStyle('s', {})).toThrow(/already defined/);
    expect(() => Ext.defineProp('x', {takesOver: true})).not.toThrow();
  });

  it('writes channel messages in order and defines the channel once', () => {
    const send = Ext.defineChannel('acme.scroll');
    Ext.defineChannel('acme.scroll');
    send(5, [1, 2], []);
    send(6, [3], []);
    Buffer.commit(1);
    const ops = commits[0];
    // OP_CHANNEL (18), channel 1, tag, 2 numbers, 0 values; then the second message.
    expect(ops.slice(0, 12)).toEqual([18, 1, 5, 2, 1, 2, 0, 18, 1, 6, 1, 3]);
  });
});
