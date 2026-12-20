/**
 * The template words of the commit buffer (LoomCommitFormat.h `DefineTemplate` / `Instantiate`, read by
 * LoomCommitReader.cpp): a template is defined once in `defs`, and an instance sends only its own values in the ops.
 */
'use strict';

global.__DEV__ = false;
jest.mock('../LoomRNContract', () => ({deepDiffer: () => true, processColor: value => value}));

describe('LoomBuffer templates', () => {
  let Buffer;
  let commits;
  beforeEach(() => {
    jest.resetModules();
    commits = [];
    global.nativeFabricUIManager = {
      loomCommit: (rootTag, defs, defsLength, ops, opsLength, side) => {
        commits.push({
          defs: Array.from(new Float64Array(defs).subarray(0, defsLength)),
          ops: Array.from(new Float64Array(ops).subarray(0, opsLength)),
          side: side.slice(),
        });
      },
    };
    Buffer = require('../LoomBuffer');
  });

  it('flags an instance whose root carries cloned props, and writes them after its dynamic entries', () => {
    const opacity = Buffer.defineKey('opacity');
    const accessible = Buffer.defineKey('accessible');
    const type = {id: Buffer.defineType('RCTView'), valid: {}, attrs: {opacity, accessible}, process: {}, diffs: {}};
    const id = Buffer.defineTemplate([{kind: 0, type, parentIndex: -1, handleSource: 0, flags: 8, props: {}, style: undefined, text: null}]);
    Buffer.writeInstantiate(id | Buffer.INSTANTIATE_ROOT_EXTRAS, 10, 3, Buffer.sideIndex({}));
    Buffer.writeDynamicEntries(type, ['opacity', 0], [0.5]);
    Buffer.writePropEntries(type, {accessible: true});
    Buffer.commit(1);
    const ops = commits[0].ops;
    const at = ops.indexOf(16);
    expect(ops[at + 1] & (1 << 30)).not.toBe(0);
    expect(ops[at + 1] & ~(1 << 30)).toBe(id);
    expect(ops[at + 5]).toBe(1); // one dynamic entry, then the extras block
  });

  it('defines a template once and writes an instance as its values only', () => {
    const opacity = Buffer.defineKey('opacity');
    const nativeID = Buffer.defineKey('nativeID');
    const width = Buffer.defineKey('width');
    Buffer.styleTable.attrs.width = width;
    const type = {id: Buffer.defineType('RCTView'), valid: {}, attrs: {opacity, nativeID}, process: {}, diffs: {}};
    const id = Buffer.defineTemplate([
      {kind: 0, type, parentIndex: -1, handleSource: 0, flags: 8, props: {nativeID: 'a'}, style: {width: 5}, text: null},
      {kind: 1, parentIndex: 0, flags: 32, text: null},
      {kind: 2},
    ]);
    const handle = {};
    Buffer.writeInstantiate(id, 10, 3, Buffer.sideIndex(handle));
    Buffer.writeDynamicEntries(type, ['opacity', 0, 'style', 1], [0.5, {width: 1}]);
    Buffer.writeWord(Buffer.sideIndex('hi'));
    Buffer.commit(1);

    const {defs, ops, side} = commits[0];
    const at = defs.indexOf(15);
    // The DEFINE_STRING of 'a', written before the template (definitions before it are [op, id, side] triples).
    let stringId = -1;
    for (let i = 0; i < at; i += 3) {
      if (defs[i] === 3 && side[defs[i + 2]] === 'a') {
        stringId = defs[i + 1];
      }
    }
    expect(defs.slice(at)).toEqual([
      15, id, 3,
      // the element: type, parent, handle source, flags, static props, static style, no static inline text
      0, type.id, -1, 0, 8, 1, nativeID * 8 + 4, stringId, 1, width * 8 + 0, 5, -1,
      // the raw text: parent, flags, its text comes with each instance
      1, 0, 32, -1,
      // a skipped node
      2,
    ]);
    // The instance: head, then the element's dynamic entries (its style is not among them), then the text.
    expect(ops.slice(0, 5)).toEqual([16, id, 10, 3, side.indexOf(handle)]);
    expect(ops.slice(5)).toEqual([1, opacity * 8 + 0, 0.5, side.indexOf('hi')]);
  });

  it('numbers templates in order', () => {
    const type = {id: Buffer.defineType('RCTView'), valid: {}, attrs: {}, process: {}, diffs: {}};
    const node = {kind: 0, type, parentIndex: -1, handleSource: 0, flags: 0, props: {}, style: undefined, text: null};
    expect(Buffer.defineTemplate([node])).toBe(1);
    expect(Buffer.defineTemplate([node])).toBe(2);
  });
});
