// Type-checks the TypeScript surface: props.d.ts, the opt-in tsconfig, and the mistakes docs/state/typescript.md warns about.
import fs from 'node:fs';
import path from 'node:path';
import {spawnSync} from 'node:child_process';
import {app, assert, check, done, pkg, requireFromApp, tmp, write} from './_kit.mjs';

const tsc = requireFromApp.resolve('typescript/bin/tsc');
const dir = tmp('loom-ts-');
const link = (name, target) => { fs.mkdirSync(path.join(dir, 'node_modules', path.dirname(name)), {recursive: true}); fs.symlinkSync(target, path.join(dir, 'node_modules', name), 'dir'); };
link('react-native-loom', pkg);
for (const name of ['list', 'paint', 'transitions']) link(`@react-native-loom/${name}`, path.join(pkg, '..', name));
link('react-native', path.dirname(requireFromApp.resolve('react-native/package.json')));
link('react', path.dirname(requireFromApp.resolve('react/package.json')));
for (const t of ['react']) { try { link(`@types/${t}`, path.dirname(requireFromApp.resolve(`@types/${t}/package.json`))); } catch (e) { /* optional */ } }
write(dir, 'tsconfig.json', JSON.stringify({compilerOptions: {strict: true, jsx: 'react-jsx', noEmit: true, skipLibCheck: true, preserveSymlinks: true, moduleResolution: 'bundler', module: 'esnext', target: 'esnext', types: []}, include: ['src']}));
const run = () => { const r = spawnSync(process.execPath, [tsc, '-p', dir], {encoding: 'utf8'}); return {status: r.status, out: `${r.stdout}${r.stderr}`}; };
const body = (name, code) => write(dir, `src/${name}.tsx`, code);

check('without the props entry, React Native types are unchanged', () => {
  body('plain', "import {View} from 'react-native';\n// @ts-expect-error paint is not a View prop until react-native-loom/props is added\nexport const a = <View paint={undefined} />;\n");
  const r = run();
  assert(r.status === 0, r.out.slice(0, 600));
});
check('with react-native-loom/props the added props and style keys type-check', () => {
  fs.unlinkSync(path.join(dir, 'src/plain.tsx'));
  body('props', "/// <reference types=\"react-native-loom/props\" />\nimport type {} from '@react-native-loom/transitions';\nimport {View, Text, TextInput} from 'react-native';\nimport {paint, rect} from '@react-native-loom/paint';\nconst card = paint(({w, h}) => [rect({w, h, fill: '#fff'})]);\nexport const a = (<View paint={card} style={{transition: 200, ':pressed': {opacity: 0.5}, when: [{maxWidth: 400, style: {padding: 4}}]}}><Text style={{lineSpacing: 4}}>x</Text><TextInput textCase=\"upper\" allowedCharacters=\"digits\" /></View>);\n");
  const r = run();
  assert(r.status === 0, r.out.slice(0, 600));
});
check('a signal is accepted where a value goes, and its mistakes are type errors', () => {
  body('signals', "import {Text} from 'react-native';\nimport {useLoomSignal} from 'react-native-loom';\nexport function A() {\n  const s = useLoomSignal(0);\n  // @ts-expect-error a signal is an object, never its value\n  const n: number = s;\n  return <Text>{s.value + n}</Text>;\n}\n");
  const r = run();
  assert(r.status === 0, r.out.slice(0, 600));
});
check('native values: an operand mismatch is a type error', () => {
  body('native', "import {useScrollSource} from 'react-native-loom';\nexport function A() {\n  const scroll = useScrollSource();\n  const ok = scroll.y.interpolate([0, 1], [0, 1]);\n  // @ts-expect-error interpolate takes numbers or color strings\n  const bad = scroll.y.interpolate([0, 1], [{}, {}]);\n  return [ok, bad];\n}\n");
  const r = run();
  assert(r.status === 0, r.out.slice(0, 600));
});
check('LoomList props and the ref handle type-check', () => {
  body('list', "import {LoomList, LoomListHandle} from '@react-native-loom/list';\nimport {Text} from 'react-native';\nimport * as React from 'react';\nexport function A() {\n  const ref = React.useRef<LoomListHandle>(null);\n  return <LoomList ref={ref} data={[{id: 'a'}]} keyExtractor={i => i.id} renderItem={({item}) => <Text>{item.id}</Text>} />;\n}\n");
  const r = run();
  assert(r.status === 0, r.out.slice(0, 600));
});
check('defineProp registries can be augmented', () => {
  body('registry', "import {defineProp} from 'react-native-loom';\ndeclare module 'react-native-loom' {\n  interface LoomViewProps {\n    glow?: number;\n  }\n}\ndefineProp('glow', {on: 'View'});\n");
  const r = run();
  assert(r.status === 0, r.out.slice(0, 600));
});
done('types');
