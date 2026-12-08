#!/usr/bin/env node
'use strict';
// Makes sure the installed variants are compiled the way a store delivers them (baseline profile + speed-profile),
// for recordings and one-off runs that do not go through run.js.
//
//   node bench/ensure-compiled.js <adb serial> [stock,js]
const {AndroidDevice} = require('./lib/android');

const [serial, list = 'stock,js'] = process.argv.slice(2);
if (!serial) {
  console.error('usage: node bench/ensure-compiled.js <adb serial> [variants]');
  process.exit(2);
}
const dev = new AndroidDevice(serial);
for (const v of list.split(',')) {
  console.log(`${v}: ${dev.ensureCompiled(v)}`);
}
