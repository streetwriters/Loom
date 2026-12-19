/**
 * `TextInput` and `Switch` with a Loom signal for `value` (Loom's overrides): a write to the signal is sent to
 * native with the component's command and nothing renders, a keystroke or toggle renders nothing, and one the
 * handlers do not accept is turned back as the controlled path does. A plain `value` keeps React Native's
 * behaviour. The native components are faked: their commands are the assertions.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

jest.mock('react-native/Libraries/Utilities/NativePlatformConstantsIOS', () => ({
  __esModule: true,
  default: {getConstants: () => ({isTesting: true, reactNativeVersion: {major: 0, minor: 89, patch: 0}, osVersion: '1', interfaceIdiom: 'phone', forceTouchAvailable: false, systemName: 'iOS'})},
}));
jest.mock('../TextInput/RCTSingelineTextInputNativeComponent', () => ({
  __esModule: true,
  default: 'RCTSinglelineTextInputView',
  Commands: {setTextAndSelection: jest.fn(), focus: jest.fn(), blur: jest.fn()},
}));
jest.mock('../TextInput/RCTMultilineTextInputNativeComponent', () => ({
  __esModule: true,
  default: 'RCTMultilineTextInputView',
  Commands: {setTextAndSelection: jest.fn(), focus: jest.fn(), blur: jest.fn()},
}));
jest.mock('../TextInput/TextInputState', () => ({
  __esModule: true,
  default: {registerInput: jest.fn(), unregisterInput: jest.fn(), currentlyFocusedInput: () => null, focusInput: jest.fn(), blurInput: jest.fn()},
}));
jest.mock('../Switch/SwitchNativeComponent', () => ({__esModule: true, default: 'RCTSwitch', Commands: {setValue: jest.fn()}}));
jest.mock('../Switch/AndroidSwitchNativeComponent', () => ({__esModule: true, default: 'AndroidSwitch', Commands: {setNativeValue: jest.fn()}}));
jest.mock('../../Pressability/usePressability', () => ({__esModule: true, default: () => ({})}));
jest.mock('../../Text/Text', () => ({__esModule: true, default: 'Text'}));

const React = require('react');
const {act} = React;
const TestRenderer = require('react-test-renderer');
const {signal} = require('../../Renderer/loom/LoomSignals');
const TextInput = require('../TextInput/TextInput').default;
const Switch = require('../Switch/Switch').default;
const {Commands: TextCommands} = require('../TextInput/RCTSingelineTextInputNativeComponent');
const {Commands: SwitchCommands} = require('../Switch/SwitchNativeComponent');

const NODE = {native: true};
const format = text => {
  const digits = text.replace(/\D/g, '');
  return digits === '' ? '' : digits.replace(/\B(?=(\d{3})+(?!\d))/g, '.') + ' €';
};

function mount(element) {
  let commits = 0;
  let root;
  act(() => {
    root = TestRenderer.create(
      React.createElement(React.Profiler, {id: 'p', onRender: () => commits++}, element),
      {createNodeMock: () => NODE},
    );
  });
  return {root, commits: () => commits};
}

beforeEach(() => {
  TextCommands.setTextAndSelection.mockClear();
  SwitchCommands.setValue.mockClear();
});

describe('TextInput with a signal value', () => {
  function input(amount, onChangeText) {
    const view = mount(React.createElement(TextInput, {value: amount, onChangeText}));
    return {...view, host: () => view.root.root.findByType('RCTSinglelineTextInputView')};
  }
  const type = (host, text, eventCount) =>
    act(() => {
      host().props.onChange({nativeEvent: {text, eventCount, target: 1}});
    });

  it('shows the signal text and does not hand the signal to native', () => {
    const {host} = input(signal('12'), () => {});
    expect(host().props.text).toBe('12');
    expect(host().props.value).toBeUndefined();
  });

  it('sends a formatted keystroke with its event count, rendering nothing', () => {
    const amount = signal('');
    const {host, commits} = input(amount, text => (amount.value = format(text)));
    const before = commits();
    type(host, '5', 1);
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 1, '5 €', -1, -1);
    type(host, '5 €5', 2);
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 2, '55 €', -1, -1);
    expect(commits()).toBe(before);
  });

  it('sends nothing when the handler accepts the text as typed', () => {
    const name = signal('');
    const {host} = input(name, text => (name.value = text));
    type(host, 'ab', 1);
    expect(TextCommands.setTextAndSelection).not.toHaveBeenCalled();
  });

  it('turns back a keystroke the handler does not accept', () => {
    const pin = signal('12');
    const {host} = input(pin, text => {
      if (/^\d*$/.test(text)) {
        pin.value = text;
      }
    });
    type(host, '12a', 3);
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 3, '12', -1, -1);
  });

  it('sends a write made outside a keystroke with the latest event count', () => {
    const amount = signal('');
    const {host, commits} = input(amount, text => (amount.value = text));
    type(host, '7', 4);
    const before = commits();
    act(() => {
      amount.value = '';
    });
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 4, '', -1, -1);
    expect(commits()).toBe(before);
  });

  it('keeps the controlled behaviour for a plain value', () => {
    function Controlled() {
      const [text, setText] = React.useState('');
      return React.createElement(TextInput, {value: text, onChangeText: t => setText(t.toUpperCase())});
    }
    const {root} = mount(React.createElement(Controlled));
    const host = () => root.root.findByType('RCTSinglelineTextInputView');
    act(() => {
      host().props.onChange({nativeEvent: {text: 'ab', eventCount: 1, target: 1}});
    });
    expect(host().props.text).toBe('AB');
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 1, 'AB', -1, -1);
  });
});

describe('TextInput selection', () => {
  const host = root => root.root.findByType('RCTSinglelineTextInputView');
  const select = (root, start, end) =>
    act(() => {
      host(root).props.onSelectionChange({nativeEvent: {selection: {start, end}, target: 1}});
    });

  it('renders nothing for a selection change without a selection prop', () => {
    const {root, commits} = mount(React.createElement(TextInput, {value: 'abc', onChangeText: () => {}}));
    const before = commits();
    select(root, 2, 2);
    expect(commits()).toBe(before);
    expect(TextCommands.setTextAndSelection).not.toHaveBeenCalled();
  });

  it('turns back a move the handler does not accept with a selection prop', () => {
    const {root} = mount(React.createElement(TextInput, {value: 'abc', selection: {start: 1, end: 1}}));
    TextCommands.setTextAndSelection.mockClear();
    select(root, 3, 3);
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 0, 'abc', 1, 1);
  });

  it('takes a signal: sends it at mount and on writes, and renders nothing', () => {
    const sel = signal({start: 1});
    const {root, commits} = mount(
      React.createElement(TextInput, {value: 'abc', selection: sel, onSelectionChange: e => (sel.value = e.nativeEvent.selection)}),
    );
    expect(host(root).props.selection).toBeNull();
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 0, null, 1, 1);
    act(() => {
      host(root).props.onChange({nativeEvent: {text: 'abc', eventCount: 5, target: 1}});
    });
    TextCommands.setTextAndSelection.mockClear();
    const before = commits();
    select(root, 2, 2);
    expect(TextCommands.setTextAndSelection).not.toHaveBeenCalled();
    act(() => {
      sel.value = {start: 0, end: 3};
    });
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 5, null, 0, 3);
    expect(commits()).toBe(before);
  });

  it('turns back a move a signal does not accept', () => {
    const sel = signal({start: 1, end: 1});
    const {root} = mount(React.createElement(TextInput, {value: 'abc', selection: sel}));
    TextCommands.setTextAndSelection.mockClear();
    select(root, 3, 3);
    expect(TextCommands.setTextAndSelection).toHaveBeenLastCalledWith(NODE, 0, null, 1, 1);
  });
});

describe('Switch with a signal value', () => {
  function toggle(on, onValueChange) {
    const view = mount(React.createElement(Switch, {value: on, onValueChange}));
    return {...view, host: () => view.root.root.findByType('RCTSwitch')};
  }
  const flip = (host, value) =>
    act(() => {
      host().props.onChange({nativeEvent: {value, target: 1}});
    });

  it('shows the signal value, and a toggle the handler accepts sends and renders nothing', () => {
    const on = signal(false);
    const {host, commits} = toggle(on, value => (on.value = value));
    expect(host().props.value).toBe(false);
    const before = commits();
    flip(host, true);
    expect(SwitchCommands.setValue).not.toHaveBeenCalled();
    expect(commits()).toBe(before);
    expect(on.peek()).toBe(true);
  });

  it('turns back a toggle the handler does not accept', () => {
    const on = signal(false);
    const {host} = toggle(on, () => {});
    flip(host, true);
    expect(SwitchCommands.setValue).toHaveBeenLastCalledWith(NODE, false);
  });

  it('sends a write made outside a toggle, rendering nothing', () => {
    const on = signal(false);
    const {commits} = toggle(on, value => (on.value = value));
    const before = commits();
    act(() => {
      on.value = true;
    });
    expect(SwitchCommands.setValue).toHaveBeenLastCalledWith(NODE, true);
    expect(commits()).toBe(before);
  });
});
