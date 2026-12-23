'use strict';

/**
 * `loom check-apk`: the native names the libraries of a built APK need and none of its libraries has. A library built
 * with the app fails to link when Loom does not export a name it uses; one shipped already built only fails when the
 * app loads it, which this finds before the app runs.
 */
const {execFileSync} = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

const SHT_DYNSYM = 11;
const STB_GLOBAL = 1;
// C++ and Yoga names: only libraries of the app have them (Android's own libraries export C names).
const APP_NAME = /^(_Z|YG)/;

/** The dynamic symbols of a little-endian ELF file: what it `defines` and what it `needs` (weak references may stay unresolved). */
function dynamicSymbols(file) {
  const b = fs.readFileSync(file);
  if (b.length < 64 || b.readUInt32BE(0) !== 0x7f454c46) {
    return null;
  }
  const wide = b[4] === 2;
  const word = at => (wide ? Number(b.readBigUInt64LE(at)) : b.readUInt32LE(at));
  const sections = word(wide ? 0x28 : 0x20);
  const sectionSize = b.readUInt16LE(wide ? 0x3a : 0x2e);
  const count = b.readUInt16LE(wide ? 0x3c : 0x30);
  const section = i => {
    const at = sections + i * sectionSize;
    return {
      type: b.readUInt32LE(at + 4),
      offset: word(at + (wide ? 0x18 : 0x10)),
      size: word(at + (wide ? 0x20 : 0x14)),
      link: b.readUInt32LE(at + (wide ? 0x28 : 0x18)),
    };
  };
  const defines = [];
  const needs = [];
  for (let i = 0; i < count; i++) {
    const table = section(i);
    if (table.type !== SHT_DYNSYM) {
      continue;
    }
    const names = section(table.link).offset;
    const entry = wide ? 24 : 16;
    for (let at = table.offset + entry; at < table.offset + table.size; at += entry) {
      const start = names + b.readUInt32LE(at);
      const name = b.toString('latin1', start, b.indexOf(0, start));
      const bind = b[at + (wide ? 4 : 12)] >> 4;
      const defined = b.readUInt16LE(at + (wide ? 6 : 14)) !== 0;
      if (defined) {
        defines.push(name);
      } else if (bind === STB_GLOBAL && APP_NAME.test(name)) {
        needs.push(name);
      }
    }
  }
  return {defines, needs};
}

/** `facebook::react::Foo::bar` of a mangled name; the name itself when it is not a plain nested one. */
function readable(name) {
  const m = /^_Z(?:T[ISV]|GV)?N?K?/.exec(name);
  const parts = [];
  for (let rest = m ? name.slice(m[0].length) : ''; ; ) {
    const size = /^\d+/.exec(rest);
    if (size === null) {
      break;
    }
    parts.push(rest.slice(size[0].length, size[0].length + Number(size[0])));
    rest = rest.slice(size[0].length + Number(size[0]));
  }
  return parts.length > 0 ? parts.join('::') : name;
}

/** The unresolved names of the libraries in `dir` (one ABI): `[{library, names}]`. */
function checkLibraries(dir) {
  const libraries = fs
    .readdirSync(dir)
    .filter(name => name.endsWith('.so'))
    .sort()
    .map(library => ({library, symbols: dynamicSymbols(path.join(dir, library))}))
    .filter(l => l.symbols !== null);
  const defined = new Set(libraries.flatMap(l => l.symbols.defines));
  return libraries
    .map(l => ({library: l.library, names: l.symbols.needs.filter(name => !defined.has(name))}))
    .filter(l => l.names.length > 0);
}

/** Checks an APK, prints the result and returns the exit code. */
function checkApk(apk, print = console.log) {
  const out = fs.mkdtempSync(path.join(os.tmpdir(), 'loom-apk-'));
  try {
    execFileSync('unzip', ['-oq', apk, 'lib/*', '-d', out]);
    let failed = false;
    for (const abi of fs.readdirSync(path.join(out, 'lib')).sort()) {
      const problems = checkLibraries(path.join(out, 'lib', abi));
      for (const {library, names} of problems) {
        failed = true;
        print(`✗ ${abi}/${library}: ${names.length} native name(s) no library of the app has`);
        [...new Set(names.map(readable))].slice(0, 10).forEach(name => print(`    ${name}`));
      }
      if (problems.length === 0) {
        print(`✓ ${abi}: every native name is there`);
      }
    }
    if (failed) {
      print('A library above fails to load. Update it, or report the names to Loom if it works on stock React Native.');
    }
    return failed ? 1 : 0;
  } finally {
    fs.rmSync(out, {recursive: true, force: true});
  }
}

module.exports = {checkApk, checkLibraries};
