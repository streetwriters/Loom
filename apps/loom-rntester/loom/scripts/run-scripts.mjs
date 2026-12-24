// Runs every scripted test of the Loom tab and prints one line per script. Usage: node loom/scripts/run-scripts.mjs [name...]
import fs from 'node:fs';
import path from 'node:path';
import {spawnSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';

const dir = path.dirname(fileURLToPath(import.meta.url));
const only = process.argv.slice(2);
const names = fs.readdirSync(dir).filter(f => f.endsWith('.mjs') && !f.startsWith('_') && f !== 'run-scripts.mjs').map(f => f.slice(0, -4)).filter(n => !only.length || only.includes(n));
let failed = 0;
for (const name of names) {
  const r = spawnSync(process.execPath, [path.join(dir, `${name}.mjs`)], {encoding: 'utf8', timeout: 3600000});
  process.stdout.write(r.stdout);
  process.stderr.write(r.stderr);
  if (r.status !== 0) failed += 1;
}
console.log(`${names.length - failed}/${names.length} scripts passed`);
process.exit(failed ? 1 : 0);
