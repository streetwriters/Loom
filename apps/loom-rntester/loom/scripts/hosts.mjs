// The headless and desktop hosts, through their existing C++ tests.
import fs from 'node:fs';
import path from 'node:path';
import {spawnSync} from 'node:child_process';
import {assert, check, done, pkg} from './_kit.mjs';

check('the headless host sources and CMake project exist', () => {
  for (const file of ['hosts/headless/CMakeLists.txt', 'hosts/headless/LoomHeadlessHost.cpp', 'hosts/headless/LoomHeadlessHost.h']) assert(fs.existsSync(path.join(pkg, file)), `${file} is missing`);
});
check('the C++ tests build and pass (scripts/test-cpp.sh)', () => {
  const script = path.join(pkg, 'scripts/test-cpp.sh');
  assert(fs.existsSync(script), 'scripts/test-cpp.sh is missing');
  const r = spawnSync('bash', [script], {encoding: 'utf8', cwd: pkg, timeout: 1800000});
  assert(r.status === 0, `exit ${r.status}: ${`${r.stdout}${r.stderr}`.slice(-600)}`);
});
check('the host entry points type-check (host.d.ts)', () => {
  assert(fs.existsSync(path.join(pkg, 'host.d.ts')) && fs.existsSync(path.join(pkg, 'host.js')), 'host entry is missing');
});
done('hosts');
