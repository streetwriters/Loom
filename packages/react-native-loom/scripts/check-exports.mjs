#!/usr/bin/env node
// Compares the symbols the native libraries of two builds export: nothing stock React Native exports may be missing
// from Loom's, or a library linked against it stops loading.
//
//   node scripts/check-exports.mjs <stock> <loom>
//
// Each side is an APK, an AAR or a folder of .so files, of the same ABI, or one iOS framework binary. Needs the NDK's
// llvm-nm (ANDROID_HOME) or, for iOS, Xcode's nm. Exits 1 when a symbol is missing.
import {execFileSync} from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const [stock, loom] = process.argv.slice(2);
if (loom == null) {
  console.error('usage: check-exports.mjs <stock> <loom>');
  process.exit(2);
}

// Emitted by the compiler wherever an inline function or template happens to be instantiated; no library links to them here.
const GENERATED = /std::__(ndk)?1::|^guard variable for |facebook::jni::|facebook::react::EventEmitterWrapper/;

const entries = folder => fs.readdirSync(folder).filter(name => !name.startsWith('.'));
const run = (command, args) => execFileSync(command, args, {encoding: 'utf8', maxBuffer: 512 << 20});

function ndkTool(name) {
  const root = path.join(process.env.ANDROID_HOME ?? path.join(os.homedir(), 'Library/Android/sdk'), 'ndk');
  const version = entries(root).sort((a, b) => a.localeCompare(b, 'en', {numeric: true})).at(-1);
  const host = path.join(root, version, 'toolchains/llvm/prebuilt');
  return path.join(host, entries(host)[0], 'bin', name);
}

function libraries(input) {
  if (/\.(apk|aar)$/.test(input)) {
    const out = fs.mkdtempSync(path.join(os.tmpdir(), 'loom-exports-'));
    run('unzip', ['-oq', input, '*.so', '-d', out]);
    return libraries(out);
  }
  if (!fs.statSync(input).isDirectory()) {
    return new Map([['binary', input]]);
  }
  const files = fs.readdirSync(input, {recursive: true}).filter(file => file.endsWith('.so'));
  return new Map(files.map(file => [path.basename(file), path.join(input, file)]));
}

function exported(file) {
  const text = file.endsWith('.so')
    ? run(ndkTool('llvm-nm'), ['-D', '-C', '--defined-only', file])
    : run('xcrun', ['nm', '-gUC', file]);
  return new Set(text.split('\n').map(line => line.replace(/^\s*[0-9a-f]*\s+\S\s+/, '')).filter(Boolean));
}

let failed = false;
const theirs = libraries(stock);
const ours = libraries(loom);
for (const [name, file] of theirs) {
  const mine = ours.get(name);
  if (mine == null) {
    console.log(`${name}: missing`);
    failed = true;
    continue;
  }
  const have = exported(mine);
  const missing = [...exported(file)].filter(symbol => !have.has(symbol) && !GENERATED.test(symbol));
  const size = target => `${(fs.statSync(target).size / 1024).toFixed(0)} KB`;
  console.log(`${name}: ${size(file)} -> ${size(mine)}, ${missing.length} missing`);
  for (const symbol of missing) {
    console.log(`  ${symbol}`);
    failed = true;
  }
}
process.exit(failed ? 1 : 0);
