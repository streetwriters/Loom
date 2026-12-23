/**
 * Jest resolver: a Loom override in src/ imports its neighbours by relative path, as the file does in React Native.
 * In an app they sit next to it in the materialized tree; here a neighbour Loom does not override is resolved from the
 * installed react-native, the same file the materialized tree copies.
 */
'use strict';

const fs = require('fs');
const path = require('path');

const SRC = path.join(__dirname, '..', '..', 'src') + path.sep;
// An upstream file under these directories that Loom overrides resolves to the override, as it does in the
// materialized tree, so the event tests run Loom's event dispatch and not the installed copy.
const OVERLAID = ['src/private/webapis/dom/events/', 'src/private/renderer/events/', 'src/private/webapis/dom/nodes/'];

function overlay(resolved, options) {
  if (resolved.startsWith(SRC)) {
    return resolved;
  }
  const upstreamRoot = path.dirname(require.resolve('react-native/package.json', {paths: [options.rootDir || __dirname]})) + path.sep;
  if (!resolved.startsWith(upstreamRoot)) {
    return resolved;
  }
  const relative = resolved.slice(upstreamRoot.length);
  if (!OVERLAID.some(prefix => relative.startsWith(prefix))) {
    return resolved;
  }
  const override = path.join(SRC, relative);
  return fs.existsSync(override) ? override : resolved;
}

module.exports = (request, options) => {
  try {
    return overlay(options.defaultResolver(request, options), options);
  } catch (error) {
    if (!options.basedir.startsWith(SRC) || !request.startsWith('.')) {
      throw error;
    }
    const upstreamRoot = path.dirname(require.resolve('react-native/package.json', {paths: [options.rootDir || __dirname]}));
    const upstreamBase = path.join(upstreamRoot, options.basedir.slice(SRC.length));
    return options.defaultResolver(request, {...options, basedir: upstreamBase});
  }
};
