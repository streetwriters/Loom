#!/usr/bin/env node
// Fails when the installed react-native has a component prop, event, command or host method with no decision in
// surface/manifest.json, or the manifest names one that react-native no longer has.
// Usage: node scripts/check-surface.mjs [react-native dir]
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createRequire} from 'node:module';
import {extractSurface} from './surface-extract.mjs';

const pkg = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const rn = process.argv[2] ?? path.dirname(createRequire(path.join(process.cwd(), 'x.js')).resolve('react-native/package.json'));
const manifest = JSON.parse(fs.readFileSync(path.join(pkg, 'surface/manifest.json'), 'utf8'));
const DECISIONS = new Set(['implemented', 'emulated', 'passthrough', 'not-in-fabric', 'unsupported']);
const surface = extractSurface(rn);
const problems = [];
let seeded = 0;
let total = 0;

function compare(label, actual, decided) {
  for (const key of actual) if (!(key in decided)) problems.push(`undecided: ${label}.${key}`);
  for (const [key, value] of Object.entries(decided)) {
    const [raw, note] = Array.isArray(value) ? value : [value];
    const decision = raw.replace(/~$/, '');
    total++;
    if (raw.endsWith('~')) seeded++;
    if (!DECISIONS.has(decision)) problems.push(`invalid decision "${decision}": ${label}.${key}`);
    else if (decision === 'unsupported') problems.push(`unsupported: ${label}.${key}`);
    else if (decision === 'not-in-fabric' && !note) problems.push(`missing note: ${label}.${key}`);
    if (!actual.has(key)) problems.push(`stale: ${label}.${key}`);
  }
}

for (const [name, c] of Object.entries(surface.components)) {
  const decided = manifest.components[name];
  if (!decided) {
    problems.push(`undecided component: ${name}`);
    continue;
  }
  for (const kind of ['props', 'events', 'commands']) compare(`${name}.${kind}`, c[kind], decided[kind] ?? {});
}
for (const name of Object.keys(manifest.components)) if (!(name in surface.components)) problems.push(`stale component: ${name}`);
for (const [name, keys] of Object.entries(surface.sections)) compare(name, keys, manifest.sections[name] ?? {});

if (problems.length > 0) {
  console.error(problems.join('\n'));
  console.error(`\n${problems.length} problems against react-native ${JSON.parse(fs.readFileSync(path.join(rn, 'package.json'), 'utf8')).version}; run scripts/gen-surface.mjs, then review the new entries.`);
  process.exit(1);
}
console.log(`surface: every react-native host prop, event, command and method has a decision (${total - seeded} reviewed, ${seeded} seeded and not yet reviewed)`);
