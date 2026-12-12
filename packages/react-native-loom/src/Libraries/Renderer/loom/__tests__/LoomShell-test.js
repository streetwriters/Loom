/**
 * `LoomShell`: the children rule. Off a replayed launch the children are mounted from the first
 * render; under hydration the shell's host View is adopted alone and the children arrive in the
 * commit that drops the placeholders.
 */
'use strict';

global.__DEV__ = false;
global.IS_REACT_ACT_ENVIRONMENT = true;

let hydrating = false;
const viewCalls = [];

jest.mock('../LoomSnapshot', () => ({
  isHydrating: () => hydrating,
}));

jest.mock('../../../StyleSheet/processColor', () => ({default: color => (typeof color === 'string' ? 1234 : null)}));
jest.mock('../../../Utilities/useColorScheme', () => ({default: () => 'light'}));

jest.mock('../../../Components/View/View', () => {
  const ReactMock = require('react');
  return {
    default: props => {
      viewCalls.push(props);
      return ReactMock.createElement('LoomShellView', null, props.children);
    },
  };
});

const React = require('react');
const TestRenderer = require('react-test-renderer');
const act = React.act || TestRenderer.act;
const {LoomShell} = require('../LoomShell');

function Child() {
  return null;
}

function render(props) {
  act(() => {
    TestRenderer.create(React.createElement(LoomShell, props, React.createElement(Child)));
  });
}

describe('LoomShell', () => {
  beforeEach(() => {
    hydrating = false;
    viewCalls.length = 0;
  });

  it('renders its children immediately when the launch did not replay', () => {
    render({id: 'messages', style: {flex: 1}});
    expect(viewCalls.length).toBe(1);
    expect(viewCalls[0].loomShell).toBe('messages');
    expect(viewCalls[0].loomShellColor).toBe(1234); // the scheme default, processed
    expect(viewCalls[0].style).toEqual({flex: 1});
    expect(React.Children.count(viewCalls[0].children)).toBe(1);
  });

  it('defaults the id to "shell" and keeps the app props', () => {
    render({testID: 'list', ready: true});
    expect(viewCalls[0].loomShell).toBe('shell');
    expect(viewCalls[0].testID).toBe('list');
  });

  it('mounts nothing while ready is false', () => {
    render({ready: false});
    expect(viewCalls[0].children).toBeNull();
  });

  it('adopts the shell alone, then mounts the children in the next commit', () => {
    hydrating = true;
    render({id: 'messages'});
    // Two commits: the adopted root has no child (React claims no placeholder), then the layout
    // effect reveals the real children.
    expect(viewCalls.length).toBe(2);
    expect(viewCalls[0].children).toBeNull();
    expect(React.Children.count(viewCalls[1].children)).toBe(1);
  });

  it('keeps the placeholders under hydration while ready is false', () => {
    hydrating = true;
    render({ready: false});
    expect(viewCalls.length).toBe(2);
    expect(viewCalls[0].children).toBeNull();
    expect(viewCalls[1].children).toBeNull();
  });
});
