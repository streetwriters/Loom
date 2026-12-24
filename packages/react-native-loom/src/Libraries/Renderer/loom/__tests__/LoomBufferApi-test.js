/**
 * Props and style keys a library defines (`defineProp`, `defineStyle`): an `expand` writes the props and style keys its
 * value stands for in its place, sends only what changed, and resets what it stopped emitting.
 */
'use strict';
global.__DEV__ = false;
jest.mock('../LoomRNContract', () => {
  const configs = new Map();
  return {
    deepDiffer: (a, b) => JSON.stringify(a) !== JSON.stringify(b),
    processColor: value => value,
    ViewConfigRegistry: {
      register: (name, make) => configs.set(name, make),
      get: name => configs.get(name)(),
    },
  };
});
const K_NUMBER = 0, K_STRING = 4, K_RESET = 3;

describe('LoomBuffer and the Loom API', () => {
  let Buffer, Ext, commits;
  beforeEach(() => {
    jest.resetModules();
    commits = [];
    global.nativeFabricUIManager = {
      loomCommit: (rootTag, defs, dl, ops, ol) => commits.push(Array.from(new Float64Array(ops).subarray(0, ol))),
    };
    Buffer = require('../LoomBuffer');
    Ext = require('../LoomApi');
  });
  const makeType = valid => ({
    id: Buffer.defineType('RCTView'),
    name: 'RCTView',
    valid,
    styled: true,
    expanding: Object.keys(valid).filter(k => valid[k] != null && typeof valid[k].expand === 'function'),
    attrs: Object.create(null),
    process: Object.create(null),
    diffs: Object.create(null),
    nested: Object.create(null),
  });
  const cssType = (options = {}) => {
    const valid = {style: {}};
    Ext.defineProp('css', {expand: v => ({backgroundColor: v.bg, opacity: v.o}), ...options});
    Ext.extend('RCTView', valid);
    Ext.defineStyle('backgroundColor', {});
    Ext.defineStyle('opacity', {});
    return makeType(valid);
  };

  it('expands a prop into a style layer and resets removed keys on update', () => {
    const type = cssType();
    const inst = {nativeTag: 7, type, propCount: 1};
    Buffer.writeProps(type, {css: {bg: 1, o: 0.5}});
    Buffer.commit(1);
    const bg = Buffer.defineKey('backgroundColor'), op = Buffer.defineKey('opacity');
    // No prop entries; a style section of two entries.
    expect(commits[0].slice(0, 6)).toEqual([0, 2, bg * 8 + K_NUMBER, 1, op * 8 + K_NUMBER, 0.5]);
    Buffer.writeUpdate(inst, {css: {bg: 1, o: 0.5}}, {css: {bg: 2}});
    Buffer.commit(1);
    // OP_UPDATE, tag, no prop entries; the style in full, since opacity is gone.
    expect(commits[1].slice(0, 6)).toEqual([7, 7, 0, 1, bg * 8 + K_NUMBER, 2]);
  });

  it("keeps the element's style over an expansion when only the expansion changes", () => {
    const type = cssType();
    const style = {backgroundColor: 9};
    Buffer.writeProps(type, {css: {bg: 1}, style});
    Buffer.writeUpdate({nativeTag: 7, type, propCount: 2}, {css: {bg: 1}, style}, {css: {bg: 2}, style});
    Buffer.commit(1);
    const bg = Buffer.defineKey('backgroundColor');
    const ops = commits[0];
    // The update's style section is written in full, the element's own value last.
    const update = ops.lastIndexOf(7) - 1;
    expect(ops.slice(update, update + 8)).toEqual([7, 7, 0, 2, bg * 8 + K_NUMBER, 2, bg * 8 + K_NUMBER, 9]);
  });

  it("puts an expansion of precedence 'above' over the element's style", () => {
    const type = cssType({precedence: 'above'});
    Buffer.writeProps(type, {css: {bg: 1}, style: {backgroundColor: 9}});
    Buffer.commit(1);
    const bg = Buffer.defineKey('backgroundColor');
    expect(commits[0].slice(0, 6)).toEqual([0, 2, bg * 8 + K_NUMBER, 9, bg * 8 + K_NUMBER, 1]);
  });

  it('writes nothing when neither the expansion nor the style changed', () => {
    const type = cssType();
    const css = {bg: 1};
    const style = {opacity: 1};
    Buffer.writeProps(type, {css, style});
    Buffer.commit(1);
    expect(Buffer.writeUpdate({nativeTag: 7, type, propCount: 2}, {css, style}, {css, style})).toBe(false);
  });

  it('makes a type of a view config that mounts as another view, as Fabric does', () => {
    const {ViewConfigRegistry} = require('../LoomRNContract');
    const Types = require('../LoomTypes');
    ViewConfigRegistry.register('div', () => ({uiViewClassName: 'RCTView', validAttributes: {opacity: true}}));
    Ext.defineProp('css', {on: 'View', expand: v => ({opacity: v})});
    const type = Types.getType('div');
    expect(type.host).toBe('RCTView');
    expect(type.styled).toBe(false);
    expect(typeof type.valid.css).toBe('object');
    expect(Ext.matches(['div'], 'div', 'RCTView')).toBe(true);
    expect(Ext.matches(['Text'], 'div', 'RCTView')).toBe(false);
  });

  it("leaves an element's style out when it takes none", () => {
    const valid = {};
    Ext.defineProp('css', {expand: v => ({opacity: v})});
    Ext.extend('RCTView', valid);
    Ext.defineStyle('opacity', {});
    const type = {...makeType(valid), styled: false};
    Buffer.writeProps(type, {css: 0.5, style: {opacity: 1, width: 3}});
    Buffer.commit(1);
    const op = Buffer.defineKey('opacity');
    expect(commits[0].slice(0, 4)).toEqual([0, 1, op * 8 + K_NUMBER, 0.5]);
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

  it('sends a message for a view to the surface of the view', async () => {
    const roots = [];
    global.nativeFabricUIManager.loomCommit = jest.fn(root => roots.push(root));
    Buffer.commit(1);
    const send = Ext.defineChannel('acme.focus');
    send({__nativeTag: 5, __internalInstanceHandle: {stateNode: {container: {containerTag: 11}}}}, [1], []);
    await Promise.resolve();
    send(6, [1], []);
    await Promise.resolve();
    expect(roots).toEqual([1, 11, 11]);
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

  it('skips style keys disabled on a component viewConfig (inline and registered styles)', () => {
    const {STYLE_ID_KEY, registerStyle} = require('../LoomStyleIds');
    Buffer.addStyleSource({display: true, opacity: true}, 'RCTView.style');
    const viewStyle = {display: true, opacity: true};
    const screenViewConfig = {validAttributes: {style: viewStyle}};
    const screenType = {
      ...makeType(screenViewConfig.validAttributes),
      name: 'RNSScreen',
      viewConfig: screenViewConfig,
    };
    const viewType = {
      ...makeType({style: viewStyle}),
      name: 'RCTView',
      viewConfig: {validAttributes: {style: viewStyle}},
    };

    // Mutate screenViewConfig.validAttributes.style after creation, as react-native-screens does in its ref callback.
    screenViewConfig.validAttributes.style = {...viewStyle, display: null};

    const registered = {display: 'none', opacity: 0.5};
    registerStyle(registered);

    const displayKey = Buffer.defineKey('display');
    const opacityKey = Buffer.defineKey('opacity');

    // Inline style on RNSScreen: display is skipped, opacity is kept.
    Buffer.writeProps(screenType, {style: {display: 'none', opacity: 0.5}});
    Buffer.commit(1);
    expect(commits[0].slice(0, 4)).toEqual([0, 1, opacityKey * 8 + K_NUMBER, 0.5]);

    // Registered StyleSheet style on RNSScreen: expanded and filtered so display is skipped.
    commits.length = 0;
    Buffer.writeProps(screenType, {style: [registered]});
    Buffer.commit(1);
    expect(commits[0].slice(0, 4)).toEqual([0, 1, opacityKey * 8 + K_NUMBER, 0.5]);

    // Regular RCTView still emits display normally.
    commits.length = 0;
    Buffer.writeProps(viewType, {style: {display: 'none', opacity: 0.5}});
    Buffer.commit(1);
    expect(commits[0][1]).toBe(2);
    expect(commits[0].some(word => (word >> 3) === displayKey)).toBe(true);
  });
});
