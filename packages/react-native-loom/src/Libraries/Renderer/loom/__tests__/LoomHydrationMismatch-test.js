/**
 * Hydration mismatch detection in a production build. React's production reconciler reports a mismatch as
 * `Minified React error #418` / `#423` / `#425`, so the renderer cannot (and does not) read error text: the
 * host config reports a mismatch when React gives up on a replayed region (`clearContainer` for the root,
 * `clearSuspenseBoundary` for a boundary), once per root, and reports a hydration only when the root and its
 * boundaries are all adopted. These tests run `react` and `react-reconciler` with NODE_ENV=production.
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

const {installFakeUIManager, node, text} = require('../../../../../tests/helpers/fakeUIManager');

const settle = () => new Promise(resolve => setTimeout(resolve, 30));

/** Renders `build(React)` over the replay `tree` with the production builds of React and the reconciler. */
async function hydrate(tree, build) {
  const previousEnv = process.env.NODE_ENV;
  process.env.NODE_ENV = 'production';
  let fake;
  let buffer;
  const recoverable = [];
  try {
    fake = installFakeUIManager({tree});
    let React;
    let Renderer;
    jest.isolateModules(() => {
      React = require('react');
      Renderer = require('../LoomRenderer');
      require('../../../../../../startup/setup');
      buffer = require('../LoomBuffer');
    });
    Renderer.render(build(React), 1, null, true, {onRecoverableError: error => recoverable.push(error)});
    await settle();
    await settle();
  } finally {
    process.env.NODE_ENV = previousEnv;
  }
  return {calls: fake.calls, recoverable, buffer, uninstall: fake.uninstall};
}

describe('hydration mismatch detection (production reconciler)', () => {
  let result;
  afterEach(() => result && result.uninstall());

  it('runs the production build, where React errors carry no message text', async () => {
    // A text that differs from the replay: the failure React reports is a minified error code.
    result = await hydrate([node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'hello')])])], React =>
      React.createElement('RCTView', null, React.createElement('RCTText', null, 'goodbye')),
    );
    expect(result.recoverable.length).toBeGreaterThan(0);
    for (const error of result.recoverable) {
      expect(error.message).toMatch(/^Minified React error #\d+/);
    }
  });

  it('reports a text mismatch once and does not report a hydration', async () => {
    result = await hydrate([node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'hello')])])], React =>
      React.createElement('RCTView', null, React.createElement('RCTText', null, 'goodbye')),
    );
    expect(result.calls.mismatch).toEqual([[1, 1]]);
    expect(result.calls.hydrated).toEqual([]);
  });

  it('reports an element mismatch (a different host type) once', async () => {
    result = await hydrate([node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'hello')])])], React =>
      React.createElement('RCTView', null, React.createElement('RCTView', null)),
    );
    expect(result.calls.mismatch).toEqual([[1, 1]]);
    expect(result.calls.hydrated).toEqual([]);
  });

  it('does not report replayed nodes React never asked for (they are dropped as stale mirror)', async () => {
    result = await hydrate([node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'hello')]), node(8, 'RCTView')])], React =>
      React.createElement('RCTView', null, React.createElement('RCTText', null, 'hello')),
    );
    expect(result.calls.mismatch).toEqual([]);
    expect(result.calls.hydrated).toEqual([1]);
  });

  it('reports a hydration and no mismatch when the replay matches', async () => {
    result = await hydrate([node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'hello')])])], React =>
      React.createElement('RCTView', null, React.createElement('RCTText', null, 'hello')),
    );
    expect(result.recoverable).toEqual([]);
    expect(result.calls.mismatch).toEqual([]);
    expect(result.calls.hydrated).toEqual([1]);
  });

  it('reports nothing for a root that was never replayed', async () => {
    result = await hydrate(null, React =>
      React.createElement('RCTView', null, React.createElement('RCTText', null, 'hello')),
    );
    expect(result.calls.mismatch).toEqual([]);
    expect(result.calls.hydrated).toEqual([]);
  });

  it('reports a mismatch inside a Suspense boundary after the container has hydrated, and no hydration', async () => {
    // The boundary's content is the second child: [open] on its first node, [close] on its last.
    const tree = [
      node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'head')]), node(8, 'RCTView', [], {open: 1, close: 1})]),
    ];
    result = await hydrate(tree, React =>
      React.createElement(
        'RCTView',
        null,
        React.createElement('RCTText', null, 'head'),
        React.createElement(React.Suspense, {fallback: null}, React.createElement('RCTText', null, 'other')),
      ),
    );
    expect(result.calls.mismatch).toEqual([[1, 1]]);
    expect(result.calls.hydrated).toEqual([]);
  });

  it('reports a hydration once the root and its Suspense boundary are adopted', async () => {
    const tree = [
      node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'head')]), node(8, 'RCTText', [text(10, 'body')], {open: 1, close: 1})]),
    ];
    result = await hydrate(tree, React =>
      React.createElement(
        'RCTView',
        null,
        React.createElement('RCTText', null, 'head'),
        React.createElement(React.Suspense, {fallback: null}, React.createElement('RCTText', null, 'body')),
      ),
    );
    expect(result.recoverable).toEqual([]);
    expect(result.calls.mismatch).toEqual([]);
    expect(result.calls.hydrated).toEqual([1]);
  });

  // React leaves a claimed boundary for an idle pass (OffscreenLane), behind every other update: a replayed screen
  // (react-freeze wraps each in a boundary) would attach its handlers long after a normal render. The renderer
  // hands the boundary on at the priority of a normal first render, which goes before an ordinary update.
  it('hydrates a Suspense boundary at the priority of a normal render, not after the ordinary updates', async () => {
    const tree = [
      node(2, 'RCTView', [node(4, 'RCTText', [text(6, 'head 0')]), node(8, 'RCTText', [text(10, 'body')], {open: 1, close: 1})]),
    ];
    const order = [];
    result = await hydrate(tree, React => {
      // A chain of ordinary (default priority) updates outside the boundary, one per pass.
      function Head() {
        const [n, setN] = React.useState(0);
        React.useEffect(() => {
          if (n < 3) {
            setN(n + 1);
          }
        }, [n]);
        order.push('head ' + n);
        return React.createElement('RCTText', null, 'head ' + n);
      }
      function Body() {
        order.push('body');
        return React.createElement('RCTText', null, 'body');
      }
      return React.createElement(
        'RCTView',
        null,
        React.createElement(Head),
        React.createElement(React.Suspense, {fallback: null}, React.createElement(Body)),
      );
    });
    expect(result.recoverable).toEqual([]);
    expect(result.calls.mismatch).toEqual([]);
    expect(result.calls.hydrated).toEqual([1]);
    // An idle pass would come after the whole chain (head 0..3, then body).
    expect(order.indexOf('body')).toBeLessThan(order.indexOf('head 2'));
  });

  // A snapshot can hold fewer children than the render makes (capture prunes a long list below the fold, and a
  // list can have grown): the missing nodes are created like client-rendered ones, not a mismatch.
  it('creates the children a pruned list is missing instead of reporting a mismatch', async () => {
    const tree = [node(2, 'RCTView', [node(4, 'RCTView', [node(6, 'RCTView')])])];
    result = await hydrate(tree, React =>
      React.createElement(
        'RCTView',
        null,
        React.createElement(
          'RCTView',
          null,
          React.createElement('RCTView', null),
          React.createElement('RCTView', null, React.createElement('RCTText', null, 'tail')),
          React.createElement('RCTView', null),
        ),
      ),
    );
    expect(result.recoverable).toEqual([]);
    expect(result.calls.mismatch).toEqual([]);
    expect(result.calls.hydrated).toEqual([1]);
    // The first child was adopted; the second (with its text view) and the third are created under node 4, the
    // text view under the second, and its string goes into the text view's own CREATE.
    const created = result.buffer.writeCreate.mock.calls.map(call => ({tag: call[0], parent: call[3], inlineText: call[4]}));
    expect(created.map(c => c.parent)).toEqual([4, created[0].tag, 4]);
    expect(created[1].inlineText).not.toBe(-1);
  });

  it('creates the missing tail of a list inside a Suspense boundary that hydrates in a later pass', async () => {
    const tree = [
      node(2, 'RCTView', [node(4, 'RCTView', [node(6, 'RCTView')], {open: 1, close: 1})]),
    ];
    result = await hydrate(tree, React =>
      React.createElement(
        'RCTView',
        null,
        React.createElement(
          React.Suspense,
          {fallback: null},
          React.createElement('RCTView', null, React.createElement('RCTView', null), React.createElement('RCTView', null)),
        ),
      ),
    );
    expect(result.recoverable).toEqual([]);
    expect(result.calls.mismatch).toEqual([]);
    expect(result.calls.hydrated).toEqual([1]);
    expect(result.buffer.writeCreate).toHaveBeenCalledTimes(1);
  });

  it('still reports a mismatch when a replayed child is of another type, even with a created tail', async () => {
    const tree = [node(2, 'RCTView', [node(4, 'RCTView', [node(6, 'RCTView')])])];
    result = await hydrate(tree, React =>
      React.createElement('RCTView', null, React.createElement('RCTView', null, React.createElement('RCTText', null), React.createElement('RCTView', null))),
    );
    expect(result.calls.mismatch).toEqual([[1, 1]]);
  });
});
