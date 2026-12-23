'use strict';

/**
 * The `reactive` feature: signal and store reads need no hook. Loom state is followed across the project (the flow
 * index, babel/flow.js and babel/flowIndex.js): from a signal or store to every module that imports it, every
 * component it is passed to as a prop, every context it is provided through, every hook that returns it. Wherever it
 * is read, the compiler rewrites the read.
 *
 * 1. A read inside JSX, on a `View` or `Text` of react-native, becomes a binding: the view updates with no render.
 *    So does a read for `value` of a `TextInput` or `Switch` of react-native, and for `selection` of a `TextInput`:
 *    Loom's override of each sends the value to native when the signal changes
 *    (`<TextInput value={amount.value}>` -> `value={amount}`).
 *      <Text>{count.value}</Text>                 ->  <Text>{count}</Text>               (a signal it can see)
 *      <Text>{item.value}</Text>                  ->  <Text>{_loomR.read(item)}</Text>    (the signal, or plain `.value`)
 *      <Text>{count.value * 2}</Text>             ->  <Text>{_loomR.derive(() => count.value * 2)}</Text>
 *      <View style={{opacity: fade.value}} />     ->  <View style={{opacity: fade}} />
 *      <Text>{user.name}</Text>                   ->  <Text>{_loomR.derive(() => user.name)}</Text>  (a store, here a prop)
 *    `derive` evaluates once: an expression that read a signal is a computed value the host binds, one that read none
 *    is its plain value, so a read the compiler is unsure of behaves exactly as written. Only the leaves of a literal
 *    style object or array are rewritten; a read that builds elements, picks a style object, or goes to another
 *    component is left to the render (2). Loom state passed to a library component (one imported from a package,
 *    such as a FlatList's `data`) is passed as `_loomR.snapshot(part)`: an immutable copy whose identity changes when
 *    anything inside it changes, which is what such components compare. An app component gets the state itself.
 *
 * 2. A component (a capitalised function with JSX, under any wrapper) or a hook (`use*`) whose render still reads Loom
 *    state, or may (a prop of a component used as a value somewhere: callers the index cannot see), gets one hook and
 *    a `finally`:
 *      function Profile() { const _t = _loomR.track(); try { ...body... } finally { _t.end(); } }
 *    Every signal read while the body runs subscribes the component, so a write renders it again, as React state
 *    would. A read in a helper it calls counts; a read in a handler, an effect or a callback does not.
 *
 * In development every rewrite is reported to the Loom devtools (`_loomR.report`, the Compiler tab), each with its
 * file:line, the code, and what it became, including the reads left to a render, the components tracked and why.
 */
const nodePath = require('path');
const fs = require('fs');
const flow = require('./flow');
const flowIndex = require('./flowIndex');

const PACKAGE = 'react-native-loom';
const CODE_MAX = 80;

const roots = new Map();
const warnedStale = new Set();

/** Without a project index (no Metro: a test, another bundler): the nearest package.json directory. */
function packageRoot(filename) {
  if (filename == null) {
    return null;
  }
  let dir = nodePath.dirname(filename);
  if (roots.has(dir)) {
    return roots.get(dir);
  }
  const start = dir;
  let found = null;
  for (let depth = 0; depth < 20; depth++) {
    if (fs.existsSync(nodePath.join(dir, 'package.json'))) {
      found = dir;
      break;
    }
    const parent = nodePath.dirname(dir);
    if (parent === dir) {
      break;
    }
    dir = parent;
  }
  roots.set(start, found);
  return found;
}

module.exports = function reactiveFeature(api) {
  const t = api.types;
  const development = api.env() !== 'production';
  const fabricJs = process.env.LOOM_JS_RENDERER === 'fabric';

  // ---- reads -------------------------------------------------------------------------------------

  function valueOf(ctx, path) {
    return ctx.solver.value(ctx.model.refOf(path));
  }

  function isPropsObject(ref) {
    return ref[0] === 'prop' && ref[3] === '*';
  }

  /** A read of Loom state: `x.value` on Loom state (or anything, in a file that imports Loom), a member of Loom state. */
  function isTrackedRead(ctx, path) {
    if ((!path.isMemberExpression() && !path.isOptionalMemberExpression()) || flow.isWriteTarget(path) || flow.isUntrackedMethod(path)) {
      return false;
    }
    const object = path.get('object');
    if (!path.node.computed && t.isIdentifier(path.node.property, {name: 'value'})) {
      if (flow.isSharedValue(object)) {
        return false;
      }
      return ctx.usesLoom || valueOf(ctx, object) > flow.NONE;
    }
    const ref = ctx.model.refOf(object);
    return !isPropsObject(ref) && ctx.solver.value(ref) > flow.NONE;
  }

  /** Whether `path` (or anything in it) reads Loom state. `everyFunction`: skip all nested functions. */
  function reads(ctx, path, everyFunction) {
    if (isTrackedRead(ctx, path)) {
      return true;
    }
    let found = false;
    path.traverse({
      Function(inner) {
        if (everyFunction || flow.runsOutsideRender(inner)) {
          inner.skip();
        }
      },
      'MemberExpression|OptionalMemberExpression'(inner) {
        if (!found && isTrackedRead(ctx, inner)) {
          found = true;
          inner.stop();
        }
      },
    });
    return found;
  }

  // ---- reporting ---------------------------------------------------------------------------------

  function placeOf(ctx, node) {
    return ctx.file + ':' + (node.loc ? node.loc.start.line : 0);
  }

  function codeOf(ctx, node) {
    let code = typeof node.start === 'number' && ctx.code != null ? ctx.code.slice(node.start, node.end) : '';
    code = code.replace(/\s+/g, ' ');
    return code.length > CODE_MAX ? code.slice(0, CODE_MAX - 3) + '...' : code;
  }

  function report(ctx, kind, node, extra) {
    if (development) {
      ctx.entries.push({kind, place: placeOf(ctx, node), code: codeOf(ctx, node), ...extra});
    }
  }

  function runtime(ctx) {
    if (ctx.local === null) {
      ctx.local = ctx.program.scope.generateUid('loomR'); // named only in a file it rewrites
    }
    return t.identifier(ctx.local);
  }

  // ---- 1. JSX reads on View / Text become bindings -----------------------------------------------

  /** A store part read: Loom state, or a member chain on it, with no call in it. */
  function isStorePart(ctx, path) {
    let current = path;
    while (current.isMemberExpression() || current.isOptionalMemberExpression()) {
      if (!current.node.computed && t.isIdentifier(current.node.property, {name: 'value'})) {
        return false;
      }
      current = current.get('object');
    }
    if (!current.isIdentifier()) {
      return false;
    }
    const ref = ctx.model.refOf(path);
    return !isPropsObject(ref) && ctx.solver.value(ref) > flow.NONE;
  }

  function componentNameOf(element) {
    const name = element.node.openingElement.name;
    if (t.isJSXIdentifier(name)) {
      return name.name;
    }
    if (t.isJSXMemberExpression(name)) {
      return 'a component';
    }
    return 'an element';
  }

  /** A host prop or text value that reads Loom state: the signal itself, or a computed value of the expression. */
  function bindLeaf(ctx, path) {
    const node = path.node;
    if (t.isMemberExpression(node) && !node.computed && t.isIdentifier(node.property, {name: 'value'})) {
      const object = path.get('object');
      if (!reads(ctx, object, true)) {
        report(ctx, 'bind', node);
        if (ctx.solver.kindOf(ctx.model.refOf(object)) === 'signal') {
          path.replaceWith(object.node);
        } else {
          path.replaceWith(t.callExpression(t.memberExpression(runtime(ctx), t.identifier('read')), [object.node]));
        }
        return;
      }
    }
    report(ctx, 'derive', node);
    const args = [t.arrowFunctionExpression([], node)];
    if (development) {
      args.push(t.objectExpression([
        t.objectProperty(t.identifier('name'), t.stringLiteral(codeOf(ctx, node))),
        t.objectProperty(t.identifier('source'), t.stringLiteral(placeOf(ctx, node))),
      ]));
    }
    path.replaceWith(t.callExpression(t.memberExpression(runtime(ctx), t.identifier('derive')), args));
    path.skip();
  }

  function leaveToRender(ctx, path, reason) {
    report(ctx, 'render', path.node, {reason});
  }

  function rewriteValue(ctx, path) {
    if (path.isFunction() || path.isJSXElement() || path.isJSXFragment() || !reads(ctx, path, true)) {
      if (!path.isFunction() && !path.isJSXElement() && !path.isJSXFragment() && reads(ctx, path, false) && flow.containsJSX(path)) {
        leaveToRender(ctx, path, 'it builds elements');
      }
      return;
    }
    if (flow.containsJSX(path)) {
      leaveToRender(ctx, path, 'it builds elements');
      return;
    }
    bindLeaf(ctx, path);
  }

  /** A style: the leaves of literal objects and arrays are bound; anything else that reads is left to the render. */
  function rewriteStyle(ctx, path) {
    if (path.isObjectExpression()) {
      for (const property of path.get('properties')) {
        if (property.isObjectProperty()) {
          rewriteStyleValue(ctx, property.get('value'));
        } else if (reads(ctx, property, true)) {
          leaveToRender(ctx, property, 'a spread style');
        }
      }
      return;
    }
    if (path.isArrayExpression()) {
      for (const element of path.get('elements')) {
        if (element.node === null) {
          continue;
        }
        if (element.isObjectExpression() || element.isArrayExpression()) {
          rewriteStyle(ctx, element);
        } else if (reads(ctx, element, true)) {
          leaveToRender(ctx, element, 'a style entry that is not a literal object');
        }
      }
      return;
    }
    if (reads(ctx, path, true)) {
      leaveToRender(ctx, path, 'a style that is not a literal object');
    }
  }

  function rewriteStyleValue(ctx, path) {
    if (path.isObjectExpression() || path.isArrayExpression()) {
      rewriteStyle(ctx, path); // transform: [{scale: s.value}], shadowOffset: {width: w.value}
      return;
    }
    rewriteValue(ctx, path);
  }

  /**
   * Under React Native's own renderer nothing binds: a signal written bare (a child, a prop, a style leaf) becomes its
   * `.value`, and the render that reads it is tracked (2), so the component renders again when it changes.
   */
  function unwrapSignal(ctx, path) {
    if (path.isIdentifier() && ctx.solver.kindOf(ctx.model.refOf(path)) === 'signal') {
      path.replaceWith(t.memberExpression(t.identifier(path.node.name), t.identifier('value')));
      path.skip();
    } else if (path.isObjectExpression()) {
      for (const property of path.get('properties')) {
        if (property.isObjectProperty()) unwrapSignal(ctx, property.get('value'));
      }
    } else if (path.isArrayExpression()) {
      for (const item of path.get('elements')) unwrapSignal(ctx, item);
    }
  }

  function unwrapElement(ctx, element) {
    for (const attribute of element.get('openingElement.attributes')) {
      if (!attribute.isJSXAttribute() || typeof attribute.node.name.name !== 'string' || /^on[A-Z]|^(ref|key|children)$/.test(attribute.node.name.name)) continue;
      const value = attribute.get('value');
      if (value.isJSXExpressionContainer() && !value.get('expression').isJSXEmptyExpression()) unwrapSignal(ctx, value.get('expression'));
    }
    if (ctx.model.hostOf(element) === 'Text') {
      for (const child of element.get('children')) {
        if (child.isJSXExpressionContainer() && !child.get('expression').isJSXEmptyExpression()) unwrapSignal(ctx, child.get('expression'));
      }
    }
  }

  function rewriteElement(ctx, element) {
    if (fabricJs) {
      unwrapElement(ctx, element);
      return;
    }
    const host = ctx.model.hostOf(element);
    const library = host === null && ctx.model.isLibraryElement(element);
    for (const attribute of element.get('openingElement.attributes')) {
      if (!attribute.isJSXAttribute()) {
        if (reads(ctx, attribute, true)) {
          leaveToRender(ctx, attribute, 'a spread prop');
        }
        continue;
      }
      const name = attribute.node.name.name;
      const value = attribute.get('value');
      if (!value.isJSXExpressionContainer() || value.get('expression').isJSXEmptyExpression()) {
        continue;
      }
      const expression = value.get('expression');
      if (typeof name !== 'string' || /^on[A-Z]/.test(name) || name === 'ref' || name === 'key' || name === 'children') {
        continue;
      }
      if (host === null) {
        const signalProps = ctx.model.signalPropsOf(element);
        if (signalProps !== null && signalProps.has(name)) {
          // `TextInput` `value` / `selection`, `Switch` `value`: the component takes the signal and updates natively.
          rewriteValue(ctx, expression);
          continue;
        }
        if (library && isStorePart(ctx, expression)) {
          report(ctx, 'snapshot', expression.node, {reason: 'Loom state passed to <' + componentNameOf(element) + '>'});
          expression.replaceWith(t.callExpression(t.memberExpression(runtime(ctx), t.identifier('snapshot')), [expression.node]));
          expression.skip();
        } else if (!expression.isFunction() && reads(ctx, expression, true)) {
          leaveToRender(ctx, expression, 'passed to <' + componentNameOf(element) + '>, which is not a View or Text');
        }
        continue;
      }
      if (name === 'style') {
        rewriteStyle(ctx, expression);
      } else {
        rewriteValue(ctx, expression);
      }
    }
    if (host !== 'Text') {
      return;
    }
    for (const child of element.get('children')) {
      if (child.isJSXExpressionContainer() && !child.get('expression').isJSXEmptyExpression()) {
        rewriteValue(ctx, child.get('expression'));
      }
    }
  }

  // ---- 2. renders that read Loom state re-render on it -------------------------------------------

  /** Whether the render of `fn` reads Loom state, and the read that says so (for the report). */
  function renderDecision(ctx, fn) {
    const found = ctx.model.collect(fn);
    let best = flow.NONE;
    let because = null;
    const consider = (value, node, via) => {
      if (value > best) {
        best = value;
        because = {node, via};
      }
    };
    for (const read of found.reads) {
      consider(ctx.solver.value(read.ref), read.node, 'read');
    }
    for (const read of found.weak) {
      if (ctx.solver.value(read.ref) === flow.LOOM) {
        consider(flow.LOOM, read.node, 'read');
      }
    }
    for (const call of found.calls) {
      if (best === flow.LOOM) {
        break;
      }
      consider(ctx.solver.callValue(call.ref, call.args), call.node, 'call');
    }
    return {value: best, because};
  }

  function reasonOf(ctx, decision) {
    const code = decision.because !== null ? codeOf(ctx, decision.because.node) : '';
    if (decision.value === flow.LOOM) {
      return decision.because.via === 'call' ? 'calls ' + code + ', which reads Loom state' : 'reads Loom state: ' + code;
    }
    return (decision.because.via === 'call' ? 'calls ' + code + ', which' : code) + ' may read Loom state (it comes from a caller the compiler cannot see)';
  }

  function injectTracking(ctx, fn, name, reason) {
    report(ctx, 'track', fn.node, {component: name, code: name, reason});
    const tracker = fn.scope.generateUidIdentifier('loomTrack');
    const args = development ? [t.stringLiteral(name), t.stringLiteral(placeOf(ctx, fn.node))] : [];
    const begin = t.variableDeclaration('const', [
      t.variableDeclarator(tracker, t.callExpression(t.memberExpression(runtime(ctx), t.identifier('track')), args)),
    ]);
    const end = t.expressionStatement(t.callExpression(t.memberExpression(tracker, t.identifier('end')), []));
    const body = fn.node.body;
    const block = t.isBlockStatement(body) ? body : t.blockStatement([t.returnStatement(body)]);
    const directives = block.directives || [];
    fn.get('body').replaceWith(
      t.blockStatement([begin, t.tryStatement(t.blockStatement(block.body), null, t.blockStatement([end]))], directives),
    );
  }

  // ---- staleness in a running Metro ------------------------------------------------------------------

  /**
   * Development, with the project index: this file's fresh summary changed what flows into other files (a prop it
   * passes, an export, what an exported helper reads). Those files were compiled against the index of this Metro
   * start and are not compiled again until Metro restarts, so say so, once per file.
   */
  function checkStale(ctx, index, previous) {
    if (warnedStale.has(ctx.filename)) {
      return;
    }
    const targets = new Set();
    for (const [key] of ctx.solver.table) {
      const file = key.split('|')[1];
      if (file !== ctx.filename && ctx.solver.nodeValue(key) > ctx.solver.heldValue(key)) {
        targets.add(nodePath.relative(index.root, file));
      }
    }
    if (previous != null) {
      const before = flow.createSolver(file => (file === ctx.filename ? previous : ctx.summaryOf(file)), index.held);
      const was = JSON.stringify(flowIndex.outgoingOf(ctx.filename, previous, before));
      const now = JSON.stringify(flowIndex.outgoingOf(ctx.filename, ctx.model.summary, ctx.solver));
      if (was !== now) {
        targets.add('the files that import it');
      }
    }
    if (targets.size > 0) {
      warnedStale.add(ctx.filename);
      console.warn(
        'react-native-loom: ' + nodePath.relative(index.root, ctx.filename) + ' changed how Loom state reaches ' +
          [...targets].join(', ') + '. Restart Metro to compile them again; until then they may not update on it.',
      );
    }
  }

  // ---- the program -------------------------------------------------------------------------------

  return {
    programEnter(program, state) {
      const filename = state.file.opts.filename || null;
      const code = state.file.code || '';
      const mentionsLoom = code.indexOf(PACKAGE) !== -1 || code.indexOf('react-native/Libraries/Loom') !== -1;
      if (filename !== null && filename.indexOf(nodePath.sep + 'node_modules' + nodePath.sep) !== -1 && !mentionsLoom) {
        return; // a dependency gets only snapshots: plain values
      }
      if (!mentionsLoom && program.node.directives.some(directive => directive.value.value === 'worklet-module')) {
        return; // a worklet's own module (Worklets' Bundle Mode): no file, so nothing to index
      }
      const dir = process.env.LOOM_FLOW_DIR;
      const index = dir ? flowIndex.load(dir) : null;
      const root = index !== null ? index.root : packageRoot(filename);
      const ctx = {
        filename,
        file: (filename || 'unknown').split('/').slice(-2).join('/'),
        code,
        entries: [],
        local: null,
        program,
        model: null,
        solver: null,
        usesLoom: false,
        summaryOf: null,
      };
      ctx.model = flow.createModel(program, filename, {types: t, resolve: flow.resolverFor(root), ignore: () => ctx.local});
      ctx.usesLoom = ctx.model.usesLoom;
      ctx.summaryOf = file =>
        file === filename ? ctx.model.summary : index !== null && index.summaries.has(file) ? index.summaries.get(file) : flowIndex.lazySummary(file, root);
      ctx.solver = flow.createSolver(ctx.summaryOf, index !== null ? index.held : undefined);
      if (filename !== null) {
        ctx.solver.solve([filename]);
      }
      if (index !== null && filename !== null && filename.startsWith(index.root + nodePath.sep)) {
        const previous = index.summaries.get(filename);
        if (JSON.stringify(previous) !== JSON.stringify(ctx.model.summary)) {
          flowIndex.recordUpdate(dir, filename, ctx.model.summary);
          if (development && previous !== undefined) {
            checkStale(ctx, index, previous);
          }
        }
      }

      program.traverse({
        Function(fn) {
          if (flow.isWidgetFunction(fn) || flow.isJestMockFactory(fn)) {
            fn.skip();
          }
        },
        JSXElement(element) {
          rewriteElement(ctx, element);
        },
      });
      ctx.solver.reset();
      const untracked = [];
      program.traverse({
        Function(fn) {
          if (flow.isWidgetFunction(fn) || flow.isJestMockFactory(fn)) {
            fn.skip();
            return;
          }
          const info = ctx.model.fnInfo(fn);
          if (info === null || info === undefined || (info.kind !== 'component' && info.kind !== 'hook')) {
            return;
          }
          const decision = renderDecision(ctx, fn);
          if (decision.value > flow.NONE) {
            injectTracking(ctx, fn, info.name, reasonOf(ctx, decision));
          } else if (development) {
            untracked.push({fn: fn.node, name: info.name});
          }
        },
      });
      if (ctx.local === null) {
        return;
      }
      for (const entry of untracked) {
        report(ctx, 'untracked', entry.fn, {component: entry.name, code: entry.name, reason: 'its render reads no Loom state'});
      }
      program.unshiftContainer(
        'body',
        t.importDeclaration([t.importSpecifier(t.identifier(ctx.local), t.identifier('__loom'))], t.stringLiteral(ctx.model.loomSource || PACKAGE)),
      );
      if (development && ctx.entries.length > 0) {
        program.pushContainer(
          'body',
          t.expressionStatement(
            t.callExpression(t.memberExpression(t.identifier(ctx.local), t.identifier('report')), [
              t.stringLiteral(ctx.file),
              t.valueToNode(ctx.entries),
            ]),
          ),
        );
      }
      program.scope.crawl();
    },
    programExit() {},
    jsxElement() {},
  };
};
