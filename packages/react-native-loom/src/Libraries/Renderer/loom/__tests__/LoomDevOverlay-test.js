/**
 * The in-app fallback: a pill that opens the four tabs over the event stream. React Native's components are
 * stood in by host strings, so the tree can be read back.
 */
'use strict';

global.__DEV__ = true;
global.IS_REACT_ACT_ENVIRONMENT = true;

jest.mock(
  'react-native',
  () => ({
    View: 'View',
    Text: 'Text',
    ScrollView: 'ScrollView',
    Pressable: 'Pressable',
    useColorScheme: () => 'dark',
  })
);

const React = require('react');
const {act, create} = require('react-test-renderer');
const {signal} = require('../LoomSignals');
const {LoomDevOverlay} = require('../LoomDevOverlay');
const Devtools = require('../LoomDevtools');

const textOf = node => {
  if (typeof node === 'string') {
    return node;
  }
  return (node.children || []).map(textOf).join('');
};

describe('LoomDevOverlay', () => {
  beforeEach(() => jest.useFakeTimers());
  afterEach(() => jest.useRealTimers());

  it('is a pill until opened, then lists signals and the write log', () => {
    const count = signal(1, {name: 'overlay-count'});
    let renderer;
    act(() => {
      renderer = create(React.createElement(LoomDevOverlay));
    });
    expect(textOf(renderer.toJSON())).toBe('Loom');
    const pill = renderer.root.findByType('Pressable');
    act(() => {
      pill.props.onPress();
    });
    act(() => {
      count.value = 2;
      jest.advanceTimersByTime(300); // the overlay refreshes at most every 250 ms
    });
    const text = textOf(renderer.toJSON());
    expect(text).toContain('Signals');
    expect(text).toContain('overlay-count');
    expect(text).toContain('Write log');
    expect(text).toContain('overlay-count: 1 -> 2');
    // The tabs switch.
    const tabs = renderer.root.findAllByType('Pressable');
    act(() => {
      tabs.find(node => textOf(node.children[0]) === 'Renderer').props.onPress();
    });
    expect(textOf(renderer.toJSON())).toContain('JS commits:');
    act(() => {
      renderer.unmount();
    });
    Devtools.clear();
  });
});
