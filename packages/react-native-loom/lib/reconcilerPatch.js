'use strict';

/**
 * The JS renderer's copy of react-reconciler, with Loom's patches applied, under the app's
 * node_modules/.loom/react-reconciler. The npm package is never modified: it stays the source, and the copy is rebuilt
 * when the reconciler or the patches change (a stamp, like `loom materialize` keeps for React Native).
 *
 * Each patch names the code it replaces in every build of the reconciler (development, production, profiling) and
 * must match exactly once in each (or `count` times), or the copy is refused: a new reconciler release fails loudly instead of running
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
  {
    // React Native's renderer is built with `alwaysThrottleRetries` off: a retry render is held back (up to 300 ms
    // since a fallback appeared) only while it still shows a fallback. The npm build holds every retry render.
    name: 'throttle-retries-only-when-suspended',
    find: /\(lanes & 62914560\) === lanes &&(\s*)(\(\(\w+ =\s*globalMostRecentFallbackTime \+\s*(?:300|FALLBACK_THROTTLE_MS))/,
    // The exit status is whatever the switch above it reads: `exitStatus` or a local holding it in production,
    // `startTime` in development.
    replace: (match, space, rest, offset, source) => {
      const switches = [...source.slice(0, offset).matchAll(/switch \((\w+)\) \{/g)];
      const status = switches[switches.length - 1][1];
      return `(lanes & 62914560) === lanes &&${space}3 === ${status} &&${space}${rest}`;
    },
  },
  {
    // ...and its throttle counts from a fallback that appeared, not from one that disappeared.
    name: 'fallback-time-on-appear',
    find: /\(null !== finishedWork\.memoizedState\) !==\s*\(null !== current && null !== current\.memoizedState\) &&(\s*)\(globalMostRecentFallbackTime = (now(?:\$1)?)\(\)\)/,
    replace: (match, space, now) =>
      `null !== finishedWork.memoizedState &&${space}(null === current || null === current.memoizedState) &&${space}(globalMostRecentFallbackTime = ${now}())`,
  },
  {
    // `useSyncExternalStore` without a server value refuses to hydrate, which drops a replayed launch screen for any
    // component that reads a store. There is no server here: the screen was captured from this app, so the store's own
    // value is the one to hydrate with.
    name: 'hydrate-stores-with-their-own-value',
    count: 2, // mount and update
    find: /if \(void 0 === getServerSnapshot\)\s*throw Error\(\s*(?:formatProdErrorMessage\(407\)|"Missing getServerSnapshot[^"]*")\s*\);/,
    replace: () => 'void 0 === getServerSnapshot && (getServerSnapshot = getSnapshot);',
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
  return declareHoistedVars(out, file);
}

/**
 * Metro before 0.88 removes a dead `if` branch together with the `var` declarations hoisted out of it, which strict mode
 * then rejects at the later assignments. The names the reconciler declares inside capability branches are declared at
 * the top of each function that uses them, so every one stays local to its function (and to each recursive call), as
 * the original `var` made it.
 */
const HOISTED_VARS = ['type', 'nextResource', 'prevHostParent', 'prevHostParentIsContainer'];

function declareHoistedVars(source, file) {
  const header = /^( *)function ([\w$]+)\(([^)]*)\) \{\n/gm;
  const all = [...source.matchAll(header)];
  if (all.length === 0) {
    throw new Error(`Loom's react-reconciler functions were not found in ${file}: update lib/reconcilerPatch.js for this reconciler.`);
  }
  const indent = Math.min(...all.map(m => m[1].length));
  const starts = all.filter(m => m[1].length === indent);
  let out = '';
  let last = 0;
  starts.forEach((start, i) => {
    const bodyAt = start.index + start[0].length;
    const end = i + 1 < starts.length ? starts[i + 1].index : source.length;
    const body = source.slice(bodyAt, end);
    const params = start[3].split(',').map(name => name.trim());
    const used = HOISTED_VARS.filter(
      name => !params.includes(name) && new RegExp(`(?<![.\\w$])${name}\\s*=[^=]`).test(body),
    );
    out += source.slice(last, bodyAt);
    if (used.length > 0) {
      out += `${' '.repeat(indent + 2)}var ${used.join(', ')};\n`;
    }
    last = bodyAt;
  });
  return out + source.slice(last);
}

function patchSource(source, file) {
  let out = source;
  for (const patch of PATCHES) {
    const global = new RegExp(patch.find.source, 'g');
    const count = (source.match(global) || []).length;
    const expected = patch.count ?? 1;
    if (count !== expected) {
      throw new Error(`Loom's react-reconciler patch "${patch.name}" matches ${count} times in ${file} (expected ${expected}): update lib/reconcilerPatch.js for this reconciler.`);
    }
    out = out.replace(global, patch.replace);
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
