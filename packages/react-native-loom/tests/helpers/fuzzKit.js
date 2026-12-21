'use strict';

const babel = require('@babel/core');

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

/**
 * Random JSX source: views, texts, dynamic props and text, conditional holes, mapped lists, components. `read` names how a
 * value is read: read.text(i), read.flag(i), read.id(i) (i < 4), read.opacity, read.list; `components: false` leaves out user components.
 */
function makeSource(random, read) {
  const pick = n => Math.floor(random() * n);
  const chance = q => random() < q;
  let counter = 0;
  const dynamicProp = () => read.id(pick(4));
  function props() {
    const parts = [`testID="s${++counter}"`];
    if (chance(0.4)) parts.push(`accessibilityLabel={${dynamicProp()}}`);
    if (chance(0.3)) parts.push(`accessibilityLabel="fixed${pick(3)}"`);
    if (chance(0.4)) parts.push(`style={{opacity: ${read.opacity}, width: ${pick(50) + 1}}}`);
    if (chance(0.3)) parts.push(`style={{height: ${pick(50) + 1}}}`);
    if (read.clones === true && chance(0.1)) parts.push(`style={{display: 'contents'}}`);
    return parts.join(' ');
  }
  // Props only a mapped Text handles: a dynamic one sends the Text's whole props with every instance.
  function textProps(nested) {
    const parts = [];
    if (chance(0.25)) parts.push(`nativeID={${dynamicProp()}}`);
    if (chance(0.2)) parts.push(`numberOfLines={${1 + pick(3)}}`);
    if (chance(0.15)) parts.push(`numberOfLines={1 + (${read.id(pick(4))}).length}`);
    if (chance(0.15)) parts.push(`style={{color: ${['"red"', '"blue"'][pick(2)]}, fontSize: ${10 + pick(8)}}}`);
    return parts.length === 0 ? '' : ' ' + parts.join(' ');
  }
  function textNode(nested = false) {
    const parts = [];
    for (let i = pick(3) + (chance(0.3) ? 0 : 1); i > 0; i--) parts.push(chance(0.5) ? `{${read.text(pick(4))}}` : ['a', 'b c', '1'][pick(3)]);
    if (read.nestedText === true && chance(0.15)) parts.push(textNode(true));
    return `<Text ${props()}${textProps(nested)}>${parts.join('')}</Text>`;
  }
  function node(depth) {
    if (depth >= 3 || chance(0.25)) return textNode();
    const kids = [];
    for (let i = pick(depth === 0 ? 5 : 4); i > 0; i--) kids.push(child(depth + 1));
    return `<View ${props()}>${kids.join('')}</View>`;
  }
  // A wrapper that clones props onto its folded child, as a touchable does.
  function clone(depth) {
    const extra = [];
    if (chance(0.6)) extra.push('accessible: true');
    if (chance(0.5)) extra.push(`nativeID: 'n${++counter}'`);
    if (chance(0.4)) extra.push(`accessibilityLabel: ${dynamicProp()}`);
    if (chance(0.3)) extra.push(`testID: 'cloned${++counter}'`);
    if (chance(0.3)) extra.push(`style: {opacity: ${read.opacity}}`);
    if (chance(0.3)) extra.push(`importantForAccessibility: '${['auto', 'yes', 'no'][pick(3)]}'`);
    if (chance(0.2)) extra.push('kids: true');
    const kids = [];
    for (let i = pick(3); i > 0; i--) kids.push(child(depth + 1));
    return `<Clone extra={{${extra.join(', ')}}}><View ${props()}>${kids.join('')}</View></Clone>`;
  }
  function child(depth) {
    const roll = pick(10);
    if (roll < 5) return node(depth);
    if (roll < 7) return `{${read.flag(pick(4))} && ${node(depth)}}`;
    if (roll < 8) return `{${read.flag(pick(4))} ? ${node(depth)} : ${node(depth)}}`;
    if (roll < 9) return `{${read.list}.map(i => <View key={i} testID={'i' + i}>${node(depth + 1)}</View>)}`;
    if (read.components === false) return node(depth);
    if (read.clones === true && chance(0.4)) return clone(depth);
    return `<Box id="c${++counter}">${node(depth)}</Box>`;
  }
  // Sometimes several roots, some conditional: the surface's children grow and shrink at the end (an append to the container).
  function root() {
    if (!chance(0.4)) return node(0);
    const parts = [node(0)];
    for (let i = 1 + pick(3); i > 0; i--) parts.push(chance(0.7) ? `{${read.flag(pick(4))} && ${node(0)}}` : node(0));
    return `<>${parts.join('')}</>`;
  }
  return `import {View, Text} from 'react-native';
export function Box({id, children}) { return <View testID={id}>{children}</View>; }
export function Clone({extra, children}) { const {kids, ...props} = extra; const React = require('react'); return kids ? React.cloneElement(children, props, React.createElement(require('react-native').View, {testID: 'extra'})) : React.cloneElement(children, props); }
export default function App(props) { const p = props.p; return ${root()}; }`;
}

const rotated = (size, shift) => Array.from({length: size}, (_, i) => (i + shift) % size);

function makeInputs(random, steps) {
  const pick = n => Math.floor(random() * n);
  const words = ['', 'x', 'yz', 'a b', '7'];
  // Some seeds only grow and shrink the list at its tail, so React appends and removes at the end.
  const mode = random();
  const tail = mode < 0.3;
  const rotate = mode >= 0.3 && mode < 0.55;
  const size = 2 + pick(5);
  let step = 0;
  const one = () => ({
    t0: words[pick(5)], t1: words[pick(5)], t2: words[pick(5)], t3: words[pick(5)],
    b0: random() < 0.5, b1: random() < 0.5, b2: random() < 0.5, b3: random() < 0.5,
    a0: 'a' + pick(3), a1: 'a' + pick(3), a2: 'a' + pick(3), a3: 'a' + pick(3),
    o: pick(5) / 4,
    list: rotate
      ? rotated(size, step++)
      : tail
      ? Array.from({length: pick(7)}, (_, i) => i)
      : Array.from({length: pick(4)}, () => pick(6)).filter((v, i, all) => all.indexOf(v) === i).sort(() => random() - 0.5),
  });
  return Array.from({length: steps + 1}, one);
}

/** Evaluates the source with the given Babel features; `load` resolves its imports. */
function compile(source, {fold, reactive}, load) {
  const loom = [require.resolve('../../babel'), {fold, reactive, signals: false}];
  const result = babel.transformSync(source, {
    filename: 'fuzz.jsx',
    babelrc: false,
    configFile: false,
    sourceType: 'module',
    plugins: [
      ...(fold || reactive ? [loom] : []),
      [require.resolve('@babel/plugin-transform-react-jsx'), {runtime: 'automatic'}],
      require.resolve('@babel/plugin-transform-modules-commonjs'),
    ],
  });
  const exports = {};
  new Function('require', 'exports', result.code)(load, exports);
  return exports;
}

function normalizeProps(props) {
  const flatten = style => (Array.isArray(style) ? Object.assign({}, ...style.map(flatten)) : style == null || style === false ? {} : style);
  const out = {};
  for (const key of Object.keys(props ?? {}).sort()) {
    if (key === 'children' || props[key] == null) continue;
    out[key] = key === 'style' ? flatten(props[key]) : props[key];
  }
  if (out.style !== undefined && Object.keys(out.style).length === 0) delete out.style;
  return JSON.stringify(out);
}

function fromJSON(json) {
  if (json === null) return [];
  return (Array.isArray(json) ? json : [json]).map(function convert(item) {
    return typeof item === 'string' ? item : [item.type, normalizeProps(item.props), ...(item.children ?? []).map(convert)];
  });
}

// A folded text slot holds an empty raw text where React creates none; a raw text is no native view, so the empty ones are dropped.
function fromModel(children) {
  return children
    .map(function convert(n) {
      if (n.type === null || n.text !== null) return n.text ?? '';
      return [n.type, normalizeProps(n.props), ...n.children.map(convert).filter(c => c !== '')];
    })
    .filter(c => c !== '');
}

module.exports = {mulberry32, makeSource, makeInputs, compile, fromJSON, fromModel};
