'use strict';

process.env.LOOM_PROJECT_ROOT = require('path').join(__dirname, '../../../apps/loom-bench-app');

// The `listBind` feature (babel/listBind.js, LoomList v2 plan 4): what it proves about a component's props, and the
// props it adds. The fold is off here so the output is plain JSX.

const test = require('node:test');
const assert = require('node:assert');
const babel = require('@babel/core');
const path = require('node:path');

function compile(source, env) {
  return babel.transformSync(source, {
    filename: '/app/src/Row.js',
    babelrc: false,
    configFile: false,
    envName: env || 'production',
    plugins: [[path.join(__dirname, '../babel'), {fold: false, signals: false}]],
    parserOpts: {plugins: ['jsx']},
  }).code;
}

const HEAD = "import {View, Text, Pressable} from 'react-native';\nimport {useLoomSignal, useLoomComputed} from 'react-native-loom';\n";

/** The `mark(Name, {...})` verdicts of a compiled function, as an object. */
function verdicts(out, name) {
  const match = new RegExp('_loomList\\.mark\\(' + name + ', (\\{[^]*?\\n\\})\\);').exec(out);
  assert.ok(match, 'no mark for ' + name + ' in\n' + out);
  // eslint-disable-next-line no-new-func
  return Function('return ' + match[1])();
}

function hoisted(out) {
  const programs = {};
  const re = /const (_loomP\d*) = (.*);\n/g;
  let match;
  while ((match = re.exec(out)) !== null) {
    // eslint-disable-next-line no-new-func
    programs[match[1]] = Function('return ' + match[2])();
  }
  return Object.values(programs);
}

test('paths, literals, choices, concatenation and string methods are host bindings', () => {
  const out = compile(
    HEAD +
      `export function Row({item}) {
        return (
          <View style={[styles.row, {backgroundColor: item.hue, height: item.big ? 80 : 40}]}>
            <Text>{item.name.charAt(0)}</Text>
            <Text>{item.handle + ' · ' + item.time}</Text>
            <Text>{\`\${item.likes} likes\`}</Text>
            <Text>{item.views >= 1000 ? (item.views / 1000).toFixed(1) + 'k' : String(item.views)}</Text>
            <Text>{item.subtitle ?? 'none'}</Text>
          </View>
        );
      }`,
  );
  assert.deepStrictEqual(verdicts(out, 'Row'), {item: true, __root: true});
  const programs = JSON.stringify(hoisted(out));
  assert.match(programs, /\["style\.backgroundColor",\["get",\["a","item",0\],"hue"\]\]/);
  assert.match(programs, /\["style\.height",\["\?",\["get",\["a","item",\d\],"big"\],\["l",80\],\["l",40\]\]\]/);
  assert.match(programs, /\["call","charAt",\["get",\["a","item",0\],"name"\],\["l",0\]\]/);
  assert.match(programs, /\["tpl",\["get",\["a","item",0\],"likes"\],\["l"," likes"\]\]/);
  assert.match(programs, /\["call","toFixed",\["\/",/);
  assert.match(programs, /\["\?\?",\["get",\["a","item",0\],"subtitle"\],\["l","none"\]\]/);
  // Every host element carries its bindings, undefined outside a list.
  assert.match(out, /loomBind=\{_lp !== undefined \? _loomList\.hb\(_lp, _loomP\d*, \[item\], \[\], 0\) : undefined\}/);
  // Outside a branch a cell force-renders, a read of item data is the source's.
  assert.match(out, /item\.name\.charAt\(0\)/);
  assert.doesNotMatch(out, /\?\./);
});

test('what programs cannot express compiles to a props getter: helpers, control flow, useMemo, spreads, built-up objects', () => {
  const getter = source => {
    const out = compile(HEAD + source);
    return {out, verdicts: verdicts(out, 'Row')};
  };
  for (const source of [
    'export function Row({item}) { if (item.hidden) { return null; } return <View><Text>{item.t}</Text></View>; }',
    "import {useMemo} from 'react';\nexport function Row({item}) { const x = useMemo(() => item.a + 1, [item.a]); return <View><Text>{x}</Text></View>; }",
    'export function Row({item}) { return <View style={item.mine ? styles.a : styles.b} />; }',
    'export function Row({item}) { const style = {}; style.height = item.h; return <View style={style} />; }',
  ]) {
    const {out, verdicts: marks} = getter(source);
    assert.strictEqual(marks.__getter, true, out);
    assert.strictEqual(marks.item, true, out);
    assert.match(out, /_loomList\.getter\(_lp, "Row\.js:\d+:\d+", \(/);
  }
  // A helper the compiler cannot see into: just that call runs in JS per item (`fn`), the rest stays native.
  const helper = compile(HEAD + 'export function Row({item}) { return <View><Text>{format(item.t)}</Text></View>; }');
  assert.doesNotMatch(helper, /_loomList\.getter\(/);
  assert.match(JSON.stringify(hoisted(helper)), /\["text",\["fn",0,"Row\.js:\d+:\d+",\["get",\["a","item",1\],"t"\]\]\]/);
  // `...rest` spread into an element: the props the function does not declare flow through natively, no getter.
  const rest = compile(HEAD + 'export function Row({item, ...rest}) { return <View {...rest}><Text>{item.t}</Text></View>; }');
  assert.doesNotMatch(rest, /_loomList\.getter\(/);
  assert.match(JSON.stringify(hoisted(rest)), /\["\.\.\.",\["item"\]\]/);
  assert.strictEqual(verdicts(rest, 'Row')['*'], undefined);
  // `if (item.hidden) return null`: the root shows only for items the getter returns sites for (flag 1).
  assert.match(getter('export function Row({item}) { if (item.hidden) { return null; } return <View><Text>{item.t}</Text></View>; }').out, /_loomList\.gb\(_lpG, 0, 3\)/);
});

test('a hook keeps the value the cell rendered; the getter says which props each hook is given, for the runtime check', () => {
  const out = compile(HEAD + "import {useContext} from 'react';\nexport function Row({item}) { const theme = useContext(Theme); const on = useStore(s => s.on[item.id]); return <View style={{opacity: format(on, theme)}} />; }");
  assert.match(out, /const theme = _loomList\.keep\(_lpH, 0, useContext\(_loomList\.ka\(_lpH, 0, 0, Theme\)\)\)/);
  // The getter checks each hook's arguments for the item against the cell's (`hv`); the selector, given directly, is
  // compared by identity, so an item makes the type a values-mode type.
  assert.match(out, /const theme = _loomList\.hv\(_h, 0, \[Theme\]\);/);
  assert.match(out, /useStore\(_loomList\.ka\(_lpH, 1, 0, s => s\.on\[item\.id\], \{\s*\$c: \[item\]\s*\}\)\)/);
  assert.match(out, /\[\["useContext", \[\]\], \["useStore", \[\]\]\]/);
});

test('what neither programs nor a getter can follow gives the prop a reason', () => {
  const map = compile(HEAD + 'export function Row({item}) { return <View>{item.tags.map(tag => <Text key={tag}>{tag}</Text>)}</View>; }');
  assert.match(verdicts(map, 'Row').item, /a child of a View/); // a `.map` of elements: the cell cannot follow the count
  // Two returned trees: a getter that says which one it took (`$r`); an item taking the other is a runtime reason.
  const two = compile(HEAD + 'export function Row({item}) { if (item.big) { return <Text>{item.t}</Text>; } return <View><Text>{item.t}</Text></View>; }');
  assert.strictEqual(verdicts(two, 'Row').__getter, true);
  assert.match(two, /"\$r": 0/);
  assert.match(two, /"\$r": 1/);
});

test('handlers, effects and dependency lists are free: the render when the list rests puts them on the item on screen', () => {
  const out = compile(
    HEAD +
      `import {useCallback, useEffect} from 'react';
      export function Row({item, onOpen}) {
        useEffect(() => { log(item.id); }, [item.id]);
        const open = useCallback(() => onOpen(item.id), [item.id, onOpen]);
        const press = () => onOpen(item.id);
        return <Pressable onPress={press} onLongPress={open}><Text>{item.t}</Text></Pressable>;
      }`,
  );
  assert.deepStrictEqual(verdicts(out, 'Row'), {item: true, __root: true});
});

test('a component prop is provenance for the child, which says what it does with it', () => {
  const out = compile(
    HEAD +
      `function Action({label, fill}) { return <View><View style={{backgroundColor: fill}} /><Text>{label}</Text></View>; }
      export function Row({item}) { return <View><Action label={item.likes} fill="#e0435f" /></View>; }`,
  );
  assert.deepStrictEqual(verdicts(out, 'Action'), {label: true, fill: true, __root: true});
  assert.match(out, /loomProps=\{_lp\d* !== undefined \? _loomList\.lp\(_lp\d*, _loomP\d*, \[item\], \[\], Action, 0\) : undefined\}/);
  assert.match(JSON.stringify(hoisted(out)), /\["label",\["get",\["a","item",0\],"likes"\]\]/);
});

test('a conditional child renders every branch in a cell, each with its visibility', () => {
  const out = compile(
    HEAD +
      `export function Row({item, previous}) {
        return (
          <View>
            {previous?.day !== item.day ? <Text>{item.day}</Text> : null}
            {item.media ? <Photo h={item.h} /> : <Text>none</Text>}
          </View>
        );
      }`,
  );
  assert.deepStrictEqual(verdicts(out, 'Row'), {previous: true, item: true, __root: true});
  // Rendered when the condition follows the item in this cell (`dyn`), or when it holds.
  assert.match(out, /_loomList\.dyn\(_lp, _loomP\d*, \[previous, item\], \[\]\) \|\| previous\?\.day !== item\.day \? <Text/);
  assert.match(out, /\|\| !item\.media \? <Text/);
  const programs = JSON.stringify(hoisted(out));
  assert.match(programs, /\["style\.display",\["\?",\["!==",\["get",\["a","previous",\d\],"day"\],\["get",\["a","item",\d\],"day"\]\],\["l","flex"\],\["l","none"\]\]\]/);
  assert.match(programs, /\["__show",\["get",\["a","item",\d\],"media"\]\]/); // the component shows its own root
});

test('a row function chooses its root by type with plain values; it is marked bindable', () => {
  const out = compile(HEAD + 'function renderPost({item}) { return item.kind === "a" ? <A item={item} /> : <B item={item} />; }');
  assert.deepStrictEqual(verdicts(out, 'renderPost'), {item: true, __root: true});
  assert.match(out, /, item\.kind === "a" \? <A item=\{item\} loomProps=/);
});

test("a row function's root choice is registered with the cell, to be checked for every item of the type", () => {
  const out = compile(HEAD + 'const KIND = "a";\nfunction renderPost({item}) { return item.kind === KIND ? <A item={item} /> : <B item={item} />; }');
  assert.match(out, /_lp !== undefined && _loomList\.choice\(_lp, _loomP\d*, \[item, KIND\], \[\], "`item\.kind === KIND`"\), item\.kind === KIND \? <A/);
  assert.ok(hoisted(out).some(p => JSON.stringify(p) === '["arr",["===",["get",["a","item",0],"kind"],["v",1]]]'));
  // A condition that calls a helper is checked the same way (JS calls the helper per item).
  const opaque = compile(HEAD + 'function renderPost({item}) { return isBig(item) ? <A item={item} /> : <B item={item} />; }');
  assert.match(opaque, /_loomList\.choice\(/);
  assert.strictEqual(verdicts(opaque, 'renderPost').item, true);
});

test('an inline renderItem is compiled on its own, before the screen around it', () => {
  const out = compile(HEAD + 'export function Screen({data}) { return <LoomList data={data} renderItem={({item}) => <Row item={item} />} />; }');
  assert.match(out, /renderItem=\{_loomList\.mark\(\(\{\s*item,\s*loomProps: _lp\s*\}\) => <Row/);
});

test('signal hooks get a call-site id, an initial value program and a computed program', () => {
  const out = compile(
    HEAD +
      `export function Like({item}) {
        const liked = useLoomSignal(item.likedByMe);
        const count = useLoomComputed(() => item.likes + (liked.value ? 1 : 0));
        const tint = useLoomComputed(() => (liked.value ? 'red' : 'gray'));
        return <Pressable onPress={() => { liked.value = !liked.value; }}><View style={{backgroundColor: tint}} /><Text>{count}</Text></Pressable>;
      }`,
  );
  assert.match(out, /loomId: "Row\.js:\d+:\d+"/);
  // Outside a cell the static options are one constant of the call site; a cell gets its own with the program.
  assert.match(out, /_lp !== undefined \? \{\s*loomId: "Row\.js:\d+:\d+",\s*loomInit: _loomList\.prog\(_lp, _loomP\d*, \[item\], \[\]\)\s*\} : _loomO\d*/);
  assert.match(out, /loomProgram: _lp !== undefined \|\| liked\.loomItem !== undefined \? _loomList\.prog\(_lp, _loomP\d*, \[item\], \[liked\]\)/);
  const programs = JSON.stringify(hoisted(out));
  assert.match(programs, /\["\+",\["get",\["a","item",0\],"likes"\],\["\?",\["g",0\],\["l",1\],\["l",0\]\]\]/);
  assert.match(programs, /\["\?",\["g",0\],\["l","red"\],\["l","gray"\]\]/);
  // A host prop bound to an item signal: guarded by the signal being item-scoped too.
  assert.match(out, /loomBind=\{_lp !== undefined \|\| tint\.loomItem !== undefined \? _loomList\.hb\(_lp, _loomP\d*, \[\], \[tint\], 0\)/);
  assert.deepStrictEqual(verdicts(out, 'Like'), {item: true, __root: true});
});

test('the children of one Text merge into one text binding', () => {
  const out = compile(HEAD + 'export function Row({item}) { return <View><Text>Hello {item.name}!</Text></View>; }');
  assert.match(JSON.stringify(hoisted(out)), /\["text",\["cat",\["l","Hello "\],\["get",\["a","item",0\],"name"\],\["l","!"\]\]\]/);
  assert.match(out, /\{_loomList\.text\(\["Hello ", item.name, "!"\]\)\}/);
});

test('a function without props it can follow, or with nothing in it that can follow an item, is untouched', () => {
  assert.doesNotMatch(compile(HEAD + 'export function Screen() { const a = load(); return <View><Text>{a}</Text></View>; }'), /_loomList/);
  assert.doesNotMatch(compile(HEAD + 'export const helper = (x) => x + 1;'), /_loomList/);
});

test('a module helper with one expression is inlined at compile time: it binds natively, no getter', () => {
  const out = compile(
    HEAD +
      `const BASE = 'https://x';
      function avatarUri(id) { return BASE + '/a/' + id + '.png'; }
      const short = n => (n >= 1000 ? (n / 1000).toFixed(1) + 'k' : String(n));
      export function Row({item}) { return <View><Text>{short(item.likes)}</Text><Pressable accessibilityLabel={avatarUri(item.id)} /></View>; }`,
  );
  assert.doesNotMatch(out, /_loomList\.getter\(/);
  const programs = JSON.stringify(hoisted(out));
  assert.match(programs, /\["call","toFixed",\["\/",\["get",\["a","item",\d\],"likes"\],\["l",1000\]\],\["l",1\]\]/);
  assert.match(programs, /\["get",\["a","item",\d\],"id"\]/);
  // A name the helper reads that is another binding at the call site: not inlined (JS calls the helper per item).
  const shadowed = compile(HEAD + "const BASE = 'a';\nfunction uri(id) { return BASE + id; }\nexport function Row({item}) { const BASE = 'b'; return <View><Text>{uri(item.id)}</Text></View>; }");
  assert.match(JSON.stringify(hoisted(shadowed)), /\["fn",0,/);
});

test('a JSX read the reactive feature rewrote still binds natively in a row: derive is its expression, read its value', () => {
  const out = compile(
    HEAD +
      `export function Like({item}) {
        const liked = useLoomSignal(item.likedByMe);
        return <Pressable onPress={() => { liked.value = !liked.value; }}><Text>{liked.value ? 'on' : 'off'} {item.title}</Text><View style={{opacity: liked.value ? 1 : 0.5}} /></Pressable>;
      }`,
  );
  assert.match(out, /_loomR\.derive(\?\.)?\(/); // the reactive feature ran first
  const programs = JSON.stringify(hoisted(out));
  assert.match(programs, /\["\?",\["g",0\],\["l","on"\],\["l","off"\]\]/);
  assert.match(programs, /\["\?",\["g",0\],\["l",1\],\["l",0\.5\]\]/);
  assert.deepStrictEqual(verdicts(out, 'Like'), {item: true, __root: true});
});

test('a Fragment gets no loomProps: what it would carry is evaluated beside it, and the element keeps only key and children', () => {
  const out = compile(
    HEAD +
      `import React, {Fragment} from 'react';
      function Badge({item}) {
        return (
          <Fragment>
            <Text>{item.name}</Text>
          </Fragment>
        );
      }
      export function Row({item}) {
        return (
          <View>
            {item.pinned && <Badge item={item} />}
            <React.Fragment key="x">
              <Text>{item.title}</Text>
            </React.Fragment>
          </View>
        );
      }`,
  );
  // No Fragment element carries a Loom prop.
  assert.doesNotMatch(out, /<(React\.)?Fragment[^>]*loom(Props|Bind)/);
  // The root Fragment's provenance is still resolved (the runtime puts the type in values mode when a parent shows the
  // component for some items only: a Fragment has no view to hide).
  assert.match(out, /return \(?_lp\d* !== undefined \? _loomList\.lp\([^]*?Fragment, 1\) : undefined, <Fragment>/);
  // The Fragment's children are bound as usual.
  assert.match(out, /<Text loomBind=/);
});

test('a render function stored in a hook, a class or an object is compiled on its own', () => {
  const cases = {
    useCallback: 'export function Screen({data}) { const renderItem = React.useCallback(({item}) => <Text>{item.title}</Text>, []); return <LoomList data={data} renderItem={renderItem} />; }',
    useMemo: 'export function Screen({data}) { const renderItem = React.useMemo(() => ({item}) => <Text>{item.title}</Text>, []); return <LoomList data={data} renderItem={renderItem} />; }',
    classProperty: 'export class Screen extends React.Component { renderItem = ({item}) => <Text>{item.title}</Text>; render() { return null; } }',
    classMethod: 'export class Screen extends React.Component { renderItem({item}) { return <Text>{item.title}</Text>; } render() { return null; } }',
    objectProperty: 'export const config = {renderItem: ({item}) => <Text>{item.title}</Text>};',
    objectMethod: 'export const config = {renderItem({item}) { return <Text>{item.title}</Text>; }};',
  };
  for (const [name, source] of Object.entries(cases)) {
    assert.match(compile(HEAD + source), /loomBind=/, name);
  }
  assert.doesNotMatch(compile(HEAD + 'export function Screen({data}) { return data.map(item => <Text>{item.title}</Text>); }'), /loomBind=/);
});

test('a read of item data keeps the source semantics; only a branch a cell force-renders is null-safe, inside the cell arm', () => {
  const plain = compile(HEAD + 'export function Row({item}) { return <View><Text style={{color: item.a.b}}>{item.user.name}</Text></View>; }');
  assert.match(plain, /item\.user\.name/);
  assert.match(plain, /item\.a\.b/);
  assert.doesNotMatch(plain, /\?\./);
  const choice = compile(HEAD + 'export function Row({item}) { return <View>{item.media ? <Text>{item.media.caption}</Text> : null}</View>; }');
  assert.match(choice, /\{_lp !== undefined \? item\?\.media\?\.caption : item\.media\.caption\}/);
  const root = compile(HEAD + 'export function Row({item}) { return item.media ? <Text>{item.media.caption}</Text> : <View />; }');
  assert.match(root, /item\?\.media\?\.caption/);
  assert.match(root, /: item\.media \? <Text [^>]*>\{item\.media\.caption\}<\/Text>/);
});
