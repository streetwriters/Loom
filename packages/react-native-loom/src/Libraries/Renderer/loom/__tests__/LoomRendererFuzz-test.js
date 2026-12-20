/**
 * Differential fuzzer for the JS renderer: seeded random React trees (views, texts, fragments, keyed and unkeyed
 * children, components with state) go through a sequence of edits (insert, delete, key reorder, replace, text and
 * state changes, unmount and remount). After every commit the native tree that the real commit buffer describes (decoded
 * into a model of the native views) must equal the tree React's own test renderer produces for the same elements.
 * LOOM_FUZZ_SEEDS=<from>-<to> (default 1-40) sets the seed range; LOOM_FUZZ_STEPS the edits per seed.
 */
'use strict';

global.__DEV__ = false;
global.RN$Bridgeless = true;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

const model = {nodes: new Map(), roots: new Map(), side: new Map(), types: new Map(), lastCreated: null};

jest.mock('../LoomBuffer', () => {
  const actual = jest.requireActual('../LoomBuffer');
  const node = tag => {
    let n = model.nodes.get(tag);
    if (n === undefined) {
      n = {tag, type: null, text: null, children: [], parent: null, hidden: false};
      model.nodes.set(tag, n);
    }
    return n;
  };
  const container = tag => {
    let n = model.nodes.get(tag);
    if (n === undefined) {
      n = {tag, type: 'root', text: null, children: [], parent: null, hidden: false};
      model.nodes.set(tag, n);
    }
    return n;
  };
  const detach = child => {
    if (child.parent !== null) {
      child.parent.children = child.parent.children.filter(c => c !== child);
      child.parent = null;
    }
  };
  const attach = (parent, child, before) => {
    detach(child);
    child.parent = parent;
    const at = before === undefined ? -1 : parent.children.indexOf(before);
    if (at < 0) parent.children.push(child);
    else parent.children.splice(at, 0, child);
  };
  return {
    ...actual,
    sideIndex(value) {
      const index = actual.sideIndex(value);
      model.side.set(index, value);
      return index;
    },
    defineType(name) {
      const id = actual.defineType(name);
      model.types.set(id, name);
      return id;
    },
    writeCreate(tag, typeId, handle, parent, text) {
      const n = node(tag);
      n.type = model.types.get(typeId);
      n.props = {};
      model.lastCreated = n;
      if (parent !== 0) attach(node(parent), n);
      if (text !== -1) {
        const t = node(tag + 2);
        t.text = model.side.get(text);
        attach(n, t);
      }
      return actual.writeCreate(tag, typeId, handle, parent, text);
    },
    writeProps(type, props) {
      model.lastCreated.props = {...props};
      return actual.writeProps(type, props);
    },
    writeUpdate(instance, oldProps, newProps) {
      node(instance.nativeTag).props = {...newProps};
      return actual.writeUpdate(instance, oldProps, newProps);
    },
    writeCreateText(tag, text, parent) {
      const n = node(tag);
      n.text = model.side.get(text);
      if (parent !== 0) attach(node(parent), n);
      return actual.writeCreateText(tag, text, parent);
    },
    writeOp(op, a, b, c) {
      switch (op) {
        case actual.OP_APPEND:
          attach(model.roots.has(a) ? container(a) : node(a), node(b));
          break;
        case actual.OP_INSERT:
          attach(model.roots.has(a) ? container(a) : node(a), node(b), node(c));
          break;
        case actual.OP_REMOVE:
          detach(node(b));
          break;
        case actual.OP_TEXT:
          node(a).text = model.side.get(b);
          break;
        case actual.OP_HIDE:
          node(a).hidden = true;
          break;
        case actual.OP_UNHIDE:
          node(a).hidden = false;
          break;
      }
      return actual.writeOp(op, a, b, c);
    },
    commit() {
      return actual.commit(...arguments);
    },
  };
});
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

const {setup} = require('../../../../../tests/helpers/eventsHarness');

const [seedFrom, seedTo] = (process.env.LOOM_FUZZ_SEEDS ?? '1-40').split('-').map(Number);
const STEPS = Number(process.env.LOOM_FUZZ_STEPS ?? 12);

function mulberry32(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

/** A spec is {kind: 'view'|'text'|'frag'|'comp', id, children: [spec] | [string]}; `keyed` says the parent keys its children. */
function makeGenerator(random) {
  let counter = 0;
  const pick = n => Math.floor(random() * n);
  const chance = p => random() < p;
  const word = () => ['a', 'bc', 'def', '', 'x y', '12'][pick(6)];
  const colors = ['red', '#00f', 'rgba(0,0,0,0.5)', 'transparent'];
  function makeProps() {
    const props = {};
    if (chance(0.4)) props.opacity = pick(5) / 4;
    if (chance(0.3)) props.accessibilityLabel = word();
    if (chance(0.2)) props.pointerEvents = ['auto', 'none', 'box-none'][pick(3)];
    if (chance(0.5)) {
      const style = {};
      if (chance(0.6)) style.width = pick(100);
      if (chance(0.6)) style.height = pick(100);
      if (chance(0.4)) style.backgroundColor = colors[pick(colors.length)];
      if (chance(0.3)) style.margin = pick(10);
      if (chance(0.2)) style.transform = [{translateX: pick(20)}];
      props.style = chance(0.3) ? [chance(0.5) && null, style, chance(0.3) && {opacity: pick(2)}].filter(v => v !== false) : style;
    }
    return props;
  }
  function make(depth, inText) {
    const id = ++counter;
    if (inText) return {kind: 'text', id, props: makeProps(), children: Array.from({length: pick(3)}, word)};
    const roll = pick(10);
    if (depth >= 3 || roll < 2) return {kind: 'text', id, props: makeProps(), children: Array.from({length: pick(3)}, word)};
    const kind = roll < 7 ? 'view' : roll < 8 ? 'frag' : 'comp';
    const spec = {kind, id, props: makeProps(), keyed: chance(0.6), children: []};
    const count = kind === 'comp' ? 1 : pick(depth === 0 ? 5 : 4);
    for (let i = 0; i < count; i++) spec.children.push(make(depth + 1, false));
    return spec;
  }
  /** One random edit of the spec tree (in place on a deep copy). */
  function edit(root) {
    const parents = [];
    (function walk(spec) {
      if (typeof spec === 'string' || spec.kind === 'text') return;
      parents.push(spec);
      spec.children.forEach(walk);
    })(root);
    if (parents.length === 0) return make(0, false);
    const parent = parents[pick(parents.length)];
    const children = parent.children;
    switch (pick(9)) {
      case 0:
        if (parent.kind !== 'comp') children.splice(pick(children.length + 1), 0, make(2, false));
        break;
      case 1:
        if (parent.kind !== 'comp' && children.length > 0) children.splice(pick(children.length), 1);
        break;
      case 2:
        if (children.length > 1) {
          const from = pick(children.length);
          const [moved] = children.splice(from, 1);
          children.splice(pick(children.length + 1), 0, moved);
        }
        break;
      case 3:
        if (children.length > 1) children.reverse();
        break;
      case 4:
        if (children.length > 0) {
          const at = pick(children.length);
          children[at] = make(2, false);
          if (parent.keyed && chance(0.5)) children[at].id = parent.children[at].id;
        }
        break;
      case 5:
        for (const child of children) if (child.kind === 'text') child.children = Array.from({length: pick(3)}, word);
        break;
      case 6:
        parent.keyed = !parent.keyed;
        break;
      case 7:
        parent.props = makeProps();
        break;
      case 8:
        if (children.length > 0) children[pick(children.length)].props = makeProps();
        break;
    }
    return root;
  }
  return {make, edit, pick, chance};
}

function elementOf(React, Comp, spec, keyed) {
  const key = keyed ? 'k' + spec.id : undefined;
  if (spec.kind === 'text') return React.createElement('RCTText', {key, testID: 't' + spec.id, ...spec.props}, ...spec.children);
  const children = spec.children.map(child => elementOf(React, Comp, child, spec.keyed));
  const kids = spec.keyed ? [children] : children;
  if (spec.kind === 'view') return React.createElement('RCTView', {key, testID: 'v' + spec.id, ...spec.props}, ...kids);
  if (spec.kind === 'frag') return React.createElement(React.Fragment, {key}, ...kids);
  return React.createElement(Comp, {key, id: spec.id}, ...kids);
}

/** Props as both sides see them: no children, functions and nullish values, styles flattened. */
function flattenStyle(style) {
  if (Array.isArray(style)) return Object.assign({}, ...style.map(flattenStyle));
  return style == null || style === false ? {} : style;
}
function normalizeProps(props) {
  const out = {};
  for (const key of Object.keys(props ?? {}).sort()) {
    if (key === 'children' || props[key] == null) continue;
    out[key] = key === 'style' ? flattenStyle(props[key]) : props[key];
  }
  if (out.style !== undefined && Object.keys(out.style).length === 0) delete out.style;
  return JSON.stringify(out);
}

/** The test renderer's host tree as nested arrays: views as [type, ...children], texts as strings. */
function fromJSON(json) {
  if (json === null) return [];
  return (Array.isArray(json) ? json : [json]).map(function convert(item) {
    return typeof item === 'string' ? item : [item.type, normalizeProps(item.props), ...(item.children ?? []).map(convert)];
  });
}

function fromModel(rootChildren) {
  return rootChildren.map(function convert(n) {
    if (n.type === null || n.text !== null) return n.text ?? '';
    return [n.type, normalizeProps(n.props), ...n.children.map(convert)];
  });
}

/** Adjacent strings are separate raw texts in both trees. */
describe('LoomRenderer fuzz against the test renderer', () => {
  for (let seed = seedFrom; seed <= seedTo; seed++) {
    it(`seed ${seed}`, () => {
      model.nodes.clear();
      model.roots.clear();
      model.side.clear();
      model.types.clear();
      const h = setup(true, {extra: {loomCommit: () => {}}});
      const {React, act} = h;
      const TestRenderer = require('react-test-renderer');
      const Registry = require('react-native/Libraries/Renderer/shims/ReactNativeViewConfigRegistry');
      Registry.register('RCTText', () => ({uiViewClassName: 'RCTText', validAttributes: {}, bubblingEventTypes: {}, directEventTypes: {}}));
      // One component type per renderer, each with its own state setters.
      const makeComp = setters =>
        function Comp({id, children}) {
          const [count, setCount] = React.useState(0);
          setters.set(id, setCount);
          return React.createElement(React.Fragment, null, count % 2 === 1 ? null : children);
        };
      const refSetters = new Map();
      const loomSetters = new Map();
      const RefComp = makeComp(refSetters);
      const LoomComp = makeComp(loomSetters);
      const random = mulberry32(seed);
      const generator = makeGenerator(random);
      let spec = generator.make(0, false);
      const rootTag = 11;
      model.roots.set(rootTag, true);
      let rendererRoot;
      act(() => {
        rendererRoot = TestRenderer.create(null);
      });
      const history = [];
      const check = label => {
        const expected = fromJSON(rendererRoot.toJSON());
        const container = model.nodes.get(rootTag);
        const actual = fromModel(container === undefined ? [] : container.children);
        if (JSON.stringify(expected) !== JSON.stringify(actual)) {
          throw new Error(`seed ${seed} after ${label}\nexpected ${JSON.stringify(expected)}\nactual   ${JSON.stringify(actual)}\nsteps ${JSON.stringify(history)}`);
        }
      };
      const render = element => {
        act(() => {
          rendererRoot.update(element);
        });
      };
      // Loom's own root: rendered through the renderer with a fixed root tag.
      const Renderer = require('../LoomRenderer');
      const loomRender = element => {
        act(() => {
          Renderer.render(element, rootTag, null, true);
        });
      };
      const both = (label, build) => {
        history.push(label);
        render(build === null ? null : build(RefComp));
        loomRender(build === null ? null : build(LoomComp));
        check(label);
      };
      const buildOf = current => Comp => elementOf(React, Comp, current, false);
      both('mount', buildOf(spec));
      for (let step = 0; step < STEPS; step++) {
        const roll = generator.pick(10);
        if (roll < 6) {
          spec = generator.edit(JSON.parse(JSON.stringify(spec)));
          both('edit ' + step, buildOf(spec));
        } else if (roll < 8 && loomSetters.size > 0) {
          const ids = [...loomSetters.keys()].filter(id => refSetters.has(id));
          const id = ids[generator.pick(ids.length)];
          history.push('state ' + id);
          act(() => {
            refSetters.get(id)(count => count + 1);
            loomSetters.get(id)(count => count + 1);
          });
          check('state ' + id);
        } else if (roll < 9) {
          both('unmount ' + step, null);
          both('remount ' + step, buildOf(spec));
        } else {
          both('noop ' + step, buildOf(spec));
        }
      }
    });
  }
});
