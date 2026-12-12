/**
 * Jest resolver: a Loom override in src/ imports its neighbours by relative path, as the file does in React Native.
 * In an app they sit next to it in the materialized tree; here a neighbour Loom does not override is resolved from the
 * installed react-native, the same file the materialized tree copies.
 */
'use strict';

const fs = require('fs');
const path = require('path');

const SRC = path.join(__dirname, '..', '..', 'src') + path.sep;
// The feature packages' own trees: laid out like React Native's, they sit next to Loom's files once materialized.
const FEATURE_SRCS = ['list', 'paint', 'transitions', 'startup'].map(name => path.join(__dirname, '..', '..', '..', name, 'src') + path.sep);

// An upstream file under these directories that Loom overrides resolves to the override, as it does in the
// materialized tree, so the event tests run Loom's event dispatch and not the installed copy.
const OVERLAID = ['src/private/webapis/dom/events/', 'src/private/renderer/events/', 'src/private/webapis/dom/nodes/'];

function overlay(resolved, options) {
  // A stand-in of Loom's resolves to the feature package's file, as it does once the package is materialized.
  if (resolved.startsWith(SRC)) {
    const relative = resolved.slice(SRC.length);
    for (const feature of FEATURE_SRCS) {
      const replacement = path.join(feature, relative);
      if (fs.existsSync(replacement)) {
        return replacement;
      }
    }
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
    const out = overlay(options.defaultResolver(request, options), options);
    if (process.env.CI && /ViewNativeComponent|NativeSourceCode/.test(request)) console.log('RESOLVE', request, 'from', options.basedir, '->', out);
    return out;
  } catch (error) {
    const feature = FEATURE_SRCS.find(dir => options.basedir.startsWith(dir));
    if (feature !== undefined && request.startsWith('.')) {
      try {
        return options.defaultResolver(request, {...options, basedir: path.join(SRC, options.basedir.slice(feature.length))});
      } catch {}
    }
    const base = feature !== undefined ? feature : SRC;
    if (!options.basedir.startsWith(base) || !request.startsWith('.')) {
      throw error;
    }
    const upstreamRoot = path.dirname(require.resolve('react-native/package.json', {paths: [options.rootDir || __dirname]}));
    const upstreamBase = path.join(upstreamRoot, options.basedir.slice(base.length));
    const out = options.defaultResolver(request, {...options, basedir: upstreamBase});
    if (process.env.CI && /ViewNativeComponent|NativeSourceCode/.test(request)) console.log('RESOLVE-FALLBACK', request, 'from', options.basedir, '->', out);
    return out;
  }
};
