'use strict';

process.env.LOOM_PROJECT_ROOT = require('path').join(__dirname, '../../../apps/loom-bench-app');

const test = require('node:test');
const assert = require('node:assert');
const babel = require('@babel/core');
const path = require('node:path');

function compile(source, options, env) {
  return babel.transformSync(source, {
    filename: '/app/src/Screen.js',
    babelrc: false,
    configFile: false,
    envName: env || 'development',
    // The fold tests run without the list analysis (its added props are covered by the listBind tests below).
    plugins: [[path.join(__dirname, '../babel'), {listBind: false, ...(options || {})}], ['@babel/plugin-transform-react-jsx', {runtime: 'automatic'}]],
  }).code;
}

const HEAD = "import {View, Text} from 'react-native';\n";

test('a View tree becomes one hoisted descriptor and one block call with only the dynamic values', () => {
  const out = compile(HEAD + 'export const A = ({n}) => <View style={{flex: 1}}><View opacity={n} /><Text>hi</Text></View>;');
  assert.match(out, /_loom\.define\(\["RCTView", \{\s*style: \{\s*flex: 1\s*\}\s*\}/); // the static style is baked in
  assert.match(out, /_loom\.block\(_loomD1, undefined, \[n\], null\)/); // one dynamic value, no hole: the Text is folded
  assert.match(out, /\["RCTText", \{\}, \["hi"\], false, "LoomText", false, 1\]/); // its string is baked in
  assert.match(out, /opacity: _loom\.s\(0\)/);
  assert.doesNotMatch(out, /<View/);
});

test("define names the module's own View and Text, read at the first render", () => {
  const out = compile("import {View as V, Text} from 'react-native';\nexport const A = () => <V><V /><Text>hi</Text></V>;");
  assert.match(out, /, \(\) => \[V, Text\], "src\/Screen\.js:2"\)/);
  assert.match(compile(HEAD + 'export const A = () => <View><View /></View>;'), /, \(\) => \[View, undefined\], /);
  assert.match(compile(HEAD + 'export const A = () => <View><View /></View>;', {}, 'production'), /\]\], false, 0, false\], \(\) => \[View, undefined\]\)/);
});

test('a second name for View in one tree makes that node a hole', () => {
  const out = compile("import {View, View as V} from 'react-native';\nexport const A = () => <View><View /><V /></View>;");
  assert.match(out, /\[\["RCTView", \{\}, \[\], false, 0, false\], _loom\.h\(0\)\]/);
  assert.match(out, /_jsx\(V, \{\}\)\)\]\)/); // the hole: an element whose props are proven (no Animated node)
});

test('handlers and refs mark the node and its ancestors as needing a handle', () => {
  const out = compile(HEAD + 'export const A = ({f}) => <View><View onPress={f} /></View>;');
  assert.match(out, /\}, \[\["RCTView", \{[^]*?\}, \[\], true, 0, false\]\], true, 0, false\]/); // a handler is never a signal
});

test('the key of the root View is the element key', () => {
  const out = compile(HEAD + 'export const A = ({id}) => <View key={id}><View /></View>;');
  assert.match(out, /_loom\.block\(_loomD1, id, /);
});

test('components, fragments and expressions are holes in order', () => {
  const out = compile(HEAD + 'export const A = () => <View><View />{x}<Foo /><></></View>;');
  assert.match(out, /_loom\.h\(0\), _loom\.h\(1\), _loom\.h\(2\)/);
});

test('a single host element, and Views from another module, are left alone', () => {
  assert.doesNotMatch(compile(HEAD + 'export const a = () => <View><Foo /></View>;'), /_loom\.(define|block)/);
  assert.doesNotMatch(compile(HEAD + 'export const x = <Text>hi</Text>;'), /_loom\.(define|block)/);
  assert.match(compile(HEAD + 'export const A = () => <View><Text /></View>;'), /_loom\.block/); // a View with a Text folds
  assert.doesNotMatch(compile("import {View} from './mine';\nexport const A = () => <View><View /></View>;"), /_loom/);
});

test('fallbacks leave the JSX and are reported with the reason and place in development', () => {
  const out = compile(HEAD + 'export const A = (p) => <View {...p}><View /></View>;\nexport const B = () => <View id="x"><View /></View>;\nexport const C = () => <View>text<View /></View>;');
  assert.doesNotMatch(out, /_loom\.block/);
  assert.match(out, /_loom\.fallback\("spread props", "src\/Screen\.js:2"\)/);
  assert.match(out, /_loom\.fallback\("the prop \\"id\\" is rewritten by View", "src\/Screen\.js:3"\)/);
  assert.match(out, /_loom\.fallback\("a string child of a View", "src\/Screen\.js:4"\)/);
});

test('no fallback report in production', () => {
  assert.doesNotMatch(compile(HEAD + 'export const A = (p) => <View {...p}><View /></View>;', {}, 'production'), /_loom\.(fallback|block)/);
});

test('an inner View the plugin cannot decide is a hole; the rest still folds', () => {
  const out = compile(HEAD + 'export const A = (p) => <View><View /><View {...p} /></View>;');
  assert.match(out, /_loom\.block\(/);
  assert.match(out, /_loom\.h\(0\)/);
});

test('fold: false leaves everything alone', () => {
  assert.doesNotMatch(compile(HEAD + 'export const A = () => <View><View /></View>;', {fold: false}), /_loom/);
});

test('values and holes are evaluated in source order, through temporaries when a value follows a hole', () => {
  const out = compile(HEAD + 'export const A = () => <View a={f()}><View b={g()} />{h()}<View c={i()} />{j()}</View>;');
  const order = [...out.matchAll(/(_v\d*) = (\w)\(\)/g)].map(m => m[2]);
  assert.deepStrictEqual(order, ['f', 'g', 'h', 'i', 'j']);
  const plain = compile(HEAD + 'export const A = () => <View a={f()}><View b={g()} />{h()}</View>;');
  assert.doesNotMatch(plain, /_v\d* =/); // values first, then holes: already in order
});

test('__self and __source from the development JSX transform are not props', () => {
  const out = compile(HEAD + 'export const A = () => <View __self={this} __source={{}}><View /></View>;');
  assert.doesNotMatch(out, /__self/);
});

test('Text: static strings are baked in, a dynamic child is a text slot, a known signal is a signal slot', () => {
  const out = compile(
    HEAD + "import {useLoomSignal} from 'react-native-loom';\nexport function A({title}) { const n = useLoomSignal(0); return <View><Text numberOfLines={1}>Hi {title}: {n}</Text></View>; }",
  );
  assert.match(out, /\["RCTText", \{\s*numberOfLines: 1\s*\}, \["Hi ", _loom\.x\(0\), ": ", _loom\.ss\(1\)\], false, "LoomText", false, 1\]/);
  assert.match(out, /_loom\.block\(_loomD1, undefined, \[title, n\], null\)/);
});

test('Text: a nested Text is a node, an element or list child is a hole, a View inside a Text is a hole', () => {
  const out = compile(HEAD + 'export const A = ({items}) => <View><Text>a<Text style={s}>b</Text>{items.map(f)}{c}<View /></Text></View>;');
  assert.match(out, /\["RCTText", \{\}, \["a", \["RCTText", \{\s*style: _loom\.s\(0\)\s*\}, \["b"\], false, "LoomText", true, 1\], _loom\.h\(0\), _loom\.x\(1\), _loom\.h\(1\)\]/);
});

test('Text: a prop Text handles itself keeps it a real Text (a hole)', () => {
  const out = compile(HEAD + 'export const A = ({f}) => <View><View /><Text onPress={f}>x</Text></View>;');
  assert.match(out, /_loom\.h\(0\)/);
  assert.doesNotMatch(out, /RCTText/);
  const selectable = compile(HEAD + "export const A = () => <View><Text style={{userSelect: 'text'}}>x</Text></View>;");
  assert.doesNotMatch(selectable, /RCTText/);
});

test('Text at the root folds with a nested Text', () => {
  const out = compile(HEAD + 'export const A = ({n}) => <Text>a<Text>{n}</Text></Text>;');
  assert.match(out, /_loom\.block\(_loomD1, undefined, \[n\], null\)/);
});

test('a prop that can be a signal makes the node bound; a handler, a ref and a literal do not', () => {
  const out = compile(HEAD + 'export const A = ({o, f}) => <View><View onPress={f} /><View opacity={o} /></View>;');
  assert.match(out, /onPress: _loom\.s\(0\)\s*\}, \[\], true, 0, false\]/);
  assert.match(out, /opacity: _loom\.s\(1\)\s*\}, \[\], false, 0, true\]/);
});

test('signals: development names and source are injected into useLoomSignal and useLoomComputed', () => {
  const src = "import {useLoomSignal, useLoomComputed} from 'react-native-loom';\nexport function A() { const count = useLoomSignal(0); const twice = useLoomComputed(() => count.value * 2, {native: true}); const own = useLoomSignal(1, {name: 'mine'}); useLoomSignal(2); }";
  const out = compile(src);
  assert.match(out, /useLoomSignal\(0, \{\s*name: "count",\s*source: "src\/Screen\.js:2"\s*\}\)/);
  assert.match(out, /\{\s*name: "twice",\s*source: "src\/Screen\.js:2",\s*native: true\s*\}/);
  assert.match(out, /useLoomSignal\(1, \{\s*name: 'mine'\s*\}\)/); // the author's own name stays
  assert.match(out, /useLoomSignal\(2\)/); // not a named variable
  assert.doesNotMatch(compile(src, {}, 'production'), /source:/);
  assert.doesNotMatch(compile(src, {signals: false}), /source:/);
});

// Any element is a node: View and Text, native components the plugin can see, and other components as leaves the
// runtime reads at the first render.
test('a native component of the module is a node that takes children, named in types', () => {
  const out = compile(HEAD + "import {requireNativeComponent} from 'react-native';\nconst Badge = requireNativeComponent('LoomBadge');\nexport const A = ({n}) => <View><Badge count={n}><View /></Badge></View>;");
  assert.match(out, /\["LoomBadge", \{\s*count: _loom\.s\(0\)\s*\}, \[\["RCTView", \{\}, \[\], false, 0, false\]\], false, 0, true, 0, 2\]/);
  assert.match(out, /\(\) => \[View, undefined, Badge\]/);
  assert.match(out, /_loom\.block\(_loomD1, undefined, \[n\], null\)/);
});

test('a codegen native component imported from a relative module is a node', () => {
  const fs = require('node:fs');
  const os = require('node:os');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'loomfold-'));
  fs.writeFileSync(path.join(dir, 'AvatarNativeComponent.ts'), "import codegenNativeComponent from 'x';\nexport default codegenNativeComponent<{}>('LoomAvatar') as HostComponent<{}>;\n");
  const out = babel.transformSync(HEAD + "import Avatar from './AvatarNativeComponent';\nexport const A = () => <View><Avatar><View /></Avatar></View>;", {
    filename: path.join(dir, 'Screen.js'),
    babelrc: false,
    configFile: false,
    plugins: [[path.join(__dirname, '../babel'), {}], ['@babel/plugin-transform-react-jsx', {runtime: 'automatic'}]],
  }).code;
  assert.match(out, /\["LoomAvatar", \{\}, \[\["RCTView"/);
  fs.rmSync(dir, {recursive: true});
});

test('another component is a leaf node read at runtime; with children it stays a hole', () => {
  const out = compile(HEAD + "import FastImage from 'react-native-fast-image';\nimport {Animated} from 'react-native';\nexport const A = ({u, s}) => <View><FastImage source={u} resizeMode=\"cover\" /><Animated.View style={s} /><FastImage><View /></FastImage></View>;");
  assert.match(out, /\[null, \{\s*source: _loom\.s\(0\),\s*resizeMode: "cover"\s*\}, \[\], false, 0, true, 2, 2\]/); // may be a signal, if native
  assert.match(out, /\[null, \{\s*style: _loom\.s\(1\)\s*\}, \[\], false, 0, true, 2, 3\]/);
  assert.match(out, /\(\) => \[View, undefined, FastImage, Animated\.View\]/);
  assert.match(out, /_loom\.h\(0\)/); // the one with children
});

test('a View with two component leaves folds; a local or lowercase component is a hole', () => {
  const two = compile(HEAD + "import {A1, B1} from './parts';\nexport const A = () => <View><A1 /><B1 /></View>;");
  assert.match(two, /_loom\.block\(_loomD1/);
  const local = compile(HEAD + 'export function A({C}) { return <View><View /><C /></View>; }');
  assert.match(local, /_loom\.h\(0\)/);
});

test("a component's single host element folds", () => {
  const text = compile(HEAD + 'export const Label = ({t}) => <Text>{t}</Text>;');
  assert.match(text, /_loom\.block\(_loomD1, undefined, \[t\], null\)/);
  const native = babel.transformSync("import ImageView from 'react-native/Libraries/Image/ImageViewNativeComponent';\nexport function Photo({h}) { return <ImageView style={{height: h}} />; }", {
    filename: path.join(__dirname, 'Photo.js'), // resolves the installed react-native
    babelrc: false,
    configFile: false,
    plugins: [[path.join(__dirname, '../babel'), {listBind: false}], ['@babel/plugin-transform-react-jsx', {runtime: 'automatic'}]],
  }).code;
  assert.match(native, /\["RCTImageView", \{/); // a package module, read through NativeComponentRegistry.get
  const wrapper = compile("import Other from './Other';\nexport function W(p) { return <Other {...p} />; }");
  assert.doesNotMatch(wrapper, /_loom/); // a component root is never a block
});

test('a component binding that is reassigned stays a hole (JSX reads it per render)', () => {
  const out = compile(HEAD + "let Icon = A;\nexport function setIcon(next) { Icon = next; }\nexport const R = () => <View><View /><Icon /></View>;");
  assert.match(out, /_loom\.h\(0\)/);
});

test('a single host element that is a branch of a conditional folds (a row joins it)', () => {
  const out = compile(HEAD + 'export function P({item}) { return <View><Text>{item.a}</Text>{item.k ? <Text>{item.t}</Text> : null}{item.q && <View />}</View>; }');
  assert.match(out, /item\.k \? _loom\.block\(_loomD\d, undefined, \[item\.t\], null\) : null/);
  assert.match(out, /item\.q && _loom\.block\(/);
});

test('values after a hole are evaluated through temporaries, in source order', () => {
  const out = compile(HEAD + 'export function Row({item}) { return <View>{item.a ? <Foo /> : null}<Text>{item.t}</Text></View>; }');
  assert.match(out, /_v\d* = /);
});

test('leaves JSX untouched when Babel caller platform is web', () => {
  const out = babel.transformSync(HEAD + 'export const A = () => <View><View /><Text>hi</Text></View>;', {
    filename: '/app/src/Screen.js',
    babelrc: false,
    configFile: false,
    caller: {name: 'metro', platform: 'web'},
    plugins: [[path.join(__dirname, '../babel'), {listBind: false}], ['@babel/plugin-transform-react-jsx', {runtime: 'automatic'}]],
  }).code;
  assert.doesNotMatch(out, /_loom/);
  assert.doesNotMatch(out, /react-native-loom/);
});

test('a host element left unfolded is marked proven only when its props cannot hold an Animated node', () => {
  const head = "import {View, Text, StyleSheet} from 'react-native';\nimport {useCallback} from 'react';\n" +
    "const C = {a: '#f00'};\nconst s = StyleSheet.create({row: {flex: 1}, tint: {color: C.a}, odd: {opacity: global.o}});\n";
  const proven = body => /_loom\.proven\(/.test(compile(head + `export function A({p, q}) { const f = useCallback(() => {}, []); return [${body}]; }`));
  assert.ok(proven('<View style={[s.row, p && s.tint]} onPress={f} />'));
  assert.ok(proven('<Text style={p ? s.row : {color: C.a}} numberOfLines={2}>{q.text}</Text>'));
  assert.ok(!proven('<View style={{opacity: p}} />')); // a parameter
  assert.ok(!proven('<View style={s.odd} />')); // a style holding an unknown value
  assert.ok(!proven('<View style={p || s.row} />')); // `||` can yield its left side
  assert.ok(!proven('<View {...q} />'));
  assert.ok(!proven('<View style={s[p]} />')); // any style, `odd` included
});

const RN = "import {View, Text, ScrollView, FlatList, Pressable, TouchableHighlight} from 'react-native';\nimport {Button, cloneElement} from './lib';\n";
const folds = source => /_loom\.block\(/.test(compile(RN + source));

test('an element handed to an app or library component is not folded: it stays the real host element', () => {
  assert.equal(folds('export function A() { return <Button icon={<View><View /></View>} />; }'), false);
  assert.equal(folds('export function A() { return <Button><View><View /></View></Button>; }'), false);
  assert.equal(folds('export function A() { const icon = <View><View /></View>; return <Button icon={icon} />; }'), false);
  assert.equal(folds('export function A() { return cloneElement(<View><View /></View>, {}); }'), false);
  assert.equal(folds('export function A() { const header = {a: <View><View /></View>}; return <Button x={header} />; }'), false);
  assert.equal(folds('export function A() { const icon = <View><View /></View>; return <ScrollView>{icon}{icon}</ScrollView>; }'), true);
  assert.equal(folds('export function A() { const icon = <View><View /></View>; log(icon); return <ScrollView>{icon}</ScrollView>; }'), false);
});

test('a named render function counts like an inline one', () => {
  const row = '<View><View /></View>';
  assert.equal(folds(`export function A() { return <Button renderItem={() => ${row}} />; }`), false);
  assert.equal(folds(`function renderRow() { return ${row}; } export function A() { return <Button renderItem={renderRow} />; }`), false);
  assert.equal(folds(`const renderRow = () => ${row}; export function A() { return <Button renderItem={renderRow} />; }`), false);
  assert.equal(folds(`export function A() { return <FlatList renderItem={() => ${row}} />; }`), true);
  assert.equal(folds(`function renderRow() { return ${row}; } export function A() { return <FlatList renderItem={renderRow} />; }`), true);
  assert.equal(folds(`function renderRow() { return ${row}; } export function A() { return <FlatList renderItem={renderRow} />; } log(renderRow());`), false);
});

test('React Native components that only render what they are given take folded elements; cloning ones do not', () => {
  const row = '<View><View /></View>';
  assert.equal(folds(`export function A() { return <ScrollView>${row}</ScrollView>; }`), true);
  assert.equal(folds(`export function A() { return <ScrollView stickyHeaderIndices={[0]}>${row}</ScrollView>; }`), false);
  assert.equal(folds(`export function A() { return <Pressable>${row}</Pressable>; }`), true);
  assert.equal(folds(`export function A() { return <FlatList ListHeaderComponent={${row}} />; }`), true);
  assert.equal(folds(`export function A() { return <FlatList stickyHeaderIndices={[0]} ListHeaderComponent={${row}} />; }`), false);
  assert.equal(folds(`export function A() { return <TouchableHighlight>${row}</TouchableHighlight>; }`), false);
  assert.equal(folds(`export function A(p) { return <ScrollView {...p}>${row}</ScrollView>; }`), false);
  assert.equal(folds(`export function A(p) { return <View>{p.list.map(i => ${row})}</View>; }`), true);
  assert.equal(folds(`export function A(p) { return <Button>{p.list.map(i => ${row})}</Button>; }`), false);
});

test('every entry of the allowlist is verified against its React Native source', () => {
  const fs = require('node:fs');
  const consumers = require('../babel/consumers');
  const rn = path.dirname(require.resolve('react-native/package.json'));
  for (const [name, entry] of Object.entries(consumers)) {
    for (const relative of [].concat(entry.file)) {
    const overlay = path.join(__dirname, '../src', relative);
    const file = fs.existsSync(overlay) ? overlay : path.join(rn, relative);
    assert.ok(fs.existsSync(file), `${name}: ${relative} not found`);
    const source = fs.readFileSync(file, 'utf8').replace(/\/\*[\s\S]*?\*\/|\/\/.*$/gm, '');
    for (const construct of ['cloneElement', 'Children.only', 'Children.count', 'Children.map', 'Children.forEach', 'Children.toArray', 'isValidElement', 'children.type', 'props.children.']) {
      if ((entry.allow || []).includes(construct)) {
        continue;
      }
      assert.ok(!source.includes(construct), `${name} (${relative}) uses ${construct}: it reads or clones what it is given`);
    }
    }
  }
});

test('a nested capitalized function folds only when every use of it is a JSX element name', () => {
  const tree = '<View><View /></View>';
  assert.equal(folds(`export function A() { function Tree() { return ${tree}; } return <ScrollView><Tree /><Tree /></ScrollView>; }`), true);
  assert.equal(folds(`export function A() { const Tree = () => ${tree}; return <ScrollView><Tree /></ScrollView>; }`), true);
  assert.equal(folds(`export function A() { function Tree() { return ${tree}; } log(Tree()); return <ScrollView><Tree /></ScrollView>; }`), false);
  assert.equal(folds(`export function A() { const Tree = () => ${tree}; return <Button render={Tree} />; }`), false);
});

// How many Views stay elements.
const unfolded = source => (compile(RN + "import {Input} from './Input';\n" + source).match(/jsxs?\)?\(View/g) || []).length;

test('a component at the same position of two trees that replace each other keeps its state', () => {
  assert.strictEqual(unfolded('export const A = ({on}) => on ? <View a={1}><Input /></View> : <View a={2}><Input /></View>;'), 2);
  assert.strictEqual(unfolded('export function A({on}) { if (on) { return <View><Text>a</Text><Input /></View>; } return <View><Text>b</Text><Input /></View>; }'), 2);
  assert.strictEqual(unfolded('export const A = ({on, children}) => on ? <View a={1}>{children}</View> : <View a={2}>{children}</View>;'), 2);
  // Nothing React would keep: other positions, other keys, no component.
  assert.strictEqual(unfolded('export const A = ({on}) => on ? <View><Input /><Text>a</Text></View> : <View><Text>b</Text><Input /></View>;'), 0);
  assert.strictEqual(unfolded('export const A = ({on}) => on ? <View key="a"><Input /></View> : <View key="b"><Input /></View>;'), 0);
  assert.strictEqual(unfolded('export const A = ({on}) => on ? <View><Text>a</Text></View> : <View><Text>b</Text></View>;'), 0);
});

test('a function that renders itself compiles, and keeps the state of what it renders', () => {
  const rows = body => `export const T = ({items}) => { const row = item => ${body}; return <View>{items.map(row)}</View>; };`;
  assert.ok(compile(RN + rows('item.items ? item.items.map(row) : <View key={item.id} />')));
  const plain = unfolded(rows('item.open ? <View><Text>a</Text>{item.kids.map(row)}</View> : <View><Text>b</Text>{item.kids.map(row)}</View>'));
  const stateful = unfolded(rows('item.open ? <View a={1}><View>{item.kids.map(row)}</View><Input /></View> : <View a={2}><View>{item.kids.map(row)}</View><Input /></View>'));
  assert.deepStrictEqual([plain, stateful], [1, 4]);
  assert.ok(compile(RN + `const T = ({items}) => {
    const a = item => item.open ? <View>{item.kids.map(b)}</View> : <View>{item.kids.map(b)}</View>;
    const b = item => item.open ? <View>{item.kids.map(a)}</View> : <View>{item.kids.map(a)}</View>;
    return <View>{items.map(a)}</View>;
  };`));
});
test('a variable that can hold an element is a hole of its Text, not a text slot', () => {
  const slots = source => /_loom\.x\(/.test(compile(RN + source));
  assert.ok(!slots('export function A({on, s}) { const label = on ? s : <Text>b</Text>; return <View><Text>{label}</Text></View>; }'));
  assert.ok(!slots('export function A({on, s}) { let label = s; if (on) { label = <Text>b</Text>; } return <View><Text>{label}</Text></View>; }'));
  assert.ok(slots('export function A({on, s}) { const label = on ? s : "b"; return <View><Text>{label}</Text></View>; }'));
});

test('a ternary a list cell splits into its branches stays one child outside a cell', () => {
  const row = (a, b) =>
    compile(
      RN + "import {Input} from './Input';\nimport {LoomList} from '@react-native-loom/list';\n" +
        `function Row({item}) { return <View><Text>{item.t}</Text>{item.on ? ${a} : ${b}}</View>; }\n` +
        'export const L = ({d}) => <LoomList data={d} renderItem={({item}) => <Row item={item} />} />;',
      {listBind: true},
    );
  assert.match(row('<View a={1}><Input n={item.n} /></View>', '<View a={2}><Input n={item.n} /></View>'), /: item\.on \? /);
  assert.doesNotMatch(row('<Text>a</Text>', '<Text>b</Text>'), /: item\.on \? /);
});
