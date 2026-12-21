'use strict';

// The `reactive` feature of react-native-loom/babel: signal and store reads in JSX become bindings, reads left in a
// component's body subscribe it, and every rewrite is reported to devtools in development.

const test = require('node:test');
const assert = require('node:assert');
const babel = require('@babel/core');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

function compile(source, {env = 'development', filename = '/app/src/Screen.js'} = {}) {
  return babel.transformSync(source, {
    filename,
    babelrc: false,
    configFile: false,
    envName: env,
    parserOpts: {plugins: /\.tsx?$/.test(filename) ? ['jsx', 'typescript'] : ['jsx']},
    plugins: [[path.join(__dirname, '../babel'), {listBind: false, fold: false, signals: false}]],
  }).code;
}

const HEAD = "import {View, Text, FlatList} from 'react-native';\nimport {useLoomSignal, signal, createStore} from 'react-native-loom';\n";

test('a file that uses no Loom state is left exactly as written', () => {
  const source = "import {View, Text} from 'react-native';\nexport const A = ({o}) => <Text>{o.value}</Text>;\n";
  const out = compile(source);
  assert.doesNotMatch(out, /_loomR/);
  assert.match(out, /\{o\.value\}/);
});

test('a bare read of a signal the compiler can see becomes the signal itself', () => {
  const out = compile(HEAD + 'export function A() { const n = useLoomSignal(0); return <View style={{opacity: n.value}}><Text>{n.value}</Text></View>; }');
  assert.match(out, /opacity: n\b/);
  assert.match(out, /<Text>\{n\}<\/Text>/);
  assert.doesNotMatch(out, /_loomR\.track/); // nothing is left in the body: no render subscription
});

test('a bare `.value` of something it cannot see goes through read; an expression through derive', () => {
  const out = compile(HEAD + 'export function A({item}) { const n = useLoomSignal(1); return <Text>{item.value} {n.value * 2}</Text>; }');
  assert.match(out, /_loomR\.read\(item\)/);
  assert.match(out, /_loomR\.derive\(\(\) => n\.value \* 2, \{\s*name: "n\.value \* 2",\s*source: "src\/Screen\.js:3"\s*\}\)/);
});

test('production drops the devtools names and the report', () => {
  const out = compile(HEAD + 'export function A() { const n = useLoomSignal(1); return <Text>{n.value + 1}</Text>; }', {env: 'production'});
  assert.match(out, /_loomR\.derive\(\(\) => n\.value \+ 1\)/);
  assert.doesNotMatch(out, /_loomR\.report/);
});

test('style: the leaves of literal objects and arrays are bound, anything else is left to the render', () => {
  const out = compile(
    HEAD +
      'const fade = signal(1); const on = signal(false);\n' +
      'export function A({s}) { return <View style={[s.box, {opacity: fade.value, transform: [{scale: fade.value * 2}]}, on.value && s.active]} />; }',
  );
  assert.match(out, /opacity: fade\b/);
  assert.match(out, /scale: _loomR\.derive\(\(\) => fade\.value \* 2/);
  assert.match(out, /on\.value && s\.active/); // picks a style object: the component re-renders on it
  assert.match(out, /_loomR\.track\("A"/);
  assert.match(out, /kind: "render",[^}]*code: "on\.value && s\.active",[^}]*reason: "a style entry that is not a literal object"/);
});

test('a read that only feeds the initial value of a signal does not subscribe the component', () => {
  const store = 'const app = createStore({count: 1});\n';
  const initial = compile(HEAD + store + 'export function Row() { const n = useLoomSignal(app.count); return <Text>{n.value}</Text>; }');
  assert.doesNotMatch(initial, /_loomR\.track/);
  const react = compile(HEAD + "import {useRef, useEffect} from 'react';\n" + store + 'export function Row() { const r = useRef(app.count); useEffect(() => { r.current = 1; }, []); return <Text>row</Text>; }');
  assert.doesNotMatch(react, /_loomR\.track/);
  const live = compile(HEAD + store + 'export function Row() { const n = useLoomSignal(app.count); if (app.count > 1) { return null; } return <Text>{n.value}</Text>; }');
  assert.match(live, /_loomR\.track\("Row"/);
});

test('a body read subscribes the component: one tracking hook and a finally around the body', () => {
  const out = compile(HEAD + 'const open = signal(false);\nexport const Panel = () => open.value ? <Text>a</Text> : null;');
  assert.match(out, /const _loomTrack = _loomR\.track\("Panel", "src\/Screen\.js:4"\);\s*try \{\s*return open\.value \?/);
  assert.match(out, /finally \{\s*_loomTrack\.end\(\);\s*\}/);
});

test('reads in handlers, effects and callbacks do not subscribe the component', () => {
  const out = compile(
    HEAD +
      "import {useEffect, useCallback} from 'react';\nconst n = signal(0);\n" +
      'export function A() { useEffect(() => { void n.value; }, []); const f = useCallback(() => n.value, []); return <Text onPress={() => { n.value = n.value + 1; }}>tap</Text>; }',
  );
  assert.doesNotMatch(out, /_loomR\.track/);
});

test('a hook that reads a signal is tracked too, and a memo or forwardRef component by its variable name', () => {
  const out = compile(
    HEAD +
      "import {memo} from 'react';\nconst n = signal(0);\n" +
      'export function useCount() { return n.value; }\nexport const Row = memo(function () { return <Text>{n.value > 1 ? "a" : "b"}</Text>; });\nexport const Big = memo(() => n.value > 3 ? <View /> : null);',
  );
  assert.match(out, /_loomR\.track\("useCount"/);
  assert.match(out, /_loomR\.track\("Big"/);
  assert.doesNotMatch(out, /_loomR\.track\("Row"/); // its only read is a binding now
});

test('JSX that builds elements from a read is left to the render', () => {
  const out = compile(HEAD + 'const todos = signal([]);\nexport function L() { return <View>{todos.value.map(t => <Text key={t}>{t}</Text>)}</View>; }');
  assert.match(out, /todos\.value\.map/);
  assert.match(out, /_loomR\.track\("L"/);
});

test('store reads are tracked without `.value`: in JSX bound, in the body subscribed', () => {
  const out = compile(
    HEAD + "export const app = createStore({user: {name: 'Ann'}, todos: []});\n" + 'export function P() { if (app.todos.length === 0) return null; return <Text>{app.user.name}</Text>; }',
  );
  assert.match(out, /_loomR\.derive\(\(\) => app\.user\.name/);
  assert.match(out, /_loomR\.track\("P"/);
});

test('a store part passed to a library component is a snapshot; an app component gets the store', () => {
  const out = compile(
    HEAD + "import {Row} from './Row';\nconst app = createStore({todos: []});\n" + 'export function L() { return <View><FlatList data={app.todos} /><Row items={app.todos} /></View>; }',
  );
  assert.match(out, /<FlatList data=\{_loomR\.snapshot\(app\.todos\)\}/);
  assert.match(out, /<Row items=\{app\.todos\}/);
});

test('a store or signal exported by a relative module is seen through the import', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'loom-reactive-'));
  fs.writeFileSync(
    path.join(dir, 'store.ts'),
    "import {createStore, signal} from 'react-native-loom';\nexport const app = createStore({user: {name: 'a'}});\nexport const count = signal(0);\n",
  );
  const out = compile(
    "import {Text} from 'react-native';\nimport {app, count} from './store';\nexport function A() { return <Text>{app.user.name} {count.value}</Text>; }",
    {filename: path.join(dir, 'Screen.js')},
  );
  assert.match(out, /import \{ __loom as _loomR \} from "react-native-loom"/);
  assert.match(out, /_loomR\.derive\(\(\) => app\.user\.name/);
  assert.match(out, /\{count\}/);
});

test('development builds report every rewrite with its place and code', () => {
  const out = compile(HEAD + 'export function A() { const n = useLoomSignal(0); return <Text>{n.value} {n.value + 1}</Text>; }');
  assert.match(out, /_loomR\.report\("src\/Screen\.js", \[/);
  assert.match(out, /kind: "bind",\s*place: "src\/Screen\.js:3",\s*code: "n\.value"/);
  assert.match(out, /kind: "derive",\s*place: "src\/Screen\.js:3",\s*code: "n\.value \+ 1"/);
});

test('peek() and subscribe() read without tracking: they do not subscribe the component', () => {
  const out = compile(HEAD + 'const n = signal(0);\nexport function A() { const v = n.peek(); n.subscribe(() => {}); return v > 1 ? <View /> : null; }');
  assert.doesNotMatch(out, /_loomR\.track/);
});

test('a write is never rewritten', () => {
  const out = compile(HEAD + 'const n = signal(0);\nexport function A() { return <Text onPress={() => n.value++}>{"x"}</Text>; }');
  assert.match(out, /n\.value\+\+/);
});

test('a LoomShell is bound like a View', () => {
  const out = compile(
    "import {LoomShell, signal} from 'react-native-loom';\nconst fade = signal(1);\nexport const S = () => <LoomShell style={{opacity: fade.value}} />;",
  );
  assert.match(out, /opacity: fade\b/);
});

test('the alias path is the same API: its file is compiled, and the helpers come from that path', () => {
  const out = compile(
    "import {Text} from 'react-native';\nimport {useLoomSignal} from 'react-native/Libraries/Loom';\nexport function A() { const n = useLoomSignal(0); return <Text>{n.value + 1}</Text>; }",
  );
  assert.match(out, /import \{ __loom as _loomR \} from "react-native\/Libraries\/Loom"/);
  assert.match(out, /_loomR\.derive\(\(\) => n\.value \+ 1/);
});

test('Loom state passed as a prop in the same file: the child binds it, and a plain prop is not tracked', () => {
  const out = compile(
    HEAD +
      "const form = createStore({email: ''});\n" +
      'function Email({value}) { return <Text>{value.email + "!"}</Text>; }\n' +
      'function Gate({value}) { return value.open ? <View /> : null; }\n' +
      'function Title({user}) { return user.name ? <View /> : null; }\n' +
      'export function Form() { return <View><Email value={form} /><Gate value={form} /><Title user={{name: "a"}} /></View>; }',
  );
  assert.match(out, /_loomR\.derive\(\(\) => value\.email \+ "!"/); // bound: Email does not render on it
  assert.match(out, /_loomR\.track\("Gate"/);
  assert.doesNotMatch(out, /_loomR\.track\("Title"/); // `user` is never Loom state
  assert.doesNotMatch(out, /_loomR\.track\("Form"/); // passing state to an app component is not reading it
});

test('a context provided with Loom state: its consumers are tracked; a plain context is not', () => {
  const out = compile(
    HEAD +
      "import {createContext, useContext} from 'react';\n" +
      'const app = createStore({dark: false});\nconst Store = createContext(null);\nconst Theme = createContext({dark: true});\n' +
      'export function Root() { return <Store.Provider value={app}><Themed /><Plain /></Store.Provider>; }\n' +
      'function Themed() { const s = useContext(Store); return s.dark ? <View /> : null; }\n' +
      'function Plain() { const theme = useContext(Theme); return theme.dark ? <View /> : null; }',
  );
  assert.match(out, /_loomR\.track\("Themed"/);
  assert.doesNotMatch(out, /_loomR\.track\("Plain"/);
});

test('a helper or hook that reads Loom state tracks the component that calls it; a hook that returns a store is followed', () => {
  const out = compile(
    HEAD +
      "const cart = createStore({items: [], user: {name: 'a'}});\n" +
      'function total() { return cart.items.length; }\n' +
      'function label(x) { return x.name; }\n' +
      'function useUser() { return cart.user; }\n' +
      'export function Total() { return total() > 0 ? <View /> : null; }\n' +
      'export function Named() { return label(cart.user) ? <View /> : null; }\n' +
      'export function Plain() { return label({name: "b"}) ? <View /> : null; }\n' +
      'export function Hooked() { const user = useUser(); return user.name ? <View /> : null; }',
  );
  assert.match(out, /_loomR\.track\("Total"/);
  assert.match(out, /_loomR\.track\("Named"/);
  assert.doesNotMatch(out, /_loomR\.track\("Plain"/); // the same helper, given a plain value
  assert.match(out, /_loomR\.track\("Hooked"/);
  assert.match(out, /_loomR\.track\("useUser"/); // `cart.user` is a read: replacing the user renders it again
});

test('a component under any wrapper is named and tracked; one used as a value in app code may get state it cannot see', () => {
  const out = compile(
    HEAD +
      "import {observer} from 'mobx-react-lite';\nconst app = createStore({on: false});\n" +
      'export const Toggle = observer(() => app.on ? <View /> : null);\n' +
      'function Home({route}) { return route.params.ready ? <View /> : null; }\n' +
      'function Other({route}) { return route.params.ready ? <View /> : null; }\n' +
      'export const screens = {Home};\n' +
      'export function Nav() { return <View><Other route={{params: {ready: true}}} /></View>; }',
  );
  assert.match(out, /_loomR\.track\("Toggle"/);
  assert.match(out, /_loomR\.track\("Home"/); // escapes into an object: its callers are unknown
  assert.match(out, /kind: "track",[^}]*component: "Home",[^}]*may read Loom state/);
  assert.doesNotMatch(out, /_loomR\.track\("Other"/);
});

test('across files: the project index follows exports, barrels, namespaces, defaults, aliases and props', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'loom-flow-'));
  const write = (name, text) => {
    fs.mkdirSync(path.dirname(path.join(dir, name)), {recursive: true});
    fs.writeFileSync(path.join(dir, name), text);
  };
  write('package.json', '{"name": "app"}');
  write('tsconfig.json', '{\n  // aliases\n  "compilerOptions": {"baseUrl": ".", "paths": {"@/*": ["src/*"]}},\n}');
  write('src/state/store.ts', "import {createStore} from 'react-native-loom';\nexport const app = createStore({todos: [{title: 'a'}], user: {name: 'b'}});\nexport default app;\n");
  write('src/state/index.ts', "export * from './store';\nexport {default as appStore} from './store';\n");
  write('src/Row.tsx', "import {View, Text} from 'react-native';\nexport default function Row({item}) { return item.done ? <View /> : <Text>{item.title}</Text>; }\n");
  write('src/Name.tsx', "import {Text} from 'react-native';\nexport function Name({user}) { return <Text>{user.name}</Text>; }\nexport function Label({text}) { return text.length ? <Text>{text}</Text> : null; }\n");
  write('src/Screen.tsx',
    "import {View} from 'react-native';\nimport Row from './Row';\nimport * as S from '@/state';\nimport {Name, Label} from './Name';\n" +
      'export function Screen() { const first = S.app.todos[0]; return <View><Row item={first} /><Name user={S.appStore.user} /><Label text="x" /></View>; }\n');
  const previous = process.env.LOOM_FLOW_DIR;
  const prepared = require('../babel/flowIndex').prepare(dir);
  process.env.LOOM_FLOW_DIR = prepared.dir;
  try {
    const compileFile = name => compile(fs.readFileSync(path.join(dir, name), 'utf8'), {filename: path.join(dir, name)});
    const row = compileFile('src/Row.tsx');
    assert.match(row, /_loomR\.track\("Row"/); // a file with no Loom import, reached through a prop
    assert.match(row, /_loomR\.derive\(\(\) => item\.title/);
    assert.match(row, /import \{ __loom as _loomR \} from "react-native-loom"/);
    const name = compileFile('src/Name.tsx');
    assert.match(name, /_loomR\.derive\(\(\) => user\.name/);
    assert.doesNotMatch(name, /_loomR\.track\("Label"/);
    assert.doesNotMatch(name, /text\.length[^;]*_loomR/);
    // A second start parses nothing; a new flow changes the hash.
    assert.strictEqual(require('../babel/flowIndex').prepare(dir).parsed, 0);
    write('src/Screen.tsx', "import {View} from 'react-native';\nimport Row from './Row';\nexport function Screen() { return <View><Row item={{title: 'x'}} /></View>; }\n");
    const after = require('../babel/flowIndex').prepare(dir);
    assert.strictEqual(after.parsed, 1);
    assert.notStrictEqual(after.hash, prepared.hash);
  } finally {
    if (previous === undefined) {
      delete process.env.LOOM_FLOW_DIR;
    } else {
      process.env.LOOM_FLOW_DIR = previous;
    }
  }
});

test('Reanimated shared values are not Loom state: their .value reads and worklets are left alone', () => {
  const out = compile(
    HEAD +
      "import Animated, {useSharedValue, useAnimatedStyle, withTiming} from 'react-native-reanimated';\n" +
      'export function Fade() {\n' +
      '  const sv = useSharedValue(0);\n' +
      '  const style = useAnimatedStyle(() => ({opacity: sv.value}));\n' +
      "  function onEnd() { 'worklet'; sv.value = withTiming(1, {}, () => sv.value); }\n" +
      '  return <View><Animated.View style={style} /><Text>{sv.value}</Text></View>;\n' +
      '}',
  );
  assert.match(out, /<Text>\{sv\.value\}<\/Text>/); // not wrapped
  assert.doesNotMatch(out, /_loomR\.track/); // no render subscription
  assert.doesNotMatch(out, /_loomR\.read\(sv\)/);
});

test('TextInput and Switch of react-native take a signal for value (and TextInput for selection); their other props are render reads', () => {
  const out = compile(
    "import {TextInput, Switch} from 'react-native';\nimport {signal} from 'react-native-loom';\n" +
      'const amount = signal(""); const on = signal(false); const hint = signal("0"); const sel = signal({start: 0});\n' +
      'export function A() { return <><TextInput value={amount.value} selection={sel.value} placeholder={hint.value} onChangeText={t => (amount.value = t)} /><Switch value={on.value} /></>; }',
  );
  assert.match(out, /value: amount\b|value=\{amount\}/);
  assert.match(out, /selection: sel\b|selection=\{sel\}/);
  assert.match(out, /value: on\b|value=\{on\}/);
  assert.match(out, /hint\.value/); // placeholder: left to the render
  assert.match(out, /_loomR\.track/); // so the component subscribes for it
});

test('a TextInput whose only Loom read is its value does not subscribe the component', () => {
  const out = compile(
    "import {TextInput} from 'react-native';\nimport {signal} from 'react-native-loom';\n" +
      'const amount = signal("");\nexport function A() { return <TextInput value={amount.value} onChangeText={t => (amount.value = t)} />; }',
  );
  assert.match(out, /value: amount\b|value=\{amount\}/);
  assert.doesNotMatch(out, /_loomR\.track/);
});

test('value of a TextInput that is not react-native\'s stays a render read', () => {
  const out = compile(
    "import {TextInput} from 'some-ui-kit';\nimport {signal} from 'react-native-loom';\n" +
      'const amount = signal("");\nexport function A() { return <TextInput value={amount.value} />; }',
  );
  assert.match(out, /amount\.value/);
});

test('under the Fabric JS renderer nothing binds: bare signals read .value and the component is tracked', () => {
  process.env.LOOM_JS_RENDERER = 'fabric';
  try {
    const out = compile(HEAD + "export function A() {\n  const n = useLoomSignal(1);\n  return <View style={{opacity: n}}><Text>{n}</Text><Text>{n.value * 2}</Text></View>;\n}\n");
    assert.match(out, /opacity: n\.value/);
    assert.match(out, /<Text>\{n\.value\}<\/Text>/);
    assert.match(out, /<Text>\{n\.value \* 2\}<\/Text>/);
    assert.match(out, /_loomR\.track\(/);
    assert.doesNotMatch(out, /_loomR\.derive/);
  } finally {
    delete process.env.LOOM_JS_RENDERER;
  }
});
