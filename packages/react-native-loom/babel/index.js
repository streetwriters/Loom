'use strict';

/**
 * `react-native-loom/babel`: the one Babel plugin of Loom. Features are switched by options (all default true)
 * and each one is a module of its own:
 *
 *   plugins: [['react-native-loom/babel', {fold: true, signals: true}]]
 *
 * - `reactive`: signal and store reads need no hook. A read in a `View` or `Text` prop or text becomes a binding (no
 *   render); a read left in a component's body re-renders it (babel/reactive.js). Runs first, so the features below
 *   see the bindings it made.
 * - `fold`: host JSX trees (`View` from react-native) become one hoisted descriptor and one `LoomBlock` element
 *   per render (babel/fold.js). It is a no-op under any other renderer: the same code builds the plain elements.
 * - `signals`: development names and source for signals (babel/signals.js). No semantic change.
 * - `paint`: a `paint(...)` call in a component that reads nothing from the component is built once, on first
 *   use, not on every render (babel/paint.js).
 * - `listBind`: how each component's props reach its views, so LoomList binds recycled cells natively
 *   (babel/listBind.js). Outside a LoomList the added props are `undefined`.
 */
const {isWidgetFunction} = require('./flow');

module.exports = function loomBabel(api, options) {
  const platform = typeof api?.caller === 'function' ? api.caller(caller => caller?.platform) : undefined;
  if (platform === 'web') {
    return {name: 'react-native-loom', visitor: {}};
  }
  const settings = {reactive: true, fold: true, signals: true, listBind: true, paint: true, ...(options || {})};
  const features = [];
  if (settings.reactive !== false) {
    features.push(require('./reactive')(api, settings));
  }
  // First: it rewrites JSX (bindings, provenance, visibility) that the fold then folds like any other.
  if (settings.listBind !== false) {
    features.push(require('./listBind')(api, settings));
  }
  if (settings.fold !== false) {
    features.push(require('./fold')(api, settings));
  }
  if (settings.signals !== false) {
    features.push(require('./signals')(api, settings));
  }
  if (settings.paint !== false) {
    features.push(require('./paint')(api, settings));
  }
  return {
    name: 'react-native-loom',
    visitor: {
      Program: {
        enter(path, state) {
          for (const feature of features) {
            feature.programEnter(path, state);
          }
        },
        exit(path, state) {
          for (const feature of features) {
            feature.programExit(path, state);
          }
        },
      },
      // The per-node features leave expo-widgets 'widget' functions as written (the other passes skip them themselves).
      Function: {
        enter(path, state) {
          if (isWidgetFunction(path)) {
            state.loomWidgetDepth = (state.loomWidgetDepth || 0) + 1;
          }
        },
        exit(path, state) {
          if (isWidgetFunction(path)) {
            state.loomWidgetDepth--;
          }
        },
      },
      CallExpression(path, state) {
        if (state.loomWidgetDepth > 0) {
          return;
        }
        for (const feature of features) {
          if (feature.callExpression !== undefined) {
            feature.callExpression(path, state);
          }
        }
      },
      JSXElement: {
        enter(path, state) {
          if (state.loomWidgetDepth > 0) {
            return;
          }
          for (const feature of features) {
            feature.jsxElement(path, state);
            if (path.removed || !path.node || path.node.type !== 'JSXElement') {
              return;
            }
          }
        },
      },
    },
  };
};
