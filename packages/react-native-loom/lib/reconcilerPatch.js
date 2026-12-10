'use strict';

/**
 * The JS renderer's copy of react-reconciler, with Loom's patches applied, under the app's
 * node_modules/.loom/react-reconciler. The npm package is never modified: it stays the source, and the copy is rebuilt
 * when the reconciler or the patches change (a stamp, like `loom materialize` keeps for React Native).
 *
 * Each patch names the code it replaces in every build of the reconciler (development, production, profiling) and
 * must match exactly once in each, or the copy is refused: a new reconciler release fails loudly instead of running
 * unpatched.
 */
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const BUILDS = ['react-reconciler.development.js', 'react-reconciler.production.js', 'react-reconciler.profiling.js'];

const PATCHES = [
  {
    // Lazy context propagation (`propagateParentContextChanges`): every fiber that bails out next to the path of an
    // update walks up toward the root, checking the context providers above it, and only the fiber itself is marked
    // as done. A LoomList catch-up renders a few cells deep in an app's tree, so each of their many siblings walks the
    // whole depth again. When a walk found no changed provider, every ancestor it passed has none above it either:
    // they are marked as done too, and the next sibling's walk stops at its parent. Ancestors past a fiber that read a
    // context in this render (524288, NeedsPropagation) are left as React leaves them.
    name: 'context-walk-once',
    find: /(parent = parent\.return;\s*\}\s*null !== current &&\s*propagateContextChanges\(\s*workInProgress,\s*current,\s*renderLanes,\s*forcePropagateEntireTree\s*\);)(\s*)(workInProgress\.flags \|= 262144;)/,
    replace: (match, before, space, after) =>
      before +
      space +
      'if (null === current)' +
      space +
      '  for (var loomCleared = workInProgress.return; null !== loomCleared && loomCleared !== parent && 0 === (loomCleared.flags & 524288); loomCleared = loomCleared.return)' +
      space +
      '    loomCleared.flags |= 262144;' +
      space +
      after,
  },
];

/**
 * The host capabilities Loom's host config (`LoomHostConfig.js`) declares, as constants. The reconciler reads each from
 * the config at runtime and branches on it; with the values fixed, a branch for a capability Loom lacks (persistent
 * mode, resources, singletons, test selectors) is code the bytecode no longer carries.
 */
const HOST_CAPABILITIES = {
  supportsMutation: '!0',
  supportsPersistence: '!1',
  supportsHydration: '!0',
  supportsMicrotasks: '!0',
  supportsTestSelectors: '!1',
  supportsResources: '!1',
  supportsSingletons: '!1',
};

function fixHostCapabilities(source, file) {
  let out = source;
  for (const [name, value] of Object.entries(HOST_CAPABILITIES)) {
    const declaration = new RegExp(`(?<![.\\w])${name} = \\$\\$\\$config\\.${name}`, 'g');
    const count = (out.match(declaration) || []).length;
    if (count !== 1) {
      throw new Error(`Loom's react-reconciler host capability "${name}" is declared ${count} times in ${file} (expected 1): update lib/reconcilerPatch.js for this reconciler.`);
    }
    out = out.replace(declaration, `_unused_${name} = $$$$$$config.${name}`);
    out = out.replace(new RegExp(`(?<![.\\w])${name}\\b(?! = \\$\\$\\$)`, 'g'), `(${value})`);
  }
  return out;
}

function patchSource(source, file) {
  let out = source;
  for (const patch of PATCHES) {
    const global = new RegExp(patch.find.source, 'g');
    const count = (source.match(global) || []).length;
    if (count !== 1) {
      throw new Error(`Loom's react-reconciler patch "${patch.name}" matches ${count} times in ${file} (expected 1): update lib/reconcilerPatch.js for this reconciler.`);
    }
    out = out.replace(patch.find, patch.replace);
  }
  return fixHostCapabilities(out, file);
}

function patchesHash() {
  const h = crypto.createHash('sha256');
  h.update(fs.readFileSync(__filename));
  return h.digest('hex');
}

function copyDir(from, to) {
  fs.mkdirSync(to, {recursive: true});
  for (const entry of fs.readdirSync(from, {withFileTypes: true})) {
    if (entry.name === 'node_modules') {
      continue;
    }
    const source = path.join(from, entry.name);
    const target = path.join(to, entry.name);
    if (entry.isDirectory()) {
      copyDir(source, target);
    } else {
      fs.copyFileSync(source, target);
    }
  }
}

/** The patched copy for `projectRoot`, written when missing or stale. `sourceDir` is the npm package. */
function patchedReconcilerDir(projectRoot, sourceDir) {
  const dest = path.join(projectRoot, 'node_modules', '.loom', 'react-reconciler');
  const version = JSON.parse(fs.readFileSync(path.join(sourceDir, 'package.json'), 'utf8')).version;
  const stamp = JSON.stringify({version, source: fs.realpathSync(sourceDir), patches: patchesHash()});
  const stampFile = path.join(dest, '.loom-stamp.json');
  try {
    if (fs.readFileSync(stampFile, 'utf8') === stamp) {
      return dest;
    }
  } catch {}
  // Built next to the destination and swapped in, so a Metro reading the old copy never sees half a package.
  const staging = dest + '.tmp-' + process.pid;
  fs.rmSync(staging, {recursive: true, force: true});
  copyDir(sourceDir, staging);
  for (const build of BUILDS) {
    const file = path.join(staging, 'cjs', build);
    if (fs.existsSync(file)) {
      fs.writeFileSync(file, patchSource(fs.readFileSync(file, 'utf8'), build));
    }
  }
  fs.writeFileSync(path.join(staging, '.loom-stamp.json'), stamp);
  fs.rmSync(dest, {recursive: true, force: true});
  fs.renameSync(staging, dest);
  return dest;
}

module.exports = {patchedReconcilerDir, patchSource, PATCHES};
