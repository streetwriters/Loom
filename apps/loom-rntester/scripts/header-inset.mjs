#!/usr/bin/env node
// Checks that RNTester's header carries the safe-area top inset in every native snapshot of a flow.
//   node scripts/header-inset.mjs <snapshot dir>
import fs from 'node:fs';
import path from 'node:path';

const dir = process.argv[2];
const header = '0/0/0/0/0/0/0/0/0/2';
const find = node => (node.path === header ? node : (node.children ?? []).map(find).find(Boolean));
let checked = 0;
for (const file of fs.readdirSync(dir).filter(f => f.endsWith('.json'))) {
  const snapshot = JSON.parse(fs.readFileSync(path.join(dir, file), 'utf8'));
  if (snapshot.views == null) continue;
  const node = find(snapshot.views);
  const top = node?.frame?.[1];
  if (top == null || top <= 0) {
    console.log(`header inset missing in ${snapshot.label}: header frame ${JSON.stringify(node?.frame ?? null)}`);
    process.exit(1);
  }
  checked++;
}
if (checked === 0) {
  console.log('header inset: no native snapshot');
  process.exit(1);
}
