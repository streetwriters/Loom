#!/usr/bin/env node
// Regenerates surface/manifest.json from the installed react-native: every host component with its props,
// events and commands. New entries are decided by whether Loom's sources mention the name; existing decisions
// are kept. Usage: node scripts/gen-surface.mjs [react-native dir]
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createRequire} from 'node:module';
import {extractSurface} from './surface-extract.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const pkg = path.resolve(here, '..');
const rn = process.argv[2] ?? path.dirname(createRequire(path.join(process.cwd(), 'x.js')).resolve('react-native/package.json'));
const file = path.join(pkg, 'surface/manifest.json');

const previous = fs.existsSync(file) ? JSON.parse(fs.readFileSync(file, 'utf8')) : {components: {}};
const surface = extractSurface(rn);

const sources = [];
(function read(dir) {
  for (const e of fs.readdirSync(dir, {withFileTypes: true})) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) {
      if (!['node_modules', '__tests__', 'tests'].includes(e.name)) read(p);
    } else if (/\.(js|cpp|h|mm|kt|java|ts)$/.test(e.name) && /loom/i.test(p.slice(pkg.length))) sources.push(fs.readFileSync(p, 'utf8'));
  }
})(path.join(pkg, 'src'));
for (const sibling of ['list', 'paint', 'transitions', 'startup']) {
  const dir = path.join(pkg, '..', sibling, 'src');
  if (fs.existsSync(dir)) (function read(d) {
    for (const e of fs.readdirSync(d, {withFileTypes: true})) {
      const p = path.join(d, e.name);
      if (e.isDirectory()) read(p);
      else if (/\.(js|cpp|h|mm|kt|java)$/.test(e.name)) sources.push(fs.readFileSync(p, 'utf8'));
    }
  })(dir);
}
const corpus = sources.join('\n');
const mentioned = name => new RegExp(`["'\\b.]${name}\\b`).test(corpus) || corpus.includes(`"${name}"`);

const out = {rn: JSON.parse(fs.readFileSync(path.join(rn, 'package.json'), 'utf8')).version, components: {}};
for (const [name, c] of Object.entries(surface.components).sort(([a], [b]) => a.localeCompare(b))) {
  const prev = previous.components[name] ?? {};
  const entry = {props: {}, events: {}, commands: {}};
  for (const kind of ['props', 'events', 'commands']) {
    for (const key of [...c[kind]].sort()) {
      entry[kind][key] = prev[kind]?.[key] ?? (mentioned(key) ? 'implemented' : 'passthrough');
    }
  }
  out.components[name] = entry;
}
out.sections = {};
for (const [name, names] of Object.entries(surface.sections)) {
  out.sections[name] = {};
  for (const key of [...names].sort()) out.sections[name][key] = previous.sections?.[name]?.[key] ?? (name === 'nativeAnimated' ? 'passthrough' : mentioned(key) ? 'implemented' : 'unsupported');
}
fs.mkdirSync(path.dirname(file), {recursive: true});
fs.writeFileSync(file, JSON.stringify(out, null, 1) + '\n');
console.log(`${Object.keys(out.components).length} components`);
