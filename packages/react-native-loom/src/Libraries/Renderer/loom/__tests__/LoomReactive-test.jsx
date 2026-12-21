/**
 * Signal and store reads with no hook, end to end: this file's JSX goes through `react-native-loom/babel` (the
 * `reactive` feature, then the fold) and mounts under the real reconciler and Loom's renderer. A read in a View or
 * Text updates that view with no render; a read in a component's body renders the component again; a store field
 * read updates only what read it. The commit buffer is mocked, so each test reads the operations written.
 */
import {View, Text} from 'react-native';
import {createStore, signal} from 'react-native-loom';

global.__DEV__ = false; // production: the compiler's development report is covered by the babel tests
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('react-native', () => ({View: 'RCTView', Text: 'LoomText'}));
jest.mock('../LoomBuffer', () => ({
  OP_CREATE: 5, OP_CREATE_TEXT: 6, OP_TEXT: 8, OP_APPEND: 9, OP_INSERT: 10, OP_REMOVE: 11, OP_HIDE: 12, OP_UNHIDE: 13, OP_ADOPT: 14,
  sideIndex: value => value, writeProps: jest.fn(() => 0), writeUpdate: jest.fn(), writeOp: jest.fn(), writeCreate: jest.fn(),
  endOp: () => {}, checkProps: () => {}, writeCreateText: jest.fn(), sameProps: (a, b) => Object.keys(a).length === Object.keys(b).length && Object.keys(a).every(key => a[key] === b[key]), hasOps: () => false, switchRoot: () => {}, currentRoot: () => 0, commit: jest.fn(), takeProfile: () => null,
  defineKey: name => name, defineType: name => name, styleTable: {attrs: {}, process: {}},
}));
jest.mock('../LoomRNContract', () => require('../../../../../tests/helpers/rnContract'));
jest.mock('react-native/Libraries/Renderer/shims/ReactFabric', () => ({
  __esModule: true,
  default: new Proxy({}, {get: (_, key) => (...args) => require('../LoomRenderer')[key](...args)}),
}));
jest.mock('react-native/Libraries/Utilities/NativePlatformConstantsIOS', () => ({
  __esModule: true,
  default: {getConstants: () => ({isTesting: true, reactNativeVersion: {major: 0, minor: 89, patch: 0}, osVersion: '1', interfaceIdiom: 'phone', forceTouchAvailable: false, systemName: 'iOS'})},
}));
jest.mock('react-native/Libraries/Components/TextInput/TextInputState', () => ({__esModule: true, default: {}}));
jest.mock('react-native/Libraries/Components/View/ViewNativeComponent', () => ({__esModule: true, default: 'RCTView'}));
jest.mock('../../../../../../../node_modules/react-native/src/private/webapis/dom/nodes/specs/NativeDOM', () => ({
  __esModule: true,
  default: require('../../../../../tests/helpers/fakeNativeDOM'),
}));
// The block runtime loads RN's own `View` and `Text` from the materialized tree; they are stand-ins here.
jest.mock('../../../Components/View/View', () => ({__esModule: true, default: function View() {}, loomHostViewProps: props => props}));
jest.mock('../../../Text/TextNativeComponent', () => ({NativeText: 'RCTText', NativeVirtualText: 'RCTVirtualText'}));
jest.mock('../../../Text/Text', () => ({__esModule: true, default: function Text() {}, loomHostTextProps: props => props, loomBlockTextProps: props => ({...props}), loomBlockTextStyle: style => style}));

jest.mock('../LoomShell', () => ({LoomShell: 'RCTView'}));
jest.mock('../LoomDevOverlay', () => ({LoomDevOverlay: () => null}));
// The package entry is the renderer's API of the current module registry (each test builds a fresh one).
jest.mock('react-native-loom', () => new Proxy({}, {get: (_, key) => require('../../../Loom/index.js')[key]}));

const {setup} = require('../../../../../tests/helpers/eventsHarness');

const OP_TEXT = 8;

function build(fold) {
  const h = setup(true, {settings: {jsRenderer: 'loom', jsFold: fold}});
  const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
  Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}}));
  Registry.register('RCTVirtualText', () => ({uiViewClassName: 'RCTVirtualText', validAttributes: {}}));
  const Buffer = require('../LoomBuffer');
  Object.assign(h, {
    Buffer,
    texts: () => Buffer.writeOp.mock.calls.filter(call => call[0] === OP_TEXT).map(call => call[2]),
    updates: () => Buffer.writeUpdate.mock.calls.map(call => call[2]),
    clear() {
      for (const name of ['writeOp', 'writeCreate', 'writeCreateText', 'writeUpdate']) {
        Buffer[name].mockClear();
      }
    },
  });
  return h;
}

const flushBound = async () => {
  for (let i = 0; i < 3; i++) {
    await Promise.resolve();
    jest.runAllTicks();
  }
  jest.runOnlyPendingTimers();
  await Promise.resolve();
};

let renders = 0;

describe.each([['folded', true], ['unfolded', false]])('reactive reads (react-native-loom/babel), %s', (_, fold) => {
  let h;
  beforeEach(() => {
    jest.useFakeTimers();
    h = build(fold);
    renders = 0;
  });
  afterEach(() => jest.useRealTimers());

  it('a JSX expression on a Text is a binding: the text updates and the component does not render', async () => {
    const count = signal(2);
    function Score() {
      renders++;
      return (
        <View>
          <Text>{count.value * 2}</Text>
          <View />
        </View>
      );
    }
    h.mount(<Score />);
    expect(h.Buffer.writeCreate.mock.calls.some(call => call[4] === '4')).toBe(true);
    h.clear();
    count.value = 5;
    await flushBound();
    expect(h.texts()).toEqual(['10']);
    expect(renders).toBe(1);
  });

  it('a bare `.value` in a style is the signal itself: the view updates with no render', async () => {
    const fade = signal(1);
    function Fade() {
      renders++;
      return (
        <View>
          <View style={{opacity: fade.value}} />
          <View />
        </View>
      );
    }
    h.mount(<Fade />);
    h.clear();
    fade.value = 0.5;
    await flushBound();
    expect(h.updates().some(props => props.style != null && props.style.opacity === 0.5)).toBe(true);
    expect(renders).toBe(1);
  });

  it('a body read renders the component again, and only when what it read changes', async () => {
    const open = signal(false);
    const unrelated = signal(0);
    function Panel() {
      renders++;
      return <View>{open.value ? <Text>open</Text> : <Text>closed</Text>}</View>;
    }
    h.mount(<Panel />);
    expect(renders).toBe(1);
    h.act(() => {
      open.value = true;
    });
    expect(renders).toBe(2);
    h.act(() => {
      unrelated.value = 1;
    });
    expect(renders).toBe(2);
  });

  it('a store field read in JSX updates only that text, with no render', async () => {
    const app = createStore({user: {name: 'Ann'}, count: 1});
    function Profile() {
      renders++;
      return (
        <View>
          <Text>{app.user.name}</Text>
          <Text>{app.count}</Text>
        </View>
      );
    }
    h.mount(<Profile />);
    h.clear();
    app.user.name = 'Bo';
    await flushBound();
    expect(h.texts()).toEqual(['Bo']);
    expect(renders).toBe(1);
  });

  it('a store passed in props: the child binds what it shows, and renders on what its body reads', async () => {
    const form = createStore({email: 'a@b.c', open: true});
    let parentRenders = 0;
    let childRenders = 0;
    let gateRenders = 0;
    function Email({value}) {
      childRenders++;
      return (
        <View>
          <Text>{value.email + '!'}</Text>
        </View>
      );
    }
    function Gate({value}) {
      gateRenders++;
      return value.open ? <View /> : null;
    }
    function Form() {
      parentRenders++;
      return (
        <View>
          <Email value={form} />
          <Gate value={form} />
        </View>
      );
    }
    h.mount(<Form />);
    h.clear();
    form.email = 'x@y.z';
    await flushBound();
    expect(h.texts()).toEqual(['x@y.z!']);
    expect([parentRenders, childRenders, gateRenders]).toEqual([1, 1, 1]);
    h.act(() => {
      form.open = false;
    });
    expect([parentRenders, childRenders, gateRenders]).toEqual([1, 1, 2]);
  });

  it('a `.value` that is not a signal is passed as written', () => {
    const option = {value: 'plain'};
    function Label() {
      return (
        <View>
          <Text>{option.value}</Text>
          <Text>{option.value + '!'}</Text>
        </View>
      );
    }
    h.mount(<Label />);
    const created = h.Buffer.writeCreate.mock.calls.map(call => call[4]).concat(h.Buffer.writeCreateText.mock.calls.map(call => call[1]));
    expect(created).toContain('plain');
    expect(created).toContain('plain!');
  });

  it('a re-render that keeps the binding writes no stale value', async () => {
    const count = signal(1);
    const label = signal('a');
    function Both() {
      renders++;
      return (
        <View>
          <Text>{label.value}</Text>
          <Text>{count.value + 1}</Text>
        </View>
      );
    }
    h.mount(<Both />);
    h.update(<Both />);
    h.clear();
    count.value = 2;
    await flushBound();
    expect(h.texts()).toEqual(['3']);
  });
});
