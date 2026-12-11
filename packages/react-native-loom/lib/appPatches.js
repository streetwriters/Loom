'use strict';

const fs = require('fs');
const os = require('os');
const path = require('path');
const {spawnSync} = require('child_process');

/**
 * The patches an app applies to react-native (pnpm `patchedDependencies`, patch-package, Yarn `.yarn/patches`),
 * found from the project upwards. Files Loom does not replace keep the app's patch through the copy of the installed
 * package; for files Loom replaces, `applyAppPatches` applies the same patch to Loom's copy.
 */
function findAppPatches(projectRoot) {
  for (let dir = path.resolve(projectRoot); ; dir = path.dirname(dir)) {
    const found = patchesIn(dir);
    if (found.length) return found;
    if (path.dirname(dir) === dir) return [];
  }
}

function patchesIn(dir) {
  const files = new Set();
  const add = rel => {
    const file = path.resolve(dir, rel);
    if (fs.existsSync(file)) files.add(file);
  };
  const pnpmKey = /^['"]?react-native@/;
  try {
    const yaml = fs.readFileSync(path.join(dir, 'pnpm-workspace.yaml'), 'utf8');
    for (const line of yaml.split(/\r?\n/)) {
      const m = /^\s*(['"]?react-native@[^:'"\s]+['"]?)\s*:\s*['"]?([^'"\s#]+)['"]?\s*$/.exec(line);
      if (m && pnpmKey.test(m[1])) add(m[2]);
    }
  } catch {}
  try {
    const pkg = JSON.parse(fs.readFileSync(path.join(dir, 'package.json'), 'utf8'));
    const patched = {...(pkg.pnpm && pkg.pnpm.patchedDependencies), ...pkg.patchedDependencies};
    for (const [key, rel] of Object.entries(patched)) if (pnpmKey.test(key)) add(rel);
  } catch {}
  for (const sub of ['patches', '.yarn/patches']) {
    try {
      for (const name of fs.readdirSync(path.join(dir, sub))) {
        if (/^react-native(\+|-npm-).*\.patch$/.test(name)) add(path.join(sub, name));
      }
    } catch {}
  }
  return [...files].sort();
}

/** A patch's per-file chunks, keyed by the path in the `a/` side of its header. */
function splitPatch(text) {
  const chunks = new Map();
  let key = null;
  let lines = [];
  const flush = () => {
    if (key != null) chunks.set(key, (chunks.get(key) || '') + lines.join('\n') + '\n');
  };
  for (const line of text.split(/\r?\n/)) {
    const m = /^diff --git a\/(.+?) b\/.+$/.exec(line);
    if (m) {
      flush();
      key = m[1];
      lines = [];
    }
    if (key != null) lines.push(line);
  }
  flush();
  return chunks;
}

function runPatch(dest, file, extra) {
  return spawnSync('patch', ['-p1', '-F0', '-f', '-s', '-d', dest, '-i', file, ...extra], {stdio: 'ignore'});
}

/**
 * Applies the app's patches to the files Loom replaces in the tree at `dest`. A patch that already holds in Loom's
 * copy is skipped; one that does not apply is reported and leaves Loom's copy as it is.
 */
function applyAppPatches({patchFiles, replaced, dest, log}) {
  if (!patchFiles.length) return;
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'loom-app-patch-'));
  try {
    for (const patchFile of patchFiles) {
      for (const [rel, chunk] of splitPatch(fs.readFileSync(patchFile, 'utf8'))) {
        if (!replaced.has(path.normalize(rel))) continue;
        const chunkFile = path.join(tmp, 'chunk.patch');
        fs.writeFileSync(chunkFile, chunk);
        const probe = runPatch(dest, chunkFile, ['--dry-run']);
        if (probe.error) {
          log(`loom: warning: the \`patch\` command is not available, so the app's patch of ${rel} was not applied to Loom's copy`);
          return;
        }
        if (probe.status === 0) {
          runPatch(dest, chunkFile, []);
          log(`loom: applied ${path.basename(patchFile)} to Loom's ${rel}`);
        } else if (runPatch(dest, chunkFile, ['-R', '--dry-run']).status !== 0) {
          log(`loom: warning: ${path.basename(patchFile)} does not apply to Loom's ${rel}, which Loom replaces; the change is not in the build`);
        }
      }
    }
  } finally {
    fs.rmSync(tmp, {recursive: true, force: true});
  }
}

module.exports = {findAppPatches, applyAppPatches, splitPatch};
