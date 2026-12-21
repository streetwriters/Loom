/**
 * The host config against the reconciler the *bundle* resolves (react-reconciler 0.34 from the
 * workspace root — not the 0.31 copy under apps/loom-bench-app/node_modules). A non-hydrating
 * render must complete without React calling any host method we do not implement: the guard below
 * throws with the missing name, which is exactly how `flushHydrationEvents` broke every commit.
 */
'use strict';

global.__DEV__ = true;
global.IS_REACT_ACT_ENVIRONMENT = true;

jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5,
  OP_CREATE_TEXT: 6,
  OP_TEXT: 8,
  OP_APPEND: 9,
  OP_INSERT: 10,
  OP_REMOVE: 11,
  OP_HIDE: 12,
  OP_UNHIDE: 13,
  OP_ADOPT: 14,
  hidesWithDisplayNone: () => true,
  sideIndex: value => value,
  writeProps: jest.fn(() => 0),
  writeUpdate: jest.fn(),
  writeOp: jest.fn(),
  writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(),
  sameProps: () => true,
  hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0,
  commit: jest.fn(),
  takeProfile: () => null,
  defineKey: name => name,
  defineType: name => name,
  styleTable: {attrs: {}, process: {}},
  processValue: (process, value) => process(value),
  resolveKey: (type, key) => (type.attrs[key] = 0),
  resolveStyleKey: key => 0,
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

const path = require('path');
const React = require('react');
const {act} = require('react');
const {create} = require('react-test-renderer');
const {hostConfig} = require('../LoomHostConfig');
const {hooks} = require('../LoomReactVersion');
const {signal, computed, effect} = require('../LoomSignals');
const {useLoomSignal, useLoomTrack, useLoomComputed} = require('../LoomHooks');
const {createStore} = require('../LoomStore');
const {derive} = require('../LoomSignals');
const Devtools = require('../LoomDevtools');

const repoRoot = path.resolve(__dirname, '../../../../../../..');
const createReconciler = require(path.join(repoRoot, 'node_modules/react-reconciler'));
const reconciler = createReconciler({...hostConfig, ...hooks});

function mount(element) {
  const container = {containerTag: 1, publicInstance: null};
  const root = reconciler.createContainer(container, 1, null, false, null, '', () => {}, () => {}, () => {}, () => {});
  act(() => {
    reconciler.updateContainer(element, root, null, null);
  });
  return {
    unmount() {
      act(() => {
        reconciler.updateContainer(null, root, null, null);
      });
    },
  };
}

const types = () => Devtools.getEvents().map(e => e.type);
const last = type => Devtools.getEvents().filter(e => e.type === type).pop();

describe('the Loom devtools event stream', () => {
  let warn;
  beforeAll(() => {
    // A build with a native signal table: the binding's fallback reason is then about the view config.
    global.nativeFabricUIManager = {loomSignalSet: jest.fn(), loomSignalBind: jest.fn(), loomSignalUnbind: jest.fn()};
  });
  afterAll(() => {
    delete global.nativeFabricUIManager;
  });
  beforeEach(() => {
    Devtools.clear();
    Devtools.setVerbose(false);
    warn = jest.spyOn(console, 'warn').mockImplementation(() => {});
  });
  afterEach(() => {
    warn.mockRestore();
  });

  it('records a signal, its name and its writes, and a computed recompute', () => {
    const count = signal(1, {name: 'count'});
    const double = computed(() => count.value * 2, {name: 'double'});
    expect(double.peek()).toBe(2);
    count.value = 5;
    expect(double.peek()).toBe(10);
    expect(last('signal:create')).toMatchObject({name: 'double', kind: 'computed'});
    expect(last('signal:write')).toMatchObject({name: 'count', old: '1', new: '5'});
    expect(types()).toContain('computed:run');
    const listed = Devtools.listSignals().filter(s => s.name === 'double');
    expect(listed[0]).toMatchObject({kind: 'computed', sources: ['count'], value: '10'});
  });

  it('names an unnamed signal after its call site', () => {
    const unnamed = signal(0);
    expect(unnamed.name).toMatch(/LoomDevtools-test/);
    expect(last('signal:create').name).toBe(unnamed.name);
  });

  it('keeps the writer stack only in verbose mode', () => {
    const a = signal(0, {name: 'a'});
    a.value = 1;
    expect(last('signal:write').stack).toBeUndefined();
    Devtools.setVerbose(true);
    a.value = 2;
    expect(last('signal:write').stack).toMatch(/LoomDevtools-test/);
  });

  it('counts effect runs and calls its subscribers', () => {
    const seen = [];
    const unsubscribe = Devtools.subscribe(event => seen.push(event.type));
    const a = signal(0, {name: 'a'});
    const dispose = effect(() => {
      void a.value;
    });
    a.value = 1;
    dispose();
    unsubscribe();
    a.value = 2;
    expect(seen).toContain('effect:run');
    expect(seen.filter(t => t === 'signal:write').length).toBe(1);
  });

  it('keeps a ring buffer', () => {
    const a = signal(0, {name: 'a'});
    for (let i = 1; i <= 2100; i++) {
      a.value = i;
    }
    expect(Devtools.getEvents().length).toBe(2000);
    expect(last('signal:write').new).toBe('2100');
  });

  it('records bindings with their mode, and a native signal that has to use the JS path warns once with the reason', () => {
    const fade = signal(1, {name: 'fade', native: true});
    const root = mount(React.createElement('RCTView', {opacity: fade}));
    const created = last('binding:create');
    expect(created).toMatchObject({signal: 'fade', path: 'opacity', mode: 'js'});
    expect(created.reason).toMatch(/view config does not know/);
    expect(warn).toHaveBeenCalledTimes(1);
    expect(warn.mock.calls[0][0]).toMatch(/"fade" is native but its binding of `opacity` runs on the JS path/);
    expect(Devtools.listSignals().find(s => s.name === 'fade').bindings).toHaveLength(1);
    root.unmount();
    expect(last('binding:dispose')).toMatchObject({signal: 'fade', path: 'opacity'});
    expect(Devtools.listSignals().find(s => s.name === 'fade').bindings).toHaveLength(0);
    const again = mount(React.createElement('RCTView', {opacity: fade}));
    expect(warn).toHaveBeenCalledTimes(1); // once per key and reason
    again.unmount();
  });

  it('records which compiled components re-render, and the signal write that caused it', async () => {
    const shared = signal(0, {name: 'shared'});
    function Subscribed() {
      const tracker = useLoomTrack('Subscribed', 'src/Screen.js:3');
      try {
        return React.createElement('RCTText', null, String(shared.value));
      } finally {
        tracker.end();
      }
    }
    function Parent() {
      return React.createElement(Subscribed);
    }
    const root = mount(React.createElement(Parent));
    await Promise.resolve();
    act(() => {
      shared.value = 3;
    });
    expect(last('render:track')).toMatchObject({component: 'Subscribed', place: 'src/Screen.js:3'});
    expect(last('render:signal')).toMatchObject({component: 'Subscribed', place: 'src/Screen.js:3', cause: 'shared'});
    expect(Devtools.counters.signalRenders).toBeGreaterThan(0);
    root.unmount();
  });

  it('names a derived binding by its code and place, and store fields by their path', () => {
    const count = signal(1, {name: 'count'});
    const bound = derive(() => count.value * 2, {name: 'count.value * 2', source: 'src/Screen.js:9'});
    const entry = Devtools.listSignals().find(s => s.name === 'count.value * 2');
    expect(entry).toMatchObject({kind: 'derived', place: 'src/Screen.js:9'});
    void bound;
    const app = createStore({user: {name: 'Ann'}}, {name: 'app', source: 'src/store.js:1'});
    expect(last('store:create')).toMatchObject({name: 'app', place: 'src/store.js:1'});
    derive(() => app.user.name, {name: 'app.user.name', source: 'src/Screen.js:10'});
    expect(Devtools.listSignals().some(s => s.name === 'app.user.name' && s.kind === 'store')).toBe(true);
    expect(Devtools.listStores().find(s => s.name === 'app').value).toMatch(/Ann/);
  });

  it('keeps what the compiler reported for each module', () => {
    Devtools.reactiveCompiled('src/Screen.js', [{kind: 'derive', place: 'src/Screen.js:9', code: 'count.value * 2'}]);
    Devtools.reactiveCompiled('src/Screen.js', [{kind: 'bind', place: 'x', code: 'y'}]); // a module reports once
    expect(last('reactive:compiled')).toMatchObject({file: 'src/Screen.js', kind: 'derive', code: 'count.value * 2'});
    expect(Devtools.listCompiled().find(f => f.file === 'src/Screen.js').entries).toHaveLength(1);
  });

  it('shows the Loom hooks in React DevTools through useDebugValue', () => {
    function Holder() {
      useLoomSignal(1);
      return null;
    }
    let renderer;
    act(() => {
      renderer = create(React.createElement(Holder));
    });
    // The hook list names useDebugValue: DevTools reads the value and binding count from it.
    expect(renderer.root._fiber._debugHookTypes).toContain('useDebugValue');
    act(() => {
      renderer.unmount();
    });
  });
});
