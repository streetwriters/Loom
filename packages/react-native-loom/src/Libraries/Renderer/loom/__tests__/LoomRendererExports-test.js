/**
 * The renderer is a drop-in for `ReactFabric`: what React Native, and the libraries that reach past it, read
 * from the renderer module must exist, and what the renderer reads from React Native's private interface must
 * exist there. Both lists are taken from the installed `react-native` at test time, so an RN version that adds
 * an export or renames a private member fails here instead of at runtime.
 *
 * Readers of the renderer module:
 * - `Libraries/ReactNative/RendererImplementation.js` (every `ReactFabric.<member>` it copies, and `render`);
 * - `Libraries/Renderer/shims/ReactFabric.js` (`stopSurface`, registered as `RN$stopSurface`);
 * - react-native-reanimated (`findHostInstance_DEPRECATED`, `dispatchCommand` through `findNodeHandle`),
 *   react-native-gesture-handler (`findHostInstance_DEPRECATED`), react-native-screens, react-native-svg and
 *   @shopify/flash-list (`findNodeHandle` from `react-native`, which is `RendererImplementation`'s).
 */
'use strict';

global.__DEV__ = false;

jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: () => true, hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
  defineKey: name => name, defineType: name => name, styleTable: {attrs: {}, process: {}},
}));
jest.mock('../LoomRNContract', () => ({
  createPublicInstance: jest.fn(),
  createPublicTextInstance: jest.fn(),
  createPublicRootInstance: jest.fn(() => null),
  deepFreezeAndThrowOnMutationInDev: () => {},
  ViewConfigRegistry: {get: () => ({validAttributes: {}})},
  insetsDiffer: () => false,
  pointsDiffer: () => false,
  sizesDiffer: () => false,
  matricesDiffer: () => false,
  deepDiffer: () => true,
  processColor: value => value,
  UIManager: {registerEventHandler: jest.fn()},
  RawEventEmitter: {},
  FeatureFlags: {},
  ErrorDialog: {showErrorDialog: () => false},
  dispatchNativeEvent: jest.fn(),
  getNodeFromPublicInstance: jest.fn(),
  getNativeTagFromPublicInstance: jest.fn(),
  getInternalInstanceHandleFromPublicInstance: jest.fn(),
}));

const fs = require('fs');
const path = require('path');

const RN = path.join(__dirname, '../../../../../../../node_modules/react-native');
const read = file => fs.readFileSync(path.join(RN, file), 'utf8');
const matches = (source, pattern) => [...source.matchAll(pattern)].map(match => match[1]);
const unique = list => [...new Set(list)].sort();

describe('the renderer module', () => {
  const Renderer = require('../LoomRenderer');
  const exported = Object.keys(Renderer).sort();

  // The list as it stands for React Native 0.89; the next two tests tie it to the installed React Native.
  it('exports exactly the members of ReactFabric, plus the reconciler', () => {
    expect(exported).toEqual(
      [
        'createPortal',
        'dispatchCommand',
        'findHostInstance_DEPRECATED',
        'findNodeHandle',
        'getNodeFromInternalInstanceHandle',
        'getPublicInstanceFromInternalInstanceHandle',
        'getPublicInstanceFromRootTag',
        'isChildPublicInstance',
        'reconciler',
        'render',
        'sendAccessibilityEvent',
        'stopSurface',
        'unmountComponentAtNode',
      ].sort(),
    );
  });

  it('has every export of the stock production renderer', () => {
    const stock = unique(matches(read('Libraries/Renderer/implementations/ReactFabric-prod.js'), /^exports\.(\w+) = /gm));
    expect(stock.length).toBeGreaterThan(8);
    expect(exported.filter(name => name !== 'reconciler')).toEqual(stock);
  });

  it('has every member RendererImplementation and the ReactFabric shim read', () => {
    const read1 = matches(read('Libraries/ReactNative/RendererImplementation.js'), /ReactFabric\.(\w+)/g);
    const read2 = matches(read('Libraries/Renderer/shims/ReactFabric.js'), /ReactFabric\.(\w+)/g);
    for (const name of unique([...read1, ...read2])) {
      expect(typeof Renderer[name]).toBe('function');
    }
  });

  it('has the members the libraries read from ReactFabric', () => {
    for (const name of ['findHostInstance_DEPRECATED', 'findNodeHandle', 'dispatchCommand', 'getPublicInstanceFromInternalInstanceHandle']) {
      expect(typeof Renderer[name]).toBe('function');
    }
  });
});

describe('React Native private interface', () => {
  it('has every member LoomRNContract reads from it', () => {
    const contract = fs.readFileSync(path.join(__dirname, '../LoomRNContract.js'), 'utf8');
    const read = unique(matches(contract, /PrivateInterface\.(\w+)/g));
    const provided = unique(matches(fs.readFileSync(path.join(RN, 'src/react-private-interface.js'), 'utf8'), /^ {2}get (\w+)\(/gm));
    expect(read.length).toBeGreaterThan(8);
    for (const name of read) {
      expect(provided).toContain(name);
    }
  });
});
